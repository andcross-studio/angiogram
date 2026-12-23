// Follows Blood's pkg/ui/linux/text_linux.c and mac/metal_mac.m (MIT, (c) 2026 Anomaly) in what NOTICE.md says.
// The renderer: what a draw list means, worked out here; what the GPU does with it, in draw.wgsl; and one gpu_*.c between them.
#define _GNU_SOURCE  // a lock that lends its holder its waiter's priority
#include "draw.h"
#include "gpu.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { LINE = 1024, BATCH = 32, WORDS = 1 << 14, LETTERS = 1 << 17, CUTS = 1 << 16, BANDS = 8, BAND_H = SHEET_H / BANDS, SECOND = 120 };
typedef struct { float pos[2], size[2], at[2], share, pad, ink[4]; } Glyph;              // draw.wgsl's
static const size_t STRIDE[KINDS] = { sizeof(Box), sizeof(Tri), sizeof(Stroke), sizeof(Glyph), sizeof(Picture) };
typedef struct { uint64_t key; uint32_t at, n; float width; } Word;                      // where its letters are
enum { WAITS, LISTED, THERE, GONE };
// A letter: on the sheet; or on its way there, cut ahead (`px`) or not yet; or gone, having made room.
typedef struct { uint64_t key; uint8_t *px; uint32_t font, letter, used, next; uint16_t x, y; Cut cut, ahead; uint8_t quarter, state; } Kept;
// The sheet is filled a band at a time, and one is always spare. When the rest are full, the band that shows least gives its place up: what of
// it was drawn of late is copied to the spare, and it is the spare from then on. So nothing in use is ever cut again.
typedef struct { uint32_t first, began, freed, lately[2]; } Band;  // `lately`: how much of it was drawn in this second, and in the one before

struct Draw {
    Gpu *gpu; float w, h, scale;
    uint8_t *items[KINDS]; uint32_t n[KINDS], room[KINDS], spans_n, spans_room, unders_room, strip_h, begun; Span *spans, *unders; Edge edges[SLOTS]; void *surface;
    Letters *letters; Word *words; Letter *shaped; Kept *kept; uint32_t words_n, shaped_n, kept_n, shelf_x, shelf_y, shelf_h, sent_x, frame, spare, here, turned; bool full; Band bands[BANDS]; uint8_t *sheet;  // the letter sheet; what is on its shelf up to sent_x the GPU has
    pthread_mutex_t mu; const Kept **of; Kept **missing; uint64_t *ready; uint32_t missing_n, missing_most, ready_at, ready_n, ready_most, forgot, told;
};

Draw *draw_open(void *surface, float w, float h, float scale) {
    Gpu *g = gpu_open(surface, STRIDE);
    if (!g) return NULL;
    Draw *d = calloc(1, sizeof *d);
    d->gpu = g; d->surface = surface; d->sheet = calloc(SHEET_H, SHEET); d->spare = BANDS - 1; d->frame = 1000; d->bands[0].began = d->turned = 1; d->scale = scale; d->letters = letters_open(scale); 
    pthread_mutexattr_t lends; pthread_mutexattr_init(&lends); pthread_mutexattr_setprotocol(&lends, PTHREAD_PRIO_INHERIT);  // whoever holds it hurries for the drawing thread
    pthread_mutex_init(&d->mu, &lends);
    d->words = calloc(WORDS, sizeof(Word)); d->shaped = malloc(LETTERS * sizeof(Letter)); d->kept = calloc(CUTS, sizeof(Kept));
    draw_resize(d, w, h);
    return d;
}
void draw_close(Draw *d) {
    if (!d) return;
    gpu_close(d->gpu); letters_close(d->letters);
    for (int k = 0; k < KINDS; k++) free(d->items[k]);
    for (uint32_t i = 0; i < CUTS; i++) free(d->kept[i].px);
    free(d->words); free(d->shaped); free(d->kept);
    free(d->ready); free(d->missing); free(d->sheet); free(d->of); free(d->spans); free(d->unders); free(d);
}
void draw_resize(Draw *d, float w, float h) {
    d->w = w; d->h = h;
    if (gpu_lost(d->gpu)) return;
    gpu_resize(d->gpu, (uint32_t)lrintf(w * d->scale), (uint32_t)lrintf(h * d->scale));
}
bool draw_picture(Draw *d, uint32_t id, const uint8_t *rgba, uint32_t w, uint32_t h) { return !gpu_lost(d->gpu) && gpu_picture(d->gpu, id, rgba, w, h); }
uint32_t draw_begun(const Draw *d) { return d->begun; }
uint32_t draw_forgotten(const Draw *d) { return d->told; }
bool draw_read(Draw *d, uint8_t *rgba) { return !gpu_lost(d->gpu) && gpu_read(d->gpu, rgba); }

// ---------- letters ----------

bool draw_face(Draw *d, uint32_t face, const char *path) { return letters_face(d->letters, face, path); }
static uint32_t sixteenths(float size) { return (uint32_t)lrintf(size * 16); }
float draw_measure(Draw *d, uint32_t face, float size, const uint8_t *text, size_t n) {
    Font f = letters_font(d->letters, face, sixteenths(size));
    float width = 0;
    if (f.id && n) letters_shape(d->letters, f.id, text, n, NULL, 0, &width);
    return width / d->scale;
}

static uint64_t mix(uint64_t h) { h = (h ^ h >> 30) * 0xbf58476d1ce4e5b9ull; h = (h ^ h >> 27) * 0x94d049bb133111ebull; return (h ^ h >> 31) | 1; }

// Everything below that reads or writes the words or the sheet's list holds `mu`. `ahead` is another thread, which lets go of it while it
// shapes or cuts, so the drawing thread never waits for either.

// A word's letters: shaped once, looked up after.
static uint32_t word(Draw *d, uint32_t font, const uint8_t *s, uint32_t n, Letter *out, uint32_t most, float *width, bool ahead) {
    uint64_t h = mix(font);  // spread first: a font's number must not cancel a letter
    for (uint32_t i = 0; i < n; i++) h = (h ^ s[i]) * 1099511628211ull;
    h = mix(h ^ (uint64_t)n << 48);
    for (int again = 0;; again++) {
        uint32_t i = (uint32_t)h & (WORDS - 1);
        while (d->words[i].key && d->words[i].key != h) i = (i + 1) & (WORDS - 1);
        Word *w = &d->words[i];
        if (w->key) {
            if (w->n < most) most = w->n;
            memcpy(out, d->shaped + w->at, most * sizeof *out);
            *width = w->width;
            return most;
        }
        if (!again) {
            if (ahead) pthread_mutex_unlock(&d->mu);
            most = letters_shape(d->letters, font, s, n, out, most, width);
            if (ahead) { pthread_mutex_lock(&d->mu); continue; }  // it may have come meanwhile
        }
        if (d->words_n > WORDS / 2 || d->shaped_n + most > LETTERS) { memset(d->words, 0, WORDS * sizeof *w); d->words_n = d->shaped_n = 0; d->forgot++; w = &d->words[(uint32_t)h & (WORDS - 1)]; }
        *w = (Word){ h, d->shaped_n, most, *width };
        memcpy(d->shaped + w->at, out, most * sizeof *out);
        d->shaped_n += most; d->words_n++;
        return most;
    }
}

// One line of text as letters: its words from the left, its middle or the right; `track` more between
// letters, or whatever fills `fit`.
typedef struct { uint32_t font, letter; float x, y; } Placed;
static uint32_t line(Draw *d, const Text *r, const uint8_t *text, Placed *out, bool ahead) {
    const float sc = d->scale;
    const bool told = r->align & 72;
    if (r->rect[0] + r->rect[1] + r->rect[2] + r->rect[3] - (r->rect[0] + r->rect[1] + r->rect[2] + r->rect[3]) != 0 || r->size < 16) return 0;  // not a place, or under a point
    const Font f = letters_font(d->letters, r->face, r->size);
    if (!f.id) return 0;
    const float track = told ? r->more[2] * sc : 0, fit = told ? r->more[3] * sc : 0;
    Letter set[LINE]; uint32_t nth[LINE]; float space, width, pen = 0; uint32_t n = 0, before = 0;
    word(d, f.id, (const uint8_t *)" ", 1, set, 1, &space, ahead);
    const uint8_t *s = text + r->at, *end = s + r->n;
    bool whole = false;  // Hebrew's words follow each other to the left: only the shaper knows where, so it has them all at once
    for (const uint8_t *c = s; c < end; c++) whole |= *c >= 0xD6 && *c <= 0xDF;
    while (s < end && n < LINE) {
        if (*s == ' ') { pen += space + track; before++; s++; continue; }
        const uint8_t *from = s;
        while (s < end && (whole || *s != ' ')) s++;
        const uint32_t have = word(d, f.id, from, (uint32_t)(s - from), set, LINE - n, &width, ahead);
        for (uint32_t j = 0; j < have; j++) out[n + j] = (Placed){ set[j].font, set[j].letter, pen + set[j].x + track * (float)j, set[j].y };
        for (uint32_t j = 0; j < have; j++) nth[n + j] = before + j;
        pen += width + track * (float)have; before += have; n += have;
    }
    const float more = fit > 0 && before ? (fit - pen) / (float)before : 0;
    if (more != 0) pen = fit;
    const int side = r->align & 3;
    const float x0 = r->rect[0] * sc + (side ? (r->rect[2] * sc - pen) * (side == 1 ? 0.5f : 1) : 0);
    const float base = r->rect[1] * sc + (r->rect[3] * sc + f.ascent - f.descent) * 0.5f;
    for (uint32_t i = 0; i < n; i++) { out[i].x += x0 + more * (float)nth[i]; out[i].y += base; }
    return n;
}
// At rest a letter stands on a whole pixel, cut a quarter of a pixel to the right as often as it needs.
static uint32_t quarter_of(float x) { return (uint32_t)((x - floorf(x)) * 4) & 3; }

static uint32_t area_of(Cut c) { return (c.w + 2u) * (c.h + 4u); }
static Kept *find(Draw *d, uint64_t key) {
    uint32_t i = (uint32_t)key & (CUTS - 1);
    while (d->kept[i].key && d->kept[i].key != key) i = (i + 1) & (CUTS - 1);
    return &d->kept[i];
}
// Those gone leave their names behind, and once in a long while the names are cleared out.
static void tidy(Draw *d) {
    if (d->kept_n < CUTS / 4 * 3) return;
    Kept *old = d->kept;
    d->kept = calloc(CUTS, sizeof(Kept)); d->kept_n = 0;
    for (int b = 0; b < BANDS; b++) d->bands[b].first = 0;
    for (uint32_t i = 0; i < CUTS; i++) if (old[i].key && old[i].state != GONE) {
        Kept *k = find(d, old[i].key); *k = old[i]; d->kept_n++;
        if (k->state == THERE && k->cut.w) { Band *b = &d->bands[k->y / BAND_H]; k->next = b->first; b->first = (uint32_t)(k - d->kept) + 1; }
    }
    free(old);
}
// A letter's place on the sheet. One not there is listed, to be there before the frame is drawn; `ahead` only claims it, for itself.
static Kept *kept(Draw *d, const Placed *p, bool ahead) {
    const uint32_t quarter = quarter_of(p->x);
    const uint64_t key = mix((uint64_t)p->font << 34 | (uint64_t)p->letter << 2 | quarter);
    Kept *k = find(d, key);
    if (!k->key) {
        if (d->kept_n > CUTS / 8 * 7) return NULL;
        *k = (Kept){ .key = key, .font = p->font, .letter = p->letter, .quarter = (uint8_t)quarter, .state = GONE }; d->kept_n++;
    }
    if (ahead) { if (k->state != GONE) return NULL; k->state = WAITS; return k; }
    // counted once a second, so that choosing a band to empty needs no look at every letter
    if (k->state == THERE && k->cut.w && k->used / SECOND != d->frame / SECOND) d->bands[k->y / BAND_H].lately[d->frame / SECOND & 1] += area_of(k->cut);
    k->used = d->frame;
    if (k->state == WAITS || k->state == GONE) {
        if (d->missing_n == d->missing_most) d->missing = realloc(d->missing, (d->missing_most = d->missing_most * 2 + 256) * sizeof *d->missing);
        k->state = LISTED; d->missing[d->missing_n++] = k;
    }
    return k;
}
// Hands the GPU what is new on the shelf, in one piece: nothing a frame on its way still reads.
static void send(Draw *d) {
    if (d->shelf_x > d->sent_x) gpu_sheet(d->gpu, d->sheet + d->shelf_y * SHEET + d->sent_x, SHEET, d->sent_x, d->shelf_y, d->shelf_x - d->sent_x, d->shelf_h);
    d->sent_x = d->shelf_x;
}
// Whether a letter was drawn in this second or the one before.
static bool of_late(const Draw *d, const Kept *k) { return k->used / SECOND + 1 >= d->frame / SECOND; }
// Puts a letter's ink on the shelf in the band being filled: a clear pixel at its sides and two above and below, as it may be drawn between
// pixels, or small. False if it has no room.
static bool shelve(Draw *d, Kept *k, Cut c, const uint8_t *ink, uint32_t stride) {
    if (d->shelf_x + c.w + 2 > SHEET) { send(d); d->shelf_x = d->sent_x = 0; d->shelf_y += d->shelf_h; d->shelf_h = 0; }
    if (d->shelf_y + c.h + 4 > (d->here + 1) * BAND_H) return false;
    k->x = (uint16_t)(d->shelf_x + 1); k->y = (uint16_t)(d->shelf_y + 2);
    uint8_t *to = d->sheet + d->shelf_y * SHEET + d->shelf_x;
    for (uint32_t y = 0; y < c.h + 4u; y++, to += SHEET) {
        if (y < 2 || y >= c.h + 2u) { memset(to, 0, c.w + 2); continue; }
        to[0] = to[c.w + 1] = 0; memcpy(to + 1, ink + (y - 2) * stride, c.w);
    }
    d->shelf_x += c.w + 2; if (c.h + 4u > d->shelf_h) d->shelf_h = c.h + 4;
    k->cut = c; k->state = THERE;
    Band *b = &d->bands[d->here];
    if (of_late(d, k)) b->lately[d->frame / SECOND & 1] += area_of(c);
    k->next = b->first; b->first = (uint32_t)(k - d->kept) + 1;
    return true;
}
static void fill(Draw *d, uint32_t band) {
    send(d);
    // it held letters until lately: frames on their way may still show them
    if (d->bands[band].freed + 3 > d->frame) gpu_idle(d->gpu);
    d->here = band; d->bands[band].began = ++d->turned;
    d->shelf_x = d->sent_x = d->shelf_h = 0; d->shelf_y = band * BAND_H;
}
// The next band to fill: one never used, or the spare, with what is still in use of the band it takes over from. False when all of them are.
static bool turn(Draw *d) {
    for (uint32_t b = 0; b < BANDS; b++) if (!d->bands[b].began && b != d->here && b != d->spare) { fill(d, b); return true; }
    // the one with least drawn of late, and of those the oldest
    uint32_t from = d->here, least = ~0u;
    for (uint32_t b = 0; b < BANDS; b++) if (b != d->spare) {
        const uint32_t area = d->bands[b].lately[0] + d->bands[b].lately[1];
        if (area < least || (area == least && d->bands[b].began < d->bands[from].began)) { least = area; from = b; }
    }
    // More than half a band of it in each: only what this frame and the last show is kept, and when that is too much there is no room.
    const bool tight = least > SHEET * BAND_H / 2;
    if (tight) {
        least = 0;
        for (uint32_t i = d->bands[from].first; i; i = d->kept[i - 1].next) if (d->kept[i - 1].used + 1 >= d->frame) least += area_of(d->kept[i - 1].cut);
        if (least > SHEET * BAND_H / 2) return false;
    }
    const uint32_t to = d->spare; uint32_t i = d->bands[from].first;
    fill(d, to);
    while (i) {
        Kept *k = &d->kept[i - 1]; i = k->next;
        const bool stays = tight ? k->used + 1 >= d->frame : of_late(d, k);
        if (!stays || !shelve(d, k, k->cut, d->sheet + k->y * SHEET + k->x, SHEET)) { k->state = GONE; k->cut = (Cut){ 0 }; }
    }
    d->bands[from] = (Band){ .began = 1, .freed = d->frame }; d->spare = from;
    return true;
}
static void put(Draw *d, Kept *k, Cut c, const uint8_t *ink, uint32_t stride) {
    if (!c.w) { k->cut = c; k->state = THERE; return; }
    if (!d->full && !shelve(d, k, c, ink, stride)) d->full = !turn(d) || !shelve(d, k, c, ink, stride);
    if (k->state != THERE) k->state = GONE;  // more in one frame than the sheet holds: it goes without
}
static void cut_missing(Draw *d) {
    static uint8_t px[BATCH][ROOM * ROOM];
    for (uint32_t i = 0; i < d->missing_n;) {
        Job jobs[BATCH]; Kept *whose[BATCH]; uint32_t n = 0;
        for (; i < d->missing_n && n < BATCH; i++) {
            Kept *k = d->missing[i];
            if (k->px) { put(d, k, k->ahead, k->px + k->ahead.w + 3, k->ahead.w + 2u); free(k->px); k->px = NULL; continue; }
            jobs[n] = (Job){ .font = k->font, .letter = k->letter, .quarter = k->quarter, .px = px[n] }; whose[n++] = k;
        }
        if (n) letters_cut(d->letters, jobs, n);
        for (uint32_t j = 0; j < n; j++) put(d, whose[j], jobs[j].cut, jobs[j].ink, ROOM);
    }
    d->missing_n = 0;
    send(d);
}

// What was cut ahead goes on the sheet at the next frames' start, no more in each than it has time for. One wanted sooner is taken by `cut_missing`.
static void take(Draw *d) {
    uint32_t area = 0;
    while (d->ready_at < d->ready_n && area < 1 << 18) {
        Kept *k = find(d, d->ready[d->ready_at++]);
        if (!k->px) continue;
        if (k->state == WAITS) { area += k->ahead.w * k->ahead.h; put(d, k, k->ahead, k->px + k->ahead.w + 3, k->ahead.w + 2u); }
        free(k->px); k->px = NULL;
    }
    if (d->ready_at == d->ready_n) d->ready_at = d->ready_n = 0;
}
void draw_ahead(Draw *d, const Text *runs, uint32_t n, const uint8_t *text) {
    Placed *set = malloc(LINE * sizeof *set); uint8_t *px = malloc(ROOM * ROOM);
    for (uint32_t i = 0; i < n; i++) {
        pthread_mutex_lock(&d->mu);
        const uint32_t have = line(d, &runs[i], text, set, true);
        for (uint32_t j = 0; j < have; j++) {
            Kept *k = d->kept_n < CUTS / 4 * 3 ? kept(d, &set[j], true) : NULL;
            if (!k) continue;
            const uint64_t key = k->key; Job job = { .font = k->font, .letter = k->letter, .quarter = k->quarter, .px = px };
            pthread_mutex_unlock(&d->mu);
            letters_cut(d->letters, &job, 1);
            const Cut c = job.cut; uint8_t *own = NULL;
            if (c.w) {
                own = malloc((c.w + 2u) * (c.h + 2u));
                for (uint32_t y = 0; y < c.h + 2u; y++) memcpy(own + y * (c.w + 2u), job.ink - ROOM - 1 + y * ROOM, c.w + 2u);
            }
            pthread_mutex_lock(&d->mu);
            k = find(d, key);  // the names may have been cleared out meanwhile
            if (k->state != WAITS || k->px) { free(own); continue; }  // a frame needed it first
            if (!own) { k->state = THERE; continue; }
            k->px = own; k->ahead = c;
            if (d->ready_n == d->ready_most) d->ready = realloc(d->ready, (d->ready_most = d->ready_most * 2 + 256) * sizeof *d->ready);
            d->ready[d->ready_n++] = key;
        }
        pthread_mutex_unlock(&d->mu);
    }
    free(set); free(px);
}

static void room(Draw *d, int k, uint32_t n) {
    if (n <= d->room[k]) return;
    d->room[k] = n * 3 / 2 + 256;
    d->items[k] = realloc(d->items[k], d->room[k] * STRIDE[k]);
    if (k == GLYPHS) d->of = realloc(d->of, d->room[k] * sizeof *d->of);
}
static float light(uint8_t c) { float s = (float)c / 255; return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f); }

// A line's letters into the frame, at a share of their size about (its start, `foot`) while a finger changes it. Where each is in the sheet
// is filled in once all are cut (`settle`).
static void letters_of(Draw *d, const Text *r, const uint8_t *text) {
    Placed set[LINE];
    const uint32_t n = line(d, r, text, set, false);
    const float share = r->share > 1 ? r->share - 1 : 1, a = (float)r->rgba[3] / 255, ox = r->rect[0] * d->scale, oy = r->foot * d->scale;
    Glyph g = { .share = share, .ink = { light(r->rgba[0]) * a, light(r->rgba[1]) * a, light(r->rgba[2]) * a, a } };
    room(d, GLYPHS, d->n[GLYPHS] + n);
    for (uint32_t i = 0; i < n; i++) {
        const Kept *k = kept(d, &set[i], false);
        if (!k) return;
        g.pos[0] = share == 1 ? floorf(set[i].x) : ox + (set[i].x - 0.25f * (float)k->quarter - ox) * share;
        g.pos[1] = share == 1 ? roundf(set[i].y) : oy + (set[i].y - oy) * share;
        d->of[d->n[GLYPHS]] = k;
        ((Glyph *)d->items[GLYPHS])[d->n[GLYPHS]++] = g;
    }
}
static void settle(Draw *d) {
    Glyph *g = (Glyph *)d->items[GLYPHS];
    for (uint32_t i = 0; i < d->n[GLYPHS]; i++, g++) {
        const Kept *k = d->of[i];
        g->pos[0] += k->cut.left * g->share; g->pos[1] -= k->cut.top * g->share;
        g->size[0] = k->cut.w; g->size[1] = k->cut.h; g->at[0] = k->x; g->at[1] = k->y;
    }
}

// ---------- a frame ----------

// Which band a thing lies in: the page is 0; the layer over it starts at 128, and its later sheets cover its earlier ones.
static uint32_t layer_of(const DrawList *l, int kind, uint32_t i) {
    uint32_t flags = 0;
    switch (kind) {
        case QUADS: flags = l->quads[i].flags; break;
        case TRIS: flags = l->tris[i].info[1]; break;
        case STROKES: flags = l->strokes[i].info[2]; break;
        case GLYPHS: { uint32_t band = 0; if (l->runs[i].align & 72) memcpy(&band, &l->runs[i].more[1], 4); flags = band << 8 | (l->runs[i].align & 128 ? 4 : 0); break; }
        default: break;
    }
    return (flags & 4 ? 128 : 0) + (flags >> 8 & 127);
}
static bool soft(const Box *q) { return q->kind >= 6; }

static void span(Draw *d, uint32_t pipe, uint32_t first, uint32_t count, uint32_t picture) {
    if (!count) return;
    if (d->spans_n == d->spans_room) d->spans = realloc(d->spans, (d->spans_room = d->spans_room * 2 + 64) * sizeof *d->spans);
    d->spans[d->spans_n++] = (Span){ pipe, first, count, picture };
}
// The list as draws: a sheet at a time from the page up, and on each its boxes, triangles, pictures, lines and letters.
static void gather(Draw *d, const DrawList *l) {
    static const struct { int kind, pipe; } order[KINDS] = { { QUADS, P_QUAD }, { TRIS, P_TRI }, { PICTURES, P_PICTURE }, { STROKES, P_STROKE }, { GLYPHS, P_GLYPH } };
    const uint32_t n[KINDS] = { l->quads_n, l->tris_n, l->strokes_n, l->runs_n, l->pictures_n };
    const void *from[KINDS] = { l->quads, l->tris, l->strokes, l->runs, l->pictures };
    bool used[256] = { 0 };
    for (int k = 0; k < KINDS; k++) for (uint32_t i = 0; i < n[k]; i++) used[layer_of(l, k, i)] = true;
    memset(d->n, 0, sizeof d->n); d->spans_n = 0;
    for (int k = 0; k < KINDS; k++) if (k != GLYPHS) room(d, k, n[k]);
    for (uint32_t layer = 0; layer < 256; layer++) {
        for (int o = 0; used[layer] && o < KINDS; o++) {
            const int k = order[o].kind; uint32_t first = d->n[k];
            for (uint32_t i = 0; i < n[k]; i++) {
                if (layer_of(l, k, i) != layer) continue;
                if (k == GLYPHS) { if ((uint64_t)l->runs[i].at + l->runs[i].n <= l->text_n) letters_of(d, &l->runs[i], l->text); continue; }
                // a picture has a texture of its own, and a soft box another pipeline than those it stands among
                if (k == PICTURES) span(d, P_PICTURE, d->n[k], 1, l->pictures[i].image);
                else if (k == QUADS && soft(&l->quads[i])) { span(d, P_QUAD, first, d->n[k] - first, 0); span(d, P_SOFT, d->n[k], 1, 0); first = d->n[k] + 1; }
                memcpy(d->items[k] + STRIDE[k] * d->n[k]++, (const uint8_t *)from[k] + STRIDE[k] * i, STRIDE[k]);
            }
            if (k != PICTURES) span(d, (uint32_t)order[o].pipe, first, d->n[k] - first, 0);
        }
    }
}

// How far down the screen a thing reaches, in points. Lines and triangles are few, and always taken along.
static bool near_to(const Draw *d, uint32_t pipe, uint32_t i, float y0, float y1) {
    float top, h, pad = 0;
    if (pipe == P_GLYPH) { const Glyph *g = (const Glyph *)d->items[GLYPHS] + i; top = g->pos[1] / d->scale; h = g->size[1] * g->share / d->scale; }
    else if (pipe == P_PICTURE) { const Picture *m = (const Picture *)d->items[PICTURES] + i; top = m->rect[1]; h = m->rect[3]; }
    else if (pipe == P_QUAD || pipe == P_SOFT) {
        const Box *q = (const Box *)d->items[QUADS] + i;
        top = q->rect[1]; h = q->rect[3]; if (q->kind == 0) pad = 2 + fabsf((float)q->shadow[0]) * 2.4f + fabsf((float)q->shadow[1]);
    } else return true;
    return top - pad < y1 && top + h + pad > y0;
}
// Whether a box hides all that was drawn before it from `y0` to `y1`.
static bool hides(const Draw *d, const Box *q, float y0, float y1) {
    return q->kind == 0 && q->flags & 2 && q->fill[3] >= 0.999f && q->rect[0] <= 0 && q->rect[0] + q->rect[2] >= d->w && q->rect[1] <= y0 && q->rect[1] + q->rect[3] >= y1;
}
// The draws before `upto` that show from `y0` to `y1`, each cut to those of its things that reach there: appended to `unders`.
static uint32_t beneath(Draw *d, uint32_t from, uint32_t upto, float y0, float y1) {
    uint32_t n = from;
    for (const Span *s = d->spans; s < d->spans + upto; s++) {
        uint32_t a = s->first, b = s->first + s->count;
        while (a < b && !near_to(d, s->pipe, a, y0, y1)) a++;
        while (b > a && !near_to(d, s->pipe, b - 1, y0, y1)) b--;
        if (s->pipe == P_QUAD) for (uint32_t i = b; i-- > a;) if (hides(d, (const Box *)d->items[QUADS] + i, y0, y1)) { a = i; n = from; break; }
        if (b > a) d->unders[n++] = (Span){ s->pipe, a, b - a, s->picture };
    }
    return n;
}

// Finds the frame's soft edges, and gives each its slot of the strip. Soft boxes of one band with one outer end are one edge; so are the panes of glass at the screen's foot.
static void soften(Draw *d, GpuFrame *f) {
    struct { float y0, y1, end; uint32_t band, upto; bool foot; } at[SLOTS];
    Slot slot[SLOTS] = { 0 }; const float ss = d->scale / 3; uint32_t n = 0, rows = 0, which[SLOTS * 4], where[SLOTS * 4], boxes = 0;
    for (uint32_t i = 0; i < d->spans_n; i++) {
        if (d->spans[i].pipe != P_SOFT) continue;
        Box *q = (Box *)d->items[QUADS] + d->spans[i].first;
        const bool pane = q->kind == 7, foot = pane || q->shadow[0] > 0.5f;
        const float end = pane || (foot && q->clip[0] <= 0) ? d->h : q->clip[0]; const uint32_t band = q->flags & ~3u;
        memcpy(q->clip, (float[4]){ end }, sizeof q->clip);
        uint32_t k = 0;
        while (k < n && !(at[k].band == band && at[k].foot == foot && at[k].end == end)) k++;
        if (k == SLOTS || boxes == SLOTS * 4 || q->rect[1] >= d->h || q->rect[1] + q->rect[3] <= 0) continue;  // none left, or not on the screen
        Slot *s = &slot[k];
        if (k == n) { n++; at[k].y0 = q->rect[1]; at[k].y1 = q->rect[1] + q->rect[3]; at[k].end = end; at[k].band = band; at[k].upto = i; at[k].foot = foot; d->edges[k] = (Edge){ 0 }; }
        at[k].y0 = fminf(at[k].y0, q->rect[1]); at[k].y1 = fmaxf(at[k].y1, q->rect[1] + q->rect[3]);
        which[boxes] = d->spans[i].first; where[boxes++] = k;
        if (pane) {
            const float x0 = q->rect[0], x1 = x0 + q->rect[2], top = d->h - q->rect[1], low = top - q->rect[3]; const bool first = s->bars[1] <= 0; float *b = s->bars;
            b[0] = first ? x0 : fminf(b[0], x0); b[1] = first ? x1 : fmaxf(b[1], x1); b[2] = first ? top : fmaxf(b[2], top); b[3] = first ? low : fminf(b[3], low);
            s->widen[3] = 1; s->ground[3] = q->shadow[2]; d->edges[k].hazy = true;
            continue;
        }
        for (int c = 0; c < 3; c++) { s->widen[c] = q->shadow[c + 1]; s->places[c] = q->radii[c]; s->ink[c] = q->border[c]; s->ground[c] = q->fill[c]; }
        s->widen[3] = fmaxf(s->widen[3], 0.65f);  // or the strip's own pixels would show
        d->edges[k].hazy |= s->ink[1] > 0;
    }
    if (!n) return;
    if (d->unders_room < n * d->spans_n) d->unders = realloc(d->unders, (d->unders_room = n * d->spans_n * 2) * sizeof *d->unders);
    uint32_t used = 0;
    for (uint32_t k = 0; k < n; k++) {
        // The strip's rows are the screen's own, three by three, wherever the edge stands, or what lies beneath would shimmer as it moves. Whole
        // rows of the haze, and as far past it as a blur reaches.
        Edge *e = &d->edges[k];
        const float lo = fmaxf(at[k].y0 - 14, 0), hi = fminf(at[k].y1 + 14, d->h); float from;
        if (at[k].foot && at[k].end >= d->h) { e->rows = ((uint32_t)ceilf((d->h - lo) * ss) + 7) & ~7u; from = d->h * ss - (float)e->rows; }
        else { const uint32_t r = (uint32_t)floorf(lo * ss) & ~7u; e->rows = ((uint32_t)ceilf(hi * ss) - r + 7) & ~7u; from = (float)r; }
        e->row = rows; rows += e->rows; e->top = (float)e->row - from;
        at[k].y0 = from / ss; at[k].y1 = (from + (float)e->rows) / ss;
        const uint32_t end = beneath(d, used, at[k].upto, at[k].y0, at[k].y1);
        e->under_n = end - used;
        // one that lies over another is made after it, and shows it
        for (uint32_t i = used; i < end; i++) if (d->unders[i].pipe == P_SOFT) for (uint32_t b = 0; b < boxes; b++)
            if (which[b] >= d->unders[i].first && which[b] < d->unders[i].first + d->unders[i].count && where[b] < k && d->edges[where[b]].round >= e->round) e->round = d->edges[where[b]].round + 1;
        if (e->round + 1 > f->rounds) f->rounds = e->round + 1;
        used = end;
    }
    used = 0;
    for (uint32_t k = 0; k < n; k++) { d->edges[k].under = d->unders + used; used += d->edges[k].under_n; }
    // It only grows, by the screen's two ends and four headings at a time, so nothing is made while a panel is dragged.
    if (rows > d->strip_h) d->strip_h = (rows + 511) & ~511u;
    const float sh = (float)d->strip_h, x = 1 / d->w, y = ss / sh;
    for (uint32_t k = 0; k < n; k++) {
        float *a = slot[k].at; const float way = at[k].foot ? -1 : 1, row = (float)d->edges[k].row;
        a[0] = row / sh; a[1] = (row + fminf((float)d->edges[k].rows, (d->h - at[k].y0) * ss)) / sh;  // past the screen's foot there is nothing
        a[3] = way * sh / ss; a[2] = way * (at[k].y0 - at[k].end) - a[0] * a[3];
    }
    for (uint32_t b = 0; b < boxes; b++) {
        Box *q = (Box *)d->items[QUADS] + which[b]; const uint32_t k = where[b]; const float row = (float)d->edges[k].row;
        q->clip[1] = at[k].foot ? (row + (float)d->edges[k].rows - 0.5f) / sh : -(row + 0.5f) / sh;  // past it another edge stands
        q->clip[2] = (row - at[k].y0 * ss) / sh; q->clip[3] = ss / sh;
    }
    f->edges = d->edges; f->edges_n = n; f->strip_w = (uint32_t)ceilf(d->w * ss * 0.5f) * 2; f->strip_h = d->strip_h;
    const float along[4][3] = { { x, y, 0 }, { x, y, 14 }, { x, 0, 0 }, { 0, y, 0 } };  // smaller; the haze, 14 points wide; along x; then y
    for (int i = 0; i < 4; i++) { f->blurs[i] = (Blur){ .along = { along[i][0], along[i][1] }, .sigma = along[i][2], .tall = sh / ss }; memcpy(f->blurs[i].slot, slot, sizeof slot); }
}

// The GPU was taken away, by the system or for good: another is opened, and all it held is given again but the pictures, which the host has
// (`draw_begun`).
static bool begin_again(Draw *d) {
    gpu_close(d->gpu);
    if (!(d->gpu = gpu_open(d->surface, STRIDE))) return false;  // asked again next frame
    d->begun++;
    draw_resize(d, d->w, d->h);
    pthread_mutex_lock(&d->mu); gpu_sheet(d->gpu, d->sheet, SHEET, 0, 0, SHEET, SHEET_H); d->sent_x = d->shelf_x; pthread_mutex_unlock(&d->mu);
    return true;
}

static bool frame_of(Draw *d, const DrawList *asked, bool again) {
    if (gpu_lost(d->gpu) && !begin_again(d)) return false;
    if (!(d->w * d->scale >= 1) || !(d->h * d->scale >= 1)) return false;
    // the page's ground is its first quad, whole and opaque: the screen is cleared to it instead
    DrawList l = *asked; GpuFrame f = { .screen = { d->w, d->h, d->scale, d->scale }, .strip = { d->w, d->h, d->scale / 3, d->scale } };
    const Box *q = l.quads;
    if (l.quads_n && q->kind == 0 && q->fill[3] >= 1 && q->rect[2] >= d->w && q->rect[3] >= d->h) {
        for (int c = 0; c < 3; c++) f.ground[c] = q->fill[c];
        l.quads++; l.quads_n--;
    }
    pthread_mutex_lock(&d->mu);
    d->full = false;
    if (++d->frame % SECOND == 0) for (int b = 0; b < BANDS; b++) d->bands[b].lately[d->frame / SECOND & 1] = 0;
    tidy(d); take(d);
    gather(d, &l); cut_missing(d);
    settle(d); d->told = d->forgot;
    pthread_mutex_unlock(&d->mu);
    soften(d, &f);
    for (int k = 0; k < KINDS; k++) { f.items[k] = d->items[k]; f.n[k] = d->n[k]; }
    f.spans = d->spans; f.spans_n = d->spans_n;
    return gpu_frame(d->gpu, &f) || (gpu_lost(d->gpu) && !again && frame_of(d, asked, true));  // it went just now: this frame, on another
}
bool draw_frame(Draw *d, const DrawList *list) { return frame_of(d, list, false); }
