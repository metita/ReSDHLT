# Final lighting

## Color grading

The RAD panel saves these settings with the project and keeps them when you change quality presets. From the command line, insert the flags before the map name.

| Option | Range | Default | Effect |
| --- | --- | --- | --- |
| -exposure | -10 to 10 EV | 0 | Each +1 doubles post-gamma RGB before limiting. |
| -temperature | -1 to 1 | 0 | Positive shifts toward red, negative toward blue. This is a relative tint in RGB. |
| -contrast | 0 to 4 | 1 | Scale about 127.5 on the 0–255 scale. Zero produces flat gray. |
| -saturation | 0 to 4 | 1 | Scale chroma around Rec. 709 luma. Zero removes light color. |
| -vibrance | -1 to 1 | 0 | Adjust low-saturation colors more strongly. Neutral grays stay neutral. |
| -lut | path | none | Apply a trilinear 3D .cube lookup after the controls above. |

Example starting points for a warm interior, assuming default gamma and scale:

* Amber shadows and highlights: `-contrast 1.24 -exposure -0.20 -temperature 0.42 -saturation 1.28 -vibrance 0.25`
* Golden yellow with stronger local color: `-contrast 1.16 -exposure -0.08 -temperature 0.08 -saturation 1.5 -vibrance 0.32`

Use `-lut "looks/warm room.cube"` with a path relative to the process working directory or an absolute path. Supported sizes are 2 through 65 per axis, red varying fastest. Optional DOMAIN_MIN and DOMAIN_MAX or LUT_3D_INPUT_RANGE describe normalized input (default 0 to 1). Coordinates clamp to the domain and interpolated outputs clamp to 0 to 1. A 1D shaper is unsupported. Prefer a 33³ table for quick iteration.

Grading runs in the existing threaded finalization step after gamma and before the limiter, final minimum, style subtraction and quantization. Both CPU and Vulkan lighting use this step. Editing the grade can reuse compatible filtered face caches. No LUT file is needed at runtime. This changes baked lightmaps only. Textures, sky and HUD retain their own colors. GoldSrc lightstyles store additive deltas, so a LUT that inverts brightness cannot reproduce negative light contributions.

## Filtered faces

As of 2.5.2, fresh GUI settings and all four presets enable incremental and face caching. Saved projects keep their settings. Command-line defaults are unchanged; add `-incremental -facecache` to opt in. Compatible fixed-sampling scenes with a single static lightstyle can use the face cache when global AO is enabled or AO is off. If Vulkan is unavailable or automatic selection chooses CPU, RAD can use the separate CPU cache. Unsupported scenes calculate lighting normally.

The CPU cache is stored in `.bsp.cpufacecache` and the Vulkan cache in `.bsp.facecache`. They hold filtered samples, direct light, global AO, patch contributions and dependency masks without sharing results between backends. Both are separate from the optional per-sample Vulkan `-lightcache`. Full hits skip sample placement, tracing and filtering. RAD still computes indirect light, interpolation and output encoding. Gamma, exposure and bounce count can change. Compatible point or spot energy edits retrace affected faces and can retain global AO. Shared mask bits can increase the work. Adaptive shadows or changes to patch light energy can prevent reuse. Changes to geometry, blur, sampling, sky, device or model data can also invalidate it. The cache is local, checksummed and disposable. Keep space for a temporary copy. Files over 512 MiB are skipped.

## Additional controls

Direct sample caching, adaptive shadows, GPU multi-bounce and convergence are off by default. The direct cache preserves accumulation order. The other controls can affect the output, so compare in-game before publishing.

## Direct sample cache

Use -lightcache -incremental with Vulkan gathering, fixed sampling and a single compact style. The extra .bsp.lightcache file holds 24 bytes per sample plus keys and checksums. Musicbox used 69.6 MB for this file. Keep the path stable and allow room for a temporary copy.

The gather shader stores a 64-bit dependency mask with the RGB result. An energy change to point/spot light i invalidates samples depending on bit i modulo 64. Collisions can only increase the number of samples retraced. Zero and sub-threshold contributions are marked to handle later increases in intensity. CPU replays depend on every bit. The device evaluates all lights for each dirty sample in original order. Near-emitter indices are remapped before CPU resolution. Keys include the scene, batch sample layout and PVS contents. A missing, stale, truncated or corrupt record triggers recomputation.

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

## Historical Vulkan Musicbox measurements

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
