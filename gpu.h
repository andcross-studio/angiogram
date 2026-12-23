// What draw.c asks of a GPU: gpu_webgpu.c everywhere, and gpu_metal.m where a phone must open at once. Both run draw.wgsl.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { QUADS, TRIS, STROKES, GLYPHS, PICTURES, KINDS };  // draw.wgsl's buffers, from binding 1
// The pipelines, those that draw into the strip after those they stand in for.
enum { P_QUAD, P_TRI, P_STROKE, P_GLYPH, P_PICTURE, P_SOFT, P_QUAD_STRIP, P_GLYPH_STRIP, P_PICTURE_STRIP, P_SMALL, P_HAZE, P_BLUR, P_MELT, PIPES };
static const char *const STAGES[PIPES][2] = {
    { "quad_vs", "quad_fs" }, { "tri_vs", "tri_fs" }, { "stroke_vs", "stroke_fs" }, { "glyph_vs", "glyph_fs" }, { "picture_vs", "picture_fs" }, { "quad_vs", "soft_fs" },
    { "quad_vs", "quad_fs" }, { "glyph_vs", "glyph_fs" }, { "picture_vs", "picture_fs" }, { "blur_vs", "small_fs" }, { "blur_vs", "haze_fs" }, { "blur_vs", "blur_fs" }, { "blur_vs", "melt_fs" } };
// The strip's textures: the page's ends, an eighth of them, the haze, one way blurred, both, the finished edge. The four blurs read and
// write them in turn; the soft pipeline reads the last three.
enum { S_PAGE, S_SMALL, S_HAZE, S_ONE, S_NEAR, S_EDGE, STRIPS };
static const int BLUR_READS[4][2] = { { S_PAGE, S_PAGE }, { S_SMALL, S_SMALL }, { S_PAGE, S_PAGE }, { S_ONE, S_HAZE } }, BLUR_WRITES[4] = { S_SMALL, S_HAZE, S_ONE, S_NEAR };
enum { SHEET = 4096, SHEET_H = 4096 };  // the letter sheet, one byte a pixel

typedef struct { uint32_t pipe, first, count, picture; } Span;                    // one draw; which picture, when it is one
typedef struct { float w, h, scale, cut; } Frame;                                 // draw.wgsl's
enum { SLOTS = 8 };                                                               // the most soft edges in a frame
typedef struct { float at[4], widen[4], places[4], ink[4], ground[4], bars[4]; } Slot;  // draw.wgsl's
typedef struct { float along[2], sigma, tall; Slot slot[SLOTS]; } Blur;           // draw.wgsl's
// An edge's rows of the strip, where the screen's top would stand there, and what lies beneath it. One over another is of a later round.
typedef struct { uint32_t row, rows, round; bool hazy; float top; const Span *under; uint32_t under_n; } Edge;
typedef struct {
    float ground[3];                                                              // the colour it is all cleared to
    const void *items[KINDS]; uint32_t n[KINDS];
    const Span *spans; uint32_t spans_n;
    Frame screen, strip;
    uint32_t strip_w, strip_h, edges_n, rounds; const Edge *edges; Blur blurs[4];
} GpuFrame;

typedef struct Gpu Gpu;
Gpu *gpu_open(void *surface, const size_t stride[KINDS]);
void gpu_close(Gpu *g);
void gpu_resize(Gpu *g, uint32_t w, uint32_t h);  // nothing is drawn while either is 0
void gpu_sheet(Gpu *g, const uint8_t *px, uint32_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h);  // before the next frame
void gpu_idle(Gpu *g);  // waits until no frame under way still reads the sheet
bool gpu_picture(Gpu *g, uint32_t id, const uint8_t *rgba, uint32_t w, uint32_t h);
bool gpu_lost(const Gpu *g);  // the system took the GPU away: open another
bool gpu_frame(Gpu *g, const GpuFrame *f);
bool gpu_read(Gpu *g, uint8_t *rgba);
