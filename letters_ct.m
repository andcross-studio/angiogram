// Letters by Core Text: iOS and macOS, in the system's own San Francisco. The faces are one app's: 0 to 8 the system's (weights,
// 5 light, 7 the italic, 8 its small capitals), the rest files. Follows Blood's pkg/ui/mac/metal_mac.m (MIT, (c) 2026 Anomaly).
#include "letters.h"
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>

enum { FACES = 32, FONTS = 256 };
typedef struct { uint32_t key, used; CTFontRef ct; Font font; } Sized;
struct Letters {
    pthread_mutex_t mu; float scale;
    CTFontDescriptorRef files[FACES]; Sized sized[FONTS]; uint32_t n, clock;
    CGColorSpaceRef grey;
};

Letters *letters_open(float scale) {
    Letters *l = calloc(1, sizeof *l);
    pthread_mutex_init(&l->mu, NULL);
    l->scale = scale;
    l->grey = CGColorSpaceCreateDeviceGray();
    return l;
}
void letters_close(Letters *l) {
    for (uint32_t i = 0; i < l->n; i++) CFRelease(l->sized[i].ct);
    for (int i = 0; i < FACES; i++) if (l->files[i]) CFRelease(l->files[i]);
    CGColorSpaceRelease(l->grey);
    free(l);
}
bool letters_face(Letters *l, uint32_t face, const char *path) {
    NSArray *found = CFBridgingRelease(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(path)]));
    if (face >= FACES || !found.count) return false;
    l->files[face] = (CTFontDescriptorRef)CFBridgingRetain(found[0]);
    return true;
}

static CTFontRef changed(CTFontRef base, CGFloat pt, NSDictionary *attributes) {
    CTFontDescriptorRef want = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attributes);
    CTFontRef made = CTFontCreateCopyWithAttributes(base, pt, NULL, want);
    CFRelease(want); CFRelease(base);
    return made;
}
static CTFontRef face_at(Letters *l, uint32_t face, CGFloat pt) {
    if (face < FACES && l->files[face]) return CTFontCreateWithFontDescriptor(l->files[face], pt, NULL);
    CTFontRef f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, pt, NULL);
    const double weight = face == 1 || face == 8 ? 0.23 : face == 2 ? 0.30 : face == 3 ? 0.40 : face == 5 ? -0.40 : 0;
    if (weight != 0) f = changed(f, pt, @{ (id)kCTFontTraitsAttribute: @{ (id)kCTFontWeightTrait: @(weight) } });
    if (face == 7) {
        CTFontRef slanted = CTFontCreateCopyWithSymbolicTraits(f, pt, NULL, kCTFontTraitItalic, kCTFontTraitItalic);
        if (slanted) { CFRelease(f); f = slanted; }
    }
    if (face == 8) {  // small capitals, whichever case the text is in
        f = changed(f, pt, @{ (id)kCTFontFeatureSettingsAttribute: @[
            @{ (id)kCTFontFeatureTypeIdentifierKey: @37, (id)kCTFontFeatureSelectorIdentifierKey: @1 },
            @{ (id)kCTFontFeatureTypeIdentifierKey: @38, (id)kCTFontFeatureSelectorIdentifierKey: @1 } ] });
    }
    return changed(f, pt, @{ (id)kCTFontOpticalSizeAttribute: @(pt) });
}
// The font's own number, whether it was asked for by face or came from Core Text for letters a face lacks.
// The longest unused makes room; its number is never given again, so nothing kept by it is taken for another's.
static uint32_t number(Letters *l, uint32_t key, CTFontRef made) {
    uint32_t at = 0;
    if (l->n < FONTS) at = l->n++;
    else { for (uint32_t i = 1; i < FONTS; i++) if (l->sized[i].used < l->sized[at].used) at = i; CFRelease(l->sized[at].ct); }
    const uint32_t id = l->sized[at].font.id ? l->sized[at].font.id + FONTS : at + 1;
    l->sized[at] = (Sized){ key, ++l->clock, made, { id, (float)CTFontGetAscent(made) * l->scale, (float)CTFontGetDescent(made) * l->scale } };
    return id;
}
// The font of this number, held until it's released; NULL when it has made room for another since.
static CTFontRef held(Letters *l, uint32_t font) {
    pthread_mutex_lock(&l->mu);
    Sized *s = font ? &l->sized[(font - 1) % FONTS] : NULL;
    CTFontRef f = s && s->font.id == font ? CFRetain(s->ct) : NULL;
    pthread_mutex_unlock(&l->mu);
    return f;
}
Font letters_font(Letters *l, uint32_t face, uint32_t size_16) {
    const uint32_t key = (face + 1) << 16 | size_16;
    pthread_mutex_lock(&l->mu);
    uint32_t i = 0;
    while (i < l->n && l->sized[i].key != key) i++;
    if (i == l->n) @autoreleasepool { i = (number(l, key, face_at(l, face, (CGFloat)size_16 / 16)) - 1) % FONTS; }
    l->sized[i].used = ++l->clock;
    const Font f = l->sized[i].font;
    pthread_mutex_unlock(&l->mu);
    return f;
}

uint32_t letters_shape(Letters *l, uint32_t font, const uint8_t *text, size_t n, Letter *out, uint32_t most, float *width) {
    *width = 0;
    CTFontRef asked = held(l, font);
    if (!asked) return 0;
    uint32_t count = 0;
    @autoreleasepool {
        NSString *s = [[NSString alloc] initWithBytes:text length:n encoding:NSUTF8StringEncoding];
        if (!s) { CFRelease(asked); return 0; }
        NSAttributedString *a = [[NSAttributedString alloc] initWithString:s attributes:@{ (id)kCTFontAttributeName: (__bridge id)asked }];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)a);
        *width = (float)CTLineGetTypographicBounds(line, NULL, NULL, NULL) * l->scale;
        CFArrayRef runs = CTLineGetGlyphRuns(line);
        for (CFIndex r = 0; most && r < CFArrayGetCount(runs); r++) {
            CTRunRef run = CFArrayGetValueAtIndex(runs, r);
            CTFontRef used = CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
            uint32_t id = font;
            if (!CFEqual(used, asked)) {
                pthread_mutex_lock(&l->mu);
                id = 0;
                for (uint32_t i = 0; i < l->n && !id; i++) if (CFEqual(l->sized[i].ct, used)) id = l->sized[i].font.id;
                if (!id) id = number(l, 0, CFRetain(used));
                pthread_mutex_unlock(&l->mu);
            }
            const CFIndex have = CTRunGetGlyphCount(run);
            for (CFIndex i = 0; id && i < have && count < most; i++) {
                CGGlyph g; CGPoint p;
                CTRunGetGlyphs(run, CFRangeMake(i, 1), &g); CTRunGetPositions(run, CFRangeMake(i, 1), &p);
                out[count++] = (Letter){ id, g, (float)p.x * l->scale, -(float)p.y * l->scale };
            }
        }
        CFRelease(line);
    }
    CFRelease(asked);
    return count;
}

// Fonts may be drawn with from any thread, each into a bitmap of its own.
static void cut(Letters *l, Job *j) {
    CTFontRef f = held(l, j->font);
    if (!f) { j->cut = (Cut){ 0 }; return; }
    CGGlyph g = (CGGlyph)j->letter; const double sc = l->scale, by = j->quarter / 4.0;
    j->cut = (Cut){ 0 };
    const CGRect b = CTFontGetBoundingRectsForGlyphs(f, kCTFontOrientationHorizontal, &g, NULL, 1);
    const double x0 = floor(b.origin.x * sc + by) - 2, y0 = floor(b.origin.y * sc) - 2;
    const double w_ = ceil((b.origin.x + b.size.width) * sc + by) + 2 - x0, h_ = ceil((b.origin.y + b.size.height) * sc) + 2 - y0;
    if (!(b.size.width > 0) || !(w_ <= ROOM) || !(h_ <= ROOM)) { CFRelease(f); return; }
    const int w = (int)w_, h = (int)h_;
    memset(j->px, 0, (size_t)h * ROOM);
    CGContextRef ctx = CGBitmapContextCreate(j->px, (size_t)w, (size_t)h, 8, ROOM, l->grey, (CGBitmapInfo)kCGImageAlphaNone);
    CGContextSetAllowsFontSmoothing(ctx, false);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true); CGContextSetShouldSubpixelPositionFonts(ctx, true);
    CGContextSetGrayFillColor(ctx, 1, 1);
    CGContextScaleCTM(ctx, sc, sc);
    CTFontDrawGlyphs(f, &g, &(CGPoint){ (by - x0) / sc, -y0 / sc }, 1, ctx);
    CGContextRelease(ctx); CFRelease(f);
    int left = w, right = 0, top = h, foot = 0;  // the ink's own box, a clear pixel inside the edge
    for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) if (j->px[y * ROOM + x]) {
        if (x < left) left = x;
        if (x > right) right = x;
        if (y < top) top = y;
        foot = y;
    }
    if (!right) return;
    j->cut = (Cut){ (int16_t)((int)x0 + left), (int16_t)((int)y0 + h - top), (uint16_t)(right - left + 1), (uint16_t)(foot - top + 1) };
    j->ink = j->px + top * ROOM + left;
}
void letters_cut(Letters *l, Job *jobs, uint32_t n) {
    if (n < 4) { for (uint32_t i = 0; i < n; i++) cut(l, jobs + i); return; }  // waking a core costs about as much
    dispatch_apply(n, DISPATCH_APPLY_AUTO, ^(size_t i) { cut(l, jobs + i); });
}
