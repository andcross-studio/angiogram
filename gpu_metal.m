// Follows Blood's pkg/ui/mac/metal_mac.m (MIT, (c) 2026 Anomaly) in what NOTICE.md says.
// draw.wgsl on Metal itself, for iOS and macOS: its shaders are translated and compiled when the app is built (shaders/, examples/mac.sh),
// which wgpu can't take, so a launch compiles nothing. Slots as shaders/src/main.rs gives them.
#include "gpu.h"
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

enum { FRAMES = 3 };
extern void (*times_told)(unsigned long long frame, double us);  // the host's counters, as times.h's
extern unsigned long long times_frame;

struct Gpu {
    CAMetalLayer *layer; id<MTLDevice> device; id<MTLCommandQueue> queue; id<MTLRenderPipelineState> pipes[PIPES]; id<MTLSamplerState> linear;
    id<MTLBuffer> buffers[FRAMES][KINDS]; size_t stride[KINDS]; bool sized; dispatch_semaphore_t free; uint32_t at;
    id<MTLTexture> target, sheet, strips[STRIPS], page_encoded, edge_lit; uint32_t strip_w, strip_h;
    NSMutableDictionary<NSNumber *, id<MTLTexture>> *pictures;
};

static id<MTLTexture> texture(Gpu *g, uint32_t w, uint32_t h, MTLPixelFormat f, MTLTextureUsage usage, MTLStorageMode mode) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];
    d.usage = usage; d.storageMode = mode;
    return [g->device newTextureWithDescriptor:d];
}
// Compiled ahead, or, built without the Metal toolchain, from its source at launch: slowly.
static id<MTLLibrary> library(Gpu *g, NSString *name, NSError **e) {
    NSURL *built = [NSBundle.mainBundle URLForResource:name withExtension:@"metallib"];
    if (built) return [g->device newLibraryWithURL:built error:e];
    NSLog(@"draw: %@ compiled at launch", name);
    NSString *source = [NSString stringWithContentsOfURL:[NSBundle.mainBundle URLForResource:name withExtension:@"metal"] encoding:NSUTF8StringEncoding error:e];
    return source ? [g->device newLibraryWithSource:source options:nil error:e] : nil;
}
Gpu *gpu_open(void *surface, const size_t stride[KINDS]) {
    Gpu *g = calloc(1, sizeof *g);
    g->device = MTLCreateSystemDefaultDevice(); g->queue = [g->device newCommandQueue]; g->free = dispatch_semaphore_create(FRAMES);
    g->pictures = [NSMutableDictionary new];
    NSError *e = nil;
    id<MTLLibrary> screen = library(g, @"screen", &e), strip = screen ? library(g, @"strip", &e) : nil;
    for (int i = 0; strip && i < PIPES; i++) {
        const bool blurs = i >= P_SMALL; id<MTLLibrary> from = i >= P_QUAD_STRIP && !blurs ? strip : screen;
        MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [from newFunctionWithName:@(STAGES[i][0])]; d.fragmentFunction = [from newFunctionWithName:@(STAGES[i][1])];
        MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
        c.pixelFormat = blurs ? MTLPixelFormatBGRA8Unorm : MTLPixelFormatBGRA8Unorm_sRGB;
        c.blendingEnabled = !blurs;
        c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
        c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        if (i == P_MELT) d.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm;
        if (!(g->pipes[i] = [g->device newRenderPipelineStateWithDescriptor:d error:&e])) break;
    }
    if (!g->pipes[PIPES - 1]) { NSLog(@"draw: no pipelines: %@", e); free(g); return NULL; }
    MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
    s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear;
    g->linear = [g->device newSamplerStateWithDescriptor:s];
    memcpy(g->stride, stride, sizeof g->stride);
    g->sheet = texture(g, SHEET, SHEET_H, MTLPixelFormatR8Unorm, MTLTextureUsageShaderRead, MTLStorageModeShared);
    if (surface) {
        g->layer = (__bridge CAMetalLayer *)surface;
        g->layer.device = g->device; g->layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB; g->layer.framebufferOnly = YES; g->layer.maximumDrawableCount = FRAMES;
    }
    return g;
}
void gpu_idle(Gpu *g) {
    for (int i = 0; i < FRAMES; i++) dispatch_semaphore_wait(g->free, DISPATCH_TIME_FOREVER);
    for (int i = 0; i < FRAMES; i++) dispatch_semaphore_signal(g->free);
}
void gpu_close(Gpu *g) { if (!g) return; gpu_idle(g); *g = (Gpu){ 0 }; free(g); }
void gpu_resize(Gpu *g, uint32_t w, uint32_t h) {
    g->sized = w && h; g->target = nil;
    if (!g->sized) return;
    if (g->layer) g->layer.drawableSize = CGSizeMake(w, h);
    else g->target = texture(g, w, h, MTLPixelFormatBGRA8Unorm_sRGB, MTLTextureUsageRenderTarget, MTLStorageModeShared);
}
void gpu_sheet(Gpu *g, const uint8_t *px, uint32_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    [g->sheet replaceRegion:MTLRegionMake2D(x, y, w, h) mipmapLevel:0 withBytes:px bytesPerRow:stride];
}
bool gpu_picture(Gpu *g, uint32_t id_, const uint8_t *rgba, uint32_t w, uint32_t h) {
    id<MTLTexture> t = texture(g, w, h, MTLPixelFormatRGBA8Unorm_sRGB, MTLTextureUsageShaderRead, MTLStorageModeShared);
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:rgba bytesPerRow:w * 4];
    g->pictures[@(id_)] = t;
    return t != nil;
}

bool gpu_lost(const Gpu *g) { return !g; }  // Apple's own GPUs don't go; a frame it refuses in the background is only lost

static id<MTLRenderCommandEncoder> pass(Gpu *g, id<MTLCommandBuffer> cb, id<MTLTexture> to, id<MTLTexture> also, const float c[3], const Frame *u, bool keep) {
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor new];
    for (int i = 0; i < (also ? 2 : 1); i++) {
        MTLRenderPassColorAttachmentDescriptor *a = d.colorAttachments[i];
        a.texture = i ? also : to; a.loadAction = keep ? MTLLoadActionLoad : MTLLoadActionClear; a.storeAction = MTLStoreActionStore; a.clearColor = MTLClearColorMake(c[0], c[1], c[2], 1);
    }
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
    [e setVertexBytes:u length:sizeof *u atIndex:0]; [e setFragmentBytes:u length:sizeof *u atIndex:0];
    for (int k = 0; k < KINDS; k++) { [e setVertexBuffer:g->buffers[g->at][k] offset:0 atIndex:1 + k]; [e setFragmentBuffer:g->buffers[g->at][k] offset:0 atIndex:1 + k]; }
    [e setFragmentSamplerState:g->linear atIndex:0];
    return e;
}
static void draw_spans(Gpu *g, id<MTLRenderCommandEncoder> e, const Span *s, uint32_t n, bool strip) {
    static const uint32_t stand_in[] = { P_QUAD_STRIP, P_TRI, P_STROKE, P_GLYPH_STRIP, P_PICTURE_STRIP, P_SOFT };
    for (; n--; s++) {
        id<MTLTexture> t = s->pipe == P_PICTURE ? g->pictures[@(s->picture)] : s->pipe == P_SOFT ? g->strips[S_NEAR] : g->sheet;
        if (!t) continue;
        [e setRenderPipelineState:g->pipes[strip ? stand_in[s->pipe] : s->pipe]];
        [e setVertexTexture:t atIndex:0]; [e setFragmentTexture:t atIndex:0];
        if (s->pipe == P_SOFT) { [e setFragmentTexture:g->strips[S_HAZE] atIndex:1]; [e setFragmentTexture:g->edge_lit atIndex:2]; }
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:s->pipe == P_TRI ? 3 : 6 instanceCount:s->count baseInstance:s->first];
    }
}
static void soften(Gpu *g, id<MTLCommandBuffer> cb, const GpuFrame *f) {
    if (g->strip_w != f->strip_w || g->strip_h != f->strip_h) {
        g->strip_w = f->strip_w; g->strip_h = f->strip_h;
        for (int i = 0; i < STRIPS; i++) {
            const uint32_t by = i == S_SMALL || i == S_HAZE ? 8 : 1;
            g->strips[i] = texture(g, (f->strip_w + by - 1) / by, f->strip_h / by, i == S_PAGE ? MTLPixelFormatBGRA8Unorm_sRGB : MTLPixelFormatBGRA8Unorm,
                                   MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView, MTLStorageModePrivate);
        }
        // the page is drawn as light and worked on as encoded; the finished edge the other way about
        g->page_encoded = [g->strips[S_PAGE] newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
        g->edge_lit = [g->strips[S_EDGE] newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB];
    }
    for (uint32_t round = 0; round < f->rounds; round++) {
        id<MTLRenderCommandEncoder> e = pass(g, cb, g->strips[S_PAGE], nil, f->ground, &f->strip, round);
        bool hazy = false;
        for (const Edge *a = f->edges; a < f->edges + f->edges_n; a++) if (a->round == round) {
            [e setViewport:(MTLViewport){ 0, a->top, f->strip_w, f->strip.h * f->strip.scale, 0, 1 }];
            [e setScissorRect:(MTLScissorRect){ 0, a->row, f->strip_w, a->rows }];
            draw_spans(g, e, a->under, a->under_n, true);
            hazy |= a->hazy;
        }
        [e endEncoding];
        for (int i = hazy ? 0 : 2; i < 4; i++) {
            e = pass(g, cb, g->strips[BLUR_WRITES[i]], i == 3 ? g->strips[S_EDGE] : nil, f->ground, &f->strip, round);
            [e setRenderPipelineState:g->pipes[P_SMALL + i]];
            [e setVertexBytes:&f->blurs[i] length:sizeof(Blur) atIndex:6]; [e setFragmentBytes:&f->blurs[i] length:sizeof(Blur) atIndex:6];
            for (int t = 0; t < 2; t++) [e setFragmentTexture:BLUR_READS[i][t] == S_PAGE ? g->page_encoded : g->strips[BLUR_READS[i][t]] atIndex:t];
            for (uint32_t k = 0; k < f->edges_n; k++) if (f->edges[k].round == round) [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:1 baseInstance:k];
            [e endEncoding];
        }
    }
}

bool gpu_frame(Gpu *g, const GpuFrame *f) {
    if (!g->sized) return false;
    id<CAMetalDrawable> drawable = g->layer ? [g->layer nextDrawable] : nil;
    if (g->layer && !drawable) return false;
    dispatch_semaphore_t done = g->free;
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    g->at = (g->at + 1) % FRAMES;
    for (int k = 0; k < KINDS; k++) if (f->n[k] * g->stride[k] > g->buffers[g->at][k].length || !g->buffers[g->at][k])
        g->buffers[g->at][k] = [g->device newBufferWithLength:(f->n[k] * 3 / 2 + 512) * g->stride[k] options:MTLResourceStorageModeShared];
    for (int k = 0; k < KINDS; k++) memcpy(g->buffers[g->at][k].contents, f->items[k], f->n[k] * g->stride[k]);
    id<MTLCommandBuffer> cb = [g->queue commandBuffer];
    if (f->edges_n) soften(g, cb, f);
    id<MTLRenderCommandEncoder> e = pass(g, cb, g->layer ? drawable.texture : g->target, nil, f->ground, &f->screen, false);
    draw_spans(g, e, f->spans, f->spans_n, false);
    [e endEncoding];
    const unsigned long long frame = times_frame++;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) {
        dispatch_semaphore_signal(done);
        if (times_told) times_told(frame, (b.GPUEndTime - b.GPUStartTime) * 1e6);
    }];
    if (drawable) [cb presentDrawable:drawable];
    [cb commit];
    if (!drawable) [cb waitUntilCompleted];
    return true;
}
bool gpu_read(Gpu *g, uint8_t *rgba) {
    if (!g->target) return false;
    [g->target getBytes:rgba bytesPerRow:g->target.width * 4 fromRegion:MTLRegionMake2D(0, 0, g->target.width, g->target.height) mipmapLevel:0];
    for (size_t i = 0; i < g->target.width * g->target.height; i++) { uint8_t b = rgba[i * 4]; rgba[i * 4] = rgba[i * 4 + 2]; rgba[i * 4 + 2] = b; }
    return true;
}
