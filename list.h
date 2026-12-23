// What a caller draws, as plain lists of these. Places and sizes are points, from the top left. Colours are linear light, premultiplied by
// their opacity (`ink` below makes one from 0xRRGGBB). The layout is Blood's (pkg/ui/mac/ui_types.h, MIT, (c) 2026 Anomaly), so that its
// lists can be drawn as they are; the names are ours, and only what is said here is read.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

// `flags` of a box, and the same bits elsewhere: 2 plain, all one ink with square corners; 4 over the page; from bit 8 on, which band of its
// layer (0 to 127): a later band covers an earlier one. Within a band boxes come first, then triangles, pictures, lines and letters,
// whatever order they were given in.
enum { PLAIN = 2, OVER = 4, BAND = 8 };
// kind 0: `fill`, corners rounded by `radii` (top left, top right, bottom right, bottom left), an edge border[0] wide in `second`, and a
// shade: shadow is how soft, how far down, 0, how dark. `clip` cuts it to a rectangle, or is all 0.
// kind 5: a wash from `fill` to `second`, downward when shadow[0] is 1, else to the right.
// kind 6: a soft edge: blurs what lies in the bands under its own. clip[0] is where its outer end is; it counts in points from there. radii: where
// it starts, where border[0] of what is beneath is left, from where on out border[2] is left, and where it is whole. border[1] is how much of a
// wide haze, border[3] how much of it all shows. shadow: 1 when the outer end is its foot, where the blur starts, over how far it widens, how wide.
// `fill` is the ground it melts into, sRGB as it is encoded. kind 7: a pane of glass at the screen's foot, fitted to one app: about to go.
typedef struct { _Alignas(16) float rect[4]; float clip[4]; uint32_t kind, flags; _Float16 radii[4], border[4], fill[4], second[4], shadow[4]; } Box;
typedef struct { _Alignas(16) float a[2]; float b[2], c[2]; _Float16 ink[4], unused[2][4]; uint32_t info[4]; } Tri;                  // info[1]: flags
// info[3] is 0, a straight line from ctrl[0], [1] to end[0], [1]; 1, a curve that leans on ctrl[2], [3]; 2, an arc about ctrl[0], [1] from the
// angle ctrl[2] to ctrl[3], end[0] its radius. end[2]: half its width; end[3]: its length. arc[3]: points between round dots, 0 for none.
// info[2]: flags, and 1 for round ends.
typedef struct { _Alignas(16) float ctrl[4], end[4]; _Float16 arc[4], ink[4]; uint32_t info[4]; } Stroke;
// One line of text, never broken: `n` bytes of UTF-8 from `at`, centred on the height of `rect`, `size` in sixteenths of a point. align: 0 left,
// 1 middle, 2 right; 128 over the page; 72 when `more` is meant: more[1] is its band (as a uint32_t's bits), more[2] points between
// letters, more[3] the width to fill. With `share` 1 + s its letters are drawn at s of their size about (rect[0], foot).
typedef struct { _Alignas(16) float rect[4], more[4]; uint32_t at, n; uint16_t size; uint8_t face, align, rgba[4]; float shift[2], share, foot; } Text;
typedef struct { _Alignas(16) float rect[4], clip[4], uv[4]; _Float16 tint[4]; uint32_t image, flags; } Picture;              // `clip` isn't read
_Static_assert(sizeof(Box) == 80 && sizeof(Tri) == 64 && sizeof(Stroke) == 64 && sizeof(Text) == 64 && sizeof(Picture) == 64, "the lists' layout");

// ---------- the commonest of them ----------
static inline float light_of(uint32_t c) { const float s = (float)(c & 255) / 255; return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f); }
static inline void ink(_Float16 to[4], uint32_t rgb, float a) {
    to[0] = (_Float16)(light_of(rgb >> 16) * a); to[1] = (_Float16)(light_of(rgb >> 8) * a); to[2] = (_Float16)(light_of(rgb) * a); to[3] = (_Float16)a;
}
static inline Box box(float x, float y, float w, float h, uint32_t rgb, float a, float radius) {
    Box b = { .rect = { x, y, w, h }, .flags = radius > 0 ? 0 : PLAIN };
    for (int i = 0; i < 4; i++) b.radii[i] = (_Float16)radius;
    ink(b.fill, rgb, a);
    return b;
}
static inline Stroke line_to(float x0, float y0, float x1, float y1, float wide, uint32_t rgb, float a) {
    Stroke s = { .ctrl = { x0, y0, (x0 + x1) / 2, (y0 + y1) / 2 }, .end = { x1, y1, wide / 2, hypotf(x1 - x0, y1 - y0) }, .info = { ~0u, 255, 1, 0 } };
    ink(s.ink, rgb, a);
    return s;
}
static inline Text text_at(float x, float y, float w, float h, uint32_t at, uint32_t n, uint8_t face, float size, uint32_t rgb) {
    return (Text){ .rect = { x, y, w, h }, .at = at, .n = n, .size = (uint16_t)lrintf(size * 16), .face = face, .rgba = { (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 255 } };
}
