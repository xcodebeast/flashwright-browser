// What the parts of the C side share. Messages are little-endian: a byte that says what it is, a u32 that says whose, and the rest.
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

// From the page.
enum {
    IN_OPEN = 1, IN_DATA, IN_END, IN_CLOSE, IN_PCM, IN_FRAME, IN_DECODE, IN_FEED_OPEN, IN_FEED,
    IN_REC_OPEN = 10, IN_REC_AUDIO, IN_REC_VIDEO, IN_REC_FLUSH, IN_REC_CLOSE,
    IN_RTC_FIRST = 20,
    IN_CODER_OPEN = 40, IN_CODER_DATA, IN_CODER_FLUSH, IN_CODER_CLOSE,
};
// To the page.
enum {
    OUT_INFO = 1, OUT_NEED, OUT_PCM, OUT_FRAME, OUT_DECODED, OUT_BROKEN, OUT_REC_DATA, OUT_REC_FAILED,
    OUT_RTC_FIRST = 20,
    OUT_CODER_PICTURE = 40, OUT_CODER_SOUND, OUT_CODER_CHUNK, OUT_CODER_FLUSHED, OUT_CODER_TOOK, OUT_CODER_FAILED, OUT_CODER_OPENED, OUT_CODER_DONE,
};

typedef struct Msg { struct Msg *next; size_t len, cap; uint8_t *data; } Msg;
typedef struct Port Port;

// Builds a message for the page.
typedef struct { uint8_t *p; size_t len, cap; } Out;
void out_begin(Out *o, uint8_t op, uint32_t id);
void out_bytes(Out *o, const void *p, size_t n);
uint8_t *out_room(Out *o, size_t n);
static inline void out_u8(Out *o, uint8_t v) { out_bytes(o, &v, 1); }
static inline void out_u32(Out *o, uint32_t v) { out_bytes(o, &v, 4); }
static inline void out_u64(Out *o, uint64_t v) { out_bytes(o, &v, 8); }
static inline void out_f64(Out *o, double v) { out_bytes(o, &v, 8); }
static inline void out_str(Out *o, const char *s) { uint32_t n = s ? strlen(s) : 0; out_u32(o, n); out_bytes(o, s, n); }
void out_send(Port *port, Out *o);

// Reads a message from the page. Reading past its end gives zeros.
typedef struct { const uint8_t *p, *end; } In;
static inline void in_get(In *i, void *to, size_t n) {
    if ((size_t)(i->end - i->p) < n) { memset(to, 0, n); i->p = i->end; return; }
    memcpy(to, i->p, n); i->p += n;
}
static inline uint8_t in_u8(In *i) { uint8_t v; in_get(i, &v, 1); return v; }
static inline uint32_t in_u32(In *i) { uint32_t v; in_get(i, &v, 4); return v; }
static inline uint64_t in_u64(In *i) { uint64_t v; in_get(i, &v, 8); return v; }
static inline double in_f64(In *i) { double v; in_get(i, &v, 8); return v; }
char *in_str(In *i); // a new string, never NULL

// Runs `work(arg)` on a thread that fwm_close waits for.
void port_run(Port *port, void *(*work)(void *), void *arg);
void port_done(Port *port); // the last thing such a thread calls

typedef struct Codecs Codecs;
Codecs *codecs_new(Port *port);
void codecs_message(Codecs *c, uint8_t op, uint32_t id, In in);
void codecs_stop(Codecs *c); // ends waits; threads finish soon after
void codecs_free(Codecs *c);

typedef struct Recorders Recorders;
Recorders *recorders_new(Port *port);
void recorders_message(Recorders *r, uint8_t op, uint32_t id, In in);
void recorders_free(Recorders *r);

typedef struct Calls Calls;
Calls *calls_new(Port *port);
void calls_message(Calls *c, uint8_t op, uint32_t id, In in);
void calls_stop(Calls *c); // its thread ends soon after
void calls_free(Calls *c);

typedef struct Coders Coders; // of WebCodecs
Coders *coders_new(Port *port);
void coders_message(Coders *c, uint8_t op, uint32_t id, In in);
void coders_stop(Coders *c);
void coders_free(Coders *c);

// What scripts have put into a MediaSource. The caller locks.
typedef struct Feed Feed;
typedef struct { int64_t group, dts; uint32_t id; bool past; } Place; // a packet, or the beginning
struct AVPacket; struct AVCodecContext;
Feed *feed_new(void);
void feed_free(Feed *f);
void feed_read(Feed *f, In in);
bool feed_ended(Feed *f);
bool feed_any(Feed *f, bool video);
bool feed_next(Feed *f, bool video, Place *at, struct AVPacket *to, uint32_t *setup);
void feed_seek(Feed *f, bool video, int64_t t, Place *at);
struct AVCodecContext *feed_codec(Feed *f, bool video, uint32_t number, int *turns, int64_t *shift);

// A decoded picture as opaque RGBA, false for a pixel format no web codec uses. `out` holds width * height * 4 bytes.
struct AVFrame;
bool picture_rgba(struct AVFrame *f, uint8_t *out);

// VP8 encoding, for recordings and calls.
typedef struct Vp8 Vp8;
typedef void (*Vp8Out)(void *to, const uint8_t *data, size_t len, bool key);
Vp8 *vp8_new(int w, int h, int kbps);
void vp8_encode(Vp8 *v, const uint8_t *rgba, double ms, bool key, Vp8Out out, void *to);
void vp8_rate(Vp8 *v, int kbps);
void vp8_free(Vp8 *v);

// What scripts encode: VP8 or VP9, in up to three layers of time.
typedef struct Encoder Encoder;
enum { ENCODER_CONSTANT, ENCODER_VARIABLE, ENCODER_QUANTIZER };
typedef struct EncoderSetup { bool nine; uint8_t mode, layers; uint32_t w, h, bits, pace; } EncoderSetup; // `pace` in microseconds for a picture
typedef struct EncoderPicture {
    const uint8_t *data; // I420 without gaps, or RGBA
    bool planes, key;
    uint8_t quantizer; // 0 to 63, more for none
    int64_t at, lasts;
} EncoderPicture;
typedef void (*EncoderOut)(void *to, const uint8_t *data, size_t len, bool key, int layer);
Encoder *encoder_new(EncoderSetup set);
bool encoder_encode(Encoder *e, const EncoderPicture *p, EncoderOut out, void *to);
void encoder_free(Encoder *e);

// Sound of any rate and channel count as 48 kHz Opus packets of 20 ms.
typedef struct Voice Voice;
typedef void (*VoiceOut)(void *to, const uint8_t *data, size_t len);
Voice *voice_new(int rate, int channels, int out_channels, int bits, bool speech);
void voice_encode(Voice *v, const float *pcm, size_t frames, VoiceOut out, void *to);
int voice_delay(Voice *v);
void voice_free(Voice *v);

// H.264, for what scripts encode and for recordings. Sizes are even.
typedef struct H264 H264;
typedef struct H264Setup {
    uint8_t profile, layers; // profile_idc, and layers of time
    bool annexb, inside, screen; // start codes instead of lengths; the parameter sets also in front of each key picture, as start codes always have it; pictures of text
    uint32_t w, h, bits, every; // no `bits`: always as fine; `every`: the distance of key pictures, 0 for none but the first
    float rate;
    uint8_t color[4]; // primaries, transfer and matrix by ISO/IEC 23091-2, and whether the range is full
} H264Setup;
typedef struct H264Picture { const uint8_t *planes[3]; int strides[3]; uint8_t color[4]; bool key; int64_t ms; } H264Picture;
typedef void (*H264Out)(void *to, const uint8_t *data, size_t len, bool key, int layer, const uint8_t *sets, size_t sets_len); // `sets`: an avcC box's content
H264 *h264_new(H264Setup set);
bool h264_encode(H264 *h, const H264Picture *p, H264Out out, void *to);
void h264_free(H264 *h);
// Opaque RGBA for it, by BT.709 with the full range.
void h264_planes(const uint8_t *rgba, int w, int h, uint8_t *const to[3], const int strides[3]);

// An MP4 in fragments, for recordings of H.264 or VP9, Opus, or both.
typedef struct Mp4 Mp4;
typedef struct Mp4Setup {
    uint32_t w, h; // 0 without pictures
    uint8_t channels; // 0 without sound
    uint16_t delay; // of the sound, in samples
    bool nine; // VP9, which has no parameter sets
    bool inside; // the parameter sets come with the pictures too, for which it has another name
    uint8_t *sets; // what h264_encode gives
    size_t sets_len;
} Mp4Setup;
Mp4 *mp4_new(Mp4Setup set);
void mp4_packet(Mp4 *m, bool sound, const uint8_t *data, size_t len, double ms, bool key);
void mp4_take(Mp4 *m, bool last, Out *to); // what's finished since the last time
void mp4_free(Mp4 *m);
