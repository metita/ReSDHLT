#ifndef GPU_GATHER_H__
#define GPU_GATHER_H__

#if _MSC_VER >= 1000
#pragma once
#endif

#include "cmdlib.h"
#include "mathlib.h"

// -gpu: run the direct lighting gather as a Vulkan compute dispatch instead of
// on the CPU. Everything outside the gather itself - sample placement, the
// lmcache blur, bounces, the final blend - is the untouched CPU code.
//
// BuildFacelights runs twice. The collect pass records every GatherSampleLight
// call it would make as a work item and throws the face's side effects away;
// the GPU then evaluates all of them at once; the consume pass replays the
// same code path and feeds each call its stored result through the same
// coring/style-slot tail the CPU gather ends with.
//
// Anything the kernel does not implement - opaque entities, studio shadows,
// more distinct light styles than it has slots, a BSP deeper than its trace
// stack - makes GpuGatherRun() decline, and RAD runs the CPU path unchanged.

extern bool     g_gpu;                                     // -gpu was given
extern bool     g_gpu_auto;                                // choose CPU for small workloads
extern bool     g_gpu_gather;                              // direct-light phase enabled
extern bool     g_gpu_transfers;                           // sparse form-factor phase enabled
extern int      g_gpu_adapter;                             // -gpuadapter, -1 = automatic
extern int      g_gpu_duty;                                // target active time, 1..100 percent

// 0 = the GPU path is not running, 1 = collect pass, 2 = consume pass.
extern int      g_gpu_phase;

// False selects the tiled CPU gather. In automatic mode Vulkan can still
// compute AO concurrently, using the CPU pass's exact sample positions.
extern bool     GpuBuildFacelights();
#ifdef SDHLT_GPU
// A small patch matrix rarely pays for staging all its ray endpoints.
// Keep a gather-only request out of the visibility and transfer phases.
inline bool GpuTracePatchVisibility(unsigned patches)
{
    return g_gpu && g_gpu_transfers &&
        (!g_gpu_auto || patches >= (g_gpu_duty <= 50 ? 16384u : 4096u));
}

inline size_t GpuVisibilityBatch()
{
    return g_gpu_duty < 100 ? 32768 : 131072;
}

struct HybridAOJob;
extern int      GpuHybridAOMode();
extern HybridAOJob *GpuHybridAOBeginFace(int capacity);
extern void     GpuHybridAOAppend(HybridAOJob *job, int cell, const vec3_t pos, const vec3_t normal);
extern bool     GpuHybridAOModels();
extern bool     GpuHybridAOModelsOnly();
extern bool     GpuHybridAOSplit();
extern void     GpuHybridAOSubmit(HybridAOJob *job, size_t host_samples);
extern void     GpuHybridAOCollect(HybridAOJob *job, vec_t *alphas);
extern void     GpuHybridAOStart();
extern bool     GpuHybridAOEnd();
#endif
extern void     GpuGatherBeginFace(int facenum);
extern void     GpuGatherResetFace(int facenum);
extern void     GpuGatherIntercept(const vec3_t pos, const byte* const pvs, const vec3_t normal,
                                   vec3_t* sample, byte* styles, int step, int miptex,
                                   int texlightgap_surfacenum);
// Drops the next stored result for the current face into a sample/styles pair,
// through the same coring and style-slot tail the CPU gather ends with.
extern void     GpuGatherApply(vec3_t* sample, byte* styles);
extern bool     GpuGatherApplyAO(vec_t* alpha_out, int backstep = 1);
extern const char* GpuDeviceDescription();

// Provided by lightmap.cpp, which owns the state the marshaller needs.
struct directlight_s;
extern struct directlight_s* RadGpuDirectLights(int leafnum);
extern void     RadGpuResetFace(int facenum);
extern void     RadGpuTexToWorld(int surfacenum, vec3_t textoworld[2]);
extern void     RadGpuPCFPlane(int face, float *out);
extern float    RadGpuPCFNear(const vec3_t pos, const vec3_t target, int face);
extern bool     RadGpuSampleMayReachSky(const byte* const pvs);
extern void     RadGpuResolveStudioItem(const vec3_t pos, const byte* const pvs, const vec3_t normal,
                                        int step, int miptex, int face,
                                        vec3_t* sample_out, byte* styles_out);
extern vec_t    RadGpuComputeAO_CPU(const vec3_t spot, const vec3_t normal);

// The two halves of BuildFacelights, so the expensive first one runs once.
extern bool     RadGpuFaceBegin(int facenum, void* state);
extern bool     RadGpuFaceBeginAdaptive(int facenum, void* state);
extern void     RadGpuFaceRefineAdaptive(int facenum, void* state);
extern void     RadGpuFaceEnd(int facenum, void* state);
extern void     RadGpuFaceAbandon(void* state);
extern size_t   RadGpuFaceStateSize();
extern size_t   RadGpuFaceStateBytes(void* state);

// Provided by trace.cpp: the tnodes, in the flat layout the kernel expects.
typedef struct
{
    float           normal[3];
    float           dist;
    int             type;
    int             children[2];
    int             pad;
}
gputnode_t;

extern int      ExportTnodes(gputnode_t* out, int max);

#endif // GPU_GATHER_H__
