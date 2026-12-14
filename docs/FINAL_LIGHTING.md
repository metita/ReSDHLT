# Final lighting beta 0.26.0-beta.1

The Windows build uses x64 and AVX2 for RAD. The GPU backend uses Vulkan compute. Keep the GUI and tools directory together. Existing project settings are preserved when opening older profiles. Choose a preset to apply new defaults explicitly.

## Rendering

- CPU studio shadows use a three-dimensional binned SAH BVH with threaded skip indices. Triangle, alpha and legacy box/hull tests remain the narrow phase.
- PCF 2–8 works with Vulkan. Each receiver reuses the validity of its rotated taps across lights. The CPU caches tap positions as well. The four-corner early exit is preserved. The shader is specialized for the selected grid.
- Vulkan AO includes the packed studio and opaque brush geometry. Unsupported intersections and stack overflow request a CPU retry. Batch limits depend on the number of directions. The log separates GPU BSP, GPU model and CPU work.
- Consecutive gather chunks keep geometry, lights and staging resources resident when capacity is sufficient. Only the two visibility tables are replaced. Buffers are released at the end of the phase.
- Automatic selection accounts for PCF and for heavy AO even with few direct lights. With at least 512 faces, global AO level 4 or 5, or level 3 with shadow models, can select Vulkan. Direct-only AO still uses CPU gathering.
- GPU precision and edge handling can affect lighting. Compare in the target game before adopting the beta. The measured deltas for one BSP are not guarantees for another map or device.

## Caching and diagnosis

Use `-incremental` and keep the map path stable. CSG preserves the .inc graph. The new schema includes shadow geometry, model files, masked texture data, device and settings, and excludes ordinary light energy keys. Dynamic opaque styles bypass graph reuse. Earlier transfer files are rejected.

Vulkan global AO writes a separate .bsp.aocache file. Each batch must match the scene fingerprint, AO parameters, positions, normals, ordering and backend, with an intact checksum. On a mismatch the remaining batches are computed again. A completed temporary file replaces the cache after the gather phase. These files are disposable and do not ship with the map. Disable incremental mode to bypass caches. Direct light and bounce accumulation still run after a light edit.

Use -profile for per-batch AO costs. Wall times for GPU dispatch, AO and CPU work can overlap. Do not add the reported phase timers to derive total elapsed time.

- SDHLT_GPU_AO_MODELS=0 keeps AO near models on the CPU, while compatible GPU work stays enabled. The optional ReSDHLT-AO-CPU.cmd launcher sets this for the child GUI only.
- SDHLT_GPU_PCF=0 forces CPU direct gathering when PCF is active.
- For a CPU-only reference, omit GPU flags and disable the incremental cache.

## Reproduction

Build the five tools, then run the following from the source root, adjusting the binary directory for your CMake configuration. The last two tests require Vulkan. The PCF test also accepts --reference-dir pointing to the previous RAD binary directory.

    python tests/incremental_rad.py --tools-dir build/local/bin
    python tests/pcf_gpu.py --tools-dir build/local/bin
    python tests/ao_cache.py --tools-dir build/local/bin
    cargo test --locked --release --manifest-path gui/Cargo.toml --bin resdhlt-gui

On Musicbox, use an isolated copy of the BSP and its matching texture lights, WAD, .ext and model assets. The comparison used the map's custom exposure. This setting triggers the existing warning for -scale other than 2 and is specific to the test. It is not a recommended default.

    sdHLRAD -threads 4 -gpu -profile -extra -aoall -aolevel 4 -aoopacity 0.7 -aoscale 96 -chop 64 -texchop 32 -bounce 8 -scale 0.315 -ambient 0.07 0.083 0.117 -moddir assets -incremental musicbox

Restore the same input BSP for each run. Clear the two disposable cache files for a cold run. Keep them for the repeat. Compare BSP lump 8 for lighting and all other lumps separately. The reference run used SDHLT_GPU_AO_MODELS=0 and omitted -incremental. The PCF benchmark replaced the settings with PCF 2, AO 3 and 12 bounces. No level geometry, textures or model assets are included in the repository.
