# Final lighting 1.0.0

## Desktop scheduling

Select **Resource use** on the Compile screen. All three modes use the same sampling, lights, bounces and cache keys. Changing quality preserves the selected mode and thread limit. A build uses the options captured at launch.

| Mode | CSG, BSP, VIS and RAD | Additional RAD option | Intended use |
| --- | --- | --- | --- |
| Smart (GUI default) | `-belowNormal` | `-responsive` | Editing maps or browsing during a build |
| Maximum (CLI default) | Default priority | None | Dedicated builds and compatibility with older tool folders |
| Background | `-low` | `-backgroundgpu` | Sharing the PC with other demanding applications |

On Windows, Smart checks how long the session has been idle. It reads only the time of the last input event. It targets shorter GPU batches during interaction, relaxes after 2.5 seconds and returns to the normal batch target after 8 seconds of inactivity. Background keeps a short target throughout. On other platforms Smart uses the interactive target. Expensive rays, GPU occupancy and driver scheduling can all extend a batch. These targets are neither frame time guarantees nor GPU utilization limits.

Windows graphics priority is requested for the RAD process only. A driver that declines the request leaves the batch controller active. CPU priority and GPU batch selection are independent on the command line. The Vulkan memory budget is optional and checked before allocating direct lighting buffers. In Smart and Background, less than 512 MiB of reported headroom limits capacity to 32,768 items. Less than 128 MiB limits it to 8,192. This affects scratch space, not the stored lighting.

**Pause** appears while RAD can accept requests during GPU direct lighting and global ambient occlusion. A request waits for a safe batch boundary. A CPU task already in flight can finish while paused. **Resume** continues in memory. Closing the GUI cancels the build. The total time includes time spent paused. A full cache hit, CPU fallback or the bounce stage may have no pause button.

Use `-profile` to compare median and p95 dispatch latency, slowest batch and total time on the same map. The latency histogram groups measurements of at least one second into the last bin. Compare cold runs separately from face-cache hits. Run `python tests/desktop_modes.py --tools-dir tools` on a Vulkan machine to verify pause, resume, pipe closure and identical BSP output.

## Finding studio models

When no explicit `-moddir` or game directory is set, the GUI checks the original map directory and its parent for referenced model files. It checks each directory itself and its `cstrike`, `cstrike_downloads`, `cstrike_addon`, `valve` and `assets` subdirectories. The root with the most matching model paths wins. A separate output directory does not affect this lookup.

For example, a map at `project/fuente/example.map` can use `project/cstrike/models/props.mdl`. Check the RAD command preview for `-moddir` and the build log for the opaque studio model count. Missing files can still produce a successful BSP without the expected shadows.

## Filtered faces

Use -facecache -incremental for fixed sampling on single-style Vulkan gather with global AO or AO disabled. Release and Cinema enable this for new presets. A saved project keeps its own settings. If automatic selection chooses CPU the face cache is inactive.

The .bsp.facecache file holds filtered positions, direct light, global AO, patch contributions and dependency masks. It is separate from the optional per-sample -lightcache. Full hits skip sample placement, tracing and filtering. RAD still computes indirect light, interpolation and output encoding. Gamma, exposure and bounce count can change. Point or spot energy edits retrace affected faces and retain global AO. Shared mask bits can increase the work. Adaptive shadows and patch-only lights invalidate the full entry on energy edits. Changes to geometry, blur, sampling, sky, device or model data can also invalidate it. The cache is local, checksummed and disposable. Keep space for a temporary copy. Files over 512 MiB are skipped.

## Additional controls

Direct sample caching, adaptive shadows, GPU multi-bounce and convergence are off by default. The direct cache preserves accumulation order. The other controls can affect the output, so compare in-game before publishing.

### Cache compatibility

The dense lamp numbering changes the cache key. After upgrading, expect one rebuild of the old `.facecache` or `.lightcache` entries. An unchanged full face-cache hit now leaves the validated file in place. This includes edits to gamma, exposure or bounce count. No manual cache deletion is needed.

### Direct light processing

Single-style Vulkan batches with only step-zero work and patch-based diffuse sky lighting can omit the diffuse sky loop in the GPU pipeline. Patch lighting still runs in the normal CPU pass. Direct sunlight, model intersections and PCF sampling are unchanged. A bounded hash probe also finds duplicate work items that previously evicted each other. Reuse requires an exact match of the material and complete shader input.

## Direct sample cache

Use -lightcache -incremental with Vulkan gathering, fixed sampling and a single compact style. The extra .bsp.lightcache file holds 24 bytes per sample plus keys and checksums. Musicbox used 69.6 MB for this file. Keep the path stable and allow room for a temporary copy.

The gather shader stores a 64-bit dependency mask with the RGB result. Direct point and spot lights receive consecutive indices. Sky, patch-only and texture emitters do not consume slots. An energy change to lamp i invalidates samples depending on bit i modulo 64. Collisions can only increase the number of samples retraced. Zero and sub-threshold contributions are marked to handle later increases in intensity. CPU replays depend on every bit. The device evaluates all lights for each dirty sample in original order. Near-emitter indices are remapped before CPU resolution. Keys include the scene, batch sample layout and PVS contents. A missing, stale, truncated or corrupt record triggers recomputation.

Changes to sky and texture light energy invalidate the direct cache. Geometry, model, light pose or style edits can do so too. With adaptive shadows every energy change invalidates direct lighting because lights share the per-receiver budget. The cache does not skip sample placement, patch lighting, filtering or bounces.

## Adaptive shadows

At PCF 2–8, -adaptshadows uses the center test for dim contributions (up to 0.02 linear units per contribution, 0.25 cumulative budget per sample). For diffuse sky level 5 and higher, it can skip additional PCF rays after three fully visible parents. It retains the center trace. These thresholds do not bound the final gamma-corrected lightmap error. Check thin railings, grilles, small openings and foliage.

## Indirect lighting

Use -gpubounces with -gpu, -gpuauto or -gpu-transfers. Compatible single-style, non-RGB scenes keep the transfer graph resident and alternate between two result buffers. Unsupported graphs, including translucent patches, custom shadow styles and graphs over 33,554,432 entries, keep CPU accumulation. Floating point precision can change lightmap bytes. Uploads and graph conversion may dominate short solves.

-converge N accepts a finite value from 0 to 1. It tests the largest absolute per-channel change in patch light after each eligible iteration. Zero requires an unchanged iterate. The GUI uses 0.01. Checking GPU convergence adds readback per iteration. Without it the GPU returns only the final iteration. Neither a speedup nor early termination is guaranteed.


The Windows build uses x64 and AVX2 for RAD. The GPU backend uses Vulkan compute. Keep the GUI and tools directory together. Existing project settings are preserved when opening older profiles. Choose a preset to apply new defaults explicitly.

## Rendering

- CPU studio shadows use a three-dimensional binned SAH BVH with threaded skip indices. Triangle, alpha and legacy box/hull tests remain the narrow phase.
- PCF 2–8 works with Vulkan. Each receiver reuses the validity of its rotated taps across lights. The CPU caches tap positions as well. The four-corner early exit is preserved. The shader is specialized for the selected grid.
- Vulkan AO includes the packed studio and opaque brush geometry. Unsupported intersections and stack overflow request a CPU retry. Batch limits depend on the number of directions. The log separates GPU BSP, GPU model and CPU work.
- Consecutive gather chunks keep geometry, lights and staging resources resident when capacity is sufficient. Only the two visibility tables are replaced. Buffers are released at the end of the phase.
- Automatic selection accounts for PCF and for heavy AO even with few direct lights. With at least 512 faces, global AO level 4 or 5, or level 3 with shadow models, can select Vulkan. Direct-only AO still uses CPU gathering.
- GPU precision and edge handling can affect lighting. Compare in the target game when changing backends. The measured deltas for one BSP are not guarantees for another map or device.

## Caching and diagnosis

Use `-incremental` and keep the map path stable. CSG preserves the .inc graph. The new schema includes shadow geometry, model files, masked texture data, device and settings, and excludes ordinary light energy keys. Dynamic opaque styles bypass graph reuse. Earlier transfer files are rejected.

Vulkan global AO writes a separate .bsp.aocache file. Each batch must match the scene fingerprint, AO parameters, positions, normals, ordering and backend, with an intact checksum. On a mismatch the remaining batches are computed again. A completed temporary file replaces the cache after the gather phase. These files are disposable and do not ship with the map. Disable incremental mode to bypass caches. Without -lightcache or -facecache, direct lighting and bounce accumulation still run after a light edit.

Use -profile for per-batch AO costs. Wall times for GPU dispatch, AO and CPU work can overlap. Do not add the reported phase timers to derive total elapsed time.

- SDHLT_GPU_AO_MODELS=0 keeps AO near models on the CPU, while compatible GPU work stays enabled. The optional ReSDHLT-AO-CPU.cmd launcher sets this for the child GUI only.
- SDHLT_GPU_PCF=0 forces CPU direct gathering when PCF is active.
- For a CPU-only reference, omit GPU flags and disable the incremental cache.

## Musicbox measurements

Internal RAD times in seconds on a Ryzen 5 5600G with a GTX 1060 3 GB, AVX2, PCF 2, AO level 3, six shadow models, fixed extra sampling, global AO, 12 bounces and adaptive shadows off. One run per setting under variable load. Earlier compiles used the same options without -facecache.

| Version | Workers | Cold | Unchanged |
| --- | ---: | ---: | ---: |
| 0.27.0-beta.1 | 4 | 54.26 | 24.05 |
| 1.0.0 | 4 | 23.21 | 2.52 |
| 1.0.0 | 12 | 16.56 | 2.32 |

The 1.0.0 Vulkan path merged 1,962,376 identical direct queries out of 2,901,023 samples. AO and direct dispatch run on the same device worker while CPU threads process other faces. The sparse pass groups transfer pairs by complexity and restores the emitter order before compression.

BSP SHA-256 was 58bbb811d1252225745ad860cff06d52b4e00dd51b59f343c4b8258865acce37 across these runs. In a local GoldClient session the spawn area rendered with lighting and models. The installed cat model was a different revision from the compilation asset. Lighting edits can invalidate some or all faces.

## Reproduction

Build the five tools, then run the following from the source root, adjusting the binary directory for your CMake configuration. All Python tests below except incremental_rad.py require Vulkan. The PCF test also accepts --reference-dir pointing to the previous RAD binary directory.

    python tests/incremental_rad.py --tools-dir build/local/bin
    python tests/pcf_gpu.py --tools-dir build/local/bin
    python tests/ao_cache.py --tools-dir build/local/bin
    python tests/face_cache.py --tools-dir build/local/bin
    python tests/direct_cache.py --tools-dir build/local/bin
    python tests/adaptive_shadows.py --tools-dir build/local/bin
    python tests/gpu_bounces.py --tools-dir build/local/bin
    cargo test --locked --release --manifest-path gui/Cargo.toml --bin resdhlt-gui

On Musicbox, use an isolated copy of the BSP and its matching texture lights, WAD, .ext and model assets. The comparison used the map's custom exposure. This setting triggers the existing warning for -scale other than 2 and is specific to the test. It is not a recommended default.

    sdHLRAD -threads 4 -gpuauto -lightcache -facecache -profile -extra -aoall -pcf 2 -aolevel 3 -aoopacity 0.7 -aoscale 96 -chop 64 -texchop 32 -bounce 12 -scale 0.315 -ambient 0.07 0.083 0.117 -moddir assets -incremental musicbox

Restore the same input BSP for each run. Clear the disposable .inc, .bsp.aocache, .bsp.lightcache and .bsp.facecache files for a cold run. Keep them for the repeat. Compare BSP lump 8 for lighting and all other lumps separately. For a fresh solve omit -incremental, -lightcache and -facecache. Change -threads 4 to -threads 12 for the last row. No level geometry, textures or model assets are included in the repository.
