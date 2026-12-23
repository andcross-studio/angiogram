// Measuring only: force-included (`-include times.h`) into any renderer that speaks the WebGPU C API, it times each frame on the GPU,
// from its first pass's start to its last one's end. Both draw.c and Blood's wgpu_linux.c are measured by this same code.
#pragma once
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#ifdef __cplusplus
extern "C" {
#endif
WGPUFuture times_device(WGPUAdapter a, const WGPUDeviceDescriptor *d, WGPURequestDeviceCallbackInfo c);
WGPURenderPassEncoder times_pass(WGPUCommandEncoder e, const WGPURenderPassDescriptor *d);
void times_submit(WGPUQueue q, size_t n, const WGPUCommandBuffer *cb);
void times_lose(void);  // takes the GPU away, as a system may
extern void (*times_told)(unsigned long long frame, double us);  // called when a frame's time is in, some frames later
extern unsigned long long times_frame;                            // the next frame to be submitted
extern void (*times_pass_told)(unsigned pass, unsigned passes, double us);  // each pass of it, in the order they were begun
extern double times_last;                                         // the last one in, us
#ifdef __cplusplus
}
#endif
#ifndef TIMES_C
#define wgpuAdapterRequestDevice times_device
#define wgpuCommandEncoderBeginRenderPass times_pass
#define wgpuQueueSubmit times_submit
#endif
