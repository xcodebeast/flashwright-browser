// WebCodecs: decoders that scripts feed packet by packet, and the encoders.
#include "fwm.h"
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <opus/opus.h>

enum { DECODE_VIDEO, DECODE_AUDIO, ENCODE_VIDEO, ENCODE_OPUS };
enum { LOW_DELAY = 1, SPEECH = 2, VARIABLE = 4, FEC = 8, DTX = 16, QUANTIZER = 32, ANNEXB = 64, SCREEN = 128 };
// The order of `CodecId` in webcodecs.blood.
static const enum AVCodecID CODECS[] = {
    AV_CODEC_ID_H264, AV_CODEC_ID_VP8, AV_CODEC_ID_VP9, AV_CODEC_ID_AV1, AV_CODEC_ID_AAC, AV_CODEC_ID_MP3, AV_CODEC_ID_OPUS, AV_CODEC_ID_VORBIS, AV_CODEC_ID_FLAC,
    AV_CODEC_ID_PCM_U8, AV_CODEC_ID_PCM_S16LE, AV_CODEC_ID_PCM_S24LE, AV_CODEC_ID_PCM_S32LE, AV_CODEC_ID_PCM_F32LE, AV_CODEC_ID_PCM_MULAW, AV_CODEC_ID_PCM_ALAW,
};

typedef struct Job { struct Job *next; uint8_t op; uint8_t *data; size_t len; } Job;
typedef struct Coder {
    struct Coder *next;
    struct Coders *owner;
    uint32_t id;
    Job *first, *last;
    bool busy, dead;
    // What follows belongs to the thread.
    bool broken;
    uint8_t kind;
    uint32_t codec, a, b; // width and height, or rate and channels
    AVCodecContext *av;
    AVPacket *packet;
    AVFrame *frame;
    int skip, skipped; // the samples at the start of Opus that only warm the decoder up
    int64_t base; // when the sound began, and how much there has been since
    uint64_t samples;
    bool placed;
    Encoder *encoder;
    H264 *h264;
    uint8_t *planes, *sets, color[4]; // for it: room for a picture, what the script has as `head`, and what the picture's numbers mean
    size_t sets_len;
    OpusEncoder *opus;
    SwrContext *swr;
    float *queue; // sound that doesn't fill a packet yet
    size_t queued, size;
    uint8_t head[19];
    bool head_sent;
    int64_t at;
    uint64_t lasts;
} Coder;
struct Coders { Port *port; pthread_mutex_t lock; Coder *list; };

static void failed(Coder *c, const char *name, const char *why) {
    c->broken = true;
    Out o; out_begin(&o, OUT_CODER_FAILED, c->id);
    out_str(&o, name); out_str(&o, why);
    out_send(c->owner->port, &o);
}
static void unsupported(Coder *c) {
    failed(c, "OperationError", "Unsupported configuration. Check isConfigSupported() and separately verify the description (if required) prior to calling configure().");
}

// ---- Decoding ----

static void send_picture(Coder *c, AVFrame *f) {
    static const struct { int from; uint8_t to, sx, sy, bytes; } FORMATS[] = { // `to` in the order of VideoPixelFormat
        {AV_PIX_FMT_YUV420P, 0, 1, 1, 1}, {AV_PIX_FMT_YUVJ420P, 0, 1, 1, 1}, {AV_PIX_FMT_YUV420P10, 1, 1, 1, 2}, {AV_PIX_FMT_YUV420P12, 2, 1, 1, 2},
        {AV_PIX_FMT_YUV422P, 6, 1, 0, 1}, {AV_PIX_FMT_YUVJ422P, 6, 1, 0, 1}, {AV_PIX_FMT_YUV422P10, 7, 1, 0, 2}, {AV_PIX_FMT_YUV422P12, 8, 1, 0, 2},
        {AV_PIX_FMT_YUV444P, 12, 0, 0, 1}, {AV_PIX_FMT_YUVJ444P, 12, 0, 0, 1}, {AV_PIX_FMT_GBRP, 12, 0, 0, 1}, {AV_PIX_FMT_YUV444P10, 13, 0, 0, 2}, {AV_PIX_FMT_GBRP10, 13, 0, 0, 2},
        {AV_PIX_FMT_YUV444P12, 14, 0, 0, 2}, {AV_PIX_FMT_GBRP12, 14, 0, 0, 2}, {AV_PIX_FMT_GRAY8, 0, 1, 1, 1},
    };
    size_t k = 0, count = sizeof FORMATS / sizeof *FORMATS;
    while (k < count && FORMATS[k].from != f->format) k++;
    if (k == count) { failed(c, "EncodingError", "Decoding error."); return; }
    int w = f->width, h = f->height, bytes = FORMATS[k].bytes;
    if (CODECS[c->codec] == AV_CODEC_ID_VP8) { // its streams can't say, and FFmpeg guesses
        f->color_primaries = AVCOL_PRI_UNSPECIFIED; f->color_trc = AVCOL_TRC_UNSPECIFIED; f->colorspace = AVCOL_SPC_UNSPECIFIED;
    }
    // libvpx, which Chromium has for VP9, counts its borders.
    int coded = CODECS[c->codec] == AV_CODEC_ID_VP9 ? (((w + 7) & ~7) + 95) & ~31 : w;
    bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P;
    bool rgb = f->format == AV_PIX_FMT_GBRP || f->format == AV_PIX_FMT_GBRP10 || f->format == AV_PIX_FMT_GBRP12;
    Out o; out_begin(&o, OUT_CODER_PICTURE, c->id);
    out_u64(&o, f->pts); out_u64(&o, (uint64_t)(uintptr_t)f->opaque); out_u8(&o, FORMATS[k].to);
    out_u32(&o, coded); out_u32(&o, h); out_u32(&o, w); out_u32(&o, h);
    out_u8(&o, f->color_primaries); out_u8(&o, f->color_trc); out_u8(&o, rgb ? AVCOL_SPC_RGB : f->colorspace); out_u8(&o, full);
    out_u32(&o, f->sample_aspect_ratio.num); out_u32(&o, f->sample_aspect_ratio.den);
    for (int p = 0; p < 3; p++) {
        int sx = p ? FORMATS[k].sx : 0, sy = p ? FORMATS[k].sy : 0;
        int pw = (w + sx) >> sx, ph = (h + sy) >> sy, cw = (coded + sx) >> sx;
        uint8_t *to = out_room(&o, (size_t)cw * ph * bytes);
        if (p && f->format == AV_PIX_FMT_GRAY8) { memset(to, 128, (size_t)cw * ph); continue; }
        for (int y = 0; y < ph; y++, to += (size_t)cw * bytes) {
            memcpy(to, f->data[p] + (ptrdiff_t)y * f->linesize[p], (size_t)pw * bytes);
            for (int x = pw; x < cw; x++) memcpy(to + (size_t)x * bytes, to + (size_t)(pw - 1) * bytes, bytes);
        }
    }
    out_send(c->owner->port, &o);
}
static void send_sound(Coder *c, AVFrame *f) {
    static const int8_t FORMATS[] = { // AVSampleFormat to the order of AudioSampleFormat
        [AV_SAMPLE_FMT_U8] = 0, [AV_SAMPLE_FMT_S16] = 1, [AV_SAMPLE_FMT_S32] = 2, [AV_SAMPLE_FMT_FLT] = 3, [AV_SAMPLE_FMT_DBL] = -1,
        [AV_SAMPLE_FMT_U8P] = 4, [AV_SAMPLE_FMT_S16P] = 5, [AV_SAMPLE_FMT_S32P] = 6, [AV_SAMPLE_FMT_FLTP] = 7,
    };
    int form = f->format >= 0 && f->format < (int)(sizeof FORMATS) ? FORMATS[f->format] : -1;
    if (form < 0) { failed(c, "EncodingError", "Decoding error."); return; }
    if (!c->placed) { c->placed = true; c->base = f->pts; c->samples = 0; }
    int drop = c->skip - c->skipped < f->nb_samples ? c->skip - c->skipped : f->nb_samples;
    c->skipped += drop;
    // As Chromium counts: what's cut off only takes time from before 0.
    if (drop && c->base < 0) c->base += (int64_t)drop * 1000000 / f->sample_rate;
    size_t n = f->nb_samples - drop, ch = f->ch_layout.nb_channels, bytes = av_get_bytes_per_sample(f->format);
    if (!n) return;
    // libopus, which Chromium has, interleaves.
    bool planar = av_sample_fmt_is_planar(f->format), weave = planar && CODECS[c->codec] == AV_CODEC_ID_OPUS;
    Out o; out_begin(&o, OUT_CODER_SOUND, c->id);
    out_u64(&o, c->base + (int64_t)(c->samples * 1000000 / f->sample_rate));
    out_u8(&o, weave ? form - 4 : form); out_u32(&o, f->sample_rate); out_u32(&o, ch); out_u32(&o, n);
    if (weave) {
        uint8_t *to = out_room(&o, n * ch * bytes);
        for (size_t k = 0; k < ch; k++) for (size_t i = 0; i < n; i++) memcpy(to + (i * ch + k) * bytes, f->extended_data[k] + (drop + i) * bytes, bytes);
    } else if (planar) for (size_t k = 0; k < ch; k++) out_bytes(&o, f->extended_data[k] + drop * bytes, n * bytes);
    else out_bytes(&o, f->data[0] + drop * ch * bytes, n * ch * bytes);
    c->samples += n;
    out_send(c->owner->port, &o);
}
static bool receive(Coder *c) {
    for (;;) {
        int r = avcodec_receive_frame(c->av, c->frame);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
        if (r < 0) return false;
        if (c->kind == DECODE_VIDEO) send_picture(c, c->frame); else send_sound(c, c->frame);
        av_frame_unref(c->frame);
        if (c->broken) return true;
    }
}
static void open_decoder(Coder *c, bool low_delay, const uint8_t *extra, uint32_t extra_len) {
    const AVCodec *codec = c->codec < sizeof CODECS / sizeof *CODECS ? avcodec_find_decoder(CODECS[c->codec]) : NULL;
    if (!codec) { unsupported(c); return; }
    AVCodecContext *v = c->av = avcodec_alloc_context3(codec);
    if (!c->packet) { c->packet = av_packet_alloc(); c->frame = av_frame_alloc(); }
    if (!v || !c->packet || !c->frame) abort();
    if (extra_len) {
        v->extradata = av_mallocz((size_t)extra_len + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!v->extradata) abort();
        memcpy(v->extradata, extra, extra_len);
        v->extradata_size = extra_len;
    }
    v->pkt_timebase = (AVRational){1, 1000000};
    v->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    v->thread_type = FF_THREAD_SLICE; // threads per picture would hold pictures back
    v->thread_count = c->kind == DECODE_VIDEO && (uint64_t)c->a * c->b > 1280 * 720 ? 4 : 1;
    // FFmpeg trims Opus once, but not after a flush.
    if (CODECS[c->codec] == AV_CODEC_ID_OPUS) v->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
    if (low_delay || CODECS[c->codec] == AV_CODEC_ID_AV1) v->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (c->kind == DECODE_AUDIO) { v->sample_rate = c->a; av_channel_layout_default(&v->ch_layout, c->b); }
    c->skip = CODECS[c->codec] == AV_CODEC_ID_OPUS && extra_len >= 12 ? extra[10] | extra[11] << 8 : 0;
    if (avcodec_open2(v, codec, NULL) < 0) { avcodec_free_context(&c->av); unsupported(c); }
}
// H.264 as MP4 keeps it: every part has its length in front.
static bool whole_parts(const AVCodecContext *v, const uint8_t *p, size_t n) {
    if (v->codec_id != AV_CODEC_ID_H264 || v->extradata_size < 7 || v->extradata[0] != 1) return true;
    size_t each = (v->extradata[4] & 3) + 1;
    while (n) {
        if (n < each) return false;
        size_t len = 0;
        for (size_t i = 0; i < each; i++) len = len << 8 | p[i];
        p += each; n -= each;
        if (!len || len > n) return false;
        p += len; n -= len;
    }
    return true;
}
static void decode(Coder *c, In in) {
    int64_t ts = (int64_t)in_u64(&in);
    uint64_t lasts = in_u64(&in);
    bool key = in_u8(&in);
    size_t n = in.end - in.p;
    if (!whole_parts(c->av, in.p, n)) { failed(c, "EncodingError", "Decoder error. (Unable to determine size of bitstream buffer.)"); return; }
    if (!n) return; // FFmpeg would take it for the end
    if (av_new_packet(c->packet, n) < 0) abort();
    memcpy(c->packet->data, in.p, n);
    c->packet->pts = c->packet->dts = ts == INT64_MIN ? ts + 1 : ts;
    c->packet->opaque = (void *)(uintptr_t)lasts;
    if (key) c->packet->flags |= AV_PKT_FLAG_KEY;
    int r = avcodec_send_packet(c->av, c->packet);
    av_packet_unref(c->packet);
    if (r == AVERROR_INVALIDDATA && (c->av->codec_id == AV_CODEC_ID_MP3 || c->av->codec_id == AV_CODEC_ID_FLAC)) return; // Chromium goes on with the next
    if (r < 0 || !receive(c)) failed(c, "EncodingError", "Decoding error.");
}
static void end_decoding(Coder *c) {
    avcodec_send_packet(c->av, NULL);
    receive(c);
    avcodec_flush_buffers(c->av);
    c->placed = false; c->skipped = 0;
}

// ---- Encoding ----

static void send_chunk(Coder *c, int64_t ts, uint64_t lasts, bool key, int layer, const uint8_t *head, uint32_t head_len, const uint8_t *data, size_t n) {
    Out o; out_begin(&o, OUT_CODER_CHUNK, c->id);
    out_u64(&o, ts); out_u64(&o, lasts); out_u8(&o, key); out_u8(&o, layer);
    bool first = !c->head_sent;
    c->head_sent = true;
    out_u8(&o, first);
    if (!first) head_len = 0;
    out_u32(&o, head_len); out_bytes(&o, head, head_len);
    out_bytes(&o, data, n);
    out_send(c->owner->port, &o);
}
static void encoded(void *to, const uint8_t *data, size_t n, bool key, int layer) { Coder *c = to; send_chunk(c, c->at, c->lasts, key, layer, NULL, 0, data, n); }
static void encoded_h264(void *to, const uint8_t *data, size_t n, bool key, int layer, const uint8_t *sets, size_t len) {
    Coder *c = to;
    if (len + 4 != c->sets_len || memcmp(sets, c->sets + 4, len)) { // others than before, which the script has to hear
        c->sets = realloc(c->sets, len + 4);
        if (!c->sets) abort();
        memcpy(c->sets, c->color, 4);
        memcpy(c->sets + 4, sets, len);
        c->sets_len = len + 4; c->head_sent = false;
    }
    send_chunk(c, c->at, c->lasts, key, layer, c->sets, c->sets_len, data, n);
}
static void encode_picture(Coder *c, In in) {
    c->at = (int64_t)in_u64(&in); c->lasts = in_u64(&in);
    EncoderPicture p = {.at = c->at, .lasts = (int64_t)c->lasts - 1};
    p.key = in_u8(&in); p.planes = in_u8(&in); p.quantizer = in_u8(&in);
    H264Picture q = {.key = p.key, .ms = c->at / 1000};
    in_get(&in, q.color, 4);
    memcpy(c->color, q.color, 4);
    p.data = in.p;
    size_t w = c->a, h = c->b, half = ((w + 1) / 2) * ((h + 1) / 2);
    bool good = (size_t)(in.end - in.p) >= (p.planes ? w * h + 2 * half : w * h * 4);
    if (good && c->h264) {
        int strides[3] = {w, w / 2, w / 2};
        if (!p.planes && !c->planes && !(c->planes = malloc(w * h * 3 / 2))) abort();
        uint8_t *y = p.planes ? (uint8_t *)p.data : c->planes, *planes[3] = {y, y + w * h, y + w * h + half};
        if (!p.planes) picture_planes(p.data, w, h, planes, strides);
        for (int i = 0; i < 3; i++) { q.planes[i] = planes[i]; q.strides[i] = strides[i]; }
        good = h264_encode(c->h264, &q, encoded_h264, c);
    } else if (good) good = encoder_encode(c->encoder, &p, encoded, c);
    if (!good) failed(c, "EncodingError", "Encoding error.");
}
static void opus_packets(Coder *c, bool end) {
    size_t ch = c->b, at = 0;
    if (end) { // what is left, and the silence that brings the encoder's delay out
        c->queue = realloc(c->queue, (c->queued + c->size) * ch * sizeof(float));
        if (!c->queue) abort();
        size_t left = c->size - c->queued % c->size;
        memset(c->queue + c->queued * ch, 0, left * ch * sizeof(float));
        c->queued += left;
    }
    for (; c->queued - at >= c->size; at += c->size) {
        uint8_t packet[4000 * 6];
        int n = opus_encode_float(c->opus, c->queue + at * ch, c->size, packet, sizeof packet);
        if (n < 0) { failed(c, "EncodingError", "Encoding error."); return; }
        send_chunk(c, c->base + (int64_t)(c->samples * 1000000 / 48000), c->size * 1000000 / 48000 + 1, true, 0, c->head, sizeof c->head, packet, n);
        c->samples += c->size;
    }
    c->queued -= at;
    memmove(c->queue, c->queue + at * ch, c->queued * ch * sizeof(float));
}
static void resample(Coder *c, const uint8_t *in, size_t frames) {
    int room = swr_get_out_samples(c->swr, frames);
    if (room < 0) return;
    c->queue = realloc(c->queue, (c->queued + room + 1) * c->b * sizeof(float));
    if (!c->queue) abort();
    uint8_t *to = (uint8_t *)(c->queue + c->queued * c->b);
    int n = swr_convert(c->swr, &to, room, in ? &in : NULL, frames);
    if (n > 0) c->queued += n;
}
static void encode_sound(Coder *c, In in) {
    int64_t ts = (int64_t)in_u64(&in);
    if (!c->placed) { c->placed = true; c->base = ts; c->samples = 0; }
    size_t frames = (in.end - in.p) / (c->b * sizeof(float));
    float *copy = malloc(frames * c->b * sizeof(float) + 1); // the message isn't aligned
    if (!copy) abort();
    in_get(&in, copy, frames * c->b * sizeof(float));
    resample(c, (const uint8_t *)copy, frames);
    free(copy);
    opus_packets(c, false);
}
static void open_encoder(Coder *c, uint32_t bits, uint32_t size, uint8_t flags, uint8_t effort, uint8_t loss) {
    c->head_sent = false;
    if (c->kind == ENCODE_VIDEO && CODECS[c->codec] == AV_CODEC_ID_H264) { // `size` is the rate as a float, and `loss` the profile
        H264Setup s = {.profile = loss, .layers = effort, .annexb = flags & ANNEXB, .screen = flags & SCREEN, .w = c->a, .h = c->b, .bits = bits, .color = {1, 1, 1, 0}};
        memcpy(&s.rate, &size, 4);
        c->h264 = h264_new(s);
        if (!c->h264) unsupported(c);
        return;
    }
    if (c->kind == ENCODE_VIDEO) {
        c->encoder = encoder_new((EncoderSetup){.nine = CODECS[c->codec] == AV_CODEC_ID_VP9, .layers = effort, .w = c->a, .h = c->b, .bits = bits, .pace = size,
            .mode = flags & QUANTIZER ? ENCODER_QUANTIZER : flags & VARIABLE ? ENCODER_VARIABLE : ENCODER_CONSTANT});
        if (!c->encoder) unsupported(c);
        return;
    }
    int e;
    c->size = size;
    c->opus = opus_encoder_create(48000, c->b, flags & SPEECH ? OPUS_APPLICATION_VOIP : flags & LOW_DELAY ? OPUS_APPLICATION_RESTRICTED_LOWDELAY : OPUS_APPLICATION_AUDIO, &e);
    if (e) { c->opus = NULL; unsupported(c); return; }
    if (bits) opus_encoder_ctl(c->opus, OPUS_SET_BITRATE(bits));
    opus_encoder_ctl(c->opus, OPUS_SET_VBR(!!(flags & VARIABLE)));
    opus_encoder_ctl(c->opus, OPUS_SET_COMPLEXITY(effort));
    opus_encoder_ctl(c->opus, OPUS_SET_INBAND_FEC(!!(flags & FEC)));
    opus_encoder_ctl(c->opus, OPUS_SET_DTX(!!(flags & DTX)));
    opus_encoder_ctl(c->opus, OPUS_SET_PACKET_LOSS_PERC(loss));
    opus_int32 delay = 0;
    opus_encoder_ctl(c->opus, OPUS_GET_LOOKAHEAD(&delay));
    AVChannelLayout layout;
    av_channel_layout_default(&layout, c->b);
    if (swr_alloc_set_opts2(&c->swr, &layout, AV_SAMPLE_FMT_FLT, 48000, &layout, AV_SAMPLE_FMT_FLT, c->a, 0, NULL) < 0 || swr_init(c->swr) < 0) { unsupported(c); return; }
    memcpy(c->head, "OpusHead\1", 9);
    c->head[9] = c->b; c->head[10] = delay; c->head[11] = delay >> 8;
    for (int i = 0; i < 4; i++) c->head[12 + i] = c->a >> 8 * i;
}

// ---- Coders and their threads ----

static void shut(Coder *c) {
    avcodec_free_context(&c->av);
    encoder_free(c->encoder); c->encoder = NULL;
    h264_free(c->h264); c->h264 = NULL;
    free(c->planes); c->planes = NULL;
    free(c->sets); c->sets = NULL; c->sets_len = 0;
    if (c->opus) opus_encoder_destroy(c->opus);
    c->opus = NULL;
    swr_free(&c->swr);
    c->queued = 0; c->placed = false; c->skipped = 0;
}
static void drain(Coder *c) {
    if (c->av) end_decoding(c);
    if (c->opus && c->swr && c->placed) { resample(c, NULL, 0); opus_packets(c, true); c->placed = false; opus_encoder_ctl(c->opus, OPUS_RESET_STATE); }
}
static void tell(Coder *c, uint8_t what) { Out o; out_begin(&o, what, c->id); out_send(c->owner->port, &o); }
static void work(Coder *c, Job *j) {
    In in = {j->data, j->data + j->len};
    if (j->op == IN_CODER_DATA) tell(c, OUT_CODER_TOOK);
    if (c->broken) return;
    if (j->op == IN_CODER_OPEN) {
        drain(c); // what came before still counts
        shut(c);
        tell(c, OUT_CODER_OPENED);
        c->kind = in_u8(&in); c->codec = in_u32(&in); c->a = in_u32(&in); c->b = in_u32(&in);
        uint8_t flags = in_u8(&in), effort = in_u8(&in), loss = in_u8(&in);
        uint32_t bits = in_u32(&in), size = in_u32(&in), extra = in_u32(&in);
        if (extra > (size_t)(in.end - in.p)) extra = in.end - in.p;
        if (c->kind <= DECODE_AUDIO) open_decoder(c, flags & LOW_DELAY, in.p, extra);
        else open_encoder(c, bits, size, flags, effort, loss);
    } else if (j->op == IN_CODER_DATA) {
        if (!c->av && !c->encoder && !c->h264 && !c->opus) return; // its configuration was refused, which the script hears in a moment
        if (c->kind <= DECODE_AUDIO) decode(c, in); else if (c->kind == ENCODE_VIDEO) encode_picture(c, in); else encode_sound(c, in);
    } else if (j->op == IN_CODER_FLUSH) {
        drain(c);
        if (c->broken) return;
        Out o; out_begin(&o, OUT_CODER_FLUSHED, c->id); out_u32(&o, in_u32(&in));
        out_send(c->owner->port, &o);
    }
}
static void drop_jobs(Coder *c) { while (c->first) { Job *j = c->first; c->first = j->next; free(j->data); free(j); } c->last = NULL; }
static void coder_free(Coder *c) {
    drop_jobs(c); shut(c);
    av_packet_free(&c->packet); av_frame_free(&c->frame);
    free(c->queue); free(c);
}
static void *coder_work(void *arg) {
    Coder *c = arg;
    Coders *all = c->owner;
    for (;;) {
        pthread_mutex_lock(&all->lock);
        Job *j = c->dead ? NULL : c->first;
        if (j) { c->first = j->next; if (!c->first) c->last = NULL; }
        else c->busy = false;
        bool dead = c->dead;
        pthread_mutex_unlock(&all->lock);
        if (!j) { if (dead) coder_free(c); break; }
        work(c, j);
        tell(c, OUT_CODER_DONE);
        free(j->data); free(j);
    }
    port_done(all->port);
    return NULL;
}

Coders *coders_new(Port *port) {
    Coders *all = calloc(1, sizeof *all);
    if (!all) abort();
    all->port = port;
    pthread_mutex_init(&all->lock, NULL);
    return all;
}
void coders_message(Coders *all, uint8_t op, uint32_t id, In in) {
    pthread_mutex_lock(&all->lock);
    Coder **at = &all->list;
    while (*at && (*at)->id != id) at = &(*at)->next;
    Coder *c = *at;
    if (op == IN_CODER_CLOSE) {
        bool idle = c && !c->busy;
        if (c) { *at = c->next; c->dead = true; drop_jobs(c); }
        pthread_mutex_unlock(&all->lock);
        if (idle) coder_free(c);
        return;
    }
    if (!c) {
        c = calloc(1, sizeof *c);
        if (!c) abort();
        c->owner = all; c->id = id; c->next = all->list; all->list = c;
    }
    Job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->op = op; j->len = in.end - in.p; j->data = malloc(j->len + 1);
    if (!j->data) abort();
    in_get(&in, j->data, j->len);
    if (c->last) c->last->next = j; else c->first = j;
    c->last = j;
    bool start = !c->busy;
    c->busy = true;
    pthread_mutex_unlock(&all->lock);
    if (start) port_run(all->port, coder_work, c);
}
// Its threads end after the packet they are at.
void coders_stop(Coders *all) {
    while (all->list) coders_message(all, IN_CODER_CLOSE, all->list->id, (In){0});
}
void coders_free(Coders *all) { pthread_mutex_destroy(&all->lock); free(all); }
