// Follows Blood's pkg/ui/linux/wgpu_linux.c (MIT, (c) 2026 Anomaly) in what NOTICE.md says.
// draw.wgsl over the WebGPU C API: wgpu-native on a device.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE  // memmem
#endif
#include "gpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

static const char WGSL[] = {
#embed "draw.wgsl"
    , 0
};
enum { MOST_PICTURES = 64 };
static const WGPUTextureFormat LIT = WGPUTextureFormat_BGRA8UnormSrgb, PLAIN = WGPUTextureFormat_BGRA8Unorm;

struct Gpu {
    WGPUInstance instance; WGPUSurface surface; WGPUAdapter adapter; WGPUDevice device; WGPUQueue queue;
    uint32_t w, h, room[KINDS]; size_t stride[KINDS]; bool lost, configured;
    WGPUBindGroupLayout groups[2]; WGPURenderPipeline pipes[PIPES];
    WGPUBuffer frames, blurs, buffers[KINDS];
    WGPUSampler linear; WGPUBindGroup screen, strip;             // group 0 for each scale
    WGPUTexture target, sheet, strips[STRIPS], page_read, edge_read; WGPUTextureView target_view, sheet_view, strip_draw, strip_views[STRIPS];
    WGPUBindGroup sheet_group, soft_group, strip_groups[4]; uint32_t strip_w, strip_h;
    struct { uint32_t id; WGPUTexture tex; WGPUBindGroup group; } pictures[MOST_PICTURES]; uint32_t pictures_n;
};

static WGPUStringView sv(const char *s) { return (WGPUStringView){ s, WGPU_STRLEN }; }
static void on_adapter(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *to, void *b) {
    (void)b; if (st == WGPURequestAdapterStatus_Success) *(WGPUAdapter *)to = a; else fprintf(stderr, "gpu: no GPU: %.*s\n", (int)m.length, m.data);
}
static void on_device(WGPURequestDeviceStatus st, WGPUDevice v, WGPUStringView m, void *to, void *b) {
    (void)b; if (st == WGPURequestDeviceStatus_Success) *(WGPUDevice *)to = v; else fprintf(stderr, "gpu: no device: %.*s\n", (int)m.length, m.data);
}
static void on_lost(WGPUDevice const *v, WGPUDeviceLostReason r, WGPUStringView m, void *lost, void *b) {
    (void)v; (void)b; *(bool *)lost = true;
    if (r != WGPUDeviceLostReason_Destroyed) fprintf(stderr, "gpu: lost: %.*s\n", (int)m.length, m.data);
}
static void on_error(WGPUDevice const *v, WGPUErrorType t, WGPUStringView m, void *a, void *b) {
    (void)v; (void)b;
    // a GPU taken away is known first by what is written to it
    if (m.data && memmem(m.data, m.length, "device is lost", 14)) { *(bool *)a = true; return; }
    fprintf(stderr, "gpu: error %d: %.*s\n", (int)t, (int)m.length, m.data);
}

static WGPUTexture texture(Gpu *d, uint32_t w, uint32_t h, WGPUTextureFormat f, WGPUTextureUsage usage) {
    return wgpuDeviceCreateTexture(d->device, &(WGPUTextureDescriptor){ .usage = usage, .dimension = WGPUTextureDimension_2D, .size = { w, h, 1 },
        .format = f, .mipLevelCount = 1, .sampleCount = 1 });
}
static WGPUTextureView view(WGPUTexture t, WGPUTextureFormat f) {
    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    vd.format = f;
    return wgpuTextureCreateView(t, &vd);
}
static WGPUBuffer buffer(Gpu *d, WGPUBufferUsage usage, uint64_t size) {
    return wgpuDeviceCreateBuffer(d->device, &(WGPUBufferDescriptor){ .usage = usage | WGPUBufferUsage_CopyDst, .size = size });
}
// Group 1: what a pass reads. A pass that reads less names the same one again.
static WGPUBindGroup reads(Gpu *d, WGPUTextureView tex, WGPUTextureView haze, WGPUTextureView edge, uint32_t blur) {
    WGPUBindGroupEntry e[4] = { { .binding = 0, .textureView = tex }, { .binding = 1, .textureView = haze }, { .binding = 2, .textureView = edge },
                                { .binding = 3, .buffer = d->blurs, .offset = blur * 1024, .size = sizeof(Blur) } };
    return wgpuDeviceCreateBindGroup(d->device, &(WGPUBindGroupDescriptor){ .layout = d->groups[1], .entryCount = 4, .entries = e });
}
static WGPUBindGroup frame_group(Gpu *d, uint32_t which) {
    WGPUBindGroupEntry e[7] = { { .binding = 0, .buffer = d->frames, .offset = which * 256, .size = sizeof(Frame) }, { .binding = 6, .sampler = d->linear } };
    for (uint32_t k = 0; k < KINDS; k++) e[2 + k] = (WGPUBindGroupEntry){ .binding = 1 + k, .buffer = d->buffers[k], .size = d->room[k] * d->stride[k] };
    return wgpuDeviceCreateBindGroup(d->device, &(WGPUBindGroupDescriptor){ .layout = d->groups[0], .entryCount = 7, .entries = e });
}

// Room for this many of each: made anew, and larger, when a frame has more than any before.
static void ensure(Gpu *d, const uint32_t n[KINDS]) {
    bool grew = false;
    for (int k = 0; k < KINDS; k++) if (n[k] > d->room[k] || !d->room[k]) {
        if (d->buffers[k]) wgpuBufferRelease(d->buffers[k]);
        d->room[k] = n[k] * 3 / 2 + 512; grew = true;
        d->buffers[k] = buffer(d, WGPUBufferUsage_Storage, d->room[k] * d->stride[k]);
    }
    if (!grew) return;
    if (d->screen) { wgpuBindGroupRelease(d->screen); wgpuBindGroupRelease(d->strip); }
    d->screen = frame_group(d, 0); d->strip = frame_group(d, 1);
}

static bool pipelines(Gpu *d) {
    WGPUShaderSourceWGSL src = { .chain = { .sType = WGPUSType_ShaderSourceWGSL }, .code = sv(WGSL) };
    WGPUShaderModule m = wgpuDeviceCreateShaderModule(d->device, &(WGPUShaderModuleDescriptor){ .nextInChain = &src.chain });
    if (!m) return false;
    const WGPUShaderStage both = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    WGPUBindGroupLayoutEntry e[7] = { 0 };
    for (uint32_t b = 0; b < 7; b++) {
        e[b].binding = b; e[b].visibility = both;
        if (b < 6) e[b].buffer.type = b ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Uniform; else e[b].sampler.type = WGPUSamplerBindingType_Filtering;
    }
    d->groups[0] = wgpuDeviceCreateBindGroupLayout(d->device, &(WGPUBindGroupLayoutDescriptor){ .entryCount = 7, .entries = e });
    memset(e, 0, sizeof e);
    for (uint32_t b = 0; b < 4; b++) {
        e[b].binding = b; e[b].visibility = both;
        if (b < 3) { e[b].texture.sampleType = WGPUTextureSampleType_Float; e[b].texture.viewDimension = WGPUTextureViewDimension_2D; } else e[b].buffer.type = WGPUBufferBindingType_Uniform;
    }
    d->groups[1] = wgpuDeviceCreateBindGroupLayout(d->device, &(WGPUBindGroupLayoutDescriptor){ .entryCount = 4, .entries = e });
    WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(d->device, &(WGPUPipelineLayoutDescriptor){ .bindGroupLayoutCount = 2, .bindGroupLayouts = d->groups });
    const WGPUBlendComponent over = { WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha };
    const WGPUBlendState blend = { over, over };
    const WGPUConstantEntry strip = { .key = sv("STRIP"), .value = 1 };
    bool ok = true;
    for (int i = 0; i < PIPES; i++) {
        bool blurs = i >= P_SMALL; uint32_t consts = i >= P_QUAD_STRIP && !blurs;
        WGPUColorTargetState t = { .format = blurs ? PLAIN : LIT, .blend = blurs ? NULL : &blend, .writeMask = WGPUColorWriteMask_All };
        WGPUColorTargetState two[2] = { t, t };
        WGPUFragmentState f = { .module = m, .entryPoint = sv(STAGES[i][1]), .constantCount = consts, .constants = &strip, .targetCount = i == P_MELT ? 2 : 1, .targets = two };
        d->pipes[i] = wgpuDeviceCreateRenderPipeline(d->device, &(WGPURenderPipelineDescriptor){ .layout = layout,
            .vertex = { .module = m, .entryPoint = sv(STAGES[i][0]), .constantCount = consts, .constants = &strip },
            .primitive = { .topology = WGPUPrimitiveTopology_TriangleList }, .multisample = { .count = 1, .mask = ~0u }, .fragment = &f });
        ok = ok && d->pipes[i];
    }
    wgpuPipelineLayoutRelease(layout); wgpuShaderModuleRelease(m);
    return ok;
}

Gpu *gpu_open(void *surface, const size_t stride[KINDS]) {
    Gpu *d = calloc(1, sizeof *d);
    d->instance = wgpuCreateInstance(NULL);
#ifdef __APPLE__
    WGPUSurfaceSourceMetalLayer layer = { .chain = { .sType = WGPUSType_SurfaceSourceMetalLayer }, .layer = surface };
    if (surface) d->surface = wgpuInstanceCreateSurface(d->instance, &(WGPUSurfaceDescriptor){ .nextInChain = &layer.chain });
#else
    (void)surface;
#endif
    // wgpu-native answers both before it returns
    wgpuInstanceRequestAdapter(d->instance, &(WGPURequestAdapterOptions){ .compatibleSurface = d->surface, .powerPreference = WGPUPowerPreference_LowPower },
        (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowSpontaneous, .callback = on_adapter, .userdata1 = &d->adapter });
    WGPUDeviceDescriptor want = WGPU_DEVICE_DESCRIPTOR_INIT;
    want.uncapturedErrorCallbackInfo.callback = on_error; want.uncapturedErrorCallbackInfo.userdata1 = &d->lost;
    want.deviceLostCallbackInfo = (WGPUDeviceLostCallbackInfo){ .mode = WGPUCallbackMode_AllowSpontaneous, .callback = on_lost, .userdata1 = &d->lost };
    if (d->adapter) wgpuAdapterRequestDevice(d->adapter, &want, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowSpontaneous, .callback = on_device, .userdata1 = &d->device });
    if (!d->device) { gpu_close(d); return NULL; }
    d->queue = wgpuDeviceGetQueue(d->device);
    if (!pipelines(d)) { gpu_close(d); return NULL; }

    d->frames = buffer(d, WGPUBufferUsage_Uniform, 512); d->blurs = buffer(d, WGPUBufferUsage_Uniform, 4096);
    memcpy(d->stride, stride, sizeof d->stride);
    d->linear = wgpuDeviceCreateSampler(d->device, &(WGPUSamplerDescriptor){ .addressModeU = WGPUAddressMode_ClampToEdge, .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge, .magFilter = WGPUFilterMode_Linear, .minFilter = WGPUFilterMode_Linear, .mipmapFilter = WGPUMipmapFilterMode_Nearest, .lodMaxClamp = 32, .maxAnisotropy = 1 });
    ensure(d, (const uint32_t[KINDS]){ 0 });
    d->sheet = texture(d, SHEET, SHEET_H, WGPUTextureFormat_R8Unorm, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    d->sheet_view = view(d->sheet, WGPUTextureFormat_R8Unorm);
    d->sheet_group = reads(d, d->sheet_view, d->sheet_view, d->sheet_view, 0);
    return d;
}

void gpu_resize(Gpu *d, uint32_t w, uint32_t h) {
    d->w = w; d->h = h;
    if (d->target) { wgpuTextureViewRelease(d->target_view); wgpuTextureRelease(d->target); d->target = NULL; }
    d->configured = d->surface && w && h;
    if (!w || !h) return;
    if (d->surface) {
        WGPUSurfaceConfigurationExtras more = { .chain = { .sType = (WGPUSType)WGPUSType_SurfaceConfigurationExtras }, .desiredMaximumFrameLatency = 2 };
        wgpuSurfaceConfigure(d->surface, &(WGPUSurfaceConfiguration){ .nextInChain = &more.chain, .device = d->device, .format = LIT,
            .usage = WGPUTextureUsage_RenderAttachment, .width = w, .height = h, .alphaMode = WGPUCompositeAlphaMode_Opaque, .presentMode = WGPUPresentMode_Fifo });
        return;
    }
    d->target = texture(d, w, h, LIT, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
    d->target_view = view(d->target, LIT);
}
static void drop_strip(Gpu *d) {
    if (!d->strip_draw) return;
    for (int i = 0; i < STRIPS; i++) { wgpuTextureViewRelease(d->strip_views[i]); wgpuTextureRelease(d->strips[i]); }
    for (int i = 0; i < 4; i++) wgpuBindGroupRelease(d->strip_groups[i]);
    wgpuTextureRelease(d->page_read); wgpuTextureRelease(d->edge_read);
    wgpuTextureViewRelease(d->strip_draw); wgpuBindGroupRelease(d->soft_group);
    d->strip_draw = NULL;
}
void gpu_close(Gpu *d) {
    if (!d) return;
    drop_strip(d);
    // everything else made on the device goes with it
    if (d->queue) wgpuQueueRelease(d->queue);
    if (d->device) { wgpuDeviceDestroy(d->device); wgpuDeviceRelease(d->device); }
    if (d->adapter) wgpuAdapterRelease(d->adapter);
    if (d->surface) wgpuSurfaceRelease(d->surface);
    wgpuInstanceRelease(d->instance);
    free(d);
}
bool gpu_picture(Gpu *d, uint32_t id, const uint8_t *rgba, uint32_t w, uint32_t h) {
    uint32_t i = 0;
    while (i < d->pictures_n && d->pictures[i].id != id) i++;
    if (i == MOST_PICTURES) return false;
    if (i < d->pictures_n) { wgpuBindGroupRelease(d->pictures[i].group); wgpuTextureRelease(d->pictures[i].tex); } else d->pictures_n++;
    WGPUTexture t = texture(d, w, h, WGPUTextureFormat_RGBA8UnormSrgb, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    wgpuQueueWriteTexture(d->queue, &(WGPUTexelCopyTextureInfo){ .texture = t, .aspect = WGPUTextureAspect_All }, rgba, (size_t)w * h * 4,
        &(WGPUTexelCopyBufferLayout){ .bytesPerRow = w * 4, .rowsPerImage = h }, &(WGPUExtent3D){ w, h, 1 });
    WGPUTextureView v = view(t, WGPUTextureFormat_RGBA8UnormSrgb);
    d->pictures[i].id = id; d->pictures[i].tex = t; d->pictures[i].group = reads(d, v, v, v, 0);
    wgpuTextureViewRelease(v);
    return true;
}

void gpu_idle(Gpu *d) { (void)d; }  // a write waits its turn among the frames by itself
void gpu_sheet(Gpu *d, const uint8_t *px, uint32_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    wgpuQueueWriteTexture(d->queue, &(WGPUTexelCopyTextureInfo){ .texture = d->sheet, .origin = { x, y, 0 }, .aspect = WGPUTextureAspect_All }, px, (size_t)stride * h,
        &(WGPUTexelCopyBufferLayout){ .bytesPerRow = stride, .rowsPerImage = h }, &(WGPUExtent3D){ w, h, 1 });
}

// ---------- a frame ----------

bool gpu_lost(const Gpu *d) { return !d || d->lost; }

static WGPURenderPassEncoder pass(WGPUCommandEncoder e, WGPUTextureView to, WGPUTextureView also, const float c[3], bool keep) {
    WGPURenderPassColorAttachment a[2];
    for (int i = 0; i < 2; i++) a[i] = (WGPURenderPassColorAttachment){ .view = i ? also : to, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = keep ? WGPULoadOp_Load : WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store, .clearValue = { c[0], c[1], c[2], 1 } };
    return wgpuCommandEncoderBeginRenderPass(e, &(WGPURenderPassDescriptor){ .colorAttachmentCount = also ? 2 : 1, .colorAttachments = a });
}
static void end(WGPURenderPassEncoder p) { wgpuRenderPassEncoderEnd(p); wgpuRenderPassEncoderRelease(p); }

static void draw_spans(Gpu *d, WGPURenderPassEncoder p, const Span *s, uint32_t n, bool strip) {
    static const uint32_t stand_in[] = { P_QUAD_STRIP, P_TRI, P_STROKE, P_GLYPH_STRIP, P_PICTURE_STRIP, P_SOFT };
    wgpuRenderPassEncoderSetBindGroup(p, 0, strip ? d->strip : d->screen, 0, NULL);
    for (; n--; s++) {
        WGPUBindGroup reads = s->pipe == P_SOFT ? d->soft_group : d->sheet_group;
        if (s->pipe == P_PICTURE) {
            uint32_t i = 0;
            while (i < d->pictures_n && d->pictures[i].id != s->picture) i++;
            if (i == d->pictures_n) continue;
            reads = d->pictures[i].group;
        }
        wgpuRenderPassEncoderSetBindGroup(p, 1, reads, 0, NULL);
        wgpuRenderPassEncoderSetPipeline(p, d->pipes[strip ? stand_in[s->pipe] : s->pipe]);
        wgpuRenderPassEncoderDraw(p, s->pipe == P_TRI ? 3 : 6, s->count, 0, s->first);
    }
}

static void make_strip(Gpu *d, uint32_t w, uint32_t h) {
    if (d->strip_w == w && d->strip_h == h) return;
    drop_strip(d);
    for (int i = 0; i < STRIPS; i++) {
        const uint32_t by = i == S_SMALL || i == S_HAZE ? 8 : 1;
        const bool copied = i == S_PAGE || i == S_EDGE;
        d->strips[i] = texture(d, (w + by - 1) / by, h / by, i == S_PAGE ? LIT : PLAIN, WGPUTextureUsage_RenderAttachment | (copied ? WGPUTextureUsage_CopySrc : WGPUTextureUsage_TextureBinding));
        if (i != S_PAGE) d->strip_views[i] = view(d->strips[i], PLAIN);
    }
    // The page is drawn as light and worked on as encoded; the finished edge the other way about. A GPU need not let one texture be read as both, but
    // any can copy the one into the other, bit for bit.
    d->page_read = texture(d, w, h, PLAIN, WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding);
    d->edge_read = texture(d, w, h, LIT, WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding);
    d->strip_draw = view(d->strips[S_PAGE], LIT); d->strip_views[S_PAGE] = view(d->page_read, PLAIN);
    WGPUTextureView *v = d->strip_views, edge = view(d->edge_read, LIT);
    for (uint32_t i = 0; i < 4; i++) d->strip_groups[i] = reads(d, v[BLUR_READS[i][0]], v[BLUR_READS[i][1]], v[BLUR_READS[i][1]], i);
    d->soft_group = reads(d, v[S_NEAR], v[S_HAZE], edge, 0);
    wgpuTextureViewRelease(edge);
    d->strip_w = w; d->strip_h = h;
}
static void copy(Gpu *d, WGPUCommandEncoder e, WGPUTexture from, WGPUTexture to) {
    wgpuCommandEncoderCopyTextureToTexture(e, &(WGPUTexelCopyTextureInfo){ .texture = from, .aspect = WGPUTextureAspect_All }, &(WGPUTexelCopyTextureInfo){ .texture = to, .aspect = WGPUTextureAspect_All },
        &(WGPUExtent3D){ d->strip_w, d->strip_h, 1 });
}
static void soften(Gpu *d, WGPUCommandEncoder e, const GpuFrame *f) {
    make_strip(d, f->strip_w, f->strip_h);
    uint8_t all[4096] = { 0 };
    for (int i = 0; i < 4; i++) memcpy(all + i * 1024, &f->blurs[i], sizeof(Blur));
    wgpuQueueWriteBuffer(d->queue, d->blurs, 0, all, sizeof all);
    for (uint32_t round = 0; round < f->rounds; round++) {
        WGPURenderPassEncoder p = pass(e, d->strip_draw, NULL, f->ground, round);
        bool hazy = false;
        for (const Edge *a = f->edges; a < f->edges + f->edges_n; a++) if (a->round == round) {
            wgpuRenderPassEncoderSetViewport(p, 0, a->top, (float)f->strip_w, f->strip.h * f->strip.scale, 0, 1);
            wgpuRenderPassEncoderSetScissorRect(p, 0, a->row, f->strip_w, a->rows);
            draw_spans(d, p, a->under, a->under_n, true);
            hazy |= a->hazy;
        }
        end(p);
        copy(d, e, d->strips[S_PAGE], d->page_read);
        for (int i = hazy ? 0 : 2; i < 4; i++) {
            p = pass(e, d->strip_views[BLUR_WRITES[i]], i == 3 ? d->strip_views[S_EDGE] : NULL, f->ground, round);
            wgpuRenderPassEncoderSetPipeline(p, d->pipes[P_SMALL + i]);
            wgpuRenderPassEncoderSetBindGroup(p, 0, d->strip, 0, NULL);
            wgpuRenderPassEncoderSetBindGroup(p, 1, d->strip_groups[i], 0, NULL);
            for (uint32_t k = 0; k < f->edges_n; k++) if (f->edges[k].round == round) wgpuRenderPassEncoderDraw(p, 6, 1, 0, k);
            end(p);
        }
        copy(d, e, d->strips[S_EDGE], d->edge_read);
    }
}

bool gpu_frame(Gpu *d, const GpuFrame *f) {
    if (!d->target && !d->configured) return false;
    ensure(d, f->n);
    WGPUSurfaceTexture st = { 0 }; WGPUTextureView to = d->target_view;
    if (d->surface) {
        wgpuSurfaceGetCurrentTexture(d->surface, &st);
        const bool stale = st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || st.status == WGPUSurfaceGetCurrentTextureStatus_Lost;
        if (stale) gpu_resize(d, d->w, d->h);  // for the next frame
        if (!st.texture) return false;
        to = view(st.texture, LIT);
    }
    for (int k = 0; k < KINDS; k++) if (f->n[k]) wgpuQueueWriteBuffer(d->queue, d->buffers[k], 0, f->items[k], f->n[k] * d->stride[k]);
    uint8_t frames[512] = { 0 };
    memcpy(frames, &f->screen, sizeof(Frame)); memcpy(frames + 256, &f->strip, sizeof(Frame));
    wgpuQueueWriteBuffer(d->queue, d->frames, 0, frames, sizeof frames);
    // wgpu-native (v29) ends the process when work is handed to a GPU that has gone: this is as late as it can be told
    if (d->lost) {
        if (d->surface) { wgpuTextureViewRelease(to); wgpuTextureRelease(st.texture); }
        return false;
    }
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d->device, NULL);
    if (f->edges_n) soften(d, e, f);
    WGPURenderPassEncoder p = pass(e, to, NULL, f->ground, false);
    draw_spans(d, p, f->spans, f->spans_n, false);
    end(p);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    wgpuCommandEncoderRelease(e);
    wgpuQueueSubmit(d->queue, 1, &cb);
    wgpuCommandBufferRelease(cb);
    if (d->surface) { wgpuSurfacePresent(d->surface); wgpuTextureViewRelease(to); wgpuTextureRelease(st.texture); }
    wgpuDevicePoll(d->device, !d->surface, NULL);
    return true;
}

static void on_map(WGPUMapAsyncStatus st, WGPUStringView m, void *ok, void *b) { (void)m; (void)b; *(bool *)ok = st == WGPUMapAsyncStatus_Success; }
bool gpu_read(Gpu *d, uint8_t *rgba) {
    if (!d->target) return false;
    const uint32_t stride = (d->w * 4 + 255) & ~255u; const uint64_t size = (uint64_t)stride * d->h;
    WGPUBuffer b = buffer(d, WGPUBufferUsage_MapRead, size);
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d->device, NULL);
    wgpuCommandEncoderCopyTextureToBuffer(e, &(WGPUTexelCopyTextureInfo){ .texture = d->target, .aspect = WGPUTextureAspect_All },
        &(WGPUTexelCopyBufferInfo){ .layout = { .bytesPerRow = stride, .rowsPerImage = d->h }, .buffer = b }, &(WGPUExtent3D){ d->w, d->h, 1 });
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    wgpuQueueSubmit(d->queue, 1, &cb);
    bool ok = false;
    wgpuBufferMapAsync(b, WGPUMapMode_Read, 0, size, (WGPUBufferMapCallbackInfo){ .mode = WGPUCallbackMode_AllowSpontaneous, .callback = on_map, .userdata1 = &ok });
    wgpuDevicePoll(d->device, true, NULL);
    const uint8_t *px = ok ? wgpuBufferGetConstMappedRange(b, 0, size) : NULL;
    for (uint32_t y = 0; px && y < d->h; y++) for (uint32_t x = 0; x < d->w; x++) {
        const uint8_t *s = px + y * stride + x * 4; uint8_t *t = rgba + ((size_t)y * d->w + x) * 4;
        t[0] = s[2]; t[1] = s[1]; t[2] = s[0]; t[3] = s[3];
    }
    wgpuCommandBufferRelease(cb); wgpuCommandEncoderRelease(e); wgpuBufferRelease(b);
    return px != NULL;
}
