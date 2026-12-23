// What a renderer meets that a page never shows: abuse <a font> [out.png]. After each, one page must come out as it did at first, to the pixel.
#define _GNU_SOURCE
#include "../draw.h"
#include "../letters.h"
#include "../times.h"
#include <math.h>
#include <png.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { W = 440, H = 956 };
static Draw *d; static uint8_t *first, *now; static int failed; static double gpu_us; static int gpu_n;
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static long held(void) { long all, here = 0; FILE *f = fopen("/proc/self/statm", "r"); if (f) { if (fscanf(f, "%ld %ld", &all, &here) != 2) here = 0; fclose(f); } return here * 4 / 1024; }
static void told(unsigned long long f, double us) { (void)f; gpu_us += us; gpu_n++; }

static Box quads[12000]; static Text runs[12000]; static uint8_t text[1 << 20]; static uint32_t nq, nr, nt;
static void put_box(float x, float y, float w, float h, float g, float a, uint32_t over) {
    quads[nq++] = (Box){ .rect = { x, y, w, h }, .flags = 2 | over, .fill = { (_Float16)(g * a), (_Float16)(g * a), (_Float16)(g * a), (_Float16)a } };
}
static void say(const char *s, float x, float y, float size, uint32_t band) {
    const uint32_t n = (uint32_t)strlen(s), none = ~0u;
    Text r = { .rect = { x, y, W - x, size * 1.4f }, .at = nt, .n = n, .size = (uint16_t)(size * 16), .rgba = { 0, 0, 0, 255 }, .align = band ? 128 | 72 : 0 };
    if (band) { memcpy(&r.more[0], &none, 4); memcpy(&r.more[1], &band, 4); }
    memcpy(text + nt, s, n); nt += n; runs[nr++] = r;
}
// A soft edge as an app sends it for a heading things scroll beneath.
static void soft(float y, float h, uint32_t band) {
    const float ramp = fminf(24, h * 0.4f);
    quads[nq++] = (Box){ .rect = { 0, y, W, h }, .clip = { y }, .kind = 6, .flags = 4 | band << 8, .radii = { (_Float16)h, (_Float16)(h * 0.35f), (_Float16)(h * 0.35f), (_Float16)(h - ramp * 0.5f) },
                              .border = { 0.2f, 0, 0.2f, 1 }, .fill = { 1, 1, 1, 1 }, .shadow = { 0, (_Float16)h, (_Float16)ramp, 3.6f } };
}
static void begin(void) { nq = nr = nt = 0; put_box(0, 0, W, H, 1, 1, 0); }
static bool show(void) { return draw_frame(d, &(DrawList){ .quads = quads, .runs = runs, .text = text, .quads_n = nq, .runs_n = nr, .text_n = nt }); }
static void page(int edges, float by) {
    begin();
    for (int i = 0; i < 26; i++) say("and the lamp turns in the lighthouse, and the", 20, 20 + 36 * (float)i, 19.5f, 0);
    // panels one over another, each with a heading things pass beneath; the last lies half over the one before
    for (int i = 0; i < edges; i++) {
        const float y = 120 + (i == 3 ? 2.4f : (float)i) * 200 + by; const uint32_t band = (uint32_t)i * 3 + 1;
        put_box(0, y, W, H - y, i % 2 ? 0.92f : 1, 1, 4 | band << 8);
        for (int k = 0; k < 6; k++) say("Ενα μικρο καραβι στο παλιο λιμανι", 20, y + 8 + 34 * (float)k, 19.5f, band);
        soft(y, 64, band + 1);
        say("Harbour log", 20, y + 18, 17, band + 2);
    }
}
// To the pixel, or how far off: a letter cut again stands elsewhere on the sheet, and a GPU's own rounding there may turn a level in 255.
static void same(const char *what, double from, long was) {
    page(4, 0); static int shown;
    const bool ok = show() && draw_read(d, now); int most = 0; long off = 0;
    for (size_t i = 0; ok && i < W * 2 * H * 2 * 4; i++) { const int e = abs(first[i] - now[i]); if (e) off++; if (e > most) most = e; if (e > 1 && shown++ < 6) printf("    %zu,%zu: %d was %d\n", i / 4 % (W * 2), i / 4 / (W * 2), now[i], first[i]); }
    if (!ok || most > 1) failed++;
    printf("%-46s %s; %ld values off, by %d at most; %.0f ms, %+ld MB\n", what, ok && most <= 1 ? "the page is the same after" : "FAILED: the page is not the same after", off, most, ms() - from, held() - was);
    if (ok && most > 1 && getenv("ABUSE_OUT")) {
        char p[512]; snprintf(p, sizeof p, "%s/off-%d.png", getenv("ABUSE_OUT"), failed);
        png_image im = { .version = PNG_IMAGE_VERSION, .width = W * 2, .height = H * 2, .format = PNG_FORMAT_RGBA }; png_image_write_to_file(&im, p, 0, now, 0, NULL);
    }
}
// every letter cut, whoever asks (linked with --wrap)
static _Atomic long cuts, inked;
void __real_letters_cut(Letters *l, Job *jobs, uint32_t n);
void __wrap_letters_cut(Letters *l, Job *jobs, uint32_t n) {
    __real_letters_cut(l, jobs, n); cuts += n;
    for (uint32_t i = 0; i < n; i++) if (jobs[i].cut.w) inked += (jobs[i].cut.w + 2) * (jobs[i].cut.h + 2);
}
// Letters to a share of today's sheet are wanted ahead, in sizes no page has, while a page shows: what does the page have to have cut again?
static void crowd(double share) {
    enum { TODAYS = 4096 * 4096 };  // Blood's sheet on a phone
    static const char *const words[3] = { "The quick brown fox jumps over the lazy dog,", "THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG,", "0123456789 :;!?()[]" };
    static uint32_t size = 400; const uint32_t from = size;
    page(2, 0); show(); show();
    const double t = ms(); const long was = held(); long before = cuts; const long ink = inked; double during = 0;
    while ((double)(inked - ink) < share * TODAYS) {
        const long had = cuts;
        for (int w = 0; w < 3; w++) for (int q = 0; q < 4; q++) {
            const Text r = { .rect = { 10 + ((float)q + 0.5f) / 8, 10, 4000, 40 }, .n = (uint32_t)strlen(words[w]), .size = (uint16_t)size, .rgba = { 0, 0, 0, 255 } };
            draw_ahead(d, &r, 1, (const uint8_t *)words[w]);
        }
        size++;
        if (cuts == had) { printf("FAILED: no more is cut ahead\n"); failed++; break; }
        const double a = ms(); show(); during = fmax(during, ms() - a);  // the page goes on meanwhile, and takes what has come
    }
    const long ahead = cuts - before; const double took = ms() - t; before = cuts;
    double worst = 0, all = 0; int n = 0;
    for (; n < 600; n++) { page(2, 0); const double a = ms(); show(); const double b = ms() - a; worst = fmax(worst, b); all += b; }
    const long again = cuts - before; before = cuts;
    // and are the letters wanted ahead still there, when a page shows them at last? The first asked for are the first to go.
    begin(); for (int w = 0; w < 3; w++) say(words[w], 10, 20 + 40 * (float)w, (float)from / 16, 0);
    for (uint32_t i = 0; i < nr; i++) runs[i].rect[0] = 10 + 0.5f / 8;
    const double c = ms(); show(); const double back = ms() - c; const long recut = cuts - before;
    printf("%.0f%% of today's sheet wanted ahead: %ld letters, %.0f ms with the page drawn between, worst %.2f; then the page %d times: %ld letters cut again, %.2f ms a frame, worst %.2f; the first wanted, shown at last: %ld cut again, %.2f ms\n", share * 100, ahead, took, during, n, again, all / n, worst, recut, back);
    if (recut && share < 0.5) { printf("FAILED: what was cut ahead is gone\n"); failed++; }
    if (again) { printf("FAILED: the page was cut again\n"); failed++; }
    same("  after it", t, was);
}
static volatile bool stop;
static void *others(void *a) {
    Text r[8]; char s[64]; uint32_t n = 0;
    while (!stop) for (int i = 0; i < 8; i++) {
        const int c = snprintf(s, sizeof s, "word%u and %zu", n++, (size_t)a);
        r[0] = (Text){ .rect = { 20.3f + (float)i, 10, 400, 30 }, .n = (uint32_t)c, .size = (uint16_t)(200 + n % 700), .rgba = { 0, 0, 0, 255 } };
        draw_ahead(d, r, 1, (const uint8_t *)s);
        draw_measure(d, 0, 12 + (float)(n % 40), (const uint8_t *)s, (size_t)c);
    }
    return NULL;
}
int main(int argc, char **argv) {
    if (argc < 2 || !(d = draw_open(NULL, W, H, 2)) || !draw_face(d, 0, argv[1])) { fputs("abuse <a font>\n", stderr); return 2; }
    times_told = told; setvbuf(stdout, NULL, _IOLBF, 0);
    first = malloc(W * 2 * H * 2 * 4); now = malloc(W * 2 * H * 2 * 4);
    page(4, 0);
    if (!show() || !draw_read(d, first)) { puts("FAILED: no first page"); return 1; }
    if (argc > 2) { png_image im = { .version = PNG_IMAGE_VERSION, .width = W * 2, .height = H * 2, .format = PNG_FORMAT_RGBA }; png_image_write_to_file(&im, argv[2], 0, first, 0, NULL); }

    if (getenv("ABUSE_SHEET")) { crowd(0.45); crowd(0.45); crowd(1.09); crowd(1.09); crowd(3); printf(failed ? "%d FAILED\n" : "all stood\n", failed); draw_close(d); return failed != 0; }
    // what a soft edge costs, moving a third of a point a frame as a dragged panel does
    for (int n = 0; n <= 4; n++) {
        double cpu = 0; gpu_us = 0; gpu_n = 0;
        for (int i = 0; i < 240; i++) { page(n, (float)(i % 60) / 3); const double a = ms(); show(); cpu += ms() - a; }
        printf("%d soft edges, dragged: %.0f us of the GPU a frame, %.2f ms in all\n", n, gpu_us / gpu_n, cpu / 240);
    }
    double t = ms(); long was = held();
    for (int i = 0; i < 5; i++) { page(2, 0); show(); times_lose(); }
    same("the GPU lost and given back, 5 times", t, was); if (draw_begun(d) != 5) { printf("FAILED: begun again %u times, not 5\n", draw_begun(d)); failed++; }

    t = ms(); was = held(); double worst = 0;
    for (int i = 0; i < 400; i++) {  // every frame its own size of type: 400 fonts, and the sheet over and over
        begin();
        for (int k = 0; k < 8; k++) say("The quick brown fox jumps over a lazy dog", 10, 20 + 100 * (float)k, 20 + (float)(i * 3 % 400) / 8, 0);
        const double a = ms(); show(); worst = fmax(worst, ms() - a);
    }
    same("the sheet of letters filled over and over", t, was); printf("    its worst frame %.1f ms\n", worst);

    t = ms(); was = held(); begin();
    for (int i = 0; i < 160; i++) say("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", (float)(i % 4) / 8, (float)(i * 6), 60 + (float)i / 4, 0);
    show(); same("more letters in a frame than the sheet holds", t, was);

    t = ms(); was = held();
    for (int i = 0; i < 400; i++) { draw_resize(d, (float)(i % 7 ? 200 + i * 37 % 900 : 0), (float)(300 + i * 53 % 1100)); page(3, 0); show(); }
    draw_resize(d, W, H); same("the window resized every frame, 1 in 7 to nothing", t, was);

    t = ms(); was = held(); draw_resize(d, W, 0); int drawn = 0;
    for (int i = 0; i < 2000; i++) { begin(); char s[32]; snprintf(s, sizeof s, "frame %d", i); say(s, 10, 10, 20 + (float)(i % 90) / 4, 0); drawn += show(); }
    draw_resize(d, W, H); same("2,000 frames with nowhere to draw", t, was); if (drawn) { printf("FAILED: %d of them said they were drawn\n", drawn); failed++; }

    crowd(1.09);
    t = ms(); was = held(); begin();
    for (int i = 0; i < 10000; i++) put_box((float)(i % 100) * 4.4f, (float)(i / 100) * 9.5f, 2, 4, 0, 1, 0);
    const double a = ms(); show(); const double took = ms() - a; draw_read(d, now); int there = 0;
    for (int i = 0; i < 10000; i++) there += now[(((i / 100) * 19 + 4) * W * 2 + (int)((float)(i % 100) * 8.8f) + 2) * 4] < 40;
    printf("10,000 boxes: %d of them on the screen, %.1f ms\n", there, took); if (there != 10000) failed++;
    same("10,000 boxes", t, was);

    t = ms(); was = held(); begin();
    put_box(NAN, 0, 10, 10, 0, 1, 0); put_box(0, INFINITY, 10, -5, 0, 1, 0); say("\xff\xfe\xc3", 10, 10, 20, 0); say("", 10, 10, 20, 0); say("far", NAN, 10, 20, 0); say("small", 10, 10, 0.02f, 0);
    say("past", 10, 10, 20, 0); runs[nr - 1].n = 1u << 30; quads[nq++] = (Box){ .rect = { 0, NAN, W, NAN }, .kind = 6, .flags = 4 };
    for (int i = 0; i < 20; i++) soft(10 * (float)i, 40, (uint32_t)i + 1);
    show(); same("a list of nonsense, and 20 soft edges", t, was);

    t = ms(); was = held(); pthread_t th[3]; int frames = 0;
    for (size_t i = 0; i < 3; i++) pthread_create(&th[i], NULL, others, (void *)i);
    while (ms() - t < 4000) { page(frames % 5, (float)(frames % 90)); show(); if (frames++ % 200 == 199) times_lose(); }
    stop = true; for (int i = 0; i < 3; i++) pthread_join(th[i], NULL);
    same("three threads cutting ahead while it draws", t, was); printf("    %d frames\n", frames);
    printf(failed ? "%d FAILED\n" : "all stood\n", failed);
    draw_close(d);
    return failed != 0;
}
