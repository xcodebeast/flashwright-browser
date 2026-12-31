// MP4 in fragments, for recordings: H.264 or VP9, and Opus. The boxes are those of Chromium's files.
#include "fwm.h"
#include <time.h>

typedef struct { uint32_t size; int64_t at; } Sample; // `at` in the track's own units
typedef struct {
    Sample *list;
    size_t count, room, sent; // `sent`: how many bytes of `data` went out with the last fragment
    Out data;
    int64_t begins, ends; // of the whole track
    uint32_t scale, lasts; // `lasts`: how long the latest sample was
    bool key; // the first in the list stands alone
} Track;
struct Mp4 {
    Mp4Setup set;
    Track tracks[2]; // pictures, sound
    Out body, places; // fragments that wait for the header, and where those that begin with a key picture are
    uint32_t number, keys;
    size_t header, before; // bytes of the header, and of the fragments taken so far
    uint64_t born;
};

static void u8(Out *o, uint8_t v) { out_bytes(o, &v, 1); }
static void u16(Out *o, uint16_t v) { u8(o, v >> 8); u8(o, v); }
static void u32(Out *o, uint32_t v) { u16(o, v >> 16); u16(o, v); }
static void u64(Out *o, uint64_t v) { u32(o, v >> 32); u32(o, v); }
static void zeros(Out *o, size_t n) { memset(out_room(o, n), 0, n); }
static size_t box(Out *o, const char *name) { size_t at = o->len; u32(o, 0); out_bytes(o, name, 4); return at; }
static size_t full(Out *o, const char *name, uint8_t version, uint32_t flags) { size_t at = box(o, name); u32(o, (uint32_t)version << 24 | flags); return at; }
static void set(Out *o, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) o->p[at + i] = v >> (24 - 8 * i); }
static void end(Out *o, size_t at) { set(o, at, o->len - at); }
static void matrix(Out *o) { for (int i = 0; i < 9; i++) u32(o, i == 8 ? 0x40000000 : i % 4 ? 0 : 0x10000); }

static bool there(Mp4 *m, int t) { return t ? m->set.channels : m->set.w; }
static int64_t length(Track *t, uint32_t scale) { return (t->ends - t->begins) * scale / t->scale; }
static void track(Mp4 *m, Out *o, int i, bool known) {
    Track *t = &m->tracks[i];
    Mp4Setup *s = &m->set;
    size_t trak = box(o, "trak"), at = full(o, "tkhd", 1, 3);
    u64(o, m->born); u64(o, m->born); u32(o, i + 1); u32(o, 0); u64(o, known ? length(t, 1000) : 0); zeros(o, 12); u16(o, i ? 0x100 : 0); u16(o, 0);
    matrix(o); u32(o, i ? 0 : s->w << 16); u32(o, i ? 0 : s->h << 16);
    end(o, at);
    size_t mdia = box(o, "mdia");
    at = full(o, "mdhd", 1, 0); u64(o, m->born); u64(o, m->born); u32(o, t->scale); u64(o, known ? length(t, t->scale) : 0); u16(o, 0x55c4); u16(o, 0); end(o, at);
    at = full(o, "hdlr", 0, 0); u32(o, 0); out_bytes(o, i ? "soun" : "vide", 4); zeros(o, 12); out_bytes(o, i ? "SoundHandler" : "VideoHandler", 13); end(o, at);
    size_t minf = box(o, "minf");
    if (i) { at = full(o, "smhd", 0, 0); zeros(o, 4); } else { at = full(o, "vmhd", 0, 1); zeros(o, 8); }
    end(o, at);
    size_t dinf = box(o, "dinf"), dref = full(o, "dref", 0, 0); u32(o, 1); end(o, full(o, "url ", 0, 1)); end(o, dref); end(o, dinf);
    size_t stbl = box(o, "stbl");
    for (int k = 0; k < 4; k++) { at = full(o, (const char *[]){"stsc", "stts", "stsz", "stco"}[k], 0, 0); zeros(o, k == 2 ? 8 : 4); end(o, at); }
    size_t stsd = full(o, "stsd", 0, 0); u32(o, 1);
    size_t entry = box(o, i ? "Opus" : s->nine ? "vp09" : s->inside ? "avc3" : "avc1"); zeros(o, 6); u16(o, 1);
    if (i) {
        zeros(o, 8); u16(o, s->channels); u16(o, 16); u32(o, 0); u32(o, 48000u << 16);
        at = box(o, "btrt"); zeros(o, 12); end(o, at);
        at = box(o, "dOps"); u8(o, 0); u8(o, s->channels); u16(o, s->delay); u32(o, 48000); u16(o, 0); u8(o, 0); end(o, at);
    } else {
        zeros(o, 16); u16(o, s->w); u16(o, s->h); u32(o, 0x480000); u32(o, 0x480000); u32(o, 0); u16(o, 1); out_bytes(o, s->nine ? "\12VPC Coding" : s->inside ? "\13AVC3 Coding" : "\13AVC1 Coding", 12); zeros(o, 20); u16(o, 24); u16(o, 0xffff);
        at = box(o, "pasp"); u32(o, 1); u32(o, 1); end(o, at);
        at = box(o, "btrt"); zeros(o, 12); end(o, at);
        if (s->nine) {
            at = full(o, "vpcC", 1, 0); u8(o, 0); u8(o, 0); u8(o, 0x81); u8(o, 1); u8(o, 13); u8(o, 1); u16(o, 0); end(o, at); // eight bits, 4:2:0, the full range
        } else { at = box(o, "avcC"); out_bytes(o, s->sets, s->sets_len); end(o, at); }
        at = box(o, "colr"); out_bytes(o, "nclx", 4); u16(o, 1); u16(o, 13); u16(o, 1); u8(o, 0x80); end(o, at);
    }
    end(o, entry); end(o, stsd); end(o, stbl); end(o, minf); end(o, mdia); end(o, trak);
}
static void header(Mp4 *m, Out *o, bool known) {
    size_t at = box(o, "ftyp"); out_bytes(o, "isom", 4); u32(o, 0x200); out_bytes(o, m->set.sets_len ? "isomiso6iso2avc1mp41" : "isomiso6iso2vp09mp41", 20); end(o, at);
    size_t moov = box(o, "moov");
    int64_t longest = 0;
    for (int i = 0; known && i < 2; i++) if (there(m, i) && length(&m->tracks[i], 1000) > longest) longest = length(&m->tracks[i], 1000);
    at = full(o, "mvhd", 1, 0); u64(o, m->born); u64(o, m->born); u32(o, 1000); u64(o, longest); u32(o, 0x10000); u16(o, 0x100); zeros(o, 10); matrix(o); zeros(o, 24); u32(o, 3); end(o, at);
    for (int i = 0; i < 2; i++) if (there(m, i)) track(m, o, i, known);
    size_t mvex = box(o, "mvex");
    for (int i = 0; i < 2; i++) if (there(m, i)) { at = full(o, "trex", 0, 0); u32(o, i + 1); u32(o, 1); zeros(o, 12); end(o, at); }
    end(o, mvex); end(o, moov);
}

// What's there of both, but for the latest picture and packet, whose length only the next ones tell.
static void fragment(Mp4 *m, bool last) {
    Out *o = &m->body;
    size_t ready[2], places[2] = {0};
    for (int i = 0; i < 2; i++) { Track *t = &m->tracks[i]; ready[i] = last || !t->count ? t->count : t->count - 1; }
    if (!ready[0] && !ready[1]) return;
    if (ready[0] && m->tracks[0].key) { u64(&m->places, m->tracks[0].list[0].at); u64(&m->places, m->before + o->len); m->keys++; }
    size_t moof = box(o, "moof"), at = full(o, "mfhd", 0, 0); u32(o, ++m->number); end(o, at);
    for (int i = 0; i < 2; i++) {
        Track *t = &m->tracks[i];
        if (!ready[i]) continue;
        size_t traf = box(o, "traf");
        at = full(o, "tfhd", 0, 0x20020); u32(o, i + 1); u32(o, i ? 0x2000000 : 0x1010000); end(o, at); // from the moof, and what most samples are
        at = full(o, "tfdt", 1, 0); u64(o, t->list[0].at); end(o, at);
        bool key = !i && t->key;
        at = full(o, "trun", 0, key ? 0x305 : 0x301); u32(o, ready[i]); places[i] = o->len; u32(o, 0);
        if (key) u32(o, 0x2000000);
        for (size_t k = 0; k < ready[i]; k++) {
            if (k + 1 < t->count) t->lasts = t->list[k + 1].at - t->list[k].at;
            u32(o, t->lasts); u32(o, t->list[k].size);
        }
        t->ends = t->list[ready[i] - 1].at + t->lasts;
        end(o, at); end(o, traf);
    }
    end(o, moof);
    size_t mdat = box(o, "mdat");
    for (int i = 0; i < 2; i++) {
        Track *t = &m->tracks[i];
        if (!ready[i]) continue;
        size_t n = 0;
        for (size_t k = 0; k < ready[i]; k++) n += t->list[k].size;
        set(o, places[i], o->len - moof);
        out_bytes(o, t->data.p, n);
        memmove(t->data.p, t->data.p + n, t->data.len -= n);
        memmove(t->list, t->list + ready[i], (t->count -= ready[i]) * sizeof *t->list);
        t->key = false;
    }
    end(o, mdat);
}

Mp4 *mp4_new(Mp4Setup set) {
    Mp4 *m = calloc(1, sizeof *m);
    if (!m) abort();
    m->set = set;
    m->set.sets = malloc(set.sets_len + 1);
    if (!m->set.sets) abort();
    if (set.sets_len) memcpy(m->set.sets, set.sets, set.sets_len);
    m->tracks[0].scale = 30000; m->tracks[1].scale = 48000;
    m->tracks[0].lasts = 1000; m->tracks[1].lasts = 960;
    m->born = (uint64_t)time(NULL) + 2082844800; // since 1904
    return m;
}
void mp4_packet(Mp4 *m, bool sound, const uint8_t *data, size_t len, double ms, bool key) {
    Track *t = &m->tracks[sound];
    int64_t at = (int64_t)(ms * t->scale / 1000 + 0.5);
    if (t->count && at <= t->list[t->count - 1].at) at = t->list[t->count - 1].at + 1;
    if (t->count == t->room) {
        t->room = t->room * 2 + 32;
        t->list = realloc(t->list, t->room * sizeof *t->list);
        if (!t->list) abort();
    }
    bool begin = !t->count && !t->ends && !t->begins;
    t->list[t->count++] = (Sample){len, at};
    if (begin) t->begins = t->ends = at;
    // As in Chromium: one for each key picture, or for a second of sound alone.
    bool whole = t->count > 1 && (sound ? !m->set.w && at - t->list[0].at >= t->scale : key);
    if (whole) fragment(m, false);
    out_bytes(&t->data, data, len);
    if (!sound && t->count == 1) t->key = key;
}
void mp4_take(Mp4 *m, bool last, Out *to) {
    if (last) fragment(m, true); else if (!m->body.len) return;
    if (!m->header) { size_t from = to->len; header(m, to, last); m->header = to->len - from; }
    out_bytes(to, m->body.p, m->body.len);
    m->before += m->body.len; m->body.len = 0;
    if (!last || !m->keys) return;
    size_t mfra = box(to, "mfra"), at = full(to, "tfra", 1, 0); u32(to, 1); u32(to, 0); u32(to, m->keys);
    for (uint32_t i = 0; i < m->keys; i++) {
        out_bytes(to, m->places.p + 16 * i, 8);
        uint64_t place = 0;
        for (int k = 8; k < 16; k++) place = place << 8 | m->places.p[16 * i + k];
        u64(to, place + m->header); u8(to, 1); u8(to, 1); u8(to, 1);
    }
    end(to, at);
    at = full(to, "mfro", 0, 0); u32(to, to->len + 4 - mfra); end(to, at);
    end(to, mfra);
}
void mp4_free(Mp4 *m) {
    if (!m) return;
    for (int i = 0; i < 2; i++) { free(m->tracks[i].list); free(m->tracks[i].data.p); }
    free(m->body.p); free(m->places.p); free(m->set.sets); free(m);
}
