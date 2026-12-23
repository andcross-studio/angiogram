# Where this comes from

Blood (https://github.com/anomalyco/blood, MIT, Copyright (c) 2026 Anomaly), at 082d3bb. Whoever wrote this had read Blood's Linux and Metal renderers
through, with their shaders, before writing a line, and had patched both. So it is not a clean-room work, and this list errs on the side of saying so.
Compared line by line with Blood's own files, no block is the same: what is alike are API calls, loops and one-line sums. "Follows" means written anew
with Blood's open and doing the same thing the same way.

| file | follows | in what |
|---|---|---|
| list.h | mac/ui_types.h | **the layout of all five structs, field for field**; the meaning of their flags and kinds 0 and 5 |
| draw.wgsl | linux/shaders.wgsl.inc | `half4`, `place`, `corner`; `quad_vs`'s padding; `erf`, `outside`, `shade`, `dither`; `quad_fs` for kinds 0 and 5; `tri_*`; `stroke_vs`, `stroke_fs`, cut down; `encode`, `decode`, `over_ground`, `glyph_fs`'s use of them; `picture_*` |
| letters_ct.m | mac/metal_mac.m | how each face of the system's is asked for; measuring by a line of Core Text; how a letter's box is found, drawn and trimmed; fonts told apart by CFEqual |
| letters_ft.c | linux/text_linux.c | how a face is opened at a size, shaped and cut; the light hinting; the fallback for letters a face lacks |
| draw.c | linux/text_linux.c, mac/metal_mac.m | a letter at rest on a whole pixel, cut at four quarters of one; a line centred on its box; shelves in a sheet; a table of letters by open addressing; boxes, triangles, pictures, lines, letters in that order within a band |
| gpu_webgpu.c | linux/wgpu_linux.c | the order of opening a device; two groups of bindings, one for a frame and one for a picture; reading a frame back; formats and blending |
| gpu_metal.m | mac/metal_mac.m | three frames of buffers and a semaphore; the layer's settings; pipelines from one table; blending |
| web/gpu.js | gpu_webgpu.c, and so the same | |
| gpu.h, letters.h, draw.h, times.*, fresh.h, linux/abuse.c, shaders/, examples/, figures/ | nothing of Blood's | |

**Ours, though they were first written as patches to Blood's files:** the soft edges, the strip and its blurs (`blur_vs` to `strip_uv` in draw.wgsl, `soften` in draw.c),
the glass, words remembered between frames, a line's extra spacing and width to fill, text at a share of its size, plain boxes, round dots, and San Francisco's
weights in letters_ft.c. The sheet in bands, letters cut ahead or together, and all of `draw_ahead` were never in Blood's.

From elsewhere: erf's constants are 7.1.26 of Abramowitz and Stegun; the noise in `dither` is Jorge Jimenez's interleaved gradient noise; the cubic in `light_of` is a
widely used fit to the sRGB curve, whose author we don't know for certain.

It links wgpu-native and, to build shaders, naga (each MIT or Apache-2.0), HarfBuzz (Old MIT) and FreeType (FTL or GPL-2.0: take it under the FTL, which asks to be named). libpng is used
by the example and the tests alone. No font is in here.
