// A few shapes and a line of text, into a picture: hello <a font file> <out.png>
#include "draw.h"
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    enum { W = 320, H = 200, SCALE = 2 };
    if (argc < 3) { fputs("hello <a font file> <out.png>\n", stderr); return 2; }
    Draw *d = draw_open(NULL, W, H, SCALE);  // NULL: off the screen
    if (!d || !draw_face(d, 16, argv[1])) { fputs("no GPU, or no such font\n", stderr); return 1; }

    const char *words = "Hello, world";
    const Box boxes[] = { box(0, 0, W, H, 0xFFFFFF, 1, 0), box(20, 20, 280, 100, 0xE23B24, 1, 16), box(40, 90, 60, 60, 0x2A508A, 0.8f, 30) };
    const Stroke lines[] = { line_to(120, 150, 300, 150, 4, 0x111112, 1) };
    const Text text[] = { text_at(40, 40, 240, 40, 0, (uint32_t)strlen(words), 16, 28, 0xFFFFFF) };
    draw_frame(d, &(DrawList){ .quads = boxes, .quads_n = 3, .strokes = lines, .strokes_n = 1, .runs = text, .runs_n = 1, .text = (const uint8_t *)words, .text_n = strlen(words) });

    uint8_t *px = malloc(W * SCALE * H * SCALE * 4);
    png_image im = { .version = PNG_IMAGE_VERSION, .width = W * SCALE, .height = H * SCALE, .format = PNG_FORMAT_RGBA };
    const bool ok = draw_read(d, px) && png_image_write_to_file(&im, argv[2], 0, px, 0, NULL);
    free(px); draw_close(d);
    return !ok;
}
