// H.264 for WebCodecs and recordings, with OpenH264 set up as Chromium has it: what comes out is the same there.
#include "fwm.h"
#include <codec_api.h>

// OpenH264 is C++, but these are all it asks of a C++ library, so none has to be shipped. The names have the type of size_t in them.
#ifdef _WIN32
#define NEW _Znwy
#define DELETE _ZdlPvy
#else
#define NEW _Znwm
#define DELETE _ZdlPvm
#endif
void *NEW(size_t n);
void *NEW(size_t n) { void *p = malloc(n ? n : 1); if (!p) abort(); return p; }
void DELETE(void *p, size_t n);
void DELETE(void *p, size_t n) { (void)n; free(p); }
void _ZdlPv(void *p);
void _ZdlPv(void *p) { free(p); }
void __cxa_pure_virtual(void);
void __cxa_pure_virtual(void) { abort(); }

struct H264 {
    ISVCEncoder *enc;
    H264Setup set;
    Out sets, data; // the parameter sets in their box, and a picture
};

static bool start(H264 *h) {
    if (WelsCreateSVCEncoder(&h->enc) || !h->enc) { h->enc = NULL; return false; }
    int quiet = WELS_LOG_QUIET;
    (*h->enc)->SetOption(h->enc, ENCODER_OPTION_TRACE_LEVEL, &quiet);
    SEncParamExt p;
    (*h->enc)->GetDefaultParams(h->enc, &p);
    H264Setup *s = &h->set;
    int slices = (uint64_t)s->w * s->h >= 1280 * 720 ? 4 : 1;
    p.iComplexityMode = MEDIUM_COMPLEXITY;
    p.iUsageType = s->screen ? SCREEN_CONTENT_REAL_TIME : CAMERA_VIDEO_REAL_TIME;
    p.iPicWidth = s->w; p.iPicHeight = s->h;
    p.fMaxFrameRate = s->rate;
    p.iRCMode = s->bits ? RC_BITRATE_MODE : RC_OFF_MODE;
    p.iTargetBitrate = s->bits ? s->bits : UNSPECIFIED_BIT_RATE;
    p.iMaxBitrate = UNSPECIFIED_BIT_RATE;
    p.bEnableFrameSkip = false;
    p.uiIntraPeriod = s->every;
    p.iTemporalLayerNum = s->layers;
    p.iSpatialLayerNum = 1;
    p.eSpsPpsIdStrategy = SPS_LISTING;
    p.iEntropyCodingModeFlag = 0;
    p.iMultipleThreadIdc = slices;
    p.bUseLoadBalancing = false; // or the same pictures come out differently each time
    SSpatialLayerConfig *l = &p.sSpatialLayers[0];
    l->iVideoWidth = s->w; l->iVideoHeight = s->h;
    l->fFrameRate = s->rate;
    l->iSpatialBitrate = p.iTargetBitrate; l->iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
    l->uiProfileIdc = s->profile;
    l->sSliceArgument.uiSliceMode = SM_FIXEDSLCNUM_SLICE; l->sSliceArgument.uiSliceNum = slices;
    if (s->color[0]) {
        l->bVideoSignalTypePresent = l->bColorDescriptionPresent = true;
        l->uiVideoFormat = 5; l->bFullRange = s->color[3];
        l->uiColorPrimaries = s->color[0]; l->uiTransferCharacteristics = s->color[1]; l->uiColorMatrix = s->color[2];
    }
    int format = videoFormatI420;
    if (!(*h->enc)->InitializeExt(h->enc, &p) && !(*h->enc)->SetOption(h->enc, ENCODER_OPTION_DATAFORMAT, &format)) return true;
    return false;
}
static void stop(H264 *h) {
    if (!h->enc) return;
    (*h->enc)->Uninitialize(h->enc);
    WelsDestroySVCEncoder(h->enc);
    h->enc = NULL;
}
H264 *h264_new(H264Setup set) {
    H264 *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->set = set;
    if (!start(h)) { h264_free(h); return NULL; }
    return h;
}
void h264_free(H264 *h) { if (!h) return; stop(h); free(h->sets.p); free(h->data.p); free(h); }

static void part(Out *o, const uint8_t *p, int n) { uint8_t len[4] = {n >> 24, n >> 16, n >> 8, n}; out_bytes(o, len, 4); out_bytes(o, p, n); }
// ISO/IEC 14496-15: an AVCDecoderConfigurationRecord with one set of each kind.
static void describe(Out *o, const uint8_t *sps, int n, const uint8_t *pps, int m) {
    uint8_t head[8] = {1, sps[1], sps[2], sps[3], 0xff, 0xe1, n >> 8, n}, next[3] = {1, m >> 8, m};
    o->len = 0;
    out_bytes(o, head, 8); out_bytes(o, sps, n);
    out_bytes(o, next, 3); out_bytes(o, pps, m);
    if (sps[1] == 100) out_bytes(o, (uint8_t[]){0xfd, 0xf8, 0xf8, 0}, 4); // 4:2:0 with 8 bits
}
bool h264_encode(H264 *h, const H264Picture *p, H264Out out, void *to) {
    if (memcmp(h->set.color, p->color, 4)) { // which its parameter sets tell, so it begins anew
        memcpy(h->set.color, p->color, 4);
        stop(h);
        if (!start(h)) return false;
    }
    if (p->key) (*h->enc)->ForceIntraFrame(h->enc, true);
    SSourcePicture pic = {.iColorFormat = videoFormatI420, .iPicWidth = h->set.w, .iPicHeight = h->set.h, .uiTimeStamp = p->ms};
    for (int i = 0; i < 3; i++) { pic.pData[i] = (uint8_t *)p->planes[i]; pic.iStride[i] = p->strides[i]; }
    SFrameBSInfo info = {0};
    if ((*h->enc)->EncodeFrame(h->enc, &pic, &info)) return false;
    if (info.eFrameType == videoFrameTypeSkip) return true;
    bool key = info.eFrameType == videoFrameTypeIDR;
    const uint8_t *sps = NULL, *pps = NULL;
    int sps_size = 0, pps_size = 0, layer = 0;
    h->data.len = 0;
    for (int i = 0; i < info.iLayerNum; i++) {
        SLayerBSInfo *l = &info.sLayerInfo[i];
        const uint8_t *at = l->pBsBuf;
        if (l->uiLayerType == VIDEO_CODING_LAYER) layer = l->uiTemporalId;
        for (int j = 0; j < l->iNalCount; at += l->pNalLengthInByte[j++]) {
            const uint8_t *unit = at + 4;
            int n = l->pNalLengthInByte[j] - 4;
            if (n < 1) continue;
            int kind = *unit & 31;
            if (kind == 7 && n > 3) { sps = unit; sps_size = n; } else if (kind == 8) { pps = unit; pps_size = n; }
            if (h->set.annexb) out_bytes(&h->data, at, n + 4);
            else if (h->set.inside || (kind != 7 && kind != 8)) part(&h->data, unit, n);
        }
    }
    if (sps && pps) describe(&h->sets, sps, sps_size, pps, pps_size);
    out(to, h->data.p, h->data.len, key, layer, h->sets.p, h->sets.len);
    return true;
}
// With the rounding of libyuv, which Chromium has for this, and not libvpx's way in encoders.c.
void h264_planes(const uint8_t *rgba, int w, int h, uint8_t *const to[3], const int strides[3]) {
    for (int y = 0; y < h; y++) {
        const uint8_t *p = rgba + (size_t)y * w * 4;
        uint8_t *o = to[0] + (ptrdiff_t)y * strides[0];
        for (int x = 0; x < w; x++) o[x] = (54 * p[4 * x] + 183 * p[4 * x + 1] + 19 * p[4 * x + 2] + 128) >> 8;
    }
    for (int y = 0; y < (h + 1) / 2; y++) {
        const uint8_t *a = rgba + (size_t)(2 * y) * w * 4, *b = 2 * y + 1 < h ? a + (size_t)w * 4 : a;
        uint8_t *u = to[1] + (ptrdiff_t)y * strides[1], *v = to[2] + (ptrdiff_t)y * strides[2];
        for (int x = 0; x < (w + 1) / 2; x++) {
            int i = 8 * x, j = 2 * x + 1 < w ? i + 4 : i, c[3];
            for (int k = 0; k < 3; k++) c[k] = (a[i + k] + a[j + k] + b[i + k] + b[j + k] + 2) >> 2;
            u[x] = (128 * c[2] - 29 * c[0] - 99 * c[1] + 32768) >> 8;
            v[x] = (128 * c[0] - 116 * c[1] - 12 * c[2] + 32768) >> 8;
        }
    }
}
