// Systems whose desktop the browser can't show windows on yet. A launch that asks for one ends with this text.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

int64_t fww_start(uint8_t *into, size_t cap) {
    static const char text[] = "Flashwright Browser can't show windows on this system yet";
    size_t n = sizeof text - 1 < cap ? sizeof text - 1 : cap;
    memcpy(into, text, n);
    return (int64_t)n;
}
int32_t fww_scale(void) { return 1000; }
int32_t fww_serve(void) { return 1; }
uint64_t fww_open(void) { return 0; }
int32_t fww_descriptor(uint64_t port) { (void)port; return -1; }
void fww_send(uint64_t port, const uint8_t *data, size_t len) { (void)port; (void)data; (void)len; }
void fww_picture(uint64_t port, uint32_t id, uint32_t all_w, uint32_t all_h, int32_t x, int32_t y, int32_t w, int32_t h, int32_t dx, int32_t dy, int32_t more, const uint8_t *rgba, size_t len) {
    (void)port; (void)id; (void)all_w; (void)all_h; (void)x; (void)y; (void)w; (void)h; (void)dx; (void)dy; (void)more; (void)rgba; (void)len;
}
int64_t fww_next(uint64_t port) { (void)port; return -1; }
void fww_take(uint64_t port, uint8_t *into, size_t len) { (void)port; (void)into; (void)len; }
void fww_close(uint64_t port) { (void)port; }
