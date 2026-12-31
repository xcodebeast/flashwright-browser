// RTCPeerConnection below its session descriptions: ICE, DTLS, SRTP, data channels, and the sound and pictures on them.
//
// One thread does all the work. What comes from the page and from libjuice's own thread waits in an inbox, so nothing here
// needs a lock but that. The page writes and reads the SDP and says here what was agreed.
#include "fwm.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
#define gmtime_r(time, into) gmtime_s(into, time)
#else
#include <arpa/inet.h>
#endif
#include <libavcodec/avcodec.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <opus/opus.h>
#include "juice.h"
#include "srtp.h"
#include "usrsctp.h"

enum { // from the page
    IN_PC_NEW = IN_RTC_FIRST, IN_PC_GATHER, IN_PC_REMOTE, IN_PC_CANDIDATE, IN_PC_CLOSE, IN_PC_RESTART,
    IN_DC_OPEN, IN_DC_SEND, IN_DC_CLOSE, IN_SEND_SOUND, IN_SEND_PICTURE, IN_RECEIVERS, IN_PULL, IN_WATCH, IN_STATS,
    FROM_JUICE_DATA = 100, FROM_JUICE_STATE, FROM_JUICE_CANDIDATE, FROM_JUICE_DONE,
};
enum { // to the page
    OUT_PC_READY = OUT_RTC_FIRST, OUT_ICE, OUT_DTLS, OUT_CANDIDATE, OUT_DC_NEW, OUT_DC_OPEN, OUT_DC_MESSAGE, OUT_DC_CLOSED, OUT_DC_DRAINED,
    OUT_ACTIVE, OUT_PULLED, OUT_PICTURE, OUT_STATS, OUT_SCTP,
};
#define MTU 1200
#define SLOTS 512
#define PLAY_RATE 48000
#define PLAY_FRAMES (PLAY_RATE) // a second

typedef struct Item { struct Item *next; uint8_t op; uint32_t id; uint32_t agent; size_t len; uint8_t data[]; } Item;
typedef struct { uint16_t seq, len; bool filled; uint8_t *data; } Slot;

typedef struct Channel {
    struct Channel *next;
    uint16_t stream;
    bool agreed, closing, ordered; // agreed: the other side knows it, so it may skip the order
    int kind; // 0 reliable, 1 retransmits, 2 lifetime
    uint32_t limit;
    Item *first, *last; // waiting for room, or for the association
    uint8_t *part; size_t part_len; // a message still coming in
} Channel;

typedef struct Sender {
    struct Sender *next;
    uint32_t ssrc;
    bool video;
    uint8_t pt;
    uint16_t seq;
    uint32_t stamp;
    double last; // when something was sent, in ms
    uint64_t packets, bytes, frames, keys, plis, nacks, resent;
    Voice *voice; int rate, channels, out;
    Vp8 *vp8; int w, h, kbps; bool want_key;
    Slot sent[SLOTS];
    double report, rtt, lost_share; int64_t lost;
    double level, energy, duration;
} Sender;

typedef struct Receiver {
    struct Receiver *next;
    uint32_t track, ssrc;
    bool video, active, watched;
    char mid[17];
    uint8_t pt;
    Slot slots[SLOTS];
    bool started; uint16_t newest, wanted; uint32_t cycles, base;
    uint64_t packets, bytes; int64_t lost;
    uint32_t expected_before, received_before;
    double transit, jitter; uint32_t sr_mid; double sr_at;
    // Sound
    OpusDecoder *opus; bool playing; int held;
    float *pcm; uint64_t written, read;
    double level, energy, duration, delay; uint64_t emitted, concealed, delay_n;
    // Pictures
    AVCodecContext *vp8; bool need_key; double gap, pli_at; uint64_t frames, keys, plis, nacks; int w, h;
    uint8_t *frame; size_t frame_len, frame_cap; bool frame_bad;
} Receiver;

typedef struct Call {
    struct Call *next;
    Calls *all;
    uint32_t id;
    juice_agent_t *juice; uint32_t agent; // which of its agents: an ICE restart makes a new one
    bool relay_only, connected, gone;
    juice_turn_server_t turn[2]; int turns; char *stun; uint16_t stun_port;
    // DTLS
    mbedtls_ssl_context ssl; mbedtls_ssl_config conf; bool ssl_up, client, remote_known, secure, failed;
    uint8_t fingerprint[32];
    const uint8_t *dgram; size_t dgram_len;
    double timer_mid, timer_end;
    uint8_t master[48], randoms[64]; bool keyed;
    srtp_t in, out;
    // SCTP
    struct socket *sctp; bool sctp_up; uint16_t sctp_port; Channel *channels;
    Sender *senders; Receiver *receivers; uint8_t mid_ext;
    char cname[17];
    uint64_t bytes_in, bytes_out, packets_in, packets_out, dc_in, dc_out, dcb_in, dcb_out; double since;
} Call;

struct Calls {
    Port *port;
    pthread_mutex_t lock; pthread_cond_t wake;
    Item *first, *last; bool stop, running;
    Call *list; uint32_t agents;
    mbedtls_entropy_context entropy; mbedtls_ctr_drbg_context rng; mbedtls_pk_context key; mbedtls_x509_crt cert; uint8_t digest[32];
    bool ready, sctp; double sctp_tick;
};

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint32_t rnd(Calls *c) { uint32_t v; mbedtls_ctr_drbg_random(&c->rng, (uint8_t *)&v, 4); return v; }
static void post(Calls *c, uint8_t op, uint32_t id, uint32_t agent, const void *data, size_t len) {
    Item *i = malloc(sizeof *i + len + 1);
    if (!i) abort();
    *i = (Item){.op = op, .id = id, .agent = agent, .len = len};
    if (len) memcpy(i->data, data, len);
    i->data[len] = 0;
    pthread_mutex_lock(&c->lock);
    if (c->last) c->last->next = i; else c->first = i;
    c->last = i;
    pthread_cond_signal(&c->wake);
    pthread_mutex_unlock(&c->lock);
}

// ---- Sending ----

static void raw_send(Call *c, const uint8_t *p, size_t n) {
    if (c->juice && juice_send(c->juice, (const char *)p, n) == 0) { c->bytes_out += n; c->packets_out++; }
}
static void send_rtp(Call *c, uint8_t *p, int n) { if (c->out && srtp_protect(c->out, p, &n) == srtp_err_status_ok) raw_send(c, p, n); }
static void send_rtcp(Call *c, uint8_t *p, int n) { if (c->out && srtp_protect_rtcp(c->out, p, &n) == srtp_err_status_ok) raw_send(c, p, n); }
static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint16_t get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void slot_put(Slot *s, uint16_t seq, const uint8_t *data, size_t len) {
    free(s->data);
    s->data = malloc(len + SRTP_MAX_TRAILER_LEN + 8);
    if (!s->data) abort();
    memcpy(s->data, data, len);
    s->seq = seq; s->len = len; s->filled = true;
}
static void rtp_out(Call *c, Sender *s, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len, bool marker) {
    uint8_t p[1500 + SRTP_MAX_TRAILER_LEN];
    if (12 + head_len + len > 1400) return;
    p[0] = 0x80; p[1] = s->pt | (marker ? 0x80 : 0);
    put16(p + 2, s->seq); put32(p + 4, s->stamp); put32(p + 8, s->ssrc);
    memcpy(p + 12, head, head_len); memcpy(p + 12 + head_len, data, len);
    size_t n = 12 + head_len + len;
    if (s->video) slot_put(&s->sent[s->seq % SLOTS], s->seq, p, n);
    s->seq++; s->packets++; s->bytes += head_len + len;
    s->last = now_ms();
    send_rtp(c, p, n);
}
typedef struct { Call *c; Sender *s; bool marker; } To;
static void sound_out(void *to, const uint8_t *data, size_t len) {
    To *t = to;
    rtp_out(t->c, t->s, NULL, 0, data, len, t->marker);
    t->marker = false;
    t->s->stamp += 960;
}
static void picture_out(void *to, const uint8_t *data, size_t len, bool key) {
    To *t = to;
    t->s->frames++;
    if (key) t->s->keys++;
    for (size_t at = 0; at < len;) {
        size_t n = len - at < MTU - 60 ? len - at : MTU - 60;
        uint8_t d = at ? 0 : 0x10;
        rtp_out(t->c, t->s, &d, 1, data + at, n, at + n == len);
        at += n;
    }
}
static Sender *sender(Call *c, uint32_t ssrc, bool video, uint8_t pt) {
    for (Sender *s = c->senders; s; s = s->next) if (s->ssrc == ssrc) { s->pt = pt; return s; }
    Sender *s = calloc(1, sizeof *s);
    if (!s) abort();
    s->ssrc = ssrc; s->video = video; s->pt = pt; s->seq = rnd(c->all) & 0x7fff; s->stamp = rnd(c->all); s->kbps = 1000; s->want_key = true;
    s->next = c->senders; c->senders = s;
    return s;
}
static void send_sound(Call *c, In *in) {
    uint32_t ssrc = in_u32(in); uint8_t pt = in_u8(in); int rate = in_u32(in), channels = in_u32(in), out = in_u8(in);
    if (!c->secure || channels < 1 || rate < 3000) return;
    Sender *s = sender(c, ssrc, false, pt);
    if (s->voice && (s->rate != rate || s->channels != channels || s->out != out)) { voice_free(s->voice); s->voice = NULL; }
    if (!s->voice) { s->voice = voice_new(rate, channels, out, 32000 * out, true); s->rate = rate; s->channels = channels; s->out = out; if (!s->voice) return; }
    size_t n = (in->end - in->p) / (4 * channels);
    float *pcm = malloc(n * channels * 4 + 4);
    if (!pcm) abort();
    memcpy(pcm, in->p, n * channels * 4);
    double sum = 0, peak = 0;
    for (size_t i = 0; i < n * channels; i++) { sum += pcm[i] * pcm[i]; if (fabs(pcm[i]) > peak) peak = fabs(pcm[i]); }
    if (n) { double d = (double)n / rate; s->level = peak; s->energy += sum / (n * channels) * d; s->duration += d; }
    To to = {c, s, false};
    double idle = s->last ? now_ms() - s->last : 0;
    if (!s->last || idle > 200) { s->stamp += (uint32_t)(idle * 48); to.marker = true; }
    voice_encode(s->voice, pcm, n, sound_out, &to);
    free(pcm);
}
static void send_picture(Call *c, In *in) {
    uint32_t ssrc = in_u32(in); uint8_t pt = in_u8(in); double ms = in_f64(in); int w = in_u32(in), h = in_u32(in);
    if (!c->secure || w < 1 || h < 1 || (size_t)(in->end - in->p) < (size_t)w * h * 4) return;
    Sender *s = sender(c, ssrc, true, pt);
    if (s->vp8 && (s->w != w || s->h != h)) { vp8_free(s->vp8); s->vp8 = NULL; }
    if (!s->vp8) { s->vp8 = vp8_new(w, h, s->kbps); s->w = w; s->h = h; s->want_key = true; if (!s->vp8) return; }
    s->stamp = (uint32_t)(int64_t)(ms * 90);
    To to = {c, s, false};
    bool key = s->want_key;
    s->want_key = false;
    vp8_encode(s->vp8, in->p, ms, key, picture_out, &to);
}

// ---- Reports ----

static uint64_t ntp(void) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    return ((uint64_t)t.tv_sec + 2208988800u) << 32 | (uint64_t)(t.tv_nsec * 4.294967296);
}
static int put_sdes(Call *c, uint8_t *p, uint32_t ssrc) {
    int n = strlen(c->cname), words = (4 + 2 + n + 1 + 3) / 4;
    memset(p, 0, 4 + words * 4);
    p[0] = 0x81; p[1] = 202; put16(p + 2, words); put32(p + 4, ssrc); p[8] = 1; p[9] = n; memcpy(p + 10, c->cname, n);
    return 4 + words * 4;
}
static uint32_t own_ssrc(Call *c) { return c->senders ? c->senders->ssrc : 1; }
static void put_block(Receiver *r, uint8_t *b, double t) {
    uint32_t highest = r->cycles + r->newest, expected = highest - r->base + 1;
    r->lost = (int64_t)expected - (int64_t)r->packets;
    uint32_t de = expected - r->expected_before, dr = r->packets - r->received_before;
    r->expected_before = expected; r->received_before = r->packets;
    uint8_t share = de && de > dr ? (uint8_t)((de - dr) * 255ull / de) : 0;
    put32(b, r->ssrc); put32(b + 4, (uint32_t)(r->lost < 0 ? 0 : r->lost) & 0xffffff); b[4] = share;
    put32(b + 8, highest); put32(b + 12, (uint32_t)r->jitter); put32(b + 16, r->sr_mid);
    put32(b + 20, r->sr_at ? (uint32_t)((t - r->sr_at) * 65.536) : 0);
}
static void report(Call *c, double t) {
    for (Sender *s = c->senders; s; s = s->next) {
        if (!s->packets || t < s->report) continue;
        s->report = t + 1000;
        uint8_t p[256 + SRTP_MAX_TRAILER_LEN];
        p[0] = 0x80; p[1] = 200; put16(p + 2, 6); put32(p + 4, s->ssrc);
        uint64_t n = ntp(); put32(p + 8, n >> 32); put32(p + 12, n);
        put32(p + 16, s->stamp); put32(p + 20, s->packets); put32(p + 24, s->bytes);
        send_rtcp(c, p, 28 + put_sdes(c, p + 28, s->ssrc));
    }
    for (Receiver *r = c->receivers; r; r = r->next) {
        if (!r->packets || t < r->gap) continue;
        r->gap = t + 1000;
        uint8_t p[256 + SRTP_MAX_TRAILER_LEN];
        p[0] = 0x81; p[1] = 201; put16(p + 2, 7); put32(p + 4, own_ssrc(c));
        put_block(r, p + 8, t);
        send_rtcp(c, p, 32 + put_sdes(c, p + 32, own_ssrc(c)));
    }
}
static void ask_key(Call *c, Receiver *r, double t) {
    if (t - r->pli_at < 300) return;
    r->pli_at = t; r->plis++;
    uint8_t p[64 + SRTP_MAX_TRAILER_LEN];
    p[0] = 0x81; p[1] = 206; put16(p + 2, 2); put32(p + 4, own_ssrc(c)); put32(p + 8, r->ssrc);
    send_rtcp(c, p, 12);
}
static void ask_again(Call *c, Receiver *r, uint16_t from, uint16_t to) {
    for (uint16_t at = from; (int16_t)(to - at) > 0;) {
        uint16_t mask = 0;
        for (int i = 1; i <= 16; i++) if ((int16_t)(to - (uint16_t)(at + i)) > 0) mask |= 1 << (i - 1);
        uint8_t p[64 + SRTP_MAX_TRAILER_LEN];
        p[0] = 0x81; p[1] = 205; put16(p + 2, 3); put32(p + 4, own_ssrc(c)); put32(p + 8, r->ssrc); put16(p + 12, at); put16(p + 14, mask);
        send_rtcp(c, p, 16);
        r->nacks++;
        at += 17;
    }
}
static void rtcp_in(Call *c, uint8_t *p, int n) {
    if (srtp_unprotect_rtcp(c->in, p, &n) != srtp_err_status_ok) return;
    double t = now_ms();
    for (int at = 0; at + 8 <= n;) {
        uint8_t *q = p + at;
        int count = q[0] & 31, type = q[1], len = 4 + 4 * get16(q + 2);
        if (at + len > n) break;
        int block = type == 200 ? 28 : 8;
        if (type == 200 && len >= 28)
            for (Receiver *r = c->receivers; r; r = r->next) if (r->ssrc == get32(q + 4)) { r->sr_mid = get32(q + 10); r->sr_at = t; }
        if (type == 200 || type == 201) for (int i = 0; i < count && block + 24 <= len; i++, block += 24)
            for (Sender *s = c->senders; s; s = s->next) if (s->ssrc == get32(q + block)) {
                s->lost_share = q[block + 4] / 256.0; s->lost = get32(q + block + 4) & 0xffffff;
                uint32_t lsr = get32(q + block + 16), dlsr = get32(q + block + 20), mid = (uint32_t)(ntp() >> 16);
                if (lsr) { double rtt = (int32_t)(mid - lsr - dlsr) / 65536.0; s->rtt = rtt > 0 ? rtt : 0.0001; }
            }
        if (type == 206 && (count == 1 || count == 4))
            for (Sender *s = c->senders; s; s = s->next) if (s->video && (count == 4 || s->ssrc == get32(q + 8))) { s->want_key = true; s->plis++; }
        if (type == 206 && count == 15 && len >= 24 && !memcmp(q + 12, "REMB", 4)) {
            double bits = (double)((q[17] & 3) << 16 | q[18] << 8 | q[19]) * pow(2, q[17] >> 2);
            for (Sender *s = c->senders; s; s = s->next) if (s->video && s->vp8) {
                int kbps = bits / 1000 < 100 ? 100 : bits / 1000 > 2500 ? 2500 : (int)(bits / 1000);
                if (abs(kbps - s->kbps) > s->kbps / 10) { s->kbps = kbps; vp8_rate(s->vp8, kbps); }
            }
        }
        if (type == 205 && count == 1) for (int i = 12; i + 4 <= len; i += 4) {
            uint16_t seq = get16(q + i), mask = get16(q + i + 2);
            for (Sender *s = c->senders; s; s = s->next) if (s->ssrc == get32(q + 8)) for (int k = 0; k <= 16; k++) {
                if (k && !(mask >> (k - 1) & 1)) continue;
                Slot *o = &s->sent[(uint16_t)(seq + k) % SLOTS];
                if (!o->filled || o->seq != (uint16_t)(seq + k)) continue;
                uint8_t again[1500 + SRTP_MAX_TRAILER_LEN];
                memcpy(again, o->data, o->len);
                s->nacks++; s->resent++;
                send_rtp(c, again, o->len);
            }
        }
        at += len;
    }
}

// ---- Receiving ----

static const uint8_t *payload(const uint8_t *p, size_t len, size_t *n) {
    size_t at = 12 + 4 * (p[0] & 15);
    if (p[0] & 16) { if (at + 4 > len) return NULL; at += 4 + 4 * get16(p + at + 2); }
    size_t end = len;
    if (p[0] & 32 && p[len - 1] <= len) end -= p[len - 1];
    if (at > end) return NULL;
    *n = end - at;
    return p + at;
}
static bool mid_of(Call *c, const uint8_t *p, size_t len, char *mid) {
    size_t at = 12 + 4 * (p[0] & 15);
    if (!c->mid_ext || !(p[0] & 16) || at + 4 > len || get16(p + at) != 0xbede) return false;
    size_t end = at + 4 + 4 * get16(p + at + 2);
    if (end > len) return false;
    for (at += 4; at < end;) {
        int id = p[at] >> 4, n = (p[at] & 15) + 1;
        if (!p[at]) { at++; continue; }
        if (id == c->mid_ext && at + 1 + n <= end) { memcpy(mid, p + at + 1, n); mid[n] = 0; return true; }
        at += 1 + n;
    }
    return false;
}
static Receiver *receiver_for(Call *c, const uint8_t *p, size_t len) {
    uint32_t ssrc = get32(p + 8);
    for (Receiver *r = c->receivers; r; r = r->next) if (r->ssrc == ssrc) return r;
    char mid[17];
    bool named = mid_of(c, p, len, mid);
    for (Receiver *r = c->receivers; r; r = r->next)
        if (named ? !strcmp(r->mid, mid) : !r->ssrc && r->pt == (p[1] & 127)) { r->ssrc = ssrc; r->started = false; return r; }
    return NULL;
}
static void show(Call *c, Receiver *r, AVFrame *f) {
    r->frames++; r->w = f->width; r->h = f->height;
    if (f->flags & AV_FRAME_FLAG_KEY) r->keys++;
    if (!r->watched) return;
    Out o; out_begin(&o, OUT_PICTURE, c->id);
    out_u32(&o, r->track); out_u32(&o, f->width); out_u32(&o, f->height);
    if (picture_rgba(f, out_room(&o, (size_t)f->width * f->height * 4))) out_send(c->all->port, &o); else free(o.p);
}
static void frame_done(Call *c, Receiver *r, double t) {
    bool key = r->frame_len && !(r->frame[0] & 1);
    if (r->frame_bad || (r->need_key && !key)) { r->need_key = true; ask_key(c, r, t); }
    else {
        r->need_key = false;
        if (!r->vp8) { r->vp8 = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_VP8)); if (!r->vp8 || avcodec_open2(r->vp8, NULL, NULL) < 0) abort(); }
        AVPacket *p = av_packet_alloc(); AVFrame *f = av_frame_alloc();
        if (!p || !f || av_new_packet(p, r->frame_len) < 0) abort();
        memcpy(p->data, r->frame, r->frame_len);
        if (avcodec_send_packet(r->vp8, p) < 0) { r->need_key = true; ask_key(c, r, t); }
        while (avcodec_receive_frame(r->vp8, f) >= 0) show(c, r, f);
        av_packet_free(&p); av_frame_free(&f);
    }
    r->frame_len = 0; r->frame_bad = false;
}
// Takes video packets in order. One that is missing is asked for again and given up after 200 ms.
static void drain_video(Call *c, Receiver *r, double t) {
    while ((int16_t)(r->newest - r->wanted) >= 0) {
        Slot *s = &r->slots[r->wanted % SLOTS];
        if (!s->filled || s->seq != r->wanted) {
            if (!r->transit) { r->transit = t; ask_again(c, r, r->wanted, r->newest); }
            if (t - r->transit < 200 && (int16_t)(r->newest - r->wanted) < SLOTS / 2) return;
            r->frame_bad = true; r->wanted++; r->transit = 0;
            continue;
        }
        r->transit = 0;
        size_t n; const uint8_t *q = payload(s->data, s->len, &n);
        bool marker = s->data[1] & 0x80;
        if (q && n > 1) {
            size_t at = 1;
            if (q[0] & 0x80 && n > 2) {
                uint8_t x = q[at++];
                if (x & 0x80 && at < n) at += q[at] & 0x80 ? 2 : 1;
                if (x & 0x40) at++;
                if (x & 0x30) at++;
            }
            bool first = (q[0] & 0x10) && !(q[0] & 7);
            if (first && r->frame_len) { r->frame_len = 0; r->frame_bad = false; }
            if (!first && !r->frame_len) r->frame_bad = true;
            if (at < n) {
                if (r->frame_len + n > r->frame_cap) { r->frame_cap = (r->frame_len + n) * 2; r->frame = realloc(r->frame, r->frame_cap); if (!r->frame) abort(); }
                memcpy(r->frame + r->frame_len, q + at, n - at); r->frame_len += n - at;
            }
        }
        s->filled = false;
        r->wanted++;
        if (marker) frame_done(c, r, t);
    }
}
static void rtp_in(Call *c, uint8_t *p, int n) {
    if (srtp_unprotect(c->in, p, &n) != srtp_err_status_ok || n < 12) return;
    Receiver *r = receiver_for(c, p, n);
    if (!r || (p[1] & 127) != r->pt) return;
    uint16_t seq = get16(p + 2);
    double t = now_ms();
    if (!r->started) {
        r->started = true; r->newest = seq; r->wanted = seq; r->base = seq; r->cycles = 0; r->packets = 0; r->playing = false; r->need_key = true;
        r->expected_before = r->received_before = 0; r->transit = 0;
    } else if ((int16_t)(seq - r->newest) > 0) { if (seq < r->newest) r->cycles += 65536; r->newest = seq; }
    r->packets++; r->bytes += n - 12;
    if (!r->video) { // RFC 3550, A.8
        double transit = t * 48 - get32(p + 4);
        if (r->packets > 1) { double d = fabs(transit - r->transit); if (d < 48000) r->jitter += (d - r->jitter) / 16; }
        r->transit = transit;
    }
    if (!r->active) { r->active = true; Out o; out_begin(&o, OUT_ACTIVE, c->id); out_u32(&o, r->track); out_send(c->all->port, &o); }
    if ((int16_t)(seq - r->wanted) < 0) return; // too late
    slot_put(&r->slots[seq % SLOTS], seq, p, n);
    if (r->video) drain_video(c, r, t);
}
// 20 ms of sound, called on that beat.
static void play(Receiver *r) {
    if (!r->started) return;
    int ready = (int16_t)(r->newest - r->wanted) + 1;
    if (!r->playing) { if (ready < 3) return; r->playing = true; }
    if (ready > 12) { r->wanted += ready - 3; ready = 3; }
    if (!r->opus) { int e; r->opus = opus_decoder_create(PLAY_RATE, 2, &e); r->pcm = calloc(PLAY_FRAMES * 2, sizeof(float)); if (e || !r->pcm) abort(); }
    float out[2 * 5760];
    int n = 0;
    Slot *s = &r->slots[r->wanted % SLOTS];
    if (ready > 0 && s->filled && s->seq == r->wanted) {
        size_t len; const uint8_t *q = payload(s->data, s->len, &len);
        n = q && len ? opus_decode_float(r->opus, q, len, out, 5760, 0) : 0;
        s->filled = false; r->wanted++; r->held = 0;
    } else if (ready > 1) { // lost, and the next one is here: it may carry a copy
        Slot *f = &r->slots[(uint16_t)(r->wanted + 1) % SLOTS];
        size_t len; const uint8_t *q = f->filled && f->seq == (uint16_t)(r->wanted + 1) ? payload(f->data, f->len, &len) : NULL;
        n = q && len ? opus_decode_float(r->opus, q, len, out, 960, 1) : opus_decode_float(r->opus, NULL, 0, out, 960, 0);
        r->wanted++; r->concealed += 960;
    } else if (r->held++ < 3) { n = opus_decode_float(r->opus, NULL, 0, out, 960, 0); r->concealed += 960; }
    else { r->playing = false; r->level = 0; return; } // nothing comes any more: fill up again before going on
    if (n <= 0) { memset(out, 0, sizeof(float) * 2 * 960); n = 960; }
    double sum = 0, peak = 0;
    for (int i = 0; i < n * 2; i++) { double a = fabsf(out[i]); sum += a * a; if (a > peak) peak = a; }
    r->level = peak; r->energy += sum / (2.0 * n) * n / PLAY_RATE; r->duration += (double)n / PLAY_RATE; r->emitted += n; r->delay += ready * 0.02 * n;
    for (int i = 0; i < n; i++, r->written++) { size_t at = r->written % PLAY_FRAMES * 2; r->pcm[at] = out[2 * i]; r->pcm[at + 1] = out[2 * i + 1]; }
}
// The next `frames` of a track at the page's rate. Silence fills what isn't there.
static void pull(Call *c, In *in) {
    uint32_t track = in_u32(in), token = in_u32(in), frames = in_u32(in);
    Out o; out_begin(&o, OUT_PULLED, c->id);
    out_u32(&o, token); out_u32(&o, frames);
    float *to = (float *)calloc(frames * 2 + 2, sizeof(float));
    if (!to) abort();
    for (Receiver *r = c->receivers; r; r = r->next) if (r->track == track && r->pcm) {
        uint64_t have = r->written - r->read;
        if (have > frames + PLAY_RATE / 5) { r->read = r->written - frames - PLAY_RATE / 25; have = r->written - r->read; }
        uint32_t n = have < frames ? have : frames;
        for (uint32_t i = 0; i < n; i++, r->read++) { size_t at = r->read % PLAY_FRAMES * 2; to[2 * i] = r->pcm[at]; to[2 * i + 1] = r->pcm[at + 1]; }
    }
    out_bytes(&o, to, (size_t)frames * 8);
    free(to);
    out_send(c->all->port, &o);
}

// ---- Data channels ----

static int sctp_send(Call *c, uint16_t stream, uint32_t ppid, const void *p, size_t n, Channel *ch) {
    struct sctp_sendv_spa spa = {0};
    spa.sendv_flags = SCTP_SEND_SNDINFO_VALID;
    spa.sendv_sndinfo.snd_sid = stream; spa.sendv_sndinfo.snd_ppid = htonl(ppid); spa.sendv_sndinfo.snd_flags = SCTP_EOR;
    if (ch && ch->agreed) {
        if (!ch->ordered) spa.sendv_sndinfo.snd_flags |= SCTP_UNORDERED;
        if (ch->kind) {
            spa.sendv_flags |= SCTP_SEND_PRINFO_VALID;
            spa.sendv_prinfo.pr_policy = ch->kind == 1 ? SCTP_PR_SCTP_RTX : SCTP_PR_SCTP_TTL; spa.sendv_prinfo.pr_value = ch->limit;
        }
    }
    return usrsctp_sendv(c->sctp, p, n, NULL, 0, &spa, sizeof spa, SCTP_SENDV_SPA, 0) < 0 ? -1 : 0;
}
static Channel *channel(Call *c, uint16_t stream) { for (Channel *h = c->channels; h; h = h->next) if (h->stream == stream) return h; return NULL; }
static void tell(Call *c, uint8_t op, uint16_t stream) { Out o; out_begin(&o, op, c->id); out_u32(&o, stream); out_send(c->all->port, &o); }
static void drain(Call *c) {
    if (!c->sctp_up) return;
    for (Channel *h = c->channels; h; h = h->next) while (h->first) {
        Item *i = h->first;
        uint32_t ppid = i->id;
        bool data = ppid != 50;
        if (sctp_send(c, h->stream, ppid, i->len ? (const void *)i->data : "", i->len ? i->len : 1, h) < 0) { if (errno == EWOULDBLOCK || errno == EAGAIN) return; }
        else if (data) { Out o; out_begin(&o, OUT_DC_DRAINED, c->id); out_u32(&o, h->stream); out_u32(&o, i->len); out_send(c->all->port, &o); c->dc_out++; c->dcb_out += i->len; }
        h->first = i->next; if (!h->first) h->last = NULL;
        free(i);
    }
}
static void queue(Channel *h, uint32_t ppid, const void *p, size_t n) {
    Item *i = malloc(sizeof *i + n);
    if (!i) abort();
    *i = (Item){.id = ppid, .len = n};
    if (n) memcpy(i->data, p, n);
    if (h->last) h->last->next = i; else h->first = i;
    h->last = i;
}
static void channel_free(Channel *h) { while (h->first) { Item *i = h->first; h->first = i->next; free(i); } free(h->part); free(h); }
static void reset_stream(Call *c, uint16_t stream) {
    uint8_t room[sizeof(struct sctp_reset_streams) + 2] = {0};
    struct sctp_reset_streams *r = (struct sctp_reset_streams *)room;
    r->srs_flags = SCTP_STREAM_RESET_OUTGOING; r->srs_number_streams = 1; r->srs_stream_list[0] = stream;
    usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_RESET_STREAMS, r, sizeof room);
}
static void channel_gone(Call *c, uint16_t stream) {
    for (Channel **at = &c->channels; *at; at = &(*at)->next) if ((*at)->stream == stream) {
        Channel *h = *at;
        if (!h->closing && c->sctp_up) reset_stream(c, stream);
        *at = h->next;
        channel_free(h);
        tell(c, OUT_DC_CLOSED, stream);
        return;
    }
}
static void dcep(Call *c, uint16_t stream, const uint8_t *p, size_t n) {
    if (n && p[0] == 2) { Channel *h = channel(c, stream); if (h) h->agreed = true; return; }
    if (n < 12 || p[0] != 3 || channel(c, stream)) return;
    size_t label = get16(p + 8), protocol = get16(p + 10);
    if (12 + label + protocol > n) return;
    Channel *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->stream = stream; h->agreed = true; h->ordered = !(p[1] & 0x80); h->kind = p[1] & 3; h->limit = get32(p + 4);
    h->next = c->channels; c->channels = h;
    uint8_t ack = 2;
    queue(h, 50, &ack, 1);
    Out o; out_begin(&o, OUT_DC_NEW, c->id);
    out_u32(&o, stream); out_u8(&o, h->ordered); out_u8(&o, h->kind); out_u32(&o, h->limit);
    out_u32(&o, label); out_bytes(&o, p + 12, label); out_u32(&o, protocol); out_bytes(&o, p + 12 + label, protocol);
    out_send(c->all->port, &o);
    drain(c);
}
static int sctp_in(struct socket *sock, union sctp_sockstore addr, void *data, size_t n, struct sctp_rcvinfo info, int flags, void *arg) {
    Call *c = arg;
    if (!data) return 1;
    if (flags & MSG_NOTIFICATION) {
        const union sctp_notification *e = data;
        if (e->sn_header.sn_type == SCTP_ASSOC_CHANGE) {
            uint16_t s = e->sn_assoc_change.sac_state;
            if (s == SCTP_COMM_UP) c->sctp_up = true;
            else if (s == SCTP_COMM_LOST || s == SCTP_SHUTDOWN_COMP) { c->sctp_up = false; while (c->channels) channel_gone(c, c->channels->stream); }
            Out o; out_begin(&o, OUT_SCTP, c->id); out_u8(&o, c->sctp_up); out_send(c->all->port, &o);
            if (c->sctp_up) for (Channel *h = c->channels; h; h = h->next) tell(c, OUT_DC_OPEN, h->stream);
        } else if (e->sn_header.sn_type == SCTP_STREAM_RESET_EVENT && !(e->sn_strreset_event.strreset_flags & (SCTP_STREAM_RESET_DENIED | SCTP_STREAM_RESET_FAILED))) {
            int count = (e->sn_strreset_event.strreset_length - sizeof(struct sctp_stream_reset_event)) / 2;
            if (e->sn_strreset_event.strreset_flags & SCTP_STREAM_RESET_INCOMING_SSN) for (int i = 0; i < count; i++) channel_gone(c, e->sn_strreset_event.strreset_stream_list[i]);
        }
    } else {
        uint32_t ppid = ntohl(info.rcv_ppid);
        Channel *h = channel(c, info.rcv_sid);
        if (ppid == 50) dcep(c, info.rcv_sid, data, n);
        else if (h) {
            bool end = flags & MSG_EOR;
            if (!end || h->part_len) {
                h->part = realloc(h->part, h->part_len + n + 1);
                if (!h->part) abort();
                memcpy(h->part + h->part_len, data, n); h->part_len += n;
            }
            if (end) {
                bool whole = !h->part_len;
                size_t len = whole ? n : h->part_len;
                if (ppid == 56 || ppid == 57) len = 0;
                c->dc_in++; c->dcb_in += len;
                Out o; out_begin(&o, OUT_DC_MESSAGE, c->id);
                out_u32(&o, info.rcv_sid); out_u8(&o, ppid == 53 || ppid == 57); out_bytes(&o, whole ? data : h->part, len);
                out_send(c->all->port, &o);
                h->part_len = 0;
            }
        }
    }
    free(data);
    return 1;
}
static int dtls_write(Call *c, const uint8_t *p, size_t n) { return c->secure ? mbedtls_ssl_write(&c->ssl, p, n) : -1; }
static int sctp_out(void *addr, void *buffer, size_t n, uint8_t tos, uint8_t df) { dtls_write(addr, buffer, n); return 0; }
static void sctp_start(Call *c) {
    if (c->sctp || !c->secure || !c->sctp_port) return;
    if (!c->all->sctp) {
        usrsctp_init_nothreads(0, sctp_out, NULL);
        usrsctp_sysctl_set_sctp_ecn_enable(0); usrsctp_sysctl_set_sctp_blackhole(2);
        usrsctp_sysctl_set_sctp_sendspace(1 << 18); usrsctp_sysctl_set_sctp_recvspace(1 << 20);
        usrsctp_sysctl_set_sctp_initial_cwnd(10);
        c->all->sctp = true; c->all->sctp_tick = now_ms();
    }
    usrsctp_register_address(c);
    c->sctp = usrsctp_socket(AF_CONN, SOCK_STREAM, IPPROTO_SCTP, sctp_in, NULL, 0, c);
    if (!c->sctp) return;
    usrsctp_set_non_blocking(c->sctp, 1);
    struct linger l = {1, 0}; usrsctp_setsockopt(c->sctp, SOL_SOCKET, SO_LINGER, &l, sizeof l);
    uint32_t on = 1;
    usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_NODELAY, &on, sizeof on);
    struct sctp_assoc_value reset = {SCTP_ALL_ASSOC, SCTP_ENABLE_RESET_STREAM_REQ | SCTP_ENABLE_CHANGE_ASSOC_REQ};
    usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_ENABLE_STREAM_RESET, &reset, sizeof reset);
    uint16_t events[] = {SCTP_ASSOC_CHANGE, SCTP_STREAM_RESET_EVENT};
    for (int i = 0; i < 2; i++) { struct sctp_event e = {.se_assoc_id = SCTP_ALL_ASSOC, .se_on = 1, .se_type = events[i]}; usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_EVENT, &e, sizeof e); }
    struct sctp_initmsg init = {.sinit_num_ostreams = 1024, .sinit_max_instreams = 1024};
    usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_INITMSG, &init, sizeof init);
    struct sctp_paddrparams path = {0}; path.spp_flags = SPP_PMTUD_DISABLE; path.spp_pathmtu = MTU - 50;
    struct sockaddr_conn at = {0};
    at.sconn_family = AF_CONN; at.sconn_port = htons(5000); at.sconn_addr = c;
#ifdef HAVE_SCONN_LEN
    at.sconn_len = sizeof at;
#endif
    usrsctp_bind(c->sctp, (struct sockaddr *)&at, sizeof at);
    at.sconn_port = htons(c->sctp_port);
    usrsctp_connect(c->sctp, (struct sockaddr *)&at, sizeof at);
    memcpy(&path.spp_address, &at, sizeof at);
    usrsctp_setsockopt(c->sctp, IPPROTO_SCTP, SCTP_PEER_ADDR_PARAMS, &path, sizeof path);
}
static void channel_open(Call *c, In *in) {
    Channel *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->stream = in_u32(in); h->ordered = in_u8(in); h->kind = in_u8(in); h->limit = in_u32(in);
    h->agreed = in_u8(in);
    char *label = in_str(in), *protocol = in_str(in);
    h->next = c->channels; c->channels = h;
    if (!h->agreed) {
        size_t a = strlen(label), b = strlen(protocol);
        uint8_t *m = calloc(1, 12 + a + b);
        if (!m) abort();
        m[0] = 3; m[1] = h->kind | (h->ordered ? 0 : 0x80); put32(m + 4, h->limit); put16(m + 8, a); put16(m + 10, b);
        memcpy(m + 12, label, a); memcpy(m + 12 + a, protocol, b);
        queue(h, 50, m, 12 + a + b);
        free(m);
    }
    free(label); free(protocol);
    if (c->sctp_up) tell(c, OUT_DC_OPEN, h->stream); // without waiting for the answer
    drain(c);
}

// ---- DTLS ----

static int bio_send(void *arg, const unsigned char *p, size_t n) { raw_send(arg, p, n); return n; }
static int bio_recv(void *arg, unsigned char *p, size_t n) {
    Call *c = arg;
    if (!c->dgram_len) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n > c->dgram_len) n = c->dgram_len;
    memcpy(p, c->dgram, n);
    c->dgram_len = 0;
    return n;
}
static void timer_set(void *arg, uint32_t mid, uint32_t end) { Call *c = arg; double t = now_ms(); c->timer_mid = end ? t + mid : 0; c->timer_end = end ? t + end : 0; }
static int timer_get(void *arg) { Call *c = arg; double t = now_ms(); return !c->timer_end ? -1 : t >= c->timer_end ? 2 : t >= c->timer_mid ? 1 : 0; }
static void keys(void *arg, mbedtls_ssl_key_export_type type, const unsigned char *secret, size_t n, const unsigned char client[32], const unsigned char server[32], mbedtls_tls_prf_types prf) {
    Call *c = arg;
    if (type != MBEDTLS_SSL_KEY_EXPORT_TLS12_MASTER_SECRET || n != 48) return;
    memcpy(c->master, secret, 48); memcpy(c->randoms, client, 32); memcpy(c->randoms + 32, server, 32);
    c->keyed = true;
}
static int any_cert(void *arg, mbedtls_x509_crt *crt, int depth, uint32_t *flags) { *flags = 0; return 0; } // the fingerprint decides, below
static bool identity(Calls *a) {
    if (a->ready) return true;
    mbedtls_entropy_init(&a->entropy); mbedtls_ctr_drbg_init(&a->rng); mbedtls_pk_init(&a->key); mbedtls_x509_crt_init(&a->cert);
    if (mbedtls_ctr_drbg_seed(&a->rng, mbedtls_entropy_func, &a->entropy, NULL, 0)) return false;
    if (mbedtls_pk_setup(&a->key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) || mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(a->key), mbedtls_ctr_drbg_random, &a->rng)) return false;
    mbedtls_x509write_cert w; mbedtls_x509write_crt_init(&w);
    uint8_t serial[8], der[1024]; mbedtls_ctr_drbg_random(&a->rng, serial, 8); serial[0] = (serial[0] & 0x7f) | 1;
    char from[16], to[16]; time_t t = time(NULL) - 86400; struct tm g;
    gmtime_r(&t, &g); strftime(from, sizeof from, "%Y%m%d%H%M%S", &g);
    t += 32 * 86400; gmtime_r(&t, &g); strftime(to, sizeof to, "%Y%m%d%H%M%S", &g);
    mbedtls_x509write_crt_set_subject_key(&w, &a->key); mbedtls_x509write_crt_set_issuer_key(&w, &a->key);
    mbedtls_x509write_crt_set_subject_name(&w, "CN=WebRTC"); mbedtls_x509write_crt_set_issuer_name(&w, "CN=WebRTC");
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3); mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_serial_raw(&w, serial, 8); mbedtls_x509write_crt_set_validity(&w, from, to);
    int n = mbedtls_x509write_crt_der(&w, der, sizeof der, mbedtls_ctr_drbg_random, &a->rng);
    mbedtls_x509write_crt_free(&w);
    if (n <= 0 || mbedtls_x509_crt_parse_der(&a->cert, der + sizeof der - n, n)) return false;
    mbedtls_sha256(der + sizeof der - n, n, a->digest, 0);
    srtp_init();
    return a->ready = true;
}
static void dtls_state(Call *c, uint8_t state) { Out o; out_begin(&o, OUT_DTLS, c->id); out_u8(&o, state); out_send(c->all->port, &o); }
static void dtls_fail(Call *c) { if (!c->failed) { c->failed = true; c->secure = false; dtls_state(c, 3); } }
static void dtls_secured(Call *c) {
    const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&c->ssl);
    uint8_t d[32];
    if (!peer || !c->keyed) { dtls_fail(c); return; }
    mbedtls_sha256(peer->raw.p, peer->raw.len, d, 0);
    if (memcmp(d, c->fingerprint, 32)) { dtls_fail(c); return; }
    uint8_t m[60], ours[30], theirs[30]; // RFC 5764, 4.2: client key, server key, client salt, server salt
    mbedtls_ssl_tls_prf(MBEDTLS_SSL_TLS_PRF_SHA256, c->master, 48, "EXTRACTOR-dtls_srtp", c->randoms, 64, m, 60);
    if (mbedtls_ssl_get_ciphersuite_id_from_ssl(&c->ssl) && strstr(mbedtls_ssl_get_ciphersuite(&c->ssl), "SHA384"))
        mbedtls_ssl_tls_prf(MBEDTLS_SSL_TLS_PRF_SHA384, c->master, 48, "EXTRACTOR-dtls_srtp", c->randoms, 64, m, 60);
    memcpy(c->client ? ours : theirs, m, 16); memcpy(c->client ? theirs : ours, m + 16, 16);
    memcpy((c->client ? ours : theirs) + 16, m + 32, 14); memcpy((c->client ? theirs : ours) + 16, m + 46, 14);
    srtp_policy_t p = {0};
    srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&p.rtp); srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&p.rtcp);
    p.window_size = 1024; p.allow_repeat_tx = 1;
    p.ssrc.type = ssrc_any_outbound; p.key = ours;
    if (srtp_create(&c->out, &p)) { dtls_fail(c); return; }
    p.ssrc.type = ssrc_any_inbound; p.key = theirs;
    if (srtp_create(&c->in, &p)) { dtls_fail(c); return; }
    c->secure = true;
    c->since = now_ms();
    dtls_state(c, 2);
    sctp_start(c);
}
static void dtls_step(Call *c) {
    if (!c->ssl_up || c->failed) return;
    if (!c->secure) {
        int r = mbedtls_ssl_handshake(&c->ssl);
        if (r == 0) dtls_secured(c);
        else if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) dtls_fail(c);
        return;
    }
    uint8_t p[2048];
    int n;
    while ((n = mbedtls_ssl_read(&c->ssl, p, sizeof p)) > 0) if (c->sctp) usrsctp_conninput(c, p, n, 0);
    if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == 0) { c->secure = false; c->failed = true; c->sctp_up = false; while (c->channels) channel_gone(c, c->channels->stream); dtls_state(c, 4); }
}
static void dtls_start(Call *c) {
    if (c->ssl_up || !c->connected || !c->remote_known) return;
    mbedtls_ssl_init(&c->ssl); mbedtls_ssl_config_init(&c->conf);
    static const mbedtls_ssl_srtp_profile profiles[] = {MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80, MBEDTLS_TLS_SRTP_UNSET};
    mbedtls_ssl_config_defaults(&c->conf, c->client ? MBEDTLS_SSL_IS_CLIENT : MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT);
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->all->rng);
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_verify(&c->conf, any_cert, NULL);
    mbedtls_ssl_conf_own_cert(&c->conf, &c->all->cert, &c->all->key);
    mbedtls_ssl_conf_dtls_srtp_protection_profiles(&c->conf, profiles);
    mbedtls_ssl_conf_dtls_cookies(&c->conf, NULL, NULL, NULL);
    mbedtls_ssl_conf_handshake_timeout(&c->conf, 100, 10000);
    mbedtls_ssl_setup(&c->ssl, &c->conf);
    mbedtls_ssl_set_mtu(&c->ssl, MTU);
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
    mbedtls_ssl_set_timer_cb(&c->ssl, c, timer_set, timer_get);
    mbedtls_ssl_set_export_keys_cb(&c->ssl, keys, c);
    c->ssl_up = true;
    dtls_state(c, 1);
    dtls_step(c);
}

// ---- ICE ----

typedef struct { Calls *all; uint32_t id, agent; } Who;
static void on_state(juice_agent_t *a, juice_state_t s, void *p) { Who *w = p; uint8_t b = s; post(w->all, FROM_JUICE_STATE, w->id, w->agent, &b, 1); }
static void on_candidate(juice_agent_t *a, const char *sdp, void *p) { Who *w = p; post(w->all, FROM_JUICE_CANDIDATE, w->id, w->agent, sdp, strlen(sdp)); }
static void on_done(juice_agent_t *a, void *p) { Who *w = p; post(w->all, FROM_JUICE_DONE, w->id, w->agent, NULL, 0); }
static void on_data(juice_agent_t *a, const char *d, size_t n, void *p) { Who *w = p; post(w->all, FROM_JUICE_DATA, w->id, w->agent, d, n); }

static void ice_new(Call *c) {
    Who *w = malloc(sizeof *w);
    if (!w) abort();
    if (c->juice) { Who *old = juice_get_user(c->juice); juice_destroy(c->juice); free(old); c->juice = NULL; }
    c->agent = ++c->all->agents; c->connected = false;
    *w = (Who){c->all, c->id, c->agent};
    juice_config_t f = {0};
    f.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
    f.stun_server_host = c->stun; f.stun_server_port = c->stun_port;
    f.turn_servers = c->turn; f.turn_servers_count = c->turns;
    f.relay_only = c->relay_only;
    f.cb_state_changed = on_state; f.cb_candidate = on_candidate; f.cb_gathering_done = on_done; f.cb_recv = on_data; f.user_ptr = w;
    c->juice = juice_create(&f);
    if (!c->juice) { free(w); return; }
    char sdp[JUICE_MAX_SDP_STRING_LEN] = "", ufrag[257] = "", pwd[257] = "";
    juice_get_local_description(c->juice, sdp, sizeof sdp);
    char *u = strstr(sdp, "a=ice-ufrag:"), *p = strstr(sdp, "a=ice-pwd:");
    // Not sscanf: with newer headers it needs a newer glibc than the program may.
    if (u) snprintf(ufrag, sizeof ufrag, "%.*s", (int)strcspn(u + 12, "\r\n"), u + 12);
    if (p) snprintf(pwd, sizeof pwd, "%.*s", (int)strcspn(p + 10, "\r\n"), p + 10);
    Out o; out_begin(&o, OUT_PC_READY, c->id);
    out_str(&o, ufrag); out_str(&o, pwd); out_bytes(&o, c->all->digest, 32);
    out_send(c->all->port, &o);
}
static void servers(Call *c, In *in) {
    free(c->stun); c->stun = NULL;
    for (int i = 0; i < c->turns; i++) { free((char *)c->turn[i].host); free((char *)c->turn[i].username); free((char *)c->turn[i].password); }
    c->turns = 0;
    c->relay_only = in_u8(in);
    int n = in_u8(in);
    while (n--) {
        bool turn = in_u8(in);
        char *host = in_str(in); uint16_t port = in_u32(in); char *user = in_str(in), *pass = in_str(in);
        if (turn && c->turns < 2) { c->turn[c->turns++] = (juice_turn_server_t){host, user, pass, port}; continue; }
        if (!turn && !c->stun) { c->stun = host; c->stun_port = port; } else free(host);
        free(user); free(pass);
    }
}

// ---- What the page agreed to receive ----

static void receiver_free(Receiver *r) {
    for (int i = 0; i < SLOTS; i++) free(r->slots[i].data);
    if (r->opus) opus_decoder_destroy(r->opus);
    avcodec_free_context(&r->vp8);
    free(r->pcm); free(r->frame); free(r);
}
static void receivers(Call *c, In *in) {
    c->mid_ext = in_u8(in);
    int n = in_u8(in);
    Receiver *old = c->receivers, *list = NULL;
    while (n--) {
        uint32_t track = in_u32(in), ssrc = in_u32(in); bool video = in_u8(in); uint8_t pt = in_u8(in); char *mid = in_str(in);
        Receiver *r = NULL;
        for (Receiver **at = &old; *at; at = &(*at)->next) if ((*at)->track == track) { r = *at; *at = r->next; break; }
        if (!r) { r = calloc(1, sizeof *r); if (!r) abort(); r->track = track; r->video = video; }
        if (ssrc && r->ssrc != ssrc) { r->ssrc = ssrc; r->started = false; }
        r->pt = pt; snprintf(r->mid, sizeof r->mid, "%s", mid);
        free(mid);
        r->next = list; list = r;
    }
    c->receivers = list;
    while (old) { Receiver *r = old; old = r->next; receiver_free(r); }
}
static void stats(Call *c, uint32_t token) {
    Out o; out_begin(&o, OUT_STATS, c->id);
    out_u32(&o, token);
    char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "", remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "";
    if (c->juice && c->connected) juice_get_selected_candidates(c->juice, local, sizeof local, remote, sizeof remote);
    out_str(&o, local); out_str(&o, remote);
    double rtt = 0;
    for (Sender *s = c->senders; s; s = s->next) if (s->rtt) rtt = s->rtt;
    out_f64(&o, rtt);
    uint64_t t[] = {c->bytes_in, c->bytes_out, c->packets_in, c->packets_out, c->dc_in, c->dc_out, c->dcb_in, c->dcb_out};
    for (int i = 0; i < 8; i++) out_f64(&o, t[i]);
    uint32_t n = 0;
    for (Sender *s = c->senders; s; s = s->next) n++;
    out_u32(&o, n);
    for (Sender *s = c->senders; s; s = s->next) {
        out_u32(&o, s->ssrc); out_u8(&o, s->video);
        double v[] = {s->packets, s->bytes, s->frames, s->keys, s->plis, s->nacks, s->resent, s->w, s->h, s->rtt, s->lost, s->lost_share, s->level, s->energy, s->duration};
        for (int i = 0; i < 15; i++) out_f64(&o, v[i]);
    }
    n = 0;
    for (Receiver *r = c->receivers; r; r = r->next) n++;
    out_u32(&o, n);
    for (Receiver *r = c->receivers; r; r = r->next) {
        if (r->started) { uint32_t e = r->cycles + r->newest - r->base + 1; r->lost = (int64_t)e - (int64_t)r->packets; }
        out_u32(&o, r->track); out_u32(&o, r->ssrc); out_u8(&o, r->video);
        double v[] = {r->packets, r->bytes, r->lost, r->jitter / 48000, r->level, r->energy, r->duration, r->emitted, r->concealed, r->delay, r->frames, r->keys, r->plis, r->nacks, r->w, r->h};
        for (int i = 0; i < 16; i++) out_f64(&o, v[i]);
    }
    out_send(c->all->port, &o);
}

// ---- The thread ----

static void call_free(Call *c) {
    if (c->ssl_up) { if (c->secure) mbedtls_ssl_close_notify(&c->ssl); }
    if (c->sctp) { usrsctp_close(c->sctp); c->sctp = NULL; }
    if (c->all->sctp) usrsctp_deregister_address(c);
    if (c->ssl_up) { mbedtls_ssl_free(&c->ssl); mbedtls_ssl_config_free(&c->conf); }
    if (c->juice) { Who *w = juice_get_user(c->juice); juice_destroy(c->juice); free(w); }
    if (c->in) srtp_dealloc(c->in);
    if (c->out) srtp_dealloc(c->out);
    while (c->channels) { Channel *h = c->channels; c->channels = h->next; channel_free(h); }
    while (c->senders) { Sender *s = c->senders; c->senders = s->next; for (int i = 0; i < SLOTS; i++) free(s->sent[i].data); voice_free(s->voice); vp8_free(s->vp8); free(s); }
    while (c->receivers) { Receiver *r = c->receivers; c->receivers = r->next; receiver_free(r); }
    In none = {NULL, NULL}; servers(c, &none);
    free(c);
}
static void handle(Calls *a, Item *i) {
    In in = {i->data, i->data + i->len};
    Call **at = &a->list;
    while (*at && (*at)->id != i->id) at = &(*at)->next;
    Call *c = *at;
    if (i->op == IN_PC_NEW) {
        if (!identity(a)) return;
        c = calloc(1, sizeof *c);
        if (!c) abort();
        c->all = a; c->id = i->id; c->next = a->list; a->list = c;
        snprintf(c->cname, sizeof c->cname, "%08x%08x", rnd(a), rnd(a));
        servers(c, &in);
        ice_new(c);
        return;
    }
    if (!c || (i->op >= FROM_JUICE_DATA && i->agent != c->agent)) return;
    switch (i->op) {
        case IN_PC_RESTART: servers(c, &in); ice_new(c); break;
        case IN_PC_GATHER: if (c->juice) juice_gather_candidates(c->juice); break;
        case IN_PC_REMOTE: {
            c->client = in_u8(&in); in_get(&in, c->fingerprint, 32); c->sctp_port = in_u32(&in);
            char *ufrag = in_str(&in), *pwd = in_str(&in), sdp[600];
            if (*ufrag && c->juice) { snprintf(sdp, sizeof sdp, "a=ice-ufrag:%.250s\r\na=ice-pwd:%.250s\r\na=ice-options:trickle\r\n", ufrag, pwd); juice_set_remote_description(c->juice, sdp); }
            free(ufrag); free(pwd);
            c->remote_known = true;
            dtls_start(c); sctp_start(c);
            break;
        }
        case IN_PC_CANDIDATE: if (c->juice) { if (i->len) juice_add_remote_candidate(c->juice, (char *)i->data); else juice_set_remote_gathering_done(c->juice); } break;
        case IN_PC_CLOSE: *at = c->next; call_free(c); break;
        case IN_DC_OPEN: channel_open(c, &in); break;
        case IN_DC_SEND: {
            Channel *h = channel(c, in_u32(&in));
            bool binary = in_u8(&in); size_t n = in.end - in.p;
            if (h && !h->closing) { queue(h, binary ? (n ? 53 : 57) : (n ? 51 : 56), in.p, n); drain(c); }
            break;
        }
        case IN_DC_CLOSE: {
            Channel *h = channel(c, in_u32(&in));
            if (!h) break;
            if (c->sctp_up) { drain(c); h->closing = true; reset_stream(c, h->stream); } else channel_gone(c, h->stream);
            break;
        }
        case IN_SEND_SOUND: send_sound(c, &in); break;
        case IN_SEND_PICTURE: send_picture(c, &in); break;
        case IN_RECEIVERS: receivers(c, &in); break;
        case IN_PULL: pull(c, &in); break;
        case IN_WATCH: { uint32_t track = in_u32(&in); bool on = in_u8(&in); for (Receiver *r = c->receivers; r; r = r->next) if (r->track == track) r->watched = on; break; }
        case IN_STATS: stats(c, in_u32(&in)); break;
        case FROM_JUICE_STATE: {
            uint8_t s = i->data[0];
            if (s == JUICE_STATE_CONNECTED || s == JUICE_STATE_COMPLETED) c->connected = true;
            Out o; out_begin(&o, OUT_ICE, c->id); out_u8(&o, s); out_send(a->port, &o);
            dtls_start(c);
            break;
        }
        case FROM_JUICE_CANDIDATE:
            if (c->relay_only && !strstr((char *)i->data, "typ relay")) break;
            // fallthrough
        case FROM_JUICE_DONE: { Out o; out_begin(&o, OUT_CANDIDATE, c->id); out_str(&o, i->len ? (char *)i->data : ""); out_send(a->port, &o); break; }
        case FROM_JUICE_DATA: {
            c->bytes_in += i->len; c->packets_in++;
            uint8_t b = i->data[0];
            if (b >= 20 && b < 64) {
                if (!c->ssl_up) { c->connected = true; dtls_start(c); }
                c->dgram = i->data; c->dgram_len = i->len;
                dtls_step(c);
                c->dgram_len = 0;
            } else if (b >= 128 && b < 192 && i->len >= 12 && c->in) {
                if (i->data[1] >= 192 && i->data[1] < 224) rtcp_in(c, i->data, i->len); else rtp_in(c, i->data, i->len);
            }
            break;
        }
    }
}
static void *calls_work(void *arg) {
    Calls *a = arg;
    double beat = now_ms();
    pthread_mutex_lock(&a->lock);
    for (;;) {
        bool timed = false;
        for (Call *c = a->list; c; c = c->next) if (c->ssl_up && !c->failed) timed = true;
        while (!a->first && !a->stop) {
            if (!timed) { pthread_cond_wait(&a->wake, &a->lock); beat = now_ms(); continue; }
            double left = beat + 20 - now_ms();
            if (left <= 0) break;
            struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
            int64_t ns = t.tv_nsec + (int64_t)(left * 1e6);
            t.tv_sec += ns / 1000000000; t.tv_nsec = ns % 1000000000;
            pthread_cond_timedwait(&a->wake, &a->lock, &t);
        }
        if (a->stop) break;
        Item *i = a->first;
        a->first = a->last = NULL;
        pthread_mutex_unlock(&a->lock);
        while (i) { Item *next = i->next; handle(a, i); free(i); i = next; }
        double t = now_ms();
        if (t - beat > 400) beat = t - 20; // it was held up: don't play a burst
        while (timed && t - beat >= 20) {
            beat += 20;
            for (Call *c = a->list; c; c = c->next) for (Receiver *r = c->receivers; r; r = r->next) { if (r->video) { if (r->started) drain_video(c, r, t); } else play(r); }
        }
        if (a->sctp && t - a->sctp_tick >= 10) { usrsctp_handle_timers((uint32_t)(t - a->sctp_tick)); a->sctp_tick = t; }
        for (Call *c = a->list; c; c = c->next) {
            if (c->ssl_up && !c->secure && c->timer_end && t >= c->timer_mid) dtls_step(c);
            if (c->secure) { report(c, t); drain(c); }
        }
        pthread_mutex_lock(&a->lock);
    }
    pthread_mutex_unlock(&a->lock);
    while (a->list) { Call *c = a->list; a->list = c->next; call_free(c); }
    if (a->sctp) for (int i = 0; i < 100 && usrsctp_finish(); i++) usrsctp_handle_timers(10);
    if (a->ready) { mbedtls_x509_crt_free(&a->cert); mbedtls_pk_free(&a->key); mbedtls_ctr_drbg_free(&a->rng); mbedtls_entropy_free(&a->entropy); srtp_shutdown(); }
    port_done(a->port);
    return NULL;
}

Calls *calls_new(Port *port) {
    juice_set_log_level(JUICE_LOG_LEVEL_NONE);
    Calls *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->port = port;
    pthread_mutex_init(&c->lock, NULL); pthread_cond_init(&c->wake, NULL);
    port_run(port, calls_work, c);
    return c;
}
void calls_message(Calls *c, uint8_t op, uint32_t id, In in) { post(c, op, id, 0, in.p, in.end - in.p); }
void calls_stop(Calls *c) {
    pthread_mutex_lock(&c->lock);
    c->stop = true;
    pthread_cond_signal(&c->wake);
    pthread_mutex_unlock(&c->lock);
}
void calls_free(Calls *c) {
    while (c->first) { Item *i = c->first; c->first = i->next; free(i); }
    pthread_mutex_destroy(&c->lock); pthread_cond_destroy(&c->wake);
    free(c);
}
