# Angiogram

![Angiogram: a small UI renderer, made for the Blood programming language. One shader source draws the same shapes on Linux with Vulkan and on a Mac with Metal.](art/angiogram.png)

A small renderer for user interfaces: a list of boxes, lines, pictures and text goes in; a frame comes out, from one shader source. It is made **for [Blood](https://blood-lang.org)**, and written in C, Objective-C and WGSL. (A working name; it may
change.)

![Drawn by examples/hello.c: a red box with round corners and the words Hello, world, a see-through blue disc over its edge, and a black line](art/hello.png)

**Things are drawn by kind, not in the order you list them.** Within a band, boxes come first, then triangles, pictures, lines and letters, because each change of kind costs the GPU a new draw. To put one thing over another, give it a later
band: `flags |= 1 << BAND`.

> **This is 0.0.x, days old, and will change.** So will Blood. There is **no Blood package yet**: today you call it from C. It opens no window of its own, and has been run on very few machines, listed below.

> **It trusts whoever calls it: don't give it lists or fonts from strangers.** [What could hurt you](#what-it-doesnt-do-yet) says more.

## Try it

On Linux, with Clang 19 or later, [wgpu-native](https://github.com/gfx-rs/wgpu-native/releases/tag/v29.0.1.1) v29.0.1.1, and the development packages of HarfBuzz, FreeType and libpng. These are the steps for Ubuntu 24.04:

```sh
git clone https://github.com/andcross-studio/angiogram && cd angiogram
sudo apt-get install -y clang-19 libharfbuzz-dev libfreetype-dev libpng-dev pkg-config unzip mesa-vulkan-drivers fonts-dejavu-core
curl -fsSLO https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-linux-x86_64-release.zip
unzip -q wgpu-linux-x86_64-release.zip -d wgpu
WGPU=$PWD/wgpu CC=clang-19 examples/build.sh
./hello /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf hello.png
```

That draws the picture above, and needs no GPU: Mesa draws in software where there is none. (Enough for this example, but [not for soft edges](#what-it-doesnt-do-yet).)

On a Mac with Apple silicon, Xcode 16.3 or later and Rust, it draws the same shapes through Metal:

```sh
brew install libpng pkg-config
bash examples/mac.sh && build-mac/hello /System/Library/Fonts/Supplemental/Arial.ttf hello.png
```

This repository's tests take these steps on both. This is most of [`examples/hello.c`](examples/hello.c):

```c
Draw *d = draw_open(NULL, W, H, SCALE);  // NULL: off the screen
draw_face(d, 16, "a-font.ttf");
const Box boxes[] = { box(0, 0, W, H, 0xFFFFFF, 1, 0), box(20, 20, 280, 100, 0xE23B24, 1, 16) };
const Text text[] = { text_at(40, 40, 240, 40, 0, 12, 16, 28, 0xFFFFFF) };
draw_frame(d, &(DrawList){ .quads = boxes, .quads_n = 2, .runs = text, .runs_n = 1, .text = (const uint8_t *)"Hello, world", .text_n = 12 });
draw_read(d, pixels);
```

## What it draws

- **Boxes:** plain, round-cornered, edged, with a soft shadow, or washed from one ink to another.
- **Lines:** straight, arcs and quadratic curves, with round ends or as round dots. **Triangles**, in one ink. **Pictures**, whole.
- **Text,** one line at a time: left, middle or right, with extra spacing or a width to fill. FreeType and HarfBuzz cut and shape it on Linux, Core Text on Apple's systems.
- **Soft edges:** a strip where what lies beneath blurs away.
- **Letters can be made ready ahead,** on another thread (`draw_ahead`), so the frame that first shows them needn't.

## The files

| | |
|---|---|
| `list.h`, `draw.h` | what you call, and the lists you fill |
| `draw.wgsl` | every shader |
| `draw.c` | what a list means |
| `gpu_webgpu.c`, `gpu_metal.m` | the two ways to a GPU |
| `letters_ft.c`, `letters_ct.m` | the two ways to letters |
| `shaders/` | turns `draw.wgsl` into Metal's language, HLSL and SPIR-V, with [naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga) |

## What it doesn't do yet

**Where it runs**
- **Linux:** into a picture only. It has never opened a window there. Tried on one GPU (AMD, with Mesa's Vulkan) and with Mesa's software Vulkan.
- **iPhone:** through Metal, in one app of ours, on one phone. You bring the `CAMetalLayer`, and there is no example.
- **macOS:** into a picture only, and only this example, on GitHub's machines.
- **The web, Windows and Android:** not here.
- **From Blood:** you would have to declare its C functions yourself. A Blood face for it is still to come.

**What it can't draw**
- Emoji, or anything in colour in a font. Text on more than one line, underlined, clipped, or cut short with an ellipsis.
- A gradient of more than two inks, or at an angle. A path of any kind but lines, arcs and one kind of curve.
- Letters taller than about 256 pixels: they are left out.
- More than eight soft edges in a frame: the rest are left out.
- Arabic is untried. A line of text reads in one direction only.
- HDR, wide colour, or a see-through window.

**Known faults**
- **It takes a lot of memory for a small program:** up to 32 MB for its sheet of letters, which can't be set, and some 200 MB in one test with a large font at hundreds of sizes.
- **Things can be missing without a word:** letters too tall, a ninth soft edge, or more letters in one frame than the sheet holds.
- The soft edges are written for Metal, but have only been seen on Linux.
- **A faint trace of old ink can stand in a soft edge** once the sheet of letters has been refilled: up to 2 in 255 in our test. A fix is being tested.
- `kind` 7, a pane of glass, and the weights of faces 0 to 8 were fitted to one app, and will go. Use faces from 16 up.
- The names in `list.h` will change, and some fields hide what they mean.

**What could hurt you**
- **Soft edges end the program on some GPUs** (`kind` 6 and 7): those whose driver can't read one texture as two formats, which wgpu calls `VIEW_FORMATS`. Mesa's software Vulkan is one, and we don't know which others are. Everything else draws there. A fix is
  written and being tested.
- **Under wgpu-native, any mistake it finds in a frame's work ends the whole program,** with no error to catch.
- **So does a GPU taken away at the wrong moment.** We watch for it up to the last moment, and a gap is left. Don't use this where unsaved work could be lost.
- **It trusts whoever calls it.** A null list with a count, text that ends in the middle of a letter, or a picture smaller than you say makes it read past the end. Lists must come from your own code, never from a file or the network.
- **Fonts go straight to FreeType and HarfBuzz.** Don't open fonts from people you don't trust.
- **One thread draws.** Only `draw_measure` and `draw_ahead` may be called from others, and never after `draw_close`.

**We claim no speed.** We have timed it only inside an app that isn't public, so nobody else could repeat it.

## Beside other tools

Blood's own [`ui`](https://github.com/anomalyco/blood/tree/HEAD/pkg/ui) has a renderer that does far more, on every platform it supports, and this one was written with that one's source open. Use Blood's unless you want something small to take apart.

## Licence

What is ours is [CC0 1.0](LICENSE). **Much of this follows Blood's renderer, which is MIT, © 2026 Anomaly,** so keep [LICENSES.md](LICENSES.md) with it: it has the notice, and [NOTICE.md](NOTICE.md) says what follows what. Blood is made by
[Anomaly](https://github.com/anomalyco/blood); this isn't part of it, or endorsed by them.
