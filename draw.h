// The one renderer: a draw list in, a frame out. One thread draws; `draw_measure` and `draw_ahead` may be called from any.
#pragma once
#include "letters.h"
#include "list.h"
typedef struct Draw Draw;
typedef struct {
    const Box *quads; const Tri *tris; const Text *runs; const Stroke *strokes; const Picture *pictures;
    const uint8_t *text;
    uint32_t quads_n, tris_n, runs_n, strokes_n, pictures_n; size_t text_n;
} DrawList;
// `surface` is the platform's: a CAMetalLayer on Apple; NULL draws off the screen.
Draw *draw_open(void *surface, float w, float h, float scale);
void draw_close(Draw *d);
void draw_resize(Draw *d, float w, float h);  // a new scale needs a new Draw
bool draw_face(Draw *d, uint32_t face, const char *path);
float draw_measure(Draw *d, uint32_t face, float size, const uint8_t *text, size_t n);  // points
bool draw_picture(Draw *d, uint32_t id, const uint8_t *rgba, uint32_t w, uint32_t h);
// Any thread, with lines as they will be drawn, whatever their height on the page: shapes their words and cuts their letters, so that the
// frame which first shows them has neither to do.
void draw_ahead(Draw *d, const Text *runs, uint32_t n, const uint8_t *text);
bool draw_frame(Draw *d, const DrawList *list);
// How often the GPU has been lost and begun again: when it goes up, hand the pictures over once more.
uint32_t draw_begun(const Draw *d);
// How often, by the last frame, the remembered words were started over: when it goes up, what was set ahead must be shaped again.
uint32_t draw_forgotten(const Draw *d);
bool draw_read(Draw *d, uint8_t *rgba);  // the last frame drawn off the screen, w x h x 4 at its scale
