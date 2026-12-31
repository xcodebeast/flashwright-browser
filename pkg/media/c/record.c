// MediaRecorder: Opus with VP8, VP9 or H.264, in WebM, Matroska or MP4, and the two encoders calls use too.
#include "fwm.h"
#include <math.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <opus/opus.h>
#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>

struct Vp8 { vpx_codec_ctx_t ctx; vpx_codec_enc_cfg_t cfg; vpx_image_t img; int w, h; int64_t last; };

Vp8 *vp8_new(int w, int h, int kbps) {
    Vp8 *v = calloc(1, sizeof *v);
    if (!v) abort();
    v->w = w; v->h = h; v->last = -1;
    vpx_codec_enc_config_default(vpx_codec_vp8_cx(), &v->cfg, 0);
    v->cfg.g_w = w; v->cfg.g_h = h;
    v->cfg.g_timebase = (vpx_rational_t){1, 1000};
    v->cfg.rc_target_bitrate = kbps;
    v->cfg.rc_end_usage = VPX_CBR;
    v->cfg.g_error_resilient = VPX_ERROR_RESILIENT_DEFAULT;
    v->cfg.g_lag_in_frames = 0;
    v->cfg.g_threads = 1;
    v->cfg.kf_mode = VPX_KF_AUTO; v->cfg.kf_max_dist = 3000;
    v->cfg.rc_min_quantizer = 4; v->cfg.rc_max_quantizer = 56;
    if (vpx_codec_enc_init(&v->ctx, vpx_codec_vp8_cx(), &v->cfg, 0)) { free(v); return NULL; }
    vpx_codec_control(&v->ctx, VP8E_SET_CPUUSED, -8);
    vpx_codec_control(&v->ctx, VP8E_SET_NOISE_SENSITIVITY, 0);
    if (!vpx_img_alloc(&v->img, VPX_IMG_FMT_I420, w, h, 32)) { vpx_codec_destroy(&v->ctx); free(v); return NULL; }
    return v;
}
void vp8_rate(Vp8 *v, int kbps) { v->cfg.rc_target_bitrate = kbps; vpx_codec_enc_config_set(&v->ctx, &v->cfg); }
static void vp8_run(Vp8 *v, double ms, bool key, Vp8Out out, void *to) {
    int64_t pts = llround(ms);
    if (pts <= v->last) pts = v->last + 1;
    v->last = pts;
    if (vpx_codec_encode(&v->ctx, &v->img, pts, 33, key ? VPX_EFLAG_FORCE_KF : 0, VPX_DL_REALTIME)) return;
    const vpx_codec_cx_pkt_t *k;
    for (vpx_codec_iter_t it = NULL; (k = vpx_codec_get_cx_data(&v->ctx, &it));)
        if (k->kind == VPX_CODEC_CX_FRAME_PKT) out(to, k->data.frame.buf, k->data.frame.sz, k->data.frame.flags & VPX_FRAME_IS_KEY);
}
void vp8_encode(Vp8 *v, const uint8_t *rgba, double ms, bool key, Vp8Out out, void *to) {
    int w = v->w, h = v->h;
    for (int y = 0; y < h; y++) {
        const uint8_t *p = rgba + (size_t)y * w * 4;
        uint8_t *o = v->img.planes[0] + (ptrdiff_t)y * v->img.stride[0];
        for (int x = 0; x < w; x++) o[x] = (66 * p[4 * x] + 129 * p[4 * x + 1] + 25 * p[4 * x + 2] + 4224) >> 8;
    }
    for (int y = 0; y < (h + 1) / 2; y++) {
        const uint8_t *a = rgba + (size_t)(2 * y) * w * 4, *b = 2 * y + 1 < h ? a + (size_t)w * 4 : a;
        uint8_t *u = v->img.planes[1] + (ptrdiff_t)y * v->img.stride[1], *c = v->img.planes[2] + (ptrdiff_t)y * v->img.stride[2];
        for (int x = 0; x < (w + 1) / 2; x++) {
            int i = 8 * x, j = 2 * x + 1 < w ? i + 4 : i;
            int r = a[i] + a[j] + b[i] + b[j], g = a[i + 1] + a[j + 1] + b[i + 1] + b[j + 1], l = a[i + 2] + a[j + 2] + b[i + 2] + b[j + 2];
            u[x] = (-38 * r - 74 * g + 112 * l + 131584) >> 10;
            c[x] = (112 * r - 94 * g - 18 * l + 131584) >> 10;
        }
    }
    vp8_run(v, ms, key, out, to);
}
void vp8_free(Vp8 *v) { if (!v) return; vpx_img_free(&v->img); vpx_codec_destroy(&v->ctx); free(v); }

struct Voice { OpusEncoder *enc; SwrContext *swr; int channels; float queue[2 * 5760]; int queued; };

Voice *voice_new(int rate, int channels, int out_channels, int bits, bool speech) {
    Voice *v = calloc(1, sizeof *v);
    if (!v) abort();
    v->channels = out_channels >= 2 ? 2 : 1;
    int e;
    v->enc = opus_encoder_create(48000, v->channels, speech ? OPUS_APPLICATION_VOIP : OPUS_APPLICATION_AUDIO, &e);
    if (e) { free(v); return NULL; }
    if (bits) opus_encoder_ctl(v->enc, OPUS_SET_BITRATE(bits));
    opus_encoder_ctl(v->enc, OPUS_SET_COMPLEXITY(speech ? 5 : 9));
    opus_encoder_ctl(v->enc, OPUS_SET_INBAND_FEC(speech));
    AVChannelLayout in, to;
    av_channel_layout_default(&in, channels); av_channel_layout_default(&to, v->channels);
    if (swr_alloc_set_opts2(&v->swr, &to, AV_SAMPLE_FMT_FLT, 48000, &in, AV_SAMPLE_FMT_FLT, rate, 0, NULL) < 0 || swr_init(v->swr) < 0) { voice_free(v); return NULL; }
    return v;
}
int voice_delay(Voice *v) { opus_int32 n = 0; opus_encoder_ctl(v->enc, OPUS_GET_LOOKAHEAD(&n)); return n; }
void voice_encode(Voice *v, const float *pcm, size_t frames, VoiceOut out, void *to) {
    const uint8_t *in = (const uint8_t *)pcm;
    int left = frames;
    for (;;) {
        uint8_t *room = (uint8_t *)(v->queue + v->queued * v->channels);
        int n = swr_convert(v->swr, &room, 5760 - v->queued, left ? &in : NULL, left);
        left = 0;
        if (n > 0) v->queued += n;
        int at = 0;
        for (; v->queued - at >= 960; at += 960) {
            uint8_t packet[1500];
            int size = opus_encode_float(v->enc, v->queue + at * v->channels, 960, packet, sizeof packet);
            if (size > 0) out(to, packet, size);
        }
        v->queued -= at;
        memmove(v->queue, v->queue + at * v->channels, v->queued * v->channels * sizeof(float));
        // More may wait in the resampler when a lot came at once. Its filter keeps a few samples for good.
        if (n <= 0 || swr_get_out_samples(v->swr, 0) < 960) return;
    }
}
void voice_free(Voice *v) { if (!v) return; if (v->enc) opus_encoder_destroy(v->enc); swr_free(&v->swr); free(v); }

// ---- Recordings ----

enum { FILE_WEBM, FILE_MATROSKA, FILE_MP4 };
typedef struct Recording {
    struct Recording *next;
    uint32_t id;
    int audio, video, rate, channels, bits_audio, bits_video;
    AVFormatContext *fmt;
    AVIOContext *io;
    Voice *voice;
    Encoder *vpx;
    H264 *h264;
    Mp4 *mp4;
    uint8_t file, profile; // of H.264; 0 for VP8 and 9 for VP9
    uint8_t *planes; // room for a picture on its way to H.264
    int w, h;
    int64_t sound_ms_x48; // samples written, at 48 kHz
    double now, base; // base: when what the file has began
    uint32_t pictures;
    bool header, inside, parts, failed; // inside: key pictures bring their parameter sets; parts: the page gets the file bit by bit
    Out chunk;
    size_t given, at; // bytes of the file the page has, and where in `chunk` the next go
} Recording;
struct Recorders { Port *port; Recording *list; };

Recorders *recorders_new(Port *port) { Recorders *r = calloc(1, sizeof *r); if (!r) abort(); r->port = port; return r; }

static int write_chunk(void *to, const uint8_t *p, int n) {
    Recording *r = to;
    if (r->at + n > r->chunk.len) out_room(&r->chunk, r->at + n - r->chunk.len);
    memcpy(r->chunk.p + r->at, p, n);
    r->at += n;
    return n;
}
// Until the page has got a part, the length can still be written at the start.
static int64_t seek_chunk(void *to, int64_t offset, int whence) {
    Recording *r = to;
    if (whence & AVSEEK_SIZE) return r->given + r->chunk.len;
    if ((whence & ~AVSEEK_FORCE) == SEEK_CUR) offset += r->given + r->at; else if ((whence & ~AVSEEK_FORCE) == SEEK_END) offset += r->given + r->chunk.len;
    if (offset < (int64_t)r->given || offset > (int64_t)(r->given + r->chunk.len)) return AVERROR(EINVAL);
    r->at = offset - r->given;
    return offset;
}
static bool start(Recording *r, double ms, const uint8_t *sets, size_t sets_len) {
    if (r->header) return true;
    r->base = ms;
    if (r->file == FILE_MP4) {
        r->mp4 = mp4_new((Mp4Setup){.w = r->video ? r->w : 0, .h = r->h, .channels = r->audio ? r->channels >= 2 ? 2 : 1 : 0, .delay = r->audio ? voice_delay(r->voice) : 0,
            .nine = r->profile == 9, .inside = r->inside, .sets = (uint8_t *)sets, .sets_len = sets_len});
        return r->header = true;
    }
    if (avformat_alloc_output_context2(&r->fmt, NULL, r->file == FILE_MATROSKA ? "matroska" : "webm", NULL) < 0) return false;
    uint8_t *buffer = av_malloc(32768);
    r->io = avio_alloc_context(buffer, 32768, 1, r, NULL, write_chunk, seek_chunk);
    r->io->seekable = r->parts ? 0 : AVIO_SEEKABLE_NORMAL;
    r->fmt->pb = r->io;
    r->fmt->flags |= AVFMT_FLAG_FLUSH_PACKETS;
    if (r->audio) {
        AVStream *s = avformat_new_stream(r->fmt, NULL);
        int ch = r->channels >= 2 ? 2 : 1, delay = voice_delay(r->voice);
        s->time_base = (AVRational){1, 48000};
        s->codecpar->codec_type = AVMEDIA_TYPE_AUDIO; s->codecpar->codec_id = AV_CODEC_ID_OPUS;
        s->codecpar->sample_rate = 48000;
        av_channel_layout_default(&s->codecpar->ch_layout, ch);
        uint8_t head[19] = "OpusHead\1";
        head[9] = ch; head[10] = delay; head[11] = delay >> 8; head[12] = 0x80; head[13] = 0xbb;
        s->codecpar->extradata = av_mallocz(19 + AV_INPUT_BUFFER_PADDING_SIZE);
        memcpy(s->codecpar->extradata, head, 19); s->codecpar->extradata_size = 19;
        s->codecpar->initial_padding = delay;
    }
    if (r->video) {
        AVStream *s = avformat_new_stream(r->fmt, NULL);
        s->time_base = (AVRational){1, 1000};
        s->codecpar->codec_type = AVMEDIA_TYPE_VIDEO; s->codecpar->codec_id = !r->profile ? AV_CODEC_ID_VP8 : r->profile == 9 ? AV_CODEC_ID_VP9 : AV_CODEC_ID_H264;
        s->codecpar->width = r->w; s->codecpar->height = r->h;
        // H.264 says it by itself.
        if (r->vpx) { s->codecpar->color_range = AVCOL_RANGE_JPEG; s->codecpar->color_primaries = AVCOL_PRI_BT709; s->codecpar->color_trc = AVCOL_TRC_IEC61966_2_1; s->codecpar->color_space = AVCOL_SPC_BT709; }
        if (sets_len) {
            s->codecpar->extradata = av_mallocz(sets_len + AV_INPUT_BUFFER_PADDING_SIZE);
            if (!s->codecpar->extradata) abort();
            memcpy(s->codecpar->extradata, sets, sets_len); s->codecpar->extradata_size = sets_len;
        }
    }
    AVDictionary *o = NULL;
    if (r->parts) av_dict_set(&o, "live", "1", 0);
    r->header = avformat_write_header(r->fmt, &o) >= 0;
    av_dict_free(&o);
    return r->header;
}
static void write_packet(Recording *r, bool sound, const uint8_t *data, size_t len, double ms, bool key) {
    ms = ms > r->base ? ms - r->base : 0;
    if (r->mp4) { mp4_packet(r->mp4, sound, data, len, ms, key); return; }
    int stream = r->audio && !sound;
    AVPacket *p = av_packet_alloc();
    if (!p || av_new_packet(p, len) < 0) abort();
    memcpy(p->data, data, len);
    p->stream_index = stream;
    AVRational ms_base = {1, 1000};
    p->pts = p->dts = av_rescale_q(llround(ms), ms_base, r->fmt->streams[stream]->time_base);
    if (key) p->flags |= AV_PKT_FLAG_KEY;
    av_write_frame(r->fmt, p);
    av_packet_free(&p);
}
static void sound_packet(void *to, const uint8_t *data, size_t len) {
    Recording *r = to;
    double ms = r->sound_ms_x48 / 48.0;
    r->sound_ms_x48 += 960;
    if (r->video && !r->header) return; // sound before the first picture has no place in the file yet
    if (start(r, ms, NULL, 0)) write_packet(r, true, data, len, ms, true);
}
static void vpx_packet(void *to, const uint8_t *data, size_t len, bool key, int layer) {
    Recording *r = to;
    (void)layer;
    if (start(r, r->now, NULL, 0)) write_packet(r, false, data, len, r->now, key);
}
static void h264_packet(void *to, const uint8_t *data, size_t len, bool key, int layer, const uint8_t *sets, size_t sets_len) {
    Recording *r = to;
    (void)layer;
    if (start(r, r->now, sets, sets_len)) write_packet(r, false, data, len, r->now, key);
}
// Both as Chromium sets them up: made for 60 pictures a second, whatever comes.
static bool encode_vpx(Recording *r, const uint8_t *rgba, bool key) {
    if (!r->vpx) r->vpx = encoder_new((EncoderSetup){.nine = r->profile == 9, .mode = ENCODER_VARIABLE, .layers = 1, .w = r->w, .h = r->h, .bits = r->bits_video, .pace = 16667});
    return r->vpx && encoder_encode(r->vpx, &(EncoderPicture){.data = rgba, .key = key, .quantizer = 64, .at = llround(r->now * 1000), .lasts = 16667}, vpx_packet, r);
}
static bool encode_h264(Recording *r, const uint8_t *rgba, bool key) {
    int w = r->w, h = r->h, half = (w + 1) / 2;
    size_t luma = (size_t)w * h, chroma = (size_t)half * ((h + 1) / 2);
    if (!r->h264) {
        // The header of an MP4 has the first size's parameter sets, so later ones travel with the pictures.
        r->h264 = h264_new((H264Setup){.profile = r->profile, .layers = 1, .inside = r->inside || r->file != FILE_MP4 || r->header, .w = w & ~1, .h = h & ~1, .bits = r->bits_video, .rate = 60, .color = {1, 13, 1, 1}});
        free(r->planes);
        r->planes = malloc(luma + 2 * chroma);
        if (!r->planes) abort();
    }
    if (!r->h264) return false;
    uint8_t *planes[3] = {r->planes, r->planes + luma, r->planes + luma + chroma};
    h264_planes(rgba, w, h, planes, (int[]){w, half, half});
    return h264_encode(r->h264, &(H264Picture){.planes = {planes[0], planes[1], planes[2]}, .strides = {w, half, half}, .color = {1, 13, 1, 1}, .key = key, .ms = llround(r->now)}, h264_packet, r);
}
static void end(Recording *r) {
    if (r->mp4) { mp4_take(r->mp4, true, &r->chunk); mp4_free(r->mp4); r->mp4 = NULL; }
    else if (r->header) av_write_trailer(r->fmt);
    if (r->io) { avio_flush(r->io); av_freep(&r->io->buffer); avio_context_free(&r->io); }
    if (r->fmt) { avformat_free_context(r->fmt); r->fmt = NULL; }
    r->header = false;
}
static void drop(Recording *r) { end(r); voice_free(r->voice); encoder_free(r->vpx); h264_free(r->h264); free(r->planes); free(r->chunk.p); free(r); }

// Encoding runs on the I/O thread: a 640x480 picture takes about a millisecond.
void recorders_message(Recorders *c, uint8_t op, uint32_t id, In in) {
    Recording **at = &c->list;
    while (*at && (*at)->id != id) at = &(*at)->next;
    Recording *r = *at;
    if (op == IN_REC_OPEN) {
        r = calloc(1, sizeof *r);
        if (!r) abort();
        r->id = id;
        r->audio = in_u8(&in); r->video = in_u8(&in); r->rate = in_u32(&in); r->channels = in_u32(&in); r->bits_audio = in_u32(&in); r->bits_video = in_u32(&in);
        r->file = in_u8(&in); r->profile = in_u8(&in); r->inside = in_u8(&in);
        if (r->audio) { r->voice = voice_new(r->rate, r->channels, r->channels, r->bits_audio, false); if (!r->voice) r->audio = 0; }
        r->next = c->list; c->list = r;
        return;
    }
    if (!r) return;
    if (op == IN_REC_AUDIO && r->audio) {
        size_t n = (in.end - in.p) / (4 * r->channels);
        float *pcm = malloc(n * 4 * r->channels + 4);
        if (!pcm) abort();
        memcpy(pcm, in.p, n * 4 * r->channels);
        voice_encode(r->voice, pcm, n, sound_packet, r);
        free(pcm);
    } else if (op == IN_REC_VIDEO && r->video) {
        double ms = in_f64(&in);
        int w = in_u32(&in), h = in_u32(&in);
        if (w <= 0 || h <= 0 || (size_t)(in.end - in.p) < (size_t)w * h * 4) return;
        if (r->w != w || r->h != h) { encoder_free(r->vpx); r->vpx = NULL; h264_free(r->h264); r->h264 = NULL; }
        r->w = w; r->h = h; r->now = ms;
        bool key = r->pictures++ % 101 == 0; // as Chromium asks for one
        if (r->failed) return;
        r->failed = !(r->profile && r->profile != 9 ? encode_h264 : encode_vpx)(r, in.p, key);
        if (r->failed) { Out o; out_begin(&o, OUT_REC_FAILED, id); out_send(c->port, &o); }
    } else if (op == IN_REC_FLUSH) {
        uint8_t why = in_u8(&in); // 0: a slice is over, 1: the recording is, 2: the page asks
        if (why == 1) { if (r->audio && !r->video) start(r, 0, NULL, 0); end(r); }
        else if (r->file == FILE_MP4) { r->parts = true; if (r->mp4) mp4_take(r->mp4, false, &r->chunk); if (!why && !r->chunk.len) return; }
        else { r->parts = true; if (r->header) { av_write_frame(r->fmt, NULL); avio_flush(r->io); r->io->seekable = 0; } }
        Out o; out_begin(&o, OUT_REC_DATA, id);
        out_u8(&o, why);
        out_bytes(&o, r->chunk.p, r->chunk.len);
        r->given += r->chunk.len;
        r->chunk.len = r->at = 0;
        out_send(c->port, &o);
    } else if (op == IN_REC_CLOSE) { *at = r->next; drop(r); }
}
void recorders_free(Recorders *c) { while (c->list) { Recording *r = c->list; c->list = r->next; drop(r); } free(c); }
