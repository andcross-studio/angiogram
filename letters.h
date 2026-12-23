// Letters, the one thing each platform does its own way: shaping words and cutting pictures of letters. Everything here may be
// called from any thread. `letters_ft.c` is FreeType and HarfBuzz; `letters_ct.m` is Core Text, whose San Francisco can't leave it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct Letters Letters;
typedef struct { uint32_t id; float ascent, descent; } Font;                         // a face at a size; pixels; id 0: none
typedef struct { uint32_t font, letter; float x, y; } Letter;                        // from the word's start, on its baseline; pixels
typedef struct { int16_t left, top; uint16_t w, h; } Cut;                            // from the pen, `top` up from the baseline
Letters *letters_open(float scale);
void letters_close(Letters *l);
bool letters_face(Letters *l, uint32_t face, const char *path);
Font letters_font(Letters *l, uint32_t face, uint32_t size_16);                      // sixteenths of a point
// Fills `out` with at most `most` letters; returns how many, and the word's width in pixels.
uint32_t letters_shape(Letters *l, uint32_t font, const uint8_t *text, size_t n, Letter *out, uint32_t most, float *width);
// Cuts `n` letters, each `quarter` quarters of a pixel to the right, on as many cores as the platform's cutter can use at once. `px` is
// ROOM square, one byte a pixel; `ink` comes back as where in it the letter starts, a clear pixel all round it. A cut 0 wide has none.
enum { ROOM = 260 };
typedef struct { uint32_t font, letter, quarter; uint8_t *px, *ink; Cut cut; } Job;
void letters_cut(Letters *l, Job *jobs, uint32_t n);
