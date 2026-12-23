// Follows Blood's pkg/ui/linux/text_linux.c (MIT, (c) 2026 Anomaly) in what NOTICE.md says.
// Letters by HarfBuzz and FreeType: Linux today; Windows, Android and the web with a face of our own to ship.
#include "letters.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_TRUETYPE_TABLES_H
#include <hb-ft.h>
#include <hb.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { FACES = 32, FONTS = 96 };  // each an open face of its own, two megabytes of a large one
typedef struct { uint32_t key, used; FT_Face ft; hb_font_t *hb; bool caps; int32_t flags; Font font; } Sized;
struct Letters {
    pthread_mutex_t mu;  // a chapter is measured off the drawing thread
    FT_Library ft; hb_buffer_t *buf; float scale;
    char *paths[FACES]; Sized sized[FONTS]; uint32_t n, clock;
};

Letters *letters_open(float scale) {
    Letters *l = calloc(1, sizeof *l);
    pthread_mutex_init(&l->mu, NULL);
    l->scale = scale; l->buf = hb_buffer_create();
    if (FT_Init_FreeType(&l->ft)) { free(l); return NULL; }
    return l;
}
void letters_close(Letters *l) {
    for (uint32_t i = 0; i < l->n; i++) { hb_font_destroy(l->sized[i].hb); FT_Done_Face(l->sized[i].ft); }
    for (int i = 0; i < FACES; i++) free(l->paths[i]);
    hb_buffer_destroy(l->buf); FT_Done_FreeType(l->ft); free(l);
}
bool letters_face(Letters *l, uint32_t face, const char *path) {
    FT_Face probe;
    if (face >= FACES || FT_New_Face(l->ft, path, 0, &probe)) return false;
    FT_Done_Face(probe);
    free(l->paths[face]); l->paths[face] = strdup(path);
    return true;
}

// San Francisco, where this machine has it, set as iOS sets it: its optical size, its weight and its own tracking. One app's
// faces 0 to 8 are weights of it (7 the italic, 8 its small capitals).
static void as_ios(Letters *l, Sized *s, uint32_t face, float pt) {
    static const float weights[9] = { 400, 510, 590, 700, 400, 274.315f, 400, 400, 510 };
    FT_ULong trak = 0; FT_MM_Var *mm = NULL;
    if (face > 8 || FT_Load_Sfnt_Table(s->ft, FT_MAKE_TAG('t', 'r', 'a', 'k'), 0, NULL, &trak) || FT_Get_MM_Var(s->ft, &mm)) return;
    FT_Fixed at[8]; hb_variation_t vars[8]; uint32_t axes = mm->num_axis < 8 ? mm->num_axis : 8;
    for (uint32_t i = 0; i < axes; i++) {
        const FT_Var_Axis *a = &mm->axis[i];
        float v = a->tag == FT_MAKE_TAG('o', 'p', 's', 'z') ? pt : a->tag == FT_MAKE_TAG('w', 'g', 'h', 't') ? weights[face] : (float)a->def / 65536;
        v = fminf(fmaxf(v, (float)a->minimum / 65536), (float)a->maximum / 65536);
        at[i] = (FT_Fixed)lrintf(v * 65536);
        vars[i] = (hb_variation_t){ (hb_tag_t)a->tag, v };
    }
    FT_Set_Var_Design_Coordinates(s->ft, axes, at);
    FT_Done_MM_Var(l->ft, mm);
    s->flags = FT_LOAD_NO_HINTING; s->caps = face == 8;
    hb_ft_font_set_load_flags(s->hb, FT_LOAD_NO_HINTING);
    hb_ft_font_changed(s->hb);
    hb_font_set_variations(s->hb, vars, axes);
    hb_font_set_ptem(s->hb, pt);
}

static Font sized(Letters *l, uint32_t face, uint32_t size_16) {
    if (face >= FACES || !l->paths[face]) face = 0;
    uint32_t key = face << 16 | size_16;
    for (uint32_t i = 0; i < l->n; i++) if (l->sized[i].key == key) { l->sized[i].used = ++l->clock; return l->sized[i].font; }
    Sized s = { .key = key, .flags = FT_LOAD_TARGET_LIGHT };
    if (!l->paths[face] || FT_New_Face(l->ft, l->paths[face], 0, &s.ft)) return (Font){ 0 };
    FT_Set_Char_Size(s.ft, 0, (FT_F26Dot6)lrintf((float)size_16 * l->scale) * 4, 72, 72);
    s.hb = hb_ft_font_create_referenced(s.ft);
    as_ios(l, &s, face, (float)size_16 / 16);
    // the longest unused makes room; its number is never given again, so nothing kept by it is taken for another's
    uint32_t at = l->n < FONTS ? l->n++ : 0;
    if (l->n == FONTS && l->sized[at].hb) {
        for (uint32_t i = 1; i < FONTS; i++) if (l->sized[i].used < l->sized[at].used) at = i;
        hb_font_destroy(l->sized[at].hb); FT_Done_Face(l->sized[at].ft);
    }
    s.used = ++l->clock;
    s.font = (Font){ l->sized[at].font.id ? l->sized[at].font.id + FONTS : at + 1, (float)s.ft->size->metrics.ascender / 64, -(float)s.ft->size->metrics.descender / 64 };
    l->sized[at] = s;
    return s.font;
}
// The font of this number, unless it has made room for another since.
static Sized *of(Letters *l, uint32_t font) { Sized *s = font ? &l->sized[(font - 1) % FONTS] : NULL; return s && s->font.id == font ? s : NULL; }
Font letters_font(Letters *l, uint32_t face, uint32_t size_16) {
    pthread_mutex_lock(&l->mu); Font f = sized(l, face, size_16); pthread_mutex_unlock(&l->mu);
    return f;
}

static hb_codepoint_t scalar(const uint8_t *s) {
    return s[0] < 0x80 ? s[0] : s[0] < 0xE0 ? (s[0] & 31u) << 6 | (s[1] & 63) : s[0] < 0xF0 ? (s[0] & 15u) << 12 | (s[1] & 63u) << 6 | (s[2] & 63)
         : (s[0] & 7u) << 18 | (s[1] & 63u) << 12 | (s[2] & 63u) << 6 | (s[3] & 63);
}
uint32_t letters_shape(Letters *l, uint32_t font, const uint8_t *text, size_t n, Letter *out, uint32_t most, float *width) {
    static const hb_feature_t caps[2] = { { HB_TAG('s', 'm', 'c', 'p'), 1, 0, ~0u }, { HB_TAG('c', '2', 's', 'c'), 1, 0, ~0u } };
    pthread_mutex_lock(&l->mu);
    Sized *s = of(l, font);
    *width = 0;
    if (!s) { pthread_mutex_unlock(&l->mu); return 0; }
    hb_buffer_clear_contents(l->buf);
    hb_buffer_add_utf8(l->buf, (const char *)text, (int)n, 0, (int)n);
    hb_buffer_guess_segment_properties(l->buf);
    hb_shape(s->hb, l->buf, caps, s->caps ? 2 : 0);
    unsigned count;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(l->buf, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(l->buf, &count);
    float pen = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!info[i].codepoint) {  // the face lacks it: the first of the others that has it, on its own
            const hb_codepoint_t c = scalar(text + info[i].cluster);
            for (uint32_t face = 0; face < FACES; face++) {
                const Font other = l->paths[face] ? sized(l, face, s->key & 0xFFFF) : (Font){ 0 };
                const FT_Face ft = other.id ? of(l, other.id)->ft : NULL;
                const FT_UInt g = ft ? FT_Get_Char_Index(ft, c) : 0;
                if (!g || FT_Load_Glyph(ft, g, of(l, other.id)->flags)) continue;
                if (i < most) out[i] = (Letter){ other.id, g, pen, 0 };
                pen += (float)ft->glyph->advance.x / 64;
                goto next;
            }
        }
        if (i < most) out[i] = (Letter){ font, info[i].codepoint, pen + (float)pos[i].x_offset / 64, -(float)pos[i].y_offset / 64 };
        pen += (float)pos[i].x_advance / 64;
        next:;
    }
    pthread_mutex_unlock(&l->mu);
    *width = pen;
    return count < most ? count : most;
}

void letters_cut(Letters *l, Job *jobs, uint32_t n) {
    for (Job *j = jobs; j < jobs + n; j++) {
        j->cut = (Cut){ 0 };
        pthread_mutex_lock(&l->mu);  // a FreeType face is one thread's at a time, so these go one by one
        Sized *s = of(l, j->font);
        if (!s) { pthread_mutex_unlock(&l->mu); continue; }
        FT_Vector by = { (FT_Pos)j->quarter * 16, 0 };
        FT_Set_Transform(s->ft, NULL, &by);
        const bool ok = !FT_Load_Glyph(s->ft, j->letter, s->flags) && !FT_Render_Glyph(s->ft->glyph, FT_RENDER_MODE_NORMAL);
        FT_Set_Transform(s->ft, NULL, NULL);
        const FT_GlyphSlot g = s->ft->glyph;
        if (ok && g->bitmap.width <= ROOM - 2 && g->bitmap.rows <= ROOM - 2) {
            j->cut = (Cut){ (int16_t)g->bitmap_left, (int16_t)g->bitmap_top, (uint16_t)g->bitmap.width, (uint16_t)g->bitmap.rows };
            memset(j->px, 0, (size_t)(j->cut.h + 2) * ROOM);
            j->ink = j->px + ROOM + 1;
            for (uint32_t y = 0; y < j->cut.h; y++) memcpy(j->ink + y * ROOM, g->bitmap.buffer + (int)y * g->bitmap.pitch, j->cut.w);
        }
        pthread_mutex_unlock(&l->mu);
    }
}
