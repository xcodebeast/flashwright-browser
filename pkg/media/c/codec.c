// Media files: bytes come in as the page downloads them, sound and pictures go out when the page asks for a time.
//
// A source has two lanes, one for pictures and one for sound, each with its own demuxer position. A lane works through its
// jobs on a thread that lives only while there are any, so a page with fifty idle sounds has no threads.
#include "fwm.h"
#include <math.h>
#include <time.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>

typedef struct { uint64_t from, to; } Span;
typedef struct Job { struct Job *next; uint8_t op; uint32_t token, count, rate; double time; } Job;

typedef struct Source Source;
typedef struct {
    Source *s;
    Job *first, *last;
    bool busy;
    bool wants_video;
    // Below here only the lane's thread touches anything.
    bool tried;
    int64_t at; // the reader's position
    AVFormatContext *fmt;
    AVIOContext *io;
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *frame, *shown;
    int stream;
    bool drained;
    // Sound
    SwrContext *swr;
    AVChannelLayout swr_layout;
    int swr_rate, swr_format;
    uint32_t rate;
    int channels;
    float *fifo;
    size_t fifo_at, fifo_len, fifo_cap; // in samples per channel
    int64_t fifo_pos;                   // the output frame number of fifo[fifo_at]
    bool placed;                        // fifo_pos is known
    // Pictures
    double shown_at;
    bool have_shown;
    // Of a source that gets packets
    Place place;                        // the packet that was read last
    uint32_t setup, next_setup;         // what the decoder is set up for, and what the held packet needs
    bool held;                          // l->packet waits until the decoder has given everything back
    int turned;
    int64_t shift;
} Lane;

struct Source {
    Source *next;
    Codecs *owner;
    uint32_t id;
    pthread_mutex_t lock;
    pthread_cond_t more;
    uint8_t *data;
    size_t cap;
    uint64_t total; // 0 while nobody knows
    bool ended, closed;
    Span *spans;
    int span_count;
    Feed *feed; // instead of bytes
    Lane lanes[2];
    int refs;
};

struct Codecs { Port *port; Source *sources; };

typedef struct { Codecs *c; uint32_t id, rate; uint8_t *data; size_t len; } Whole;

Codecs *codecs_new(Port *port) {
    av_log_set_level(AV_LOG_QUIET);
    Codecs *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->port = port;
    return c;
}

// ---- The bytes that have come ----

static uint64_t span_end(Source *s, uint64_t at) { // how far the bytes from `at` on reach, `at` when they haven't come
    for (int i = 0; i < s->span_count; i++) if (s->spans[i].from <= at && at < s->spans[i].to) return s->spans[i].to;
    return at;
}
static void span_add(Source *s, uint64_t from, uint64_t to) {
    int n = 0;
    for (int i = 0; i < s->span_count; i++) {
        Span x = s->spans[i];
        if (x.to < from || x.from > to) { s->spans[n++] = x; continue; }
        if (x.from < from) from = x.from;
        if (x.to > to) to = x.to;
    }
    s->spans = realloc(s->spans, (n + 1) * sizeof(Span));
    if (!s->spans) abort();
    s->spans[n] = (Span){from, to};
    s->span_count = n + 1;
}
static int read_bytes(void *opaque, uint8_t *buf, int size) {
    Lane *l = opaque;
    Source *s = l->s;
    pthread_mutex_lock(&s->lock);
    int got = 0;
    int64_t asked = -1;
    time_t again = 0;
    for (;;) {
        if (s->closed) { got = AVERROR_EXIT; break; }
        if (s->total && (uint64_t)l->at >= s->total) { got = AVERROR_EOF; break; }
        uint64_t end = span_end(s, l->at);
        if (end > (uint64_t)l->at) {
            uint64_t n = end - l->at;
            got = n < (uint64_t)size ? (int)n : size;
            memcpy(buf, s->data + l->at, got);
            l->at += got;
            break;
        }
        if (s->ended) { got = AVERROR_EOF; break; }
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        // The page downloads one part at a time, so what was asked for may have made way for what the other lane needs.
        if (asked != l->at || t.tv_sec >= again) {
            asked = l->at; again = t.tv_sec + 2;
            Out o; out_begin(&o, OUT_NEED, s->id); out_u64(&o, l->at); out_send(s->owner->port, &o);
        }
        t.tv_sec += 1;
        pthread_cond_timedwait(&s->more, &s->lock, &t);
    }
    pthread_mutex_unlock(&s->lock);
    return got;
}
static int64_t seek_bytes(void *opaque, int64_t offset, int whence) {
    Lane *l = opaque;
    pthread_mutex_lock(&l->s->lock);
    int64_t total = l->s->total;
    pthread_mutex_unlock(&l->s->lock);
    if (whence & AVSEEK_SIZE) return total; // 0 when unknown: FFmpeg's MP3 demuxer takes an error for a huge file, and then doesn't believe the length in its header
    whence &= ~AVSEEK_FORCE;
    if (whence == SEEK_CUR) offset += l->at;
    else if (whence == SEEK_END) { if (!total) return AVERROR(ENOSYS); offset += total; }
    if (offset < 0) return AVERROR(EINVAL);
    return l->at = offset;
}

// ---- A lane's demuxer and decoder ----

static void lane_shut(Lane *l) {
    avcodec_free_context(&l->codec);
    if (l->fmt) avformat_close_input(&l->fmt);
    if (l->io) { av_freep(&l->io->buffer); avio_context_free(&l->io); }
    av_packet_free(&l->packet); av_frame_free(&l->frame); av_frame_free(&l->shown);
    swr_free(&l->swr); av_channel_layout_uninit(&l->swr_layout);
    free(l->fifo); l->fifo = NULL;
}
// Of the tracks there's a decoder for: the others count as little as in Chromium, so a film whose pictures can't be shown is heard.
static int best(AVFormatContext *f, bool video) {
    const AVCodec *codec;
    int i = av_find_best_stream(f, video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (i >= 0 && (f->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) return -1; // the cover of a song
    return i;
}
static bool lane_open(Lane *l) {
    if (l->tried) return l->fmt != NULL;
    l->tried = true;
    l->stream = -1;
    AVFormatContext *f = avformat_alloc_context();
    uint8_t *buffer = av_malloc(32768);
    l->io = avio_alloc_context(buffer, 32768, 0, l, read_bytes, NULL, seek_bytes);
    if (!f || !l->io) abort();
    pthread_mutex_lock(&l->s->lock);
    l->io->seekable = l->s->total ? AVIO_SEEKABLE_NORMAL : 0;
    pthread_mutex_unlock(&l->s->lock);
    f->pb = l->io;
    if (avformat_open_input(&f, NULL, NULL, NULL) < 0) { lane_shut(l); return false; }
    l->fmt = f;
    if (avformat_find_stream_info(f, NULL) < 0) { lane_shut(l); return false; }
    l->packet = av_packet_alloc(); l->frame = av_frame_alloc(); l->shown = av_frame_alloc();
    if (!l->packet || !l->frame || !l->shown) abort();
    l->stream = best(f, l->wants_video);
    for (unsigned i = 0; i < f->nb_streams; i++) if ((int)i != l->stream) f->streams[i]->discard = AVDISCARD_ALL;
    return true;
}
static bool lane_codec(Lane *l) {
    if (l->s->feed) { // its decoder comes with the first packet
        if (!l->packet) { l->packet = av_packet_alloc(); l->frame = av_frame_alloc(); l->shown = av_frame_alloc(); }
        if (!l->packet || !l->frame || !l->shown) abort();
        pthread_mutex_lock(&l->s->lock);
        bool any = feed_any(l->s->feed, l->wants_video);
        pthread_mutex_unlock(&l->s->lock);
        return any;
    }
    if (l->codec) return true;
    if (!lane_open(l) || l->stream < 0) return false;
    AVCodecParameters *p = l->fmt->streams[l->stream]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(p->codec_id);
    if (!codec) return false;
    AVCodecContext *c = avcodec_alloc_context3(codec);
    if (!c) abort();
    avcodec_parameters_to_context(c, p);
    c->pkt_timebase = l->fmt->streams[l->stream]->time_base;
    c->thread_count = l->wants_video && (int64_t)p->width * p->height > 1280 * 720 ? 4 : 1;
    if (avcodec_open2(c, codec, NULL) < 0) { avcodec_free_context(&c); return false; }
    l->codec = c;
    return true;
}
// What begins before 0 moves there, what begins later keeps its times. An MP3's start is only what its encoder put before the sound.
static double origin(Lane *l) {
    int64_t from = l->fmt->start_time;
    return from == AV_NOPTS_VALUE || (from > 0 && strcmp(l->fmt->iformat->name, "mp3")) ? 0 : from / (double)AV_TIME_BASE;
}
// Where the clock begins: at the first sound or picture.
static double first_time(Lane *l, int a, int v) {
    double from = INFINITY;
    for (int k = 0; k < 2; k++) {
        int i = k ? v : a;
        if (i < 0) continue;
        AVStream *st = l->fmt->streams[i];
        if (st->start_time == AV_NOPTS_VALUE) return 0;
        double t = st->start_time * av_q2d(st->time_base) - origin(l);
        // Opus begins with a run-up that isn't heard.
        if (st->codecpar->codec_id == AV_CODEC_ID_OPUS) t -= st->codecpar->initial_padding / 48000.0;
        if (t < from) from = t;
    }
    return from > 0 && from < INFINITY ? from : 0;
}
// When the last packet of an MP4 that begins late starts, which is where Chromium ends it: its duration doesn't count the wait.
static double last_time(Lane *l, int a, int v) {
    double to = 0;
    for (int k = 0; k < 2; k++) {
        int i = k ? v : a;
        if (i < 0) continue;
        AVStream *st = l->fmt->streams[i];
        int first = 0, last = avformat_index_get_entries_count(st) - 1;
        while (first < last && avformat_index_get_entry(st, first)->flags & AVINDEX_DISCARD_FRAME) first++;
        if (last < 0 || st->start_time == AV_NOPTS_VALUE) continue;
        double t = (st->start_time + avformat_index_get_entry(st, last)->timestamp - avformat_index_get_entry(st, first)->timestamp) * av_q2d(st->time_base) - origin(l);
        if (t > to) to = t;
    }
    return to;
}
static double seconds(Lane *l, int64_t ts) {
    if (l->s->feed) return (ts - l->shift) / 1e6;
    return ts * av_q2d(l->fmt->streams[l->stream]->time_base) - origin(l);
}

static int next_fed(Lane *l) {
    Feed *feed = l->s->feed;
    for (;;) {
        int r = l->codec ? avcodec_receive_frame(l->codec, l->frame) : AVERROR(EAGAIN);
        if (r >= 0) return 1;
        if (r == AVERROR_EOF) {
            if (!l->held) return 0;
            avcodec_free_context(&l->codec);
        } else if (r != AVERROR(EAGAIN)) return r;
        if (!l->held) {
            pthread_mutex_lock(&l->s->lock);
            bool got = feed_next(feed, l->wants_video, &l->place, l->packet, &l->next_setup), ended = feed_ended(feed);
            pthread_mutex_unlock(&l->s->lock);
            if (!got) {
                if (!l->codec || (!ended && !l->wants_video)) return 0; // sound goes on here when more has come
                l->drained = true;
                avcodec_send_packet(l->codec, NULL);
                continue;
            }
            l->held = true;
            if (l->codec && l->next_setup != l->setup) { avcodec_send_packet(l->codec, NULL); continue; }
        }
        if (!l->codec) {
            pthread_mutex_lock(&l->s->lock);
            l->codec = feed_codec(feed, l->wants_video, l->next_setup, &l->turned, &l->shift);
            pthread_mutex_unlock(&l->s->lock);
            l->setup = l->next_setup;
        }
        l->held = false;
        r = l->codec ? avcodec_send_packet(l->codec, l->packet) : AVERROR_DECODER_NOT_FOUND;
        av_packet_unref(l->packet);
        if (r < 0 && r != AVERROR(EAGAIN) && (l->wants_video || !l->codec)) return r;
    }
}
// The next decoded frame in l->frame: 1, 0 at the end, below 0 when the data is broken.
static int next_frame(Lane *l) {
    if (l->s->feed) return next_fed(l);
    for (;;) {
        int r = avcodec_receive_frame(l->codec, l->frame);
        if (r >= 0) return 1;
        if (r == AVERROR_EOF) return 0;
        if (r != AVERROR(EAGAIN)) return r;
        if (l->drained) return 0;
        for (;;) {
            r = av_read_frame(l->fmt, l->packet);
            if (r < 0) {
                if (r == AVERROR_EXIT) return r;
                l->drained = true;
                avcodec_send_packet(l->codec, NULL);
                break;
            }
            bool ours = l->packet->stream_index == l->stream;
            if (ours) r = avcodec_send_packet(l->codec, l->packet);
            av_packet_unref(l->packet);
            // As in Chromium, sound with a bad packet goes on, a picture's decoder gives up.
            if (ours && r < 0 && r != AVERROR(EAGAIN) && l->wants_video) return r;
            if (ours) break;
        }
    }
}
static void lane_seek(Lane *l, double time) {
    if (time < 0) time = 0;
    if (l->s->feed) {
        pthread_mutex_lock(&l->s->lock);
        feed_seek(l->s->feed, l->wants_video, llround(time * 1e6), &l->place);
        pthread_mutex_unlock(&l->s->lock);
        av_packet_unref(l->packet);
        l->held = l->drained = false;
        if (l->codec) avcodec_flush_buffers(l->codec);
        return;
    }
    int64_t ts = llround((time + origin(l)) * AV_TIME_BASE);
    if (avformat_seek_file(l->fmt, -1, INT64_MIN, ts, ts, 0) < 0) avformat_seek_file(l->fmt, -1, INT64_MIN, ts, INT64_MAX, AVSEEK_FLAG_ANY);
    avcodec_flush_buffers(l->codec);
    l->drained = false;
}

// ---- Sound ----

static bool swr_ready(Lane *l, AVFrame *f) {
    AVChannelLayout in = f->ch_layout;
    if (in.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&in, f->ch_layout.nb_channels);
    if (l->swr && l->swr_rate == f->sample_rate && l->swr_format == f->format && !av_channel_layout_compare(&l->swr_layout, &in)) return true;
    swr_free(&l->swr);
    if (!l->channels) l->channels = in.nb_channels;
    AVChannelLayout to = {0};
    if (in.nb_channels == l->channels) av_channel_layout_copy(&to, &in); else av_channel_layout_default(&to, l->channels);
    int r = swr_alloc_set_opts2(&l->swr, &to, AV_SAMPLE_FMT_FLT, l->rate, &in, f->format, f->sample_rate, 0, NULL);
    av_channel_layout_uninit(&to);
    if (r < 0 || swr_init(l->swr) < 0) { swr_free(&l->swr); return false; }
    av_channel_layout_uninit(&l->swr_layout);
    av_channel_layout_copy(&l->swr_layout, &in);
    l->swr_rate = f->sample_rate; l->swr_format = f->format;
    return true;
}
static float *fifo_room(Lane *l, size_t frames) {
    if (l->fifo_at && (l->fifo_at + l->fifo_len + frames > l->fifo_cap)) {
        memmove(l->fifo, l->fifo + l->fifo_at * l->channels, l->fifo_len * l->channels * sizeof(float));
        l->fifo_at = 0;
    }
    if (l->fifo_len + frames > l->fifo_cap) {
        l->fifo_cap = (l->fifo_len + frames) * 3 / 2;
        l->fifo = realloc(l->fifo, l->fifo_cap * l->channels * sizeof(float));
        if (!l->fifo) abort();
    }
    return l->fifo + (l->fifo_at + l->fifo_len) * l->channels;
}
static int fill_sound(Lane *l) { // decodes one more frame into the queue: 1, or 0 at the end
    int r = next_frame(l);
    if (r > 0) {
        if (!swr_ready(l, l->frame)) { av_frame_unref(l->frame); return 0; }
        if (!l->placed) {
            int64_t ts = l->frame->best_effort_timestamp;
            l->fifo_pos = ts == AV_NOPTS_VALUE ? 0 : llround(seconds(l, ts) * l->rate);
            l->placed = true;
        } else if (l->s->feed && l->frame->pts != AV_NOPTS_VALUE) {
            // Between two appended stretches something may be missing, or there twice.
            int64_t due = l->fifo_pos + l->fifo_len + swr_get_delay(l->swr, l->rate), off = llround(seconds(l, l->frame->pts) * l->rate) - due;
            if (off > l->rate / 50 && off < 10 * (int64_t)l->rate) {
                memset(fifo_room(l, off), 0, off * l->channels * sizeof(float));
                l->fifo_len += off;
            } else if (off >= 10 * (int64_t)l->rate) { l->fifo_pos = due + off; l->fifo_at = l->fifo_len = 0; }
            else if (off < 0 && -off * l->frame->sample_rate >= (int64_t)l->frame->nb_samples * l->rate) { av_frame_unref(l->frame); return 1; }
        }
        int room = swr_get_out_samples(l->swr, l->frame->nb_samples);
        uint8_t *to = (uint8_t *)fifo_room(l, room);
        int n = swr_convert(l->swr, &to, room, (const uint8_t **)l->frame->extended_data, l->frame->nb_samples);
        av_frame_unref(l->frame);
        if (n > 0) l->fifo_len += n;
        return 1;
    }
    if (l->s->feed && !l->drained) return 0;
    if (l->swr) { // what the resampler still holds
        int room = swr_get_out_samples(l->swr, 0);
        if (room > 0) {
            uint8_t *to = (uint8_t *)fifo_room(l, room);
            int n = swr_convert(l->swr, &to, room, NULL, 0);
            if (n > 0) { l->fifo_len += n; swr_free(&l->swr); return 1; }
        }
        swr_free(&l->swr);
    }
    return 0;
}
static void fifo_drop(Lane *l, size_t n) {
    if (n > l->fifo_len) n = l->fifo_len;
    l->fifo_at += n; l->fifo_len -= n; l->fifo_pos += n;
    if (!l->fifo_len) l->fifo_at = 0;
}
static void do_pcm(Lane *l, Job *j) {
    Out o; out_begin(&o, OUT_PCM, l->s->id);
    out_u32(&o, j->token);
    if (l->rate && l->rate != j->rate) { swr_free(&l->swr); l->fifo_len = l->fifo_at = 0; l->placed = false; }
    l->rate = j->rate;
    if (!lane_codec(l)) { out_u32(&o, j->rate); out_u32(&o, 0); out_u32(&o, 0); out_u8(&o, 1); out_send(l->s->owner->port, &o); return; }
    int64_t want = llround(j->time * j->rate);
    if (!l->placed || (l->s->feed && l->drained) || want < l->fifo_pos || want > l->fifo_pos + (int64_t)l->fifo_len + 2 * (int64_t)l->rate) {
        if (l->placed || l->s->feed || want > (int64_t)l->rate / 2) {
            lane_seek(l, j->time - 0.1); // codecs need a run-up
            swr_free(&l->swr);
            l->fifo_len = l->fifo_at = 0;
            l->placed = false;
        }
    }
    bool more = true;
    while (more) {
        if (l->placed && l->fifo_pos < want) fifo_drop(l, want - l->fifo_pos);
        if (l->placed && l->fifo_pos >= want && l->fifo_pos + (int64_t)l->fifo_len >= want + j->count) break;
        more = fill_sound(l) > 0;
    }
    if (l->placed && l->fifo_pos < want) fifo_drop(l, want - l->fifo_pos);
    int ch = l->channels ? l->channels : 1;
    size_t gap = l->placed && l->fifo_pos > want ? l->fifo_pos - want : 0; // sound that starts later than asked
    if (gap > j->count) gap = j->count;
    size_t have = l->placed ? l->fifo_len : 0;
    if (have > j->count - gap) have = j->count - gap;
    if (!have && !more) gap = 0;
    out_u32(&o, j->rate); out_u32(&o, ch); out_u32(&o, gap + have); out_u8(&o, !more);
    memset(out_room(&o, gap * ch * sizeof(float)), 0, gap * ch * sizeof(float));
    if (have) { out_bytes(&o, l->fifo + l->fifo_at * ch, have * ch * sizeof(float)); fifo_drop(l, have); }
    out_send(l->s->owner->port, &o);
}

// ---- Pictures ----

typedef struct { float y, rv, gu, gv, bu; float black; } Matrix;
static Matrix matrix_of(AVFrame *f) {
    double kr, kb;
    enum AVColorSpace cs = f->colorspace;
    if (cs == AVCOL_SPC_UNSPECIFIED) cs = f->height < 720 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
    switch (cs) {
        case AVCOL_SPC_BT709: kr = 0.2126; kb = 0.0722; break;
        case AVCOL_SPC_BT2020_NCL: case AVCOL_SPC_BT2020_CL: kr = 0.2627; kb = 0.0593; break;
        case AVCOL_SPC_SMPTE240M: kr = 0.212; kb = 0.087; break;
        default: kr = 0.299; kb = 0.114;
    }
    bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P;
    double kg = 1 - kr - kb, ys = full ? 1 : 255.0 / 219, cs2 = full ? 1 : 255.0 / 224;
    return (Matrix){ys, 2 * (1 - kr) * cs2, -2 * (1 - kb) * kb / kg * cs2, -2 * (1 - kr) * kr / kg * cs2, 2 * (1 - kb) * cs2, full ? 0 : 16};
}
static inline uint8_t clamp8(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)(v + 0.5f); }

// 8 to 12 bits, any chroma size, as planar YUV or RGB. False for a format no web codec uses.
bool picture_rgba(AVFrame *f, uint8_t *out) {
    int sx, sy, w = f->width, h = f->height, shift = 0;
    switch (f->format) {
        case AV_PIX_FMT_YUV420P: case AV_PIX_FMT_YUVJ420P: sx = sy = 1; break;
        case AV_PIX_FMT_YUV422P: case AV_PIX_FMT_YUVJ422P: sx = 1; sy = 0; break;
        case AV_PIX_FMT_YUV440P: sx = 0; sy = 1; break;
        case AV_PIX_FMT_YUV444P: case AV_PIX_FMT_YUVJ444P: case AV_PIX_FMT_GBRP: sx = sy = 0; break;
        case AV_PIX_FMT_YUV420P10: sx = sy = 1; shift = 2; break;
        case AV_PIX_FMT_YUV422P10: sx = 1; sy = 0; shift = 2; break;
        case AV_PIX_FMT_YUV444P10: case AV_PIX_FMT_GBRP10: sx = sy = 0; shift = 2; break;
        case AV_PIX_FMT_YUV420P12: sx = sy = 1; shift = 4; break;
        case AV_PIX_FMT_GRAY8: sx = sy = -1; break;
        default: return false;
    }
    bool rgb = f->format == AV_PIX_FMT_GBRP || f->format == AV_PIX_FMT_GBRP10;
    Matrix m = matrix_of(f);
    float *line = malloc(3 * (w + 1) * sizeof(float));
    if (!line) abort();
    float *ly = line, *lu = line + w + 1, *lv = lu + w + 1;
    float scale = 1.0f / (1 << shift);
    for (int y = 0; y < h; y++) {
        const uint8_t *py = f->data[0] + (ptrdiff_t)y * f->linesize[0];
        if (shift) for (int x = 0; x < w; x++) ly[x] = ((const uint16_t *)py)[x] * scale;
        else for (int x = 0; x < w; x++) ly[x] = py[x];
        if (sx < 0) for (int x = 0; x < w; x++) lu[x] = lv[x] = 128;
        else for (int k = 0; k < 2; k++) {
            const uint8_t *pc = f->data[k + 1] + (ptrdiff_t)(y >> sy) * f->linesize[k + 1];
            float *to = k ? lv : lu;
            if (sx) for (int x = 0; x < (w + 1) / 2; x++) to[2 * x] = to[2 * x + 1] = shift ? ((const uint16_t *)pc)[x] * scale : pc[x];
            else for (int x = 0; x < w; x++) to[x] = shift ? ((const uint16_t *)pc)[x] * scale : pc[x];
        }
        uint8_t *o = out + (size_t)y * w * 4;
        if (rgb) for (int x = 0; x < w; x++) { o[4 * x] = clamp8(lv[x]); o[4 * x + 1] = clamp8(ly[x]); o[4 * x + 2] = clamp8(lu[x]); o[4 * x + 3] = 255; }
        else for (int x = 0; x < w; x++) {
            float l = (ly[x] - m.black) * m.y, u = lu[x] - 128, v = lv[x] - 128;
            o[4 * x] = clamp8(l + m.rv * v);
            o[4 * x + 1] = clamp8(l + m.gu * u + m.gv * v);
            o[4 * x + 2] = clamp8(l + m.bu * u);
            o[4 * x + 3] = 255;
        }
    }
    free(line);
    return true;
}
static int turns(Lane *l) { // quarter turns clockwise
    if (l->s->feed) return l->turned;
    AVCodecParameters *p = l->fmt->streams[l->stream]->codecpar;
    const AVPacketSideData *d = av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!d || d->size < 36) return 0;
    double a = av_display_rotation_get((const int32_t *)d->data);
    return isnan(a) ? 0 : ((int)llround(-a / 90) % 4 + 4) % 4;
}
static void natural_size(Lane *l, uint32_t *w, uint32_t *h) {
    AVStream *st = l->fmt->streams[l->stream];
    double pw = st->codecpar->width, ph = st->codecpar->height;
    AVRational a = av_guess_sample_aspect_ratio(l->fmt, st, NULL);
    if (a.num > 0 && a.den > 0) { if (a.num > a.den) pw = pw * a.num / a.den; else ph = ph * a.den / a.num; }
    *w = llround(pw); *h = llround(ph);
    if (turns(l) & 1) { uint32_t t = *w; *w = *h; *h = t; }
}
static void send_picture(Lane *l, uint32_t token, AVFrame *f, double at, double next, bool end) {
    Out o; out_begin(&o, OUT_FRAME, l->s->id);
    out_u32(&o, token); out_f64(&o, at); out_f64(&o, next); out_u8(&o, end);
    int turn = turns(l), w = f->width, h = f->height;
    out_u32(&o, turn & 1 ? h : w); out_u32(&o, turn & 1 ? w : h);
    uint8_t *px = out_room(&o, (size_t)w * h * 4);
    uint8_t *flat = turn ? malloc((size_t)w * h * 4) : px;
    if (!flat) abort();
    if (!picture_rgba(f, flat)) memset(flat, 0, (size_t)w * h * 4);
    if (turn) {
        const uint32_t *from = (const uint32_t *)flat;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            size_t to = turn == 1 ? (size_t)x * h + (h - 1 - y) : turn == 2 ? (size_t)(h - 1 - y) * w + (w - 1 - x) : (size_t)(w - 1 - x) * h + y;
            memcpy(px + to * 4, from + (size_t)y * w + x, 4);
        }
        free(flat);
    }
    out_send(l->s->owner->port, &o);
}
static double picture_time(Lane *l, AVFrame *f) {
    int64_t ts = f->best_effort_timestamp;
    double t = ts == AV_NOPTS_VALUE ? (l->have_shown ? l->shown_at + 1 / 30.0 : 0) : seconds(l, ts);
    return t < 0 ? 0 : t;
}
static void nothing(Lane *l, uint32_t token, bool broken) {
    Out o; out_begin(&o, broken ? OUT_BROKEN : OUT_FRAME, l->s->id);
    out_u32(&o, token);
    if (!broken) { out_f64(&o, -1); out_f64(&o, -1); out_u8(&o, 1); out_u32(&o, 0); out_u32(&o, 0); }
    out_send(l->s->owner->port, &o);
}
// The picture that shows at a time, and the `count - 1` after it. l->shown is the last one decoded and not yet sent.
static void do_frame(Lane *l, Job *j) {
    if (!lane_codec(l)) { nothing(l, j->token, false); return; }
    double t = j->time + 1e-4;
    if ((l->s->feed && (l->drained || !l->have_shown)) || (l->have_shown ? t < l->shown_at || t > l->shown_at + 1.5 : t > 1.5)) {
        lane_seek(l, j->time);
        av_frame_unref(l->shown);
        l->have_shown = false;
    }
    uint32_t left = j->count;
    while (left) {
        if (!l->have_shown) {
            int r = next_frame(l);
            if (r <= 0) { nothing(l, j->token, r < 0 && r != AVERROR_EXIT); return; }
            av_frame_move_ref(l->shown, l->frame);
            l->shown_at = picture_time(l, l->shown);
            l->have_shown = true;
        }
        int r = next_frame(l);
        if (r < 0) { nothing(l, j->token, r != AVERROR_EXIT); return; }
        if (!r && l->s->feed) { // more may come after it
            pthread_mutex_lock(&l->s->lock);
            bool ended = feed_ended(l->s->feed);
            pthread_mutex_unlock(&l->s->lock);
            send_picture(l, j->token, l->shown, l->shown_at, ended ? INFINITY : l->shown_at + (l->shown->duration > 0 ? l->shown->duration / 1e6 : 1 / 30.0), false);
            if (left > 1) nothing(l, j->token, false);
            return;
        }
        if (!r) { // the last one: it stays for whoever asks again
            send_picture(l, j->token, l->shown, l->shown_at, INFINITY, true);
            return;
        }
        double next = picture_time(l, l->frame);
        if (next > t || left < j->count) { send_picture(l, j->token, l->shown, l->shown_at, next, false); left--; }
        av_frame_unref(l->shown);
        av_frame_move_ref(l->shown, l->frame);
        l->shown_at = next;
    }
}

// Flashwright: what the file has that Chromium plays and this browser leaves out, unless another track of its kind plays.
enum { LACKS_H264 = 1, LACKS_AAC = 2, LACKS_HLS = 4 };
static uint8_t lacking(Lane *l, bool has_sound, bool has_video) {
    uint8_t lacks = 0;
    if (l->fmt) {
        for (unsigned i = 0; i < l->fmt->nb_streams; i++) {
            enum AVCodecID id = l->fmt->streams[i]->codecpar->codec_id;
            if (id == AV_CODEC_ID_H264 && !has_video) lacks |= LACKS_H264;
            if (id == AV_CODEC_ID_AAC && !has_sound) lacks |= LACKS_AAC;
        }
        return lacks;
    }
    // There's no demuxer for bare AAC and for playlists.
    Source *s = l->s;
    pthread_mutex_lock(&s->lock);
    uint64_t end = span_end(s, 0), at = 0;
    const uint8_t *b = s->data;
    if (end >= 10 && !memcmp(b, "ID3", 3)) at = 10 + ((uint64_t)(b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127));
    if (at + 2 <= end && b[at] == 0xff && (b[at + 1] & 0xf6) == 0xf0) lacks = LACKS_AAC;
    else if (end >= 7 && !memcmp(b, "#EXTM3U", 7)) lacks = LACKS_HLS;
    pthread_mutex_unlock(&s->lock);
    return lacks;
}

enum { INFO_UNREADABLE, INFO_PLAYS, INFO_NOTHING }; // the last: no track there's a decoder for
static void do_info(Lane *l) {
    Out o; out_begin(&o, OUT_INFO, l->s->id);
    bool ok = lane_open(l);
    int a = ok ? best(l->fmt, false) : -1, v = l->stream;
    bool plays = ok && (a >= 0 || v >= 0);
    out_u8(&o, !ok ? INFO_UNREADABLE : plays ? INFO_PLAYS : INFO_NOTHING);
    out_u8(&o, lacking(l, a >= 0, v >= 0));
    if (plays) {
        double d = l->fmt->duration == AV_NOPTS_VALUE ? INFINITY : l->fmt->duration / (double)AV_TIME_BASE;
        uint32_t w = 0, h = 0;
        if (v >= 0) natural_size(l, &w, &h);
        AVCodecParameters *p = a >= 0 ? l->fmt->streams[a]->codecpar : NULL;
        out_f64(&o, d); out_u32(&o, p ? p->sample_rate : 0); out_u32(&o, p ? p->ch_layout.nb_channels : 0); out_u32(&o, w); out_u32(&o, h);
        AVRational fps = v >= 0 ? l->fmt->streams[v]->avg_frame_rate : (AVRational){0, 1};
        out_f64(&o, fps.den ? av_q2d(fps) : 0);
        double whole = l->fmt->bit_rate, sound = p ? p->bit_rate : 0; // containers often leave out a stream's own rate
        if (p && !sound) sound = whole / 2 < 96000 ? whole / 2 : 96000;
        out_f64(&o, !p ? 0 : v < 0 || sound >= whole ? 1 : sound / whole);
        double from = first_time(l, a, v);
        out_f64(&o, from);
        out_f64(&o, from > 0 && !strncmp(l->fmt->iformat->name, "mov", 3) ? last_time(l, a, v) : 0);
    }
    out_send(l->s->owner->port, &o);
}

// ---- Jobs ----

static void source_unref(Source *s) {
    pthread_mutex_lock(&s->lock);
    int left = --s->refs;
    pthread_mutex_unlock(&s->lock);
    if (left) return;
    for (int i = 0; i < 2; i++) lane_shut(&s->lanes[i]);
    free(s->data); free(s->spans); feed_free(s->feed);
    pthread_mutex_destroy(&s->lock); pthread_cond_destroy(&s->more);
    free(s);
}
static void *lane_work(void *arg) {
    Lane *l = arg;
    Source *s = l->s;
    Port *port = s->owner->port;
    pthread_mutex_lock(&s->lock);
    while (l->first) {
        Job *j = l->first;
        l->first = j->next;
        if (!l->first) l->last = NULL;
        bool closed = s->closed;
        pthread_mutex_unlock(&s->lock);
        if (!closed) switch (j->op) {
            case IN_OPEN: do_info(l); break;
            case IN_PCM: do_pcm(l, j); break;
            case IN_FRAME: do_frame(l, j); break;
        }
        free(j);
        pthread_mutex_lock(&s->lock);
    }
    l->busy = false;
    pthread_mutex_unlock(&s->lock);
    source_unref(s);
    port_done(port);
    return NULL;
}
static void enqueue(Source *s, int lane, Job job) {
    Job *j = malloc(sizeof *j);
    if (!j) abort();
    *j = job;
    Lane *l = &s->lanes[lane];
    pthread_mutex_lock(&s->lock);
    if (l->last) l->last->next = j; else l->first = j;
    l->last = j;
    bool start = !l->busy;
    if (start) { l->busy = true; s->refs++; }
    pthread_mutex_unlock(&s->lock);
    if (start) port_run(s->owner->port, lane_work, l);
}
static Source *find(Codecs *c, uint32_t id) {
    for (Source *s = c->sources; s; s = s->next) if (s->id == id) return s;
    return NULL;
}

// ---- decodeAudioData ----

static void *whole_work(void *arg) {
    Whole *w = arg;
    Port *port = w->c->port;
    Source *s = calloc(1, sizeof *s);
    if (!s) abort();
    s->owner = w->c; s->id = w->id; s->data = w->data; s->total = w->len; s->ended = true; s->refs = 1;
    pthread_mutex_init(&s->lock, NULL); pthread_cond_init(&s->more, NULL);
    if (w->len) span_add(s, 0, w->len);
    Lane *l = &s->lanes[1];
    l->s = s; l->rate = w->rate;
    if (lane_codec(l)) while (fill_sound(l) > 0) {}
    Out o; out_begin(&o, OUT_DECODED, w->id);
    size_t n = l->fifo_len; int ch = l->channels;
    out_u32(&o, n ? ch : 0); out_u32(&o, n);
    if (n) { // one channel after the other
        float *to = (float *)out_room(&o, n * ch * sizeof(float) + 3);
        uint8_t *at = (uint8_t *)to;
        for (int c = 0; c < ch; c++) for (size_t i = 0; i < n; i++, at += 4) memcpy(at, &l->fifo[(l->fifo_at + i) * ch + c], 4);
        o.len -= 3;
    } else out_u8(&o, lacking(l, false, false));
    out_send(port, &o);
    source_unref(s);
    free(w);
    port_done(port);
    return NULL;
}

void codecs_message(Codecs *c, uint8_t op, uint32_t id, In in) {
    if (op == IN_OPEN || op == IN_FEED_OPEN) {
        Source *s = calloc(1, sizeof *s);
        if (!s) abort();
        s->owner = c; s->id = id; s->total = in_u64(&in); s->refs = 1;
        pthread_mutex_init(&s->lock, NULL); pthread_cond_init(&s->more, NULL);
        for (int i = 0; i < 2; i++) { s->lanes[i].s = s; s->lanes[i].stream = -1; }
        s->lanes[0].wants_video = true;
        s->next = c->sources; c->sources = s;
        if (op == IN_OPEN) enqueue(s, 0, (Job){.op = IN_OPEN}); else s->feed = feed_new();
        return;
    }
    if (op == IN_DECODE) {
        Whole *w = calloc(1, sizeof *w);
        if (!w) abort();
        w->c = c; w->id = id; w->rate = in_u32(&in); w->len = in.end - in.p;
        w->data = malloc(w->len + 1);
        if (!w->data) abort();
        memcpy(w->data, in.p, w->len);
        port_run(c->port, whole_work, w);
        return;
    }
    Source *s = find(c, id);
    if (!s) return;
    switch (op) {
        case IN_DATA: {
            uint64_t at = in_u64(&in), n = in.end - in.p;
            pthread_mutex_lock(&s->lock);
            if (at + n > s->cap) {
                size_t cap = s->total > at + n ? s->total : (at + n) * 3 / 2;
                uint8_t *p = realloc(s->data, cap);
                if (!p) abort();
                s->data = p; s->cap = cap;
            }
            memcpy(s->data + at, in.p, n);
            if (n) span_add(s, at, at + n);
            pthread_cond_broadcast(&s->more);
            pthread_mutex_unlock(&s->lock);
            break;
        }
        case IN_FEED:
            pthread_mutex_lock(&s->lock);
            if (s->feed) feed_read(s->feed, in);
            pthread_mutex_unlock(&s->lock);
            break;
        case IN_END:
            pthread_mutex_lock(&s->lock);
            s->ended = true;
            if (!s->total && s->span_count) s->total = s->spans[s->span_count - 1].to;
            pthread_cond_broadcast(&s->more);
            pthread_mutex_unlock(&s->lock);
            break;
        case IN_PCM: { Job j = {.op = op}; j.token = in_u32(&in); j.time = in_f64(&in); j.count = in_u32(&in); j.rate = in_u32(&in); enqueue(s, 1, j); break; }
        case IN_FRAME: { Job j = {.op = op}; j.token = in_u32(&in); j.time = in_f64(&in); j.count = in_u32(&in); enqueue(s, 0, j); break; }
        case IN_CLOSE: {
            for (Source **at = &c->sources; *at; at = &(*at)->next) if (*at == s) { *at = s->next; break; }
            pthread_mutex_lock(&s->lock);
            s->closed = true;
            pthread_cond_broadcast(&s->more);
            pthread_mutex_unlock(&s->lock);
            source_unref(s);
            break;
        }
    }
}
void codecs_stop(Codecs *c) {
    while (c->sources) {
        Source *s = c->sources;
        c->sources = s->next;
        pthread_mutex_lock(&s->lock);
        s->closed = true;
        pthread_cond_broadcast(&s->more);
        pthread_mutex_unlock(&s->lock);
        source_unref(s);
    }
}
void codecs_free(Codecs *c) { free(c); }
