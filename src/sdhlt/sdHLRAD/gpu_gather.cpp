#include "qrad.h"
#include "gpu_gather.h"

bool            g_gpu = false;
bool            g_gpu_auto = false;
bool            g_gpu_gather = false;
bool            g_gpu_transfers = false;
int             g_gpu_adapter = -1;
int             g_gpu_phase = 0;

#ifdef SDHLT_GPU

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <utility>
#include <vector>

#include "gpu/gpu.h"
#include "gpu/gui_pause.h"

namespace
{
    // The upper clamp, and the size the resident chunk buffers are cut to; the
    // dispatch loop steers the live chunk somewhere below this.
    const size_t GATHER_CHUNK_ITEMS = 65536;

    // A work item's cost scales with how many emitters the kernel walks for
    // it, so a fixed item count says nothing about how long a dispatch runs: a
    // map carrying 16k texlight emitters can spend many seconds in one, and
    // Windows resets the device after about two. Measure each dispatch and
    // steer the next one at a target instead. The target is deliberately far
    // under that window - the spread around the average is wide and only the
    // peak matters. An extra dispatch costs microseconds of submit overhead,
    // while one overshoot loses the whole gather to the CPU fallback.
    const double GATHER_TARGET_SECONDS = 0.35;
    const double GATHER_CEILING_SECONDS = 0.70;
    const size_t GATHER_CHUNK_MIN = 256;
    const size_t GATHER_CHUNK_START = 2048;
    const size_t GPU_AUTO_GATHER_LIGHTS = 400;
    const size_t GPU_AUTO_SKY_RAYS = 64;

    // Only the compiler's process is affected. Queue priority inside a single
    // Vulkan device does not give the desktop priority over that device.
    void ConfigureDesktopPriority ()
    {
#ifdef _WIN32
        if (!g_gpu_responsiveness) return;
        HMODULE gdi = LoadLibraryW (L"gdi32.dll");
        if (!gdi) return;
        // D3DKMT_SCHEDULINGPRIORITYCLASS (d3dkmthk.h is optional).
        using SetClass = LONG (WINAPI *)(HANDLE, int);
        auto set_class = reinterpret_cast<SetClass> (GetProcAddress (gdi, "D3DKMTSetProcessSchedulingPriorityClass"));
        const int idle = 0, below_normal = 1;
        const int requested = g_gpu_responsiveness == 2 ? idle : below_normal;
        const bool applied = set_class && set_class (GetCurrentProcess (), requested) >= 0;
        Log ("  Windows GPU priority: %s\n", !applied ? "driver default" :
             (requested == idle ? "idle" : "below normal"));
        FreeLibrary (gdi);
#endif
    }

    // This is a latency target, not a fixed item cap. Some maps take longer
    // even for one workgroup. Never drop rays, lights or samples to meet it.
    double DesktopTarget ()
    {
        if (!g_gpu_responsiveness) return GATHER_TARGET_SECONDS;
        if (g_gpu_responsiveness == 2) return 0.025;
#ifdef _WIN32
        LASTINPUTINFO input = {sizeof (LASTINPUTINFO), 0};
        if (GetLastInputInfo (&input))
        {
            DWORD idle = GetTickCount () - input.dwTime;
            if (idle >= 8000) return GATHER_TARGET_SECONDS;
            if (idle >= 2500) return 0.240;
        }
#endif
        return 0.120;
    }

    struct DispatchStats
    {
        size_t histogram[1001] = {};
        size_t interactive = 0;
        double previous_target = 0;
        void record (double elapsed, double target)
        {
            const size_t ms = size_t (elapsed * 1000 + 0.5);
            ++histogram[ms < 1000 ? ms : 1000];
            if (target < GATHER_TARGET_SECONDS) ++interactive;
        }
        size_t percentile (size_t count, size_t percent) const
        {
            size_t n = (count * percent + 99) / 100;
            for (size_t i = 0; i < 1000; ++i)
            {
                if (histogram[i] >= n) return i;
                n -= histogram[i];
            }
            return 1000;
        }
    };

    struct gpu_gather_data
    {
        // collect
        std::vector< std::vector< rad::gpu::work_item_gpu > > face_items;
        std::vector< std::vector< int > > face_miptex;
        std::vector< std::vector< byte > > pvs_rows;
        std::map< std::string, int > row_lookup;
        std::mutex row_mutex;
        size_t rowbytes;
        bool ao_models = false;
        size_t ao_gpu_bsp = 0, ao_gpu_models = 0, ao_cpu = 0;

        // consume
        std::vector< rad::gpu::work_item_gpu > items;       // flat, face major
        std::vector< int > face_first;
        std::vector<byte> cached;
        std::vector< int > face_cursor;
        std::vector< rad::gpu::gather_result_gpu > results;
        int style_to_compact[ALLSTYLES];
        std::vector< int > compact_to_style;
        std::vector< int > ordered_styles;

        gpu_gather_data () : rowbytes (0)
        {
            for (int s = 0; s < ALLSTYLES; s++)
            {
                style_to_compact[s] = -1;
            }
        }
    };

    gpu_gather_data *g_data = NULL;

    // One chunk of faces on its way through collect, device and finish. Two
    // are alive at a time: the device works on one while the CPU collects the
    // next, which is why the items and results are not in g_data any more.
    struct gpu_chunk
    {
        int base;
        int count;
        std::vector< char > state;                          // facebuild_t per face
        std::vector< unsigned char > live;
        std::vector< rad::gpu::work_item_gpu > items;       // flat, face major
        std::vector< int > item_miptex;                     // miptex per item (for CPU studio fallback)
        std::vector< rad::gpu::gather_result_gpu > results;
        std::vector< float > ao_alphas;                     // -aoall: per-item AO alpha from GPU/CPU
        std::vector< std::vector< byte > > pvs_rows;
        std::vector< rad::gpu::near_pair > nearpairs;       // texlight pairs the kernel routed back
        std::vector< size_t > near_groups;                  // first pair of each item, plus the end
        std::vector< uint32_t > studio_items;               // items whose rays hit a studio model AABB
        size_t bytes;
        uint64_t direct_key = 0;
        std::vector<uint32_t> dirty;
        std::vector<std::pair<uint32_t, uint32_t>> direct_copies;
    };
    gpu_chunk *g_active_chunk = NULL;                       // the one ChunkCollect/ChunkFinish work on
    const gpu_chunk *g_apply_chunk = NULL;                  // the one GpuGatherApply reads
    std::vector< float > g_face_gap;                        // 6 or 18 floats per face, kept for the CPU resolver
    std::vector< directlight_t * > g_flatlights;            // same order as scene.lights

    thread_local int t_current_face = -1;

    // Consecutive lmcache points almost always share a PVS row - CalcLightmap
    // only decompresses one when the leaf changes - so remembering the last
    // one per thread turns a mutex and a std::string per gather call, a million
    // of them per map, into a memcmp that nearly always hits.
    thread_local std::vector< byte > t_last_pvs;
    thread_local int t_last_row = -1;
    thread_local int t_last_generation = -1;
    // The row table is rebuilt for every chunk, so a remembered index is only
    // good for the chunk it came from.
    int g_row_generation = 0;

    struct direct_light_stats
    {
        size_t total;
        size_t surface;
        size_t point_spot;
        size_t sky_rays;
    };

    direct_light_stats CountDirectLights ()
    {
        direct_light_stats stats = { 0, 0, 0, 0 };
        const int numleafs = 1 + g_dmodels[0].visleafs;
        for (int leaf = 0; leaf < numleafs; leaf++)
        {
            for (directlight_t *light = RadGpuDirectLights (leaf); light; light = light->next)
            {
                if (light->topatch)
                {
                    continue;
                }
                if (light->type == emit_skylight)
                {
                    const size_t rays = (light->numsunnormals > 1) ? (size_t)light->numsunnormals : 1;
                    stats.sky_rays += rays;
                    stats.total += rays;
                }
                else if (light->type == emit_surface)
                {
                    stats.surface++;
                    stats.total++;
                }
                else
                {
                    stats.point_spot++;
                    stats.total++;
                }
            }
        }
        return stats;
    }

    bool MarshalScene (rad::gpu::gather_scene &scene)
    {
        int tnodecount = ExportTnodes (NULL, 0);
        if (tnodecount <= 0)
        {
            return false;
        }
        // Same 32 byte layout, declared twice so that trace.cpp does not have
        // to know about the GPU backend and gpu.h does not have to know about
        // RAD. The assert is what keeps that honest.
        static_assert (sizeof (gputnode_t) == sizeof (rad::gpu::tnode_gpu),
                       "gputnode_t must match the kernel's Tnode layout");
        scene.tnodes.resize ((size_t)tnodecount);
        if (ExportTnodes ((gputnode_t *)&scene.tnodes[0], tnodecount) != tnodecount)
        {
            return false;
        }

        // The kernel walks the lights in the CPU's order: leaf index ascending,
        // then the leaf's list in order. Flatten in exactly that order and the
        // per-sample accumulation order - and so the result - is preserved.
        const int numleafs = 1 + g_dmodels[0].visleafs;
        int energy_index = 0;
        for (int i = 0; i < numleafs; i++)
        {
            directlight_t *l = RadGpuDirectLights (i);
            if (!l)
            {
                continue;
            }
            rad::gpu::lightleaf_gpu leaf;
            leaf.leafnum = i;
            leaf.firstlight = (int)scene.lights.size ();
            leaf.numlights = 0;
            leaf.pad = 0;
            for (; l; l = l->next)
            {
                if (l->style < 0 || l->style >= ALLSTYLES)
                {
                    return false;
                }
                if (g_data->style_to_compact[l->style] < 0)
                {
                    if ((int)g_data->compact_to_style.size () >= rad::gpu::max_compact_styles)
                    {
                        return false;                       // more distinct styles than the kernel handles
                    }
                    g_data->style_to_compact[l->style] = (int)g_data->compact_to_style.size ();
                    g_data->compact_to_style.push_back (l->style);
                }

                rad::gpu::light_gpu out;
                memset (&out, 0, sizeof (out));
                out.type = (int)l->type;
                out.compact_style = g_data->style_to_compact[l->style];
                out.topatch = l->topatch? 1: 0;
                // Store a dense dependency index in the unused ABI slot.
                // Texture emitters, sky and patch-only lights do not consume
                // bits. Keep the actual light list in its original order.
                out.pad0 = !g_adaptive_shadows && !l->topatch &&
                    (l->type == emit_point || l->type == emit_spotlight) ? energy_index++ : -1;
                out.sun_ofs = (int)(scene.sun_normals.size () / 4);
                out.sun_count = 0;
                if (l->type == emit_skylight && l->sunnormals && l->sunnormalweights)
                {
                    out.sun_count = l->numsunnormals;
                    for (int j = 0; j < l->numsunnormals; j++)
                    {
                        scene.sun_normals.push_back ((float)l->sunnormals[j][0]);
                        scene.sun_normals.push_back ((float)l->sunnormals[j][1]);
                        scene.sun_normals.push_back ((float)l->sunnormals[j][2]);
                        scene.sun_normals.push_back ((float)l->sunnormalweights[j]);
                    }
                }
                for (int x = 0; x < 3; x++)
                {
                    out.origin[x] = (float)l->origin[x];
                    out.intensity[x] = (float)l->intensity[x];
                    out.normal[x] = (float)l->normal[x];
                    out.diffuse[x] = (float)l->diffuse_intensity[x];
                    out.diffuse2[x] = (float)l->diffuse_intensity2[x];
                }
                out.stopdot = (float)l->stopdot;
                out.stopdot2 = (float)l->stopdot2;
                out.fade = (float)l->fade;
                out.texlightgap = (float)l->texlightgap;
                out.patch_area = (float)l->patch_area;
                out.patch_emitter_range = (float)l->patch_emitter_range;
                scene.lights.push_back (out);
                g_flatlights.push_back (l);
                leaf.numlights++;
            }
            scene.lightleafs.push_back (leaf);
        }
        if (scene.lights.empty ())
        {
            return false;
        }

        const int skylevel = g_softsky? g_skylevel: SKYLEVEL_SOFTSKYOFF;
        scene.num_sky_normals = (uint32_t)g_numskynormals[skylevel];
        for (int j = 0; j < g_numskynormals[skylevel]; j++)
        {
            scene.sky_normals.push_back ((float)g_skynormals[skylevel][j][0]);
            scene.sky_normals.push_back ((float)g_skynormals[skylevel][j][1]);
            scene.sky_normals.push_back ((float)g_skynormals[skylevel][j][2]);
            scene.sky_normals.push_back ((float)g_skynormalsizes[skylevel][j]);
        }
        // Append packed level-4 parent triples right after the normals for
        // coarse-to-fine sky dome traversal (zero extra descriptor bindings).
        if (skylevel >= 5 && g_skyparents[skylevel])
        {
            for (int j = 0; j < g_numskynormals[skylevel]; j++)
            {
                float packed = 0.0f;
                memcpy (&packed, &g_skyparents[skylevel][j], sizeof (float));
                scene.sky_normals.push_back (packed);
            }
        }
        scene.sky_lighting_fix = g_sky_lighting_fix? 1: 0;
        scene.sky_step_match = (g_softsky || g_fastmode)? 1: 0;
        scene.indirect_sun = (float)g_indirect_sun;
        scene.light_skip = (float)g_lightskip;

        // The texlightgap basis, per face: the kernel needs it as data, the CPU
        // resolver reuses the same table.
        scene.pcf = g_pcf;
        scene.face_gap.assign ((size_t)g_numfaces * (g_pcf > 1 ? 18 : 6), 0.0f);
        for (int f = 0; f < g_numfaces; f++)
        {
            if (g_pcf > 1)
            {
                RadGpuPCFPlane (f, &scene.face_gap[(size_t)f * 18]);
                continue;
            }
            vec3_t textoworld[2];
            RadGpuTexToWorld (f, textoworld);
            for (int x = 0; x < 2; x++)
            {
                scene.face_gap[(size_t)f * 6 + x * 3 + 0] = (float)textoworld[x][0];
                scene.face_gap[(size_t)f * 6 + x * 3 + 1] = (float)textoworld[x][1];
                scene.face_gap[(size_t)f * 6 + x * 3 + 2] = (float)textoworld[x][2];
            }
        }
        // Register switchable opaque entity styles into the compact style table so
        // CPU-resolved rays hitting them can write their redirected style cleanly.
        for (unsigned oi = 0; oi < g_opaque_face_count; oi++)
        {
            const int st = g_opaque_face_list[oi].style;
            if (st >= 0 && st < ALLSTYLES && g_data->style_to_compact[st] < 0)
            {
                if ((int)g_data->compact_to_style.size () >= rad::gpu::max_compact_styles)
                {
                    return false;
                }
                g_data->style_to_compact[st] = (int)g_data->compact_to_style.size ();
                g_data->compact_to_style.push_back (st);
            }
        }
        // Append flat studio + opaque brush entity BVH + triangles to face_gap so
        // gather.comp can raytrace opaque shadows directly on the GPU without any
        // extra Vulkan descriptor bindings.
        scene.studio_box_ofs = 0;
        {
            const uint32_t ofs = (uint32_t)scene.face_gap.size ();
            if (ExportStudioBVH (scene.face_gap))
            {
                scene.studio_box_ofs = ofs;
            }
        }
        // Trailer read by gather.comp, after all packed triangle indices.
        scene.face_gap.push_back (g_adaptive_shadows ? 1.0f : 0.0f);
        return true;
    }

    // The CPU resolver for near pairs: the emit_surface case of
    // GatherSampleLight with the near branch taken. The kernel routes those
    // back here because they need the emitter's winding, an alternate origin
    // and a sight-area integration - reference code, so the result is the
    // reference result.
    bool ResolveNearPair (const vec3_t pos, const vec3_t normal, const directlight_t *l,
                          vec_t lighting_power, vec_t lighting_scale, const float *gap6, int face,
                          vec3_t add_out, int &style_out)
    {
        const bool lighting_diversify = (lighting_power != 1.0 || lighting_scale != 1.0);

        vec3_t testline_origin;
        VectorCopy (l->origin, testline_origin);
        vec3_t delta;
        VectorSubtract (l->origin, pos, delta);
        VectorMA (delta, -PATCH_HUNT_OFFSET, l->normal, delta);
        vec_t dist = VectorNormalize (delta);
        vec_t dot = DotProduct (delta, normal);
        if (dist < 1.0)
        {
            dist = 1.0;
        }

        bool light_behind_surface = false;
        if (dot <= NORMAL_EPSILON)
        {
            light_behind_surface = true;
        }
        if (lighting_diversify && !light_behind_surface)
        {
            dot = lighting_scale * pow (dot, lighting_power);
        }
        vec_t dot2 = -DotProduct (delta, l->normal);
        if (l->texlightgap > 0)
        {
            vec3_t g0, g1;
            VectorCopy (gap6, g0);
            VectorCopy (gap6 + 3, g1);
            vec_t test = dot2 * dist;
            test -= l->texlightgap * fabs (DotProduct (l->normal, g0));
            test -= l->texlightgap * fabs (DotProduct (l->normal, g1));
            if (test < -ON_EPSILON)
            {
                return false;
            }
        }
        if (dot2 * dist <= MINIMUM_PATCH_DISTANCE)
        {
            return false;
        }

        vec_t range = l->patch_emitter_range;
        vec_t ratio;
        if (l->stopdot > 0.0)
        {
            vec_t range_scale = 1 - l->stopdot2 * l->stopdot2;
            range_scale = 1 / sqrt (qmax (NORMAL_EPSILON, range_scale));
            range_scale = qmin (range_scale, 2);
            range *= range_scale;
            if (dot2 <= l->stopdot2 + NORMAL_EPSILON)
            {
                if (dist >= range)
                {
                    return false;
                }
                ratio = 0.0;
            }
            else if (dot2 <= l->stopdot)
            {
                ratio = dot * dot2 * (dot2 - l->stopdot2) / (dist * dist * (l->stopdot - l->stopdot2));
            }
            else
            {
                ratio = dot * dot2 / (dist * dist);
            }
        }
        else
        {
            ratio = dot * dot2 / (dist * dist);
        }
        if (ratio * l->patch_area > 0.4f)
        {
            ratio = 0.4f / l->patch_area;
        }
        if (!(dist < range - ON_EPSILON))
        {
            return false;                                   // the kernel handles the far branch
        }

        if (light_behind_surface)
        {
            dot = 0.0;
            ratio = 0.0;
        }
        GetAlternateOrigin (pos, normal, l->patch, testline_origin);
        vec_t sightarea;
        int skylevel = l->patch->emitter_skylevel;
        if (l->stopdot > 0.0)
        {
            const vec_t *emitnormal = getPlaneFromFaceNumber (l->patch->faceNumber)->normal;
            if (l->stopdot2 >= 0.8)
            {
                skylevel += 1;
            }
            sightarea = CalcSightArea_SpotLight (pos, normal, l->patch->winding, emitnormal,
                                                 l->stopdot, l->stopdot2, skylevel,
                                                 lighting_power, lighting_scale);
        }
        else
        {
            sightarea = CalcSightArea (pos, normal, l->patch->winding, skylevel,
                                       lighting_power, lighting_scale);
        }
        vec_t frac = dist / range;
        frac = (frac - 0.5) * 2;
        frac = qmax (0, qmin (frac, 1));
        vec_t ratio2 = (sightarea / l->patch_area);
        ratio = frac * ratio + (1 - frac) * ratio2;

        const float visibility = g_pcf > 1 ? RadGpuPCFNear (pos, testline_origin, face)
            : (TestLine (pos, testline_origin) == CONTENTS_EMPTY ? 1.0f : 0.0f);
        if (visibility <= 0.0f)
        {
            return false;
        }
        vec3_t transparency = { 1.0, 1.0, 1.0 };
        int opaquestyle = -1;
        if (TestSegmentAgainstOpaqueList (pos, testline_origin, transparency, opaquestyle))
        {
            return false;
        }
        style_out = l->style;
        if (opaquestyle != -1)
        {
            if (style_out == 0 || style_out == opaquestyle)
            {
                style_out = opaquestyle;
            }
            else
            {
                return false;
            }
        }
        VectorScale (l->intensity, ratio, add_out);
        VectorMultiply (add_out, transparency, add_out);
        if (g_pcf > 1)
            VectorScale (add_out, visibility, add_out);
        return true;
    }
}

void GpuGatherBeginFace (int facenum)
{
    t_current_face = facenum;
}

void GpuGatherResetFace (int facenum)
{
    g_data->face_items[facenum].clear ();
    g_data->face_miptex[facenum].clear ();
    g_data->face_cursor[facenum] = 0;
}

void GpuGatherIntercept (const vec3_t pos, const byte* const pvs, const vec3_t normal,
                         vec3_t *sample, byte *styles, int step, int miptex,
                         int texlightgap_surfacenum)
{
    (void)sample;
    (void)styles;
    gpu_gather_data &d = *g_data;
    // Group by the face whose BuildFacelights is running, not by the sample's
    // own surface: near an edge, texlightgap_surfacenum names a neighbouring
    // face another thread owns.
    const int facenum = t_current_face;
    if (facenum < 0)
    {
        Error ("GPU gather: intercept outside BuildFacelights");
    }

    {
        rad::gpu::work_item_gpu item;
        memset (&item, 0, sizeof (item));
        for (int x = 0; x < 3; x++)
        {
            item.pos[x] = (float)pos[x];
            item.normal[x] = (float)normal[x];
        }
        item.cone_power = (float)g_lightingconeinfo[miptex][0];
        item.cone_scale = (float)g_lightingconeinfo[miptex][1];
        item.step = step;
        item.face = texlightgap_surfacenum;
        item.sky_reach = RadGpuSampleMayReachSky (pvs)? 1: 0;
        if (t_last_row >= 0 && t_last_generation == g_row_generation
            && t_last_pvs.size () == d.rowbytes
            && !memcmp (&t_last_pvs[0], pvs, d.rowbytes))
        {
            item.pvs_row = t_last_row;
        }
        else
        {
            std::lock_guard< std::mutex > guard (d.row_mutex);
            std::string key ((const char *)pvs, d.rowbytes);
            std::map< std::string, int >::iterator it = d.row_lookup.find (key);
            if (it == d.row_lookup.end ())
            {
                it = d.row_lookup.insert (std::make_pair (key, (int)d.pvs_rows.size ())).first;
                d.pvs_rows.push_back (std::vector< byte > (pvs, pvs + d.rowbytes));
            }
            item.pvs_row = it->second;
            t_last_pvs.assign (pvs, pvs + d.rowbytes);
            t_last_row = it->second;
            t_last_generation = g_row_generation;
        }
        d.face_items[facenum].push_back (item);
        d.face_miptex[facenum].push_back (miptex);
    }
}

bool GpuGatherApplyAO (vec_t *alpha_out, int backstep)
{
    if (!g_apply_chunk || g_apply_chunk->ao_alphas.empty ())
    {
        return false;
    }
    const int facenum = t_current_face;
    if (facenum < 0)
    {
        return false;
    }
    const int cursor = g_data->face_cursor[facenum] - backstep;
    if (cursor < 0)
    {
        return false;
    }
    const int flat = g_data->face_first[facenum] + cursor;
    if (flat < 0 || (size_t)flat >= g_apply_chunk->ao_alphas.size ())
    {
        return false;
    }
    *alpha_out = (vec_t)g_apply_chunk->ao_alphas[flat];
    return true;
}

// The apply half. CalcLightmap re-walks its lmcache points in the same order
// under the same conditions, so the nth call for a face is the nth item that
// face recorded - no key, no lookup, just a cursor.
void GpuGatherApply (vec3_t *sample, byte *styles)
{
    gpu_gather_data &d = *g_data;
    const int facenum = t_current_face;
    if (facenum < 0)
    {
        Error ("GPU gather: apply outside BuildFacelights");
    }
    const int cursor = d.face_cursor[facenum]++;
    if (cursor >= (int)d.face_items[facenum].size ())
    {
        Error ("GPU gather: face %d asked for result %d of %d", facenum, cursor,
               (int)d.face_items[facenum].size ());
    }
    const int flat = d.face_first[facenum] + cursor;
    const rad::gpu::gather_result_gpu &r = g_apply_chunk->results[flat];
    const vec_t *pos = NULL;
    vec3_t itempos;
    {
        const rad::gpu::work_item_gpu &item = g_apply_chunk->items[flat];
        VectorCopy (item.pos, itempos);
        pos = itempos;
    }

    // The same tail the CPU gather ends with: ascending style order, coring
    // threshold, style slot assignment, discarded light bookkeeping.
    for (int style : d.ordered_styles)
    {
        const int compact = d.style_to_compact[style];
        if (!(r.touched & (1u << compact)))
        {
            continue;
        }
        vec3_t adds;
        adds[0] = r.adds[compact * 3 + 0];
        adds[1] = r.adds[compact * 3 + 1];
        adds[2] = r.adds[compact * 3 + 2];

        if (VectorMaximum (adds) > g_corings[style] * 0.1)
        {
            int style_index;
            for (style_index = 0; style_index < ALLSTYLES; style_index++)
            {
                if (styles[style_index] == style || styles[style_index] == 255)
                {
                    break;
                }
            }
            if (style_index == ALLSTYLES)                   // shouldn't happen
            {
                return;
            }
            if (styles[style_index] == 255)
            {
                styles[style_index] = (byte)style;
            }
            VectorAdd (sample[style_index], adds, sample[style_index]);
        }
        else
        {
            if (VectorMaximum (adds) > g_maxdiscardedlight + NORMAL_EPSILON)
            {
                ThreadLock ();
                if (VectorMaximum (adds) > g_maxdiscardedlight + NORMAL_EPSILON)
                {
                    g_maxdiscardedlight = VectorMaximum (adds);
                    VectorCopy (pos, g_maxdiscardedpos);
                }
                ThreadUnlock ();
            }
        }
    }
}

const char *GpuDeviceDescription ()
{
    static std::string desc;
    rad::gpu::set_adapter_override (g_gpu_adapter);
    if (rad::gpu::available ())
    {
        desc = rad::gpu::device_name ();
    }
    else
    {
        desc = "unavailable, CPU: " + rad::gpu::last_error ();
    }
    return desc.c_str ();
}

void GpuGatherFinish ()
{
    g_gpu_phase = 0;
    delete g_data;
    g_data = NULL;
    g_face_gap.clear ();
    g_flatlights.clear ();
}

namespace
{
    // How much of a chunk's face state we are willing to hold at once. The
    // lmcache dominates it - one vec3_t per light style per lmcache point,
    // megabytes on a large face with -extra - and it is the price of not
    // recomputing everything a second time.
    // Two chunks are alive at once (see gpu_chunk), so this is half of what one
    // alone was allowed.
    const size_t CHUNK_BYTE_BUDGET = 256u * 1024u * 1024u;
    const int CHUNK_FACES_START = 64;
    const int CHUNK_FACES_MAX = 4096;

    void ChunkCollect (int i)
    {
        gpu_chunk &c = *g_active_chunk;
        void *state = &c.state[(size_t)i * RadGpuFaceStateSize ()];
        if (!g_data->cached.empty () && g_data->cached[c.base + i]) return;
        c.live[i] = RadGpuFaceBegin (c.base + i, state)? 1: 0;
    }

    void ChunkCollectAdaptive (int i)
    {
        gpu_chunk &c = *g_active_chunk;
        void *state = &c.state[(size_t)i * RadGpuFaceStateSize ()];
        c.live[i] = RadGpuFaceBeginAdaptive (c.base + i, state)? 1: 0;
    }

    void ChunkRefineAdaptive (int i)
    {
        gpu_chunk &c = *g_active_chunk;
        if (!c.live[i])
        {
            return;
        }
        void *state = &c.state[(size_t)i * RadGpuFaceStateSize ()];
        RadGpuFaceRefineAdaptive (c.base + i, state);
    }

    void ChunkFinish (int i)
    {
        gpu_chunk &c = *g_active_chunk;
        if (!c.live[i])
        {
            return;
        }
        void *state = &c.state[(size_t)i * RadGpuFaceStateSize ()];
        RadGpuFaceEnd (c.base + i, state);
    }

    // Identical gathers occur frequently where extra samples are nudged
    // back onto an edge. PVS rows are already interned by content per chunk.
    // Include the addressed face (PCF frame and texlightgap) and miptex
    // (CPU replay), not just the position and normal used for AO.
    void CompactDirectItems (gpu_chunk &c)
    {
        const bool partial = !c.dirty.empty ();
        const size_t n = partial ? c.dirty.size () : c.items.size ();
        if (n < 64 || c.items.size () > UINT32_MAX) return;
        size_t capacity = 1;
        while (capacity < n && capacity < (1u << 20)) capacity *= 2;
        std::vector<uint32_t> slots (capacity, UINT32_MAX);
        // Compact in place for partial sample-cache hits. Otherwise reuse the
        // very same dispatch/scatter path, preserving the original face order.
        if (!partial) c.dirty.resize (n);
        size_t unique = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const uint32_t k = partial ? c.dirty[i] : (uint32_t)i;
            const auto &item = c.items[k];
            uint32_t key = (uint32_t)item.face;
            for (int axis = 0; axis < 3; ++axis)
            {
                uint32_t bits;
                memcpy (&bits, &item.pos[axis], sizeof bits);
                key = (key ^ bits) * 2654435761u;
            }
            // Allow nearby candidates to coexist despite aligned grid coordinates.
            // Bound both memory and probe time. A miss only repeats work.
            key ^= key >> 16;
            key *= 0x7feb352du;
            key ^= key >> 15;
            size_t bin = key & (capacity - 1);
            bool duplicate = false;
            for (int probe = 0; probe < 8; ++probe)
            {
                const uint32_t slot = slots[bin];
                if (slot == UINT32_MAX) break;
                if (c.item_miptex[slot] == c.item_miptex[k] &&
                    !memcmp (&item, &c.items[slot], sizeof item))
                {
                    c.direct_copies.emplace_back (k, slot);
                    duplicate = true;
                    break;
                }
                bin = (bin + 1) & (capacity - 1);
            }
            if (duplicate) continue;
            slots[bin] = k;
            c.dirty[unique++] = k;
        }
        c.dirty.resize (unique == c.items.size () ? 0 : unique);
    }

    // Dispatches the items collected for one chunk. Returns false if the
    // device failed, in which case the caller has to abandon the GPU path.
    bool DispatchChunk (gpu_chunk &c, size_t &chunk_hint,
                        std::vector< rad::gpu::near_pair > &near_pairs,
                        size_t &dispatches, double &spent, double &slowest,
                        size_t &chunk_ceiling, size_t hard_limit, DispatchStats &stats)
    {
        const bool partial = !c.dirty.empty ();
        const size_t total = partial ? c.dirty.size () : c.items.size ();
        std::vector<rad::gpu::work_item_gpu> compact;
        const size_t minimum = GATHER_CHUNK_MIN;
        // A single 64-lane workgroup leaves most SMs empty. On expensive
        // PCF maps, fewer groups may cost almost the same time per submit.
        // Probe conservatively, then keep several groups in flight per SM.
        const size_t occupancy = g_gpu_responsiveness == 2 ? 640 : 2560;
        unsigned fast_batches = 0;
        for (size_t base = 0; base < total;)
        {
            GuiPauseCheckpoint ();
            const double target = DesktopTarget ();
            if (target < stats.previous_target)
                chunk_hint = qmin (chunk_hint, qmax (occupancy, size_t (chunk_hint * target / stats.previous_target)));
            stats.previous_target = target;
            const size_t count = qmin (total - base, qmin (chunk_hint, hard_limit));
            if (partial)
            {
                compact.resize (count);
                for (size_t i = 0; i < count; ++i)
                    compact[i] = c.items[c.dirty[base + i]];
            }
            std::vector< rad::gpu::gather_result_gpu > chunk_results;
            std::vector< rad::gpu::near_pair > chunk_near;
            const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now ();
            const bool ok = rad::gpu::gather_batch (partial ? compact.data () : &c.items[base], count, chunk_results, chunk_near);
            const double elapsed = std::chrono::duration< double > (std::chrono::steady_clock::now () - started).count ();
            if (!ok)
            {
                Warning ("-gpu: %s (dispatch %d, item %d of %d, chunk %d, %.3fs)",
                         rad::gpu::last_error ().c_str (), (int)dispatches + 1, (int)base,
                         (int)c.items.size (), (int)count, elapsed);
                return false;
            }
            stats.record (elapsed, target);
            dispatches++;
            spent += elapsed;
            if (elapsed > slowest)
            {
                slowest = elapsed;
            }
            if (partial)
            {
                for (size_t i = 0; i < count; ++i)
                    c.results[c.dirty[base + i]] = chunk_results[i];
            }
            else memcpy (&c.results[base], &chunk_results[0],
                    chunk_results.size () * sizeof (rad::gpu::gather_result_gpu));
            for (size_t p = 0; p < chunk_near.size (); p++)
            {
                rad::gpu::near_pair pair = chunk_near[p];
                if (pair.item >= count) return false;
                pair.item = partial ? c.dirty[base + pair.item] : pair.item + (uint32_t)base;
                near_pairs.push_back (pair);
            }
            base += count;

            // Shrink immediately after a slow dispatch. One transient stall
            // can otherwise pin the entire map to a few hundred items. Only
            // recover on sustained headroom at the cap, never past the PCF
            // budget. A short tail batch is not evidence of headroom.
            if (count == chunk_ceiling && chunk_ceiling < hard_limit &&
                elapsed < GATHER_TARGET_SECONDS * 0.5 && elapsed > 1e-6)
            {
                if (++fast_batches == 8)
                {
                    chunk_ceiling = qmin (hard_limit, chunk_ceiling + chunk_ceiling / 8);
                    fast_batches = 0;
                }
            }
            else
                fast_batches = 0;
            if (elapsed > GATHER_CEILING_SECONDS)
            {
                const double scaled = (double)count * (GATHER_CEILING_SECONDS / elapsed);
                const size_t capped = scaled < (double)GATHER_CHUNK_MIN? GATHER_CHUNK_MIN: (size_t)scaled;
                if (capped < chunk_ceiling)
                {
                    chunk_ceiling = capped;
                }
            }
            if (elapsed > 1e-6)
            {
                double factor = target / elapsed;
                if (g_gpu_responsiveness && count < occupancy * 2 &&
                    elapsed < (g_gpu_responsiveness == 2 ? 0.100 : 0.220))
                    factor = qmax (factor, (double)occupancy / count);
                factor = qmax (0.25, qmin (factor, 1.5));  // creep up, shrink at once
                const double next = (double)count * factor;
                const size_t ceiling = qmin (chunk_ceiling, hard_limit);
                chunk_hint = next < (double)minimum ? minimum
                           : (next > (double)ceiling? ceiling: (size_t)next);
            }
        }
        return true;
    }

    // The texlight near branch, resolved with the reference CPU functions for
    // the pairs the kernel routed back. Sorted by item then light so the merge
    // order matches the CPU's ascending light loop. Millions of pairs on a
    // texlight map, each a CalcSightArea, so they are spread over the thread
    // pool by item: one thread owns all the pairs of an item, which keeps the
    // accumulation order, and no two threads touch the same result.
    gpu_chunk *g_near_chunk = NULL;

    void ResolveNearGroup (int g)
    {
        gpu_chunk &c = *g_near_chunk;
        for (size_t p = c.near_groups[g]; p < c.near_groups[g + 1]; p++)
        {
            const rad::gpu::near_pair &pair = c.nearpairs[p];
            if (pair.light >= g_flatlights.size ())
            {
                continue;
            }
            const rad::gpu::work_item_gpu &item = c.items[pair.item];
            directlight_t *l = g_flatlights[pair.light];
            vec3_t pos, normal, add;
            VectorCopy (item.pos, pos);
            VectorCopy (item.normal, normal);
            int style_out = l->style;
            if (ResolveNearPair (pos, normal, l, item.cone_power, item.cone_scale,
                                 &g_face_gap[(size_t)item.face * (g_pcf > 1 ? 18 : 6)], item.face, add, style_out))
            {
                rad::gpu::gather_result_gpu &out = c.results[pair.item];
                const int compact = g_data->style_to_compact[style_out];
                if (compact >= 0 && compact < rad::gpu::max_compact_styles)
                {
                    out.adds[compact * 3 + 0] += (float)add[0];
                    out.adds[compact * 3 + 1] += (float)add[1];
                    out.adds[compact * 3 + 2] += (float)add[2];
                    out.touched |= 1u << compact;
                }
            }
        }
    }

    void ResolveNearPairs (gpu_chunk &c)
    {
        if (c.nearpairs.empty ())
        {
            return;
        }
        std::sort (c.nearpairs.begin (), c.nearpairs.end (),
            [](const rad::gpu::near_pair &a, const rad::gpu::near_pair &b)
            {
                return a.item != b.item? a.item < b.item: a.light < b.light;
            });
        c.near_groups.clear ();
        for (size_t p = 0; p < c.nearpairs.size (); p++)
        {
            if (p == 0 || c.nearpairs[p].item != c.nearpairs[p - 1].item)
            {
                c.near_groups.push_back (p);
            }
        }
        c.near_groups.push_back (c.nearpairs.size ());
        g_near_chunk = &c;
        RunThreadsOnIndividual ((int)c.near_groups.size () - 1, false, ResolveNearGroup);
        g_near_chunk = NULL;
        std::vector< rad::gpu::near_pair > ().swap (c.nearpairs);
        std::vector< size_t > ().swap (c.near_groups);
    }

    // Studio model fallback: items whose rays intersected a studio model AABB
    // in gather.comp (pad0 & 4) are resolved with reference CPU GatherSampleLight
    // on the thread pool while the GPU works on the next chunk.
    gpu_chunk *g_studio_chunk = NULL;

    void ResolveStudioOne (int idx)
    {
        gpu_chunk &c = *g_studio_chunk;
        const uint32_t k = c.studio_items[idx];
        const rad::gpu::work_item_gpu &item = c.items[k];
        vec3_t pos, normal;
        VectorCopy (item.pos, pos);
        VectorCopy (item.normal, normal);
        vec3_t sample[ALLSTYLES];
        byte styles[ALLSTYLES];
        memset (sample, 0, sizeof (sample));
        memset (styles, 255, sizeof (styles));
        RadGpuResolveStudioItem (pos, c.pvs_rows[item.pvs_row].data (), normal,
                                 item.step, c.item_miptex[k], item.face,
                                 sample, styles);
        rad::gpu::gather_result_gpu &out = c.results[k];
        memset (&out, 0, sizeof (out));
        // The CPU replay does not produce a point-light dependency mask.
        out.pad1 = out.pad2 = UINT32_MAX;
        for (int s = 0; s < ALLSTYLES && styles[s] != 255; s++)
        {
            const int compact = g_data->style_to_compact[styles[s]];
            if (compact >= 0 && compact < rad::gpu::max_compact_styles)
            {
                out.adds[compact * 3 + 0] = (float)sample[s][0];
                out.adds[compact * 3 + 1] = (float)sample[s][1];
                out.adds[compact * 3 + 2] = (float)sample[s][2];
                out.touched |= 1u << compact;
            }
        }
    }

    size_t ResolveStudioItems (gpu_chunk &c)
    {
        c.studio_items.clear ();
        for (size_t k = 0; k < c.results.size (); k++)
        {
            if (c.results[k].pad0 & 4u)
            {
                c.studio_items.push_back ((uint32_t)k);
            }
        }
        if (c.studio_items.empty ())
        {
            return 0;
        }
        const size_t n = c.studio_items.size ();
        g_studio_chunk = &c;
        g_gpu_phase = 0;
        RunThreadsOnIndividual ((int)n, false, ResolveStudioOne);
        g_gpu_phase = 1;
        g_studio_chunk = NULL;
        std::vector< uint32_t > ().swap (c.studio_items);
        return n;
    }

    // Scatter only after both CPU fallback stages. A representative may have
    // near-emitter contributions, a studio replay, or both. Replicate its
    // final style bits and dependency mask along with all the radiance values.
    void ExpandDirectItems (gpu_chunk &c)
    {
        for (const auto &copy : c.direct_copies)
            c.results[copy.first] = c.results[copy.second];
        c.direct_copies.clear ();
        c.dirty.clear ();
    }

    // Keep simple BSP samples together, so only batches near studio models
    // or opaque brushes pay for a second traversal. Bound the ray budget for
    // high AO levels on older devices that are subject to Windows TDR.
    const size_t AO_BATCH_SAMPLES = 16384;
    gpu_chunk *g_ao_chunk = NULL;
    std::vector< uint32_t > g_ao_cpu_items;

    void ComputeAOCpuOne (int idx)
    {
        gpu_chunk &c = *g_ao_chunk;
        const uint32_t k = g_ao_cpu_items[idx];
        const rad::gpu::work_item_gpu &item = c.items[k];
        vec3_t pos, normal;
        VectorCopy (item.pos, pos);
        VectorCopy (item.normal, normal);
        c.ao_alphas[k] = (float)RadGpuComputeAO_CPU (pos, normal);
    }

    void ComputeChunkAO (gpu_chunk &c, bool &ao_gpu_active, bool on_device_thread)
    {
        if (!g_ao_enable || !g_ao_all || c.items.empty ())
        {
            return;
        }
        c.ao_alphas.assign (c.items.size (), 0.0f);
        std::vector< uint32_t > gpu_indices, model_indices;
        g_ao_cpu_items.clear ();
        gpu_indices.reserve (c.items.size ());
        // Adjacent faces and nudged edge samples often share exactly the same
        // position and normal. AO depends on neither the face nor the PVS.
        // Hash collisions may evict a candidate but never reuse a different ray.
        size_t slot_count = 1;
        while (slot_count < c.items.size () && slot_count < (1u << 20))
            slot_count *= 2;
        std::vector<uint32_t> slots (slot_count, UINT32_MAX);
        std::vector<std::pair<uint32_t, uint32_t>> duplicates;
        for (size_t k = 0; k < c.items.size (); k++)
        {
            const rad::gpu::work_item_gpu &item = c.items[k];
            if (item.step != 0)
            {
                continue;
            }
            uint32_t key = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                uint32_t bits;
                memcpy (&bits, &item.pos[axis], sizeof bits);
                key = (key ^ bits) * 2654435761u;
            }
            uint32_t &slot = slots[(key ^ (key >> 16)) & (slot_count - 1)];
            if (slot != UINT32_MAX &&
                !memcmp (c.items[slot].pos, item.pos, sizeof item.pos) &&
                !memcmp (c.items[slot].normal, item.normal, sizeof item.normal))
            {
                duplicates.emplace_back ((uint32_t)k, slot);
                continue;
            }
            slot = (uint32_t)k;
            vec3_t pos;
            VectorCopy (item.pos, pos);
            if (!ao_gpu_active)
                g_ao_cpu_items.push_back ((uint32_t)k);
            else if (!StudioSphereNearAny (pos, g_ao_scale))
                gpu_indices.push_back ((uint32_t)k);
            else if (g_data->ao_models)
                model_indices.push_back ((uint32_t)k);
            else
                g_ao_cpu_items.push_back ((uint32_t)k);
        }
        auto dispatch_ao = [&](const std::vector< uint32_t > &indices, bool models)
        {
            if (indices.empty ())
                return;
            if (!ao_gpu_active)
            {
                g_ao_cpu_items.insert (g_ao_cpu_items.end (), indices.begin (), indices.end ());
                return;
            }
            const size_t directions = (size_t)g_numskynormals[g_ao_level];
            const size_t budget = models ? 524288u : 4194304u;
            // At AO5 a fixed model budget only fills eight 64-lane groups.
            // Probe each chunk at the original size before growing on fast
            // devices. Keep an absolute ray cap even after very cheap batches.
            const size_t initial = qmin (AO_BATCH_SAMPLES, budget / directions);
            // Keep the existing watchdog budget on other drivers, including Polaris.
            const bool grow = models && rad::gpu::device_name ().find ("NVIDIA") != std::string::npos;
            const size_t ceiling = grow ? qmin (AO_BATCH_SAMPLES, size_t (4194304) / directions) : initial;
            size_t limit = initial;
            std::vector< rad::gpu::ao_sample > batch;
            std::vector< float > alphas;
            batch.reserve (ceiling);
            for (size_t base = 0; base < indices.size (); )
            {
                GuiPauseCheckpoint ();
                const double target = DesktopTarget ();
                const size_t n = qmin (indices.size () - base, limit);
                batch.resize (n);
                for (size_t i = 0; i < n; i++)
                {
                    const rad::gpu::work_item_gpu &it = c.items[indices[base + i]];
                    batch[i].pos[0] = it.pos[0];
                    batch[i].pos[1] = it.pos[1];
                    batch[i].pos[2] = it.pos[2];
                    batch[i].normal[0] = it.normal[0];
                    batch[i].normal[1] = it.normal[1];
                    batch[i].normal[2] = it.normal[2];
                }
                const double started = I_FloatTime ();
                if (rad::gpu::ao_run (batch.data (), n, models, (float)g_ao_scale, (float)g_ao_gain,
                                      (float)g_ao_opacity, (float)g_ao_minweight, alphas))
                {
                    for (size_t i = 0; i < n; i++)
                    {
                        if (alphas[i] < 0.0f)
                        {
                            g_ao_cpu_items.push_back (indices[base + i]);
                        }
                        else
                        {
                            c.ao_alphas[indices[base + i]] = alphas[i];
                            if (models)
                                ++g_data->ao_gpu_models;
                            else
                                ++g_data->ao_gpu_bsp;
                        }
                    }
                }
                else
                {
                    Warning ("GPU AO dispatch failed (%s); falling back to CPU for remaining AO\n",
                             rad::gpu::last_error ().c_str ());
                    ao_gpu_active = false;
                    for (size_t i = base; i < indices.size (); i++)
                    {
                        g_ao_cpu_items.push_back (indices[i]);
                    }
                    break;
                }
                base += n;
                const double elapsed = I_FloatTime () - started;
                if (elapsed > target * 1.3 && limit > 64 && target < GATHER_TARGET_SECONDS)
                    limit = qmax (size_t (64), limit / 2);
                else if (elapsed < qmin (0.030, target * 0.65) && limit < ceiling)
                    limit = qmin (limit * 2, ceiling);
                else if (elapsed > 0.100 && limit > initial)
                    limit = qmax (limit / 2, initial);
            }
        };
        dispatch_ao (gpu_indices, false);
        dispatch_ao (model_indices, true);
        g_data->ao_cpu += g_ao_cpu_items.size ();
        if (!g_ao_cpu_items.empty ())
        {
            g_ao_chunk = &c;
            // The main thread may already own the RAD worker pool. A rare
            // unsupported ray on the device path must not re-enter the pool.
            if (on_device_thread)
            {
                for (int idx = 0; idx < (int)g_ao_cpu_items.size (); ++idx)
                    ComputeAOCpuOne (idx);
            }
            else RunThreadsOnIndividual ((int)g_ao_cpu_items.size (), false, ComputeAOCpuOne);
            g_ao_chunk = NULL;
            g_ao_cpu_items.clear ();
        }
        for (const auto &copy : duplicates)
            c.ao_alphas[copy.first] = c.ao_alphas[copy.second];
        if (!duplicates.empty ())
            Log ("  AO: reused %zu identical position/normal pairs\n", duplicates.size ());
    }
}

#include <cstdio>
#ifndef _WIN32
#include <unistd.h>
#endif

extern uint64_t RadSceneFingerprint ();
extern bool RadPackFaces (std::vector<byte> &);
extern bool RadUnpackFaces (const byte *, const byte *, const std::vector<byte> &);
extern bool g_profile;

namespace
{
    #include "direct_cache.inl"

    // Records follow gather order. Never allocate from disk counts, and never
    // reuse an answer without matching every AO input and checking its payload.
    class AoCache
    {
        FILE *in = nullptr, *out = nullptr;
        std::string path, tmp;
        uint64_t scene = 0;
        size_t hits = 0, samples = 0;
        bool writable = false;

        static void mix (uint64_t &h, const void *p, size_t n)
        {
            const unsigned char *b = static_cast<const unsigned char *> (p);
            while (n--) h = (h ^ *b++) * UINT64_C(1099511628211);
        }
        template<class T> static void add (uint64_t &h, const T &v)
        {
            mix (h, &v, sizeof v);
        }
    public:
        void begin (bool gpu, bool models)
        {
            if (!g_incremental || !g_ao_enable || !g_ao_all) return;
            scene = RadSceneFingerprint ();
            add (scene, UINT64_C(0x414f524144000001)); // AO schema
            add (scene, g_ao_level);
            add (scene, g_ao_scale);
            add (scene, g_ao_gain);
            add (scene, g_ao_opacity);
            add (scene, g_ao_minweight);
            add (scene, models);
            add (scene, gpu);
            const std::string device = rad::gpu::device_name ();
            mix (scene, device.data (), device.size ());
            path = std::string (g_source) + ".aocache";
#ifdef _WIN32
            const auto pid = GetCurrentProcessId ();
#else
            const auto pid = getpid ();
#endif
            tmp = path + "." + std::to_string (pid) + ".tmp";
            in = fopen (path.c_str (), "rb");
            out = fopen (tmp.c_str (), "wbx");
            writable = out != nullptr;
        }
        void run (gpu_chunk &c, bool &gpu, bool on_device_thread = false)
        {
            const double start = I_FloatTime ();
            bool hit = false;
            const size_t n = c.items.size ();
            if (!g_ao_enable || !g_ao_all || !n) return;
            samples += n;
            uint64_t key = scene;
            if (in || out)
            {
                add (key, c.base);
                add (key, c.count);
                add (key, n);
                add (key, gpu);
                for (const auto &item : c.items)
                {
                    add (key, item.step);
                    add (key, item.pos);
                    add (key, item.normal);
                }
            }
            uint64_t record[3];
            if (in)
            {
                if (fread (record, sizeof record, 1, in) == 1 && record[0] == key && record[1] == n)
                {
                    c.ao_alphas.resize (n);
                    if (fread (c.ao_alphas.data (), sizeof(float), n, in) == n)
                    {
                        uint64_t check = key;
                        mix (check, c.ao_alphas.data (), n * sizeof(float));
                        hit = check == record[2] && std::all_of (c.ao_alphas.begin (), c.ao_alphas.end (),
                            [](float a) { return a >= 0 && a <= 1.001f; });
                    }
                }
                if (!hit) { fclose (in); in = nullptr; }
            }
            if (hit) hits += n;
            else
            {
                const bool before = gpu;
                ComputeChunkAO (c, gpu, on_device_thread);
                if (before != gpu) writable = false;
            }
            if (writable)
            {
                record[0] = key;
                record[1] = n;
                record[2] = key;
                mix (record[2], c.ao_alphas.data (), n * sizeof(float));
                writable = fwrite (record, sizeof record, 1, out) == 1 &&
                    fwrite (c.ao_alphas.data (), sizeof(float), n, out) == n;
            }
            if (g_profile)
                Log ("[PROF] AO faces %d..%d, %zu items, %s %.3fs\n", c.base, c.base+c.count-1,
                     n, hit ? "cache" : "compute", I_FloatTime () - start);
        }
        void finish (bool success)
        {
            if (in) { fclose (in); in = nullptr; }
            if (path.empty ()) return;
            Log ("AO cache: %zu/%zu items reused\n", hits, samples);
            if (!out) return;
            const bool save = fclose (out) == 0 && writable && success && hits != samples;
            out = nullptr;
            if (save)
            {
#ifdef _WIN32
                if (MoveFileExA (tmp.c_str (), path.c_str (), MOVEFILE_REPLACE_EXISTING)) return;
#else
                if (std::rename (tmp.c_str (), path.c_str ()) == 0) return;
#endif
            }
            std::remove (tmp.c_str ());
        }
        ~AoCache () { if (in || out) finish (false); }
    };
}

bool GpuBuildFacelights ()
{
    if (g_numfaces <= 0)
    {
        return false;
    }
    if (g_gpu_auto)
    {
        const direct_light_stats stats = CountDirectLights ();
        // Four corners are tested first even at higher PCF settings.
        const size_t taps = g_pcf > 1 ? 4 : 1;
        // AO is independent of emitter count. A room with one sun and
        // thousands of model-adjacent samples can still be AO-bound.
        extern int num_models;
        const bool heavy_ao = g_ao_enable && g_ao_all && g_numfaces >= 512 &&
            (g_ao_level >= 4 || (num_models > 0 && g_ao_level >= 3));
        if (heavy_ao)
            Log ("GPU auto: AO level %d on %d faces with %d shadow models\n", g_ao_level, g_numfaces, num_models);
        if (!heavy_ao && stats.sky_rays * taps < GPU_AUTO_SKY_RAYS && stats.total * taps < GPU_AUTO_GATHER_LIGHTS)
        {
            Log ("BuildFacelights: GPU auto chose CPU (%d active lights, %d sky rays; GPU crossover starts near %d lights or %d sky rays)\n",
                 (int)stats.total, (int)stats.sky_rays, (int)(GPU_AUTO_GATHER_LIGHTS / taps), (int)(GPU_AUTO_SKY_RAYS / taps));
            return false;
        }
    }
    rad::gpu::set_adapter_override (g_gpu_adapter);

    g_data = new gpu_gather_data ();
    g_data->rowbytes = (size_t)((g_dmodels[0].visleafs + 7) / 8);
    g_data->face_items.resize (g_numfaces);
    g_data->face_miptex.resize (g_numfaces);
    g_data->face_first.assign (g_numfaces, 0);
    g_data->face_cursor.assign (g_numfaces, 0);

    rad::gpu::gather_scene scene;
    if (!MarshalScene (scene))
    {
        Warning ("-gpu: the map exceeds the kernel's light or style limits; using the CPU path");
        GpuGatherFinish ();
        return false;
    }

    if (!rad::gpu::available ())
    {
        Warning ("-gpu gather: %s; using the CPU path", rad::gpu::last_error ().c_str ());
        GpuGatherFinish ();
        return false;
    }

    // The face_gap table is needed by the CPU near-pair resolver as well as by
    // the kernel, so keep a copy; gather_begin only reads the scene.
    ConfigureDesktopPriority ();
    g_face_gap = scene.face_gap;
    g_data->ordered_styles = g_data->compact_to_style;
    std::sort (g_data->ordered_styles.begin (), g_data->ordered_styles.end ());

    Log ("BuildFacelights (GPU: %s, %d lights in %d lit leaves):\n",
         rad::gpu::device_name ().c_str (), (int)scene.lights.size (), (int)scene.lightleafs.size ());
    if (g_pcf > 1)
        Log ("  Vulkan PCF (%d x %d taps)\n", g_pcf, g_pcf);
    g_gpu_phase = 1;

    bool ao_gpu_active = false;
    if (g_ao_enable && g_ao_all)
    {
        std::vector< float > ao_normals;
        const int aonum = g_numskynormals[g_ao_level];
        ao_normals.reserve ((size_t)aonum * 4);
        for (int k = 0; k < aonum; k++)
        {
            ao_normals.push_back ((float)g_skynormals[g_ao_level][k][0]);
            ao_normals.push_back ((float)g_skynormals[g_ao_level][k][1]);
            ao_normals.push_back ((float)g_skynormals[g_ao_level][k][2]);
            ao_normals.push_back ((float)g_skynormalsizes[g_ao_level][k]);
        }
        const char *models = std::getenv ("SDHLT_GPU_AO_MODELS");
        g_data->ao_models = scene.studio_box_ofs != 0 && !(models && *models == '0');
        ao_gpu_active = rad::gpu::ao_begin (scene, g_data->ao_models, ao_normals, (uint32_t)AO_BATCH_SAMPLES);
        if (!ao_gpu_active && g_data->ao_models)
        {
            // A full geometry upload can fail on low-VRAM cards. Retry BSP only.
            g_data->ao_models = false;
            ao_gpu_active = rad::gpu::ao_begin (scene, false, ao_normals, (uint32_t)AO_BATCH_SAMPLES);
        }
        if (!ao_gpu_active)
            Warning ("GPU AO setup failed (%s); using CPU AO", rad::gpu::last_error ().c_str ());
    }

    DirectCache direct_cache;
    direct_cache.begin (scene, ao_gpu_active);
    if (!g_data->cached.empty () && std::find (g_data->cached.begin (), g_data->cached.end (), 0) == g_data->cached.end ())
    {
        rad::gpu::gather_end ();
        if (g_ao_enable && g_ao_all) rad::gpu::ao_end ();
        GpuGatherFinish ();
        return true;
    }
    RadEnsurePositionMaps ();
    AoCache ao_cache;
    if (g_data->cached.empty ()) ao_cache.begin (ao_gpu_active, g_data->ao_models);
    const size_t statesize = RadGpuFaceStateSize ();
    int chunkfaces = CHUNK_FACES_START;
    size_t dispatches = 0;
    double spent = 0.0;
    double slowest = 0.0;
    // PCF adds up to n*n rays to each visible light. Start small on
    // heavy sky chunks, then let observed dispatch latency drive the size.
    const size_t factor = (size_t)g_pcf * g_pcf;
    size_t chunk_hint = qmax (GATHER_CHUNK_MIN, GATHER_CHUNK_START / factor);
    // The near-pair allocation scales by 512 bytes per item. Plan once
    // before creating the resident buffers so a low budget really saves VRAM.
    const uint64_t free_mb = rad::gpu::memory_headroom_mb ();
    size_t buffer_cap = GATHER_CHUNK_ITEMS;
    if (g_gpu_responsiveness && free_mb < 512)
        buffer_cap = free_mb < 128 ? 8192 : 32768;
    if (free_mb != UINT64_MAX)
        Log ("  Vulkan local budget remaining: %llu MiB, gather capacity: %zu items\n",
             (unsigned long long)free_mb, buffer_cap);
    const size_t hard_limit = qmin (buffer_cap, GATHER_CHUNK_ITEMS / factor);
    size_t chunk_ceiling = hard_limit;
    DispatchStats latency;
    GuiPauseScope pause_scope;
    size_t totalsamples = 0;
    size_t totalstudio = 0;
    size_t direct_copies = 0;
    double t_collect = 0, t_finish = 0, t_near = 0, t_studio = 0, t_ao = 0;
    bool ok = true;

    int base = 0;

    // First half of a chunk: sample placement, phong normals, PVS, and the
    // gather calls recorded rather than traced. Threaded, like the CPU pass.
    // Returns the chunk with its items flattened, ready for the device, and
    // retunes chunkfaces for the next one.
    auto collect = [&]() -> std::unique_ptr< gpu_chunk >
    {
        std::unique_ptr< gpu_chunk > c (new gpu_chunk ());
        c->base = base;
        c->count = qmin (chunkfaces, g_numfaces - base);
        c->state.assign ((size_t)c->count * statesize, 0);
        c->live.assign (c->count, 0);
        c->bytes = 0;

        // The row table is per chunk: what the intercepts record goes to
        // g_data and is moved into the chunk once they are done.
        g_data->pvs_rows.clear ();
        g_data->row_lookup.clear ();
        g_row_generation++;                                 // retires the per-thread row memo

        g_active_chunk = c.get ();
        g_gpu_phase = 1;
        double t0 = I_FloatTime ();
        RunThreadsOnIndividual (c->count, false, ChunkCollect);
        t_collect += I_FloatTime () - t0;

        for (int i = 0; i < c->count; i++)
        {
            const int f = c->base + i;
            g_data->face_first[f] = (int)c->items.size ();
            c->items.insert (c->items.end (),
                             g_data->face_items[f].begin (), g_data->face_items[f].end ());
            c->item_miptex.insert (c->item_miptex.end (),
                                   g_data->face_miptex[f].begin (), g_data->face_miptex[f].end ());
            if (c->live[i])
            {
                c->bytes += RadGpuFaceStateBytes (&c->state[(size_t)i * statesize]);
            }
        }
        c->results.resize (c->items.size ());
        c->pvs_rows.swap (g_data->pvs_rows);
        totalsamples += c->items.size ();

        // Aim the next chunk at the byte budget, so a map of small faces gets
        // big batches and a map of huge ones does not run the machine out of
        // memory.
        if (c->bytes > 0)
        {
            const double perface = (double)c->bytes / c->count;
            double next = (double)CHUNK_BYTE_BUDGET / perface;
            if (next < CHUNK_FACES_START) next = CHUNK_FACES_START;
            if (next > CHUNK_FACES_MAX) next = CHUNK_FACES_MAX;
            chunkfaces = (int)next;
        }
        base += c->count;
        return c;
    };

    // The device half, run on its own thread so the CPU can collect the next
    // chunk meanwhile. All Vulkan calls of a chunk happen on that thread, one
    // chunk at a time.
    auto dispatch = [&](gpu_chunk &c) -> bool
    {
#ifdef _WIN32
        // The thread pool keeps every core busy meanwhile; this thread feeds
        // the device and must not wait behind it.
        if (!g_gpu_responsiveness) SetThreadPriority (GetCurrentThread (), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
        if (c.items.empty ())
        {
            return true;
        }
        if (direct_cache.restore (c)) return true;
        CompactDirectItems (c);
        direct_copies += c.direct_copies.size ();
        // Only the PVS changes between chunks of this immutable scene.
        const uint32_t stride_words = (uint32_t)((g_data->rowbytes + 3) / 4 + 1);
        std::vector< uint32_t > pvs_words (c.pvs_rows.size () * stride_words, 0);
        for (size_t r = 0; r < c.pvs_rows.size (); r++)
        {
            memcpy (&pvs_words[r * stride_words], &c.pvs_rows[r][0], g_data->rowbytes);
        }
        const size_t cap = qmin (c.items.size (), buffer_cap);
        const bool direct_only = scene.sky_step_match == 1 &&
            std::all_of (c.items.begin (), c.items.end (), [](const rad::gpu::work_item_gpu &it) {
                return it.step == 0;
            });
        if (!rad::gpu::gather_begin (scene, pvs_words, stride_words, (uint32_t)cap, true, direct_only))
        {
            Warning ("-gpu: %s; using the CPU path", rad::gpu::last_error ().c_str ());
            return false;
        }
        const bool good = DispatchChunk (c, chunk_hint, c.nearpairs,
                                         dispatches, spent, slowest, chunk_ceiling, hard_limit, latency);
        return good;
    };

    auto abandon = [&](gpu_chunk &c)
    {
        for (int i = 0; i < c.count; i++)
        {
            if (c.live[i])
            {
                RadGpuFaceAbandon (&c.state[(size_t)i * statesize]);
            }
        }
    };

    // The device works on one chunk while the CPU collects the next and then
    // finishes the previous, so neither side waits on the other for long.
    const bool use_adaptive = (g_extraadapt > 0.0f && g_extra && (!g_ao_enable || g_ao_all) && !g_drawnudge);
    if (use_adaptive)
    {
        while (base < g_numfaces)
        {
            std::unique_ptr< gpu_chunk > cur (new gpu_chunk ());
            cur->base = base;
            cur->count = qmin (chunkfaces, g_numfaces - base);
            cur->state.assign ((size_t)cur->count * statesize, 0);
            cur->live.assign (cur->count, 0);
            cur->bytes = 0;

            // Pass 1: collect base luxel centers (~1/9 of -extra points)
            g_data->pvs_rows.clear ();
            g_data->row_lookup.clear ();
            g_row_generation++;
            g_active_chunk = cur.get ();
            g_gpu_phase = 1;
            double t0 = I_FloatTime ();
            RunThreadsOnIndividual (cur->count, false, ChunkCollectAdaptive);
            t_collect += I_FloatTime () - t0;

            for (int i = 0; i < cur->count; i++)
            {
                const int f = cur->base + i;
                g_data->face_first[f] = (int)cur->items.size ();
                cur->items.insert (cur->items.end (),
                                   g_data->face_items[f].begin (), g_data->face_items[f].end ());
                cur->item_miptex.insert (cur->item_miptex.end (),
                                         g_data->face_miptex[f].begin (), g_data->face_miptex[f].end ());
                if (cur->live[i])
                {
                    cur->bytes += RadGpuFaceStateBytes (&cur->state[(size_t)i * statesize]);
                }
            }
            cur->results.resize (cur->items.size ());
            cur->pvs_rows.swap (g_data->pvs_rows);
            totalsamples += cur->items.size ();

            if (cur->bytes > 0)
            {
                const double perface = (double)cur->bytes / cur->count;
                double next = (double)CHUNK_BYTE_BUDGET / perface;
                if (next < CHUNK_FACES_START) next = CHUNK_FACES_START;
                if (next > CHUNK_FACES_MAX) next = CHUNK_FACES_MAX;
                chunkfaces = (int)next;
            }
            base += cur->count;

            if (!dispatch (*cur))
            {
                abandon (*cur);
                ok = false;
                break;
            }
            double t2 = I_FloatTime ();
            ResolveNearPairs (*cur);
            t_near += I_FloatTime () - t2;
            double ts1 = I_FloatTime ();
            totalstudio += ResolveStudioItems (*cur);
            ExpandDirectItems (*cur);
            t_studio += I_FloatTime () - ts1;
            double tao1 = I_FloatTime ();
            ao_cache.run (*cur, ao_gpu_active);
            t_ao += I_FloatTime () - tao1;

            // Pass 2: apply base results, compute refine mask, collect ONLY edge/penumbra points
            g_data->pvs_rows.clear ();
            g_data->row_lookup.clear ();
            g_row_generation++;
            g_active_chunk = cur.get ();
            g_apply_chunk = cur.get ();
            g_gpu_phase = 1;
            double t3 = I_FloatTime ();
            RunThreadsOnIndividual (cur->count, false, ChunkRefineAdaptive);
            t_collect += I_FloatTime () - t3;
            g_apply_chunk = NULL;

            cur->items.clear ();
            cur->item_miptex.clear ();
            cur->ao_alphas.clear ();
            for (int i = 0; i < cur->count; i++)
            {
                const int f = cur->base + i;
                g_data->face_first[f] = (int)cur->items.size ();
                cur->items.insert (cur->items.end (),
                                   g_data->face_items[f].begin (), g_data->face_items[f].end ());
                cur->item_miptex.insert (cur->item_miptex.end (),
                                         g_data->face_miptex[f].begin (), g_data->face_miptex[f].end ());
            }
            cur->results.resize (cur->items.size ());
            cur->pvs_rows.swap (g_data->pvs_rows);
            totalsamples += cur->items.size ();

            if (!dispatch (*cur))
            {
                abandon (*cur);
                ok = false;
                break;
            }
            double t4 = I_FloatTime ();
            ResolveNearPairs (*cur);
            t_near += I_FloatTime () - t4;
            double ts2 = I_FloatTime ();
            totalstudio += ResolveStudioItems (*cur);
            ExpandDirectItems (*cur);
            t_studio += I_FloatTime () - ts2;
            double tao2 = I_FloatTime ();
            ao_cache.run (*cur, ao_gpu_active);
            t_ao += I_FloatTime () - tao2;

            // Pass 3: apply refined results and finish faces
            g_active_chunk = cur.get ();
            g_apply_chunk = cur.get ();
            g_gpu_phase = 0;
            double t1 = I_FloatTime ();
            RunThreadsOnIndividual (cur->count, false, ChunkFinish);
            t_finish += I_FloatTime () - t1;
            g_gpu_phase = 1;
            g_apply_chunk = NULL;

            for (int i = 0; i < cur->count; i++)
            {
                std::vector< rad::gpu::work_item_gpu > ().swap (g_data->face_items[cur->base + i]);
                std::vector< int > ().swap (g_data->face_miptex[cur->base + i]);
            }
        }
        g_active_chunk = NULL;
    }
    else
    {
    std::unique_ptr< gpu_chunk > cur;
    // Serialize Vulkan submissions on one worker. While both lighting
    // kernels run, the main pool can place samples and finish earlier faces.
    // Keep CPU-heavy AO fallback on the original pool.
    const bool pipe_ao = ao_gpu_active && g_data->cached.empty () &&
        (g_data->ao_models || !scene.studio_box_ofs);
    auto run_device = [&](gpu_chunk &c) {
        if (!dispatch (c)) return false;
        if (pipe_ao)
        {
            const double started = I_FloatTime ();
            ao_cache.run (c, ao_gpu_active, true);
            t_ao += I_FloatTime () - started;
        }
        return true;
    };
    std::thread worker;
    bool device_ok = false;
    if (base < g_numfaces)
    {
        cur = collect ();
        gpu_chunk *c = cur.get ();
        worker = std::thread ([&device_ok, &run_device, c]() { device_ok = run_device (*c); });
    }
    while (cur)
    {
        std::unique_ptr< gpu_chunk > next;
        if (base < g_numfaces)
        {
            next = collect ();
        }
        worker.join ();

        if (!device_ok)
        {
            // Nothing has been written to the map yet for this chunk, and the
            // chunks before it were finished properly - but their lightmaps
            // would be half a compile. Give up on the whole GPU path and let
            // RAD redo BuildFacelights from scratch on the CPU.
            abandon (*cur);
            if (next)
            {
                abandon (*next);
            }
            ok = false;
            break;
        }
        if (next)
        {
            gpu_chunk *c = next.get ();
            worker = std::thread ([&device_ok, &run_device, c]() { device_ok = run_device (*c); });
        }

        // The near pairs the device handed back, on the thread pool while the
        // device is busy with the next chunk.
        double t2 = I_FloatTime ();
        ResolveNearPairs (*cur);
        t_near += I_FloatTime () - t2;

        // Samples whose rays crossed a studio model AABB are resolved with
        // reference CPU GatherSampleLight on the thread pool.
        double ts = I_FloatTime ();
        totalstudio += ResolveStudioItems (*cur);
        ExpandDirectItems (*cur);
        t_studio += I_FloatTime () - ts;

        direct_cache.save (*cur);
        direct_cache.record_faces (*cur);

        // -aoall: retry unsupported samples on the CPU.
        if (!pipe_ao && g_data->cached.empty ())
        {
            const double tao = I_FloatTime ();
            ao_cache.run (*cur, ao_gpu_active);
            t_ao += I_FloatTime () - tao;
        }

        // Second half: the blur, the patch accumulation and the lightmap
        // write, each face reading the results the device just produced.
        g_active_chunk = cur.get ();
        g_apply_chunk = cur.get ();
        g_gpu_phase = 0;
        double t1 = I_FloatTime ();
        RunThreadsOnIndividual (cur->count, false, ChunkFinish);
        t_finish += I_FloatTime () - t1;
        g_gpu_phase = 1;
        g_apply_chunk = NULL;

        // Done with this chunk's items; the memory is worth reclaiming on a
        // large map, and the results are already in the lightmaps.
        for (int i = 0; i < cur->count; i++)
        {
            std::vector< rad::gpu::work_item_gpu > ().swap (g_data->face_items[cur->base + i]);
            std::vector< int > ().swap (g_data->face_miptex[cur->base + i]);
        }
        cur = std::move (next);
    }
    g_active_chunk = NULL;
    }

    rad::gpu::gather_end ();
    if (ok) direct_cache.save_faces (ao_gpu_active);
    direct_cache.finish (ok);
    ao_cache.finish (ok);
    if (g_ao_enable && g_ao_all)
    {
        Log ("  AO samples: GPU BSP %zu, GPU models %zu, CPU %zu\n",
             g_data->ao_gpu_bsp, g_data->ao_gpu_models, g_data->ao_cpu);
        rad::gpu::ao_end ();
    }

    if (!ok)
    {
        GpuGatherFinish ();
        for (int f = 0; f < g_numfaces; f++)
        {
            RadGpuResetFace (f);
        }
        return false;
    }

    if (dispatches && (g_profile || g_gpu_responsiveness))
        Log ("  Direct dispatch latency: median %zu ms, p95 %zu ms, %zu short-target batches\n",
             latency.percentile (dispatches, 50), latency.percentile (dispatches, 95), latency.interactive);
    if (g_profile && direct_copies)
        Log ("  Direct gather: reused %zu identical work items\n", direct_copies);
    Log ("  %d samples, %d dispatches, %.2fs on the device (slowest %.3fs)\n",
         (int)totalsamples, (int)dispatches, spent, slowest);
    Log ("  collect %.2fs, near pairs %.2fs, studio %.2fs (%d items), ao %.2fs, finish %.2fs\n",
         t_collect, t_near, t_studio, (int)totalstudio, t_ao, t_finish);
    GpuGatherFinish ();
    return true;
}

#else // !SDHLT_GPU

bool GpuBuildFacelights ()
{
    Warning ("-gpu: this build has no GPU backend; using the CPU path");
    return false;
}

bool GpuGatherApplyAO (vec_t *, int) { return false; }
void GpuGatherResetFace (int) {}

void GpuGatherBeginFace (int)
{
}

void GpuGatherIntercept (const vec3_t, const byte* const, const vec3_t, vec3_t *, byte *, int, int, int)
{
    Error ("GpuGatherIntercept called in a build without the GPU backend");
}

void GpuGatherApply (vec3_t *, byte *)
{
    Error ("GpuGatherApply called in a build without the GPU backend");
}

const char *GpuDeviceDescription ()
{
    return "not built in (will use the CPU)";
}

#endif
