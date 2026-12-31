// The packets of a source that scripts fill with MediaSource. The page parses the containers and decides what stays; here
// the packets wait in the order of decoding until a lane wants them.
#include "fwm.h"
#include <libavcodec/avcodec.h>

typedef struct { int64_t group, pts, dts; uint32_t id, setup; AVPacket *packet; } Fed;
typedef struct { uint32_t number, codec, hz, channels, width, height, turns, extra_len; uint8_t *extra; } Setup;
typedef struct { Fed *list; size_t n, cap; Setup *setups; size_t setup_count; } Shelf;
struct Feed { Shelf shelves[2]; bool ended; };

enum { FEED_SETUP, FEED_KEEP, FEED_DROP, FEED_ENDED };

// As `mse.Codec` numbers them.
static const enum AVCodecID CODECS[] = {
    AV_CODEC_ID_H264, AV_CODEC_ID_VP8, AV_CODEC_ID_VP9, AV_CODEC_ID_AV1, AV_CODEC_ID_AAC, AV_CODEC_ID_MP3, AV_CODEC_ID_OPUS, AV_CODEC_ID_VORBIS, AV_CODEC_ID_FLAC,
};

Feed *feed_new(void) {
    Feed *f = calloc(1, sizeof *f);
    if (!f) abort();
    return f;
}
void feed_free(Feed *f) {
    if (!f) return;
    for (int k = 0; k < 2; k++) {
        Shelf *s = &f->shelves[k];
        for (size_t i = 0; i < s->n; i++) av_packet_free(&s->list[i].packet);
        for (size_t i = 0; i < s->setup_count; i++) free(s->setups[i].extra);
        free(s->list); free(s->setups);
    }
    free(f);
}
bool feed_ended(Feed *f) { return f->ended; }
bool feed_any(Feed *f, bool video) { return f->shelves[video].setup_count > 0; }

static bool before(int64_t group, int64_t dts, uint32_t id, const Fed *b) {
    if (group != b->group) return group < b->group;
    if (dts != b->dts) return dts < b->dts;
    return id < b->id;
}
static size_t first_after(Shelf *s, int64_t group, int64_t dts, uint32_t id) {
    size_t lo = 0, hi = s->n;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (before(group, dts, id, &s->list[mid])) hi = mid; else lo = mid + 1; }
    return lo;
}
static int by_number(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

// A list of changes from the page.
void feed_read(Feed *f, In in) {
    while (in.p < in.end) {
        uint8_t what = in_u8(&in);
        if (what == FEED_ENDED) { f->ended = in_u8(&in); continue; }
        Shelf *s = &f->shelves[in_u8(&in) != 0];
        if (what == FEED_SETUP) {
            Setup x = {0};
            x.number = in_u32(&in); x.codec = in_u32(&in); x.hz = in_u32(&in); x.channels = in_u32(&in);
            x.width = in_u32(&in); x.height = in_u32(&in); x.turns = in_u32(&in); x.extra_len = in_u32(&in);
            x.extra = calloc(1, (size_t)x.extra_len + AV_INPUT_BUFFER_PADDING_SIZE);
            s->setups = realloc(s->setups, (s->setup_count + 1) * sizeof *s->setups);
            if (!x.extra || !s->setups) abort();
            in_get(&in, x.extra, x.extra_len);
            s->setups[s->setup_count++] = x;
        } else if (what == FEED_KEEP) {
            Fed x = {0};
            x.id = in_u32(&in); x.setup = in_u32(&in);
            x.pts = (int64_t)in_u64(&in); x.dts = (int64_t)in_u64(&in); x.group = (int64_t)in_u64(&in);
            int64_t dur = (int64_t)in_u64(&in);
            bool key = in_u8(&in);
            uint32_t len = in_u32(&in);
            x.packet = av_packet_alloc();
            if (!x.packet || av_new_packet(x.packet, len) < 0) abort();
            in_get(&in, x.packet->data, len);
            x.packet->pts = x.pts; x.packet->dts = x.dts; x.packet->duration = dur;
            if (key) x.packet->flags |= AV_PKT_FLAG_KEY;
            if (s->n == s->cap) {
                s->cap = s->cap ? s->cap * 2 : 64;
                s->list = realloc(s->list, s->cap * sizeof *s->list);
                if (!s->list) abort();
            }
            size_t at = first_after(s, x.group, x.dts, x.id);
            memmove(s->list + at + 1, s->list + at, (s->n - at) * sizeof *s->list);
            s->list[at] = x;
            s->n++;
        } else if (what == FEED_DROP) {
            uint32_t n = in_u32(&in);
            if (n > (size_t)(in.end - in.p) / 4) return;
            uint32_t *gone = malloc(n * sizeof *gone + 1);
            if (!gone) abort();
            for (uint32_t i = 0; i < n; i++) gone[i] = in_u32(&in);
            qsort(gone, n, sizeof *gone, by_number);
            size_t kept = 0;
            for (size_t i = 0; i < s->n; i++) {
                if (bsearch(&s->list[i].id, gone, n, sizeof *gone, by_number)) av_packet_free(&s->list[i].packet);
                else s->list[kept++] = s->list[i];
            }
            s->n = kept;
            free(gone);
        } else return;
    }
}

// The next packet after `at` that can be decoded there. False when there's none yet.
bool feed_next(Feed *f, bool video, Place *at, AVPacket *to, uint32_t *setup) {
    Shelf *s = &f->shelves[video];
    size_t i = at->past ? first_after(s, at->group, at->dts, at->id) : 0;
    // A packet of another group needs that group's first one.
    while (i < s->n && !(s->list[i].packet->flags & AV_PKT_FLAG_KEY) && !(at->past && s->list[i].group == at->group)) i++;
    if (i == s->n) return false;
    Fed *x = &s->list[i];
    if (av_packet_ref(to, x->packet) < 0) abort();
    *at = (Place){.group = x->group, .dts = x->dts, .id = x->id, .past = true};
    *setup = x->setup;
    return true;
}
// Go to the last packet that stands alone and shows at `t` or before.
void feed_seek(Feed *f, bool video, int64_t t, Place *at) {
    Shelf *s = &f->shelves[video];
    *at = (Place){0};
    for (size_t i = 0; i < s->n && s->list[i].group <= t; i++) {
        Fed *x = &s->list[i];
        if ((x->packet->flags & AV_PKT_FLAG_KEY) && x->pts <= t) *at = (Place){.group = x->group, .dts = x->dts, .id = x->id ? x->id - 1 : 0, .past = true};
    }
}

// A decoder for one of the setups, or NULL.
AVCodecContext *feed_codec(Feed *f, bool video, uint32_t number, int *turns, int64_t *shift) {
    Shelf *s = &f->shelves[video];
    Setup *x = NULL;
    for (size_t i = 0; i < s->setup_count; i++) if (s->setups[i].number == number) x = &s->setups[i];
    if (!x || x->codec >= sizeof CODECS / sizeof *CODECS) return NULL;
    const AVCodec *codec = avcodec_find_decoder(CODECS[x->codec]);
    if (!codec) return NULL;
    AVCodecContext *c = avcodec_alloc_context3(codec);
    if (!c) abort();
    if (x->extra_len) {
        c->extradata = av_mallocz((size_t)x->extra_len + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!c->extradata) abort();
        memcpy(c->extradata, x->extra, x->extra_len);
        c->extradata_size = x->extra_len;
    }
    c->pkt_timebase = (AVRational){1, 1000000};
    if (video) c->thread_count = (int64_t)x->width * x->height > 1280 * 720 ? 4 : 1;
    else { c->thread_count = 1; c->sample_rate = x->hz; if (x->channels) av_channel_layout_default(&c->ch_layout, x->channels); }
    if (avcodec_open2(c, codec, NULL) < 0) { avcodec_free_context(&c); return NULL; }
    *turns = x->turns & 3;
    // The first samples of Opus only warm the decoder up, and the packets' times count them.
    *shift = CODECS[x->codec] == AV_CODEC_ID_OPUS && x->extra_len >= 12 ? (int64_t)(x->extra[10] | x->extra[11] << 8) * 1000 / 48 : 0;
    return c;
}
