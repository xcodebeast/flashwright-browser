// The picture encoders of WebCodecs: VP8 and VP9.
#include "fwm.h"
#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>

struct Encoder {
    vpx_codec_ctx_t ctx;
    vpx_image_t img;
    EncoderSetup set;
    int64_t base, last; // the time of the first picture, and of the latest since then
    int place; // in the pattern of the layers
};

// A picture only leans on those of its own layer or a lower one, so a receiver can leave out the higher ones.
enum { ONLY_LAST = VP8_EFLAG_NO_REF_GF | VP8_EFLAG_NO_REF_ARF, KEEP_BOTH = VP8_EFLAG_NO_UPD_GF | VP8_EFLAG_NO_UPD_ARF, KEEP_ALL = KEEP_BOTH | VP8_EFLAG_NO_UPD_LAST };
static const struct { uint8_t layer; vpx_enc_frame_flags_t flags; } PATTERN[4][4] = {
    {{0}}, {{0}},
    {{0, ONLY_LAST | KEEP_BOTH}, {1, ONLY_LAST | KEEP_ALL | VP8_EFLAG_NO_UPD_ENTROPY}},
    {{0, ONLY_LAST | KEEP_BOTH}, {2, ONLY_LAST | KEEP_ALL | VP8_EFLAG_NO_UPD_ENTROPY},
     {1, ONLY_LAST | VP8_EFLAG_NO_UPD_LAST | VP8_EFLAG_NO_UPD_ARF | VP8_EFLAG_NO_UPD_ENTROPY}, {2, VP8_EFLAG_NO_REF_ARF | KEEP_ALL | VP8_EFLAG_NO_UPD_ENTROPY}},
};

Encoder *encoder_new(EncoderSetup set) {
    Encoder *e = calloc(1, sizeof *e);
    if (!e) abort();
    e->set = set; e->last = -1;
    vpx_codec_iface_t *codec = set.nine ? vpx_codec_vp9_cx() : vpx_codec_vp8_cx();
    vpx_codec_enc_cfg_t cfg;
    if (vpx_codec_enc_config_default(codec, &cfg, 0)) { free(e); return NULL; }
    uint64_t area = (uint64_t)set.w * set.h;
    cfg.g_w = set.w; cfg.g_h = set.h;
    cfg.g_timebase = (vpx_rational_t){1, 1000000};
    cfg.g_lag_in_frames = 0;
    cfg.g_threads = area <= 640 * 360 ? 1 : area <= 1280 * 720 ? 2 : 4;
    cfg.g_error_resilient = set.layers > 1 ? VPX_ERROR_RESILIENT_DEFAULT : 0;
    cfg.rc_target_bitrate = set.bits / 1000 ? set.bits / 1000 : 1;
    // As in Chromium: pictures at a constant rate come out as big as there, nearly always to the byte.
    cfg.rc_buf_sz = 1000; cfg.rc_buf_initial_sz = cfg.rc_buf_optimal_sz = 600;
    cfg.rc_undershoot_pct = cfg.rc_overshoot_pct = 50;
    cfg.rc_end_usage = set.mode == ENCODER_VARIABLE ? VPX_VBR : VPX_CBR;
    cfg.rc_min_quantizer = set.mode == ENCODER_QUANTIZER ? 0 : 2; cfg.rc_max_quantizer = set.mode == ENCODER_QUANTIZER ? 63 : 58;
    if (set.layers > 1) cfg.kf_mode = VPX_KF_DISABLED; // the pattern begins anew with each, so only where the script wants one
    else cfg.kf_max_dist = 3000;
    if (vpx_codec_enc_init(&e->ctx, codec, &cfg, 0)) { free(e); return NULL; }
    if (set.nine) {
        int columns = 0;
        while (columns < 2 && 1u << columns < cfg.g_threads) columns++;
        vpx_codec_control(&e->ctx, VP8E_SET_CPUUSED, 7);
        vpx_codec_control(&e->ctx, VP9E_SET_TILE_COLUMNS, columns);
        if (set.mode != ENCODER_VARIABLE) vpx_codec_control(&e->ctx, VP9E_SET_AQ_MODE, 3);
    } else vpx_codec_control(&e->ctx, VP8E_SET_CPUUSED, -6);
    vpx_codec_control(&e->ctx, VP8E_SET_MAX_INTRA_BITRATE_PCT, 600);
    if (!vpx_img_alloc(&e->img, VPX_IMG_FMT_I420, set.w, set.h, 32)) { vpx_codec_destroy(&e->ctx); free(e); return NULL; }
    return e;
}
// As BT.709 of full range.
void picture_planes(const uint8_t *rgba, int w, int h, uint8_t *const to[3], const int strides[3]) {
    for (int y = 0; y < h; y++) {
        const uint8_t *p = rgba + (size_t)y * w * 4;
        uint8_t *o = to[0] + (ptrdiff_t)y * strides[0];
        for (int x = 0; x < w; x++) o[x] = (13933 * p[4 * x] + 46871 * p[4 * x + 1] + 4732 * p[4 * x + 2] + 32768) >> 16;
    }
    for (int y = 0; y < (h + 1) / 2; y++) {
        const uint8_t *a = rgba + (size_t)(2 * y) * w * 4, *b = 2 * y + 1 < h ? a + (size_t)w * 4 : a;
        uint8_t *u = to[1] + (ptrdiff_t)y * strides[1], *c = to[2] + (ptrdiff_t)y * strides[2];
        for (int x = 0; x < (w + 1) / 2; x++) {
            int i = 8 * x, j = 2 * x + 1 < w ? i + 4 : i;
            int r = a[i] + a[j] + b[i] + b[j], g = a[i + 1] + a[j + 1] + b[i + 1] + b[j + 1], l = a[i + 2] + a[j + 2] + b[i + 2] + b[j + 2];
            u[x] = (-7509 * r - 25259 * g + 32768 * l + 33685504 - 1) >> 18;
            c[x] = (32768 * r - 29763 * g - 3005 * l + 33685504 - 1) >> 18;
        }
    }
}
static void from_planes(vpx_image_t *to, int w, int h, const uint8_t *from) {
    for (int p = 0; p < 3; p++) {
        int pw = p ? (w + 1) / 2 : w, ph = p ? (h + 1) / 2 : h;
        for (int y = 0; y < ph; y++, from += pw) memcpy(to->planes[p] + (ptrdiff_t)y * to->stride[p], from, pw);
    }
}
bool encoder_encode(Encoder *e, const EncoderPicture *p, EncoderOut out, void *to) {
    if (p->planes) from_planes(&e->img, e->set.w, e->set.h, p->data); else picture_planes(p->data, e->set.w, e->set.h, e->img.planes, e->img.stride);
    if (e->set.nine && e->set.mode == ENCODER_QUANTIZER && p->quantizer < 64) vpx_codec_control(&e->ctx, VP9E_SET_QUANTIZER_ONE_PASS, p->quantizer);
    int64_t lasts = p->lasts > 0 && p->lasts < 1000000 ? p->lasts : e->set.pace;
    if (e->last < 0) e->base = p->at;
    int64_t at = p->at - e->base;
    if (at <= e->last) at = e->last + lasts; // times that go back would stop it
    bool key = p->key || e->last < 0;
    e->last = at;
    if (key) e->place = 0;
    int layer = PATTERN[e->set.layers][e->place].layer;
    vpx_enc_frame_flags_t flags = key ? VPX_EFLAG_FORCE_KF : PATTERN[e->set.layers][e->place].flags;
    if (e->set.layers > 1) e->place = (e->place + 1) % (e->set.layers == 2 ? 2 : 4);
    if (vpx_codec_encode(&e->ctx, &e->img, at, lasts, flags, VPX_DL_REALTIME)) return false;
    const vpx_codec_cx_pkt_t *k;
    for (vpx_codec_iter_t it = NULL; (k = vpx_codec_get_cx_data(&e->ctx, &it));)
        if (k->kind == VPX_CODEC_CX_FRAME_PKT) out(to, k->data.frame.buf, k->data.frame.sz, k->data.frame.flags & VPX_FRAME_IS_KEY, layer);
    return true;
}
void encoder_free(Encoder *e) { if (!e) return; vpx_img_free(&e->img); vpx_codec_destroy(&e->ctx); free(e); }
