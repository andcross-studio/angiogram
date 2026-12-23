#define TIMES_C
#include "times.h"
#include <stdio.h>
#include <stdlib.h>
enum { RING = 8, PASSES = 8 };
static WGPUDevice device; static WGPUQuerySet set; static WGPUBuffer solved, back[RING]; static float period;
static _Atomic int busy[RING]; static unsigned long long whose[RING]; static uint32_t counts[RING], at, passes;
void (*times_told)(unsigned long long, double); void (*times_pass_told)(unsigned, unsigned, double); unsigned long long times_frame; double times_last;

static WGPURequestDeviceCallbackInfo theirs;
static void made(WGPURequestDeviceStatus st, WGPUDevice v, WGPUStringView m, void *a, void *b) {
    (void)a; (void)b;
    if (st == WGPURequestDeviceStatus_Success && wgpuDeviceHasFeature(v, WGPUFeatureName_TimestampQuery)) {
        device = v;
        WGPUQueue q = wgpuDeviceGetQueue(v); period = wgpuQueueGetTimestampPeriod(q); wgpuQueueRelease(q);
        set = wgpuDeviceCreateQuerySet(v, &(WGPUQuerySetDescriptor){ .type = WGPUQueryType_Timestamp, .count = PASSES * 2 });
        solved = wgpuDeviceCreateBuffer(v, &(WGPUBufferDescriptor){ .usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, .size = PASSES * 16 });
        for (int i = 0; i < RING; i++) back[i] = wgpuDeviceCreateBuffer(v, &(WGPUBufferDescriptor){ .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = PASSES * 16 });
    }
    theirs.callback(st, v, m, theirs.userdata1, theirs.userdata2);
}
WGPUFuture times_device(WGPUAdapter a, const WGPUDeviceDescriptor *d, WGPURequestDeviceCallbackInfo c) {
    static const WGPUFeatureName want = WGPUFeatureName_TimestampQuery;
    WGPUDeviceDescriptor with = *d;
    if (wgpuAdapterHasFeature(a, want)) { with.requiredFeatureCount = 1; with.requiredFeatures = &want; } else fprintf(stderr, "times: this GPU tells no times\n");
    set = NULL; at = passes = 0; times_frame = 0;
    for (int i = 0; i < RING; i++) busy[i] = 0;
    theirs = c; c.callback = made;
    return wgpuAdapterRequestDevice(a, &with, c);
}
void times_lose(void) { wgpuDeviceDestroy(device); set = NULL; passes = 0; }
WGPURenderPassEncoder times_pass(WGPUCommandEncoder e, const WGPURenderPassDescriptor *d) {
    WGPURenderPassDescriptor with = *d; WGPUPassTimestampWrites w = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    if (set && !busy[at] && passes < PASSES) { w.querySet = set; w.beginningOfPassWriteIndex = passes * 2; w.endOfPassWriteIndex = passes * 2 + 1; with.timestampWrites = &w; passes++; }
    return wgpuCommandEncoderBeginRenderPass(e, &with);
}
static void in(WGPUMapAsyncStatus st, WGPUStringView m, void *slot, void *b) {
    (void)m; (void)b;
    uint32_t i = (uint32_t)(size_t)slot;
    if (st == WGPUMapAsyncStatus_Success) {
        const uint64_t *t = wgpuBufferGetConstMappedRange(back[i], 0, PASSES * 16);
        uint64_t lo = ~0ull, hi = 0;
        for (uint32_t k = 0; k < counts[i]; k++) { if (t[2 * k] && t[2 * k] < lo) lo = t[2 * k]; if (t[2 * k + 1] > hi) hi = t[2 * k + 1]; }
        times_last = hi > lo ? (double)(hi - lo) * period / 1000 : 0;
        if (times_pass_told) for (uint32_t k = 0; k < counts[i]; k++) times_pass_told(k, counts[i], t[2 * k + 1] > t[2 * k] ? (double)(t[2 * k + 1] - t[2 * k]) * period / 1000 : 0);
        wgpuBufferUnmap(back[i]);
        if (times_told) times_told(whose[i], times_last);
    }
    busy[i] = 0;
}
void times_submit(WGPUQueue q, size_t n, const WGPUCommandBuffer *cb) {
    wgpuQueueSubmit(q, n, cb);
    if (!passes) return;
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(device, NULL);
    wgpuCommandEncoderResolveQuerySet(e, set, 0, passes * 2, solved, 0);
    wgpuCommandEncoderCopyBufferToBuffer(e, solved, 0, back[at], 0, passes * 16);
    WGPUCommandBuffer c = wgpuCommandEncoderFinish(e, NULL);
    wgpuQueueSubmit(q, 1, &c);
    wgpuCommandBufferRelease(c); wgpuCommandEncoderRelease(e);
    busy[at] = 1; counts[at] = passes; whose[at] = times_frame++;
    wgpuBufferMapAsync(back[at], WGPUMapMode_Read, 0, PASSES * 16, (WGPUBufferMapCallbackInfo){ .mode = WGPUCallbackMode_AllowSpontaneous, .callback = in, .userdata1 = (void *)(size_t)at });
    at = (at + 1) % RING; passes = 0;
}
