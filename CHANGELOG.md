# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [2.10.2] - 2026-12-30

- Prefer tiled CPU direct lighting in sdHLRAD GPU auto mode when many sun
  directions dominate PCF work. Preserve sunlight spread, shadow settings
  and the existing GPU transfer policy. Forced Vulkan remains available.

## [2.10.1] - 2026-12-30

- Accept up to 96 vertices per CSG polygon in sdHLBSP, including collision
  hulls. Split large draw faces to retain the 28-edge output limit even
  with `-notjunc`. Report the actual vertex count and limit on failure.

## [2.10.0] - 2026-12-30

- Add `NULLDETAIL` tool texture (with `DETAILBRUSH` alias and optional `1`–`9`
  level suffix) in `sdHLCSG` and `sdhlt.wad`: discards the painted face like
  `NULL` and promotes only that solid brush to a higher `detaillevel`
  (`chopdown = 0`) while keeping full collision on hull 0 and clip hulls 1–3,
  preventing detail brushes inside brush entities (such as bars in a
  `func_door`) from chopping adjacent frame faces.

## [2.9.0] - 2026-12-27

- RAD can overlap tiled CPU lighting with Vulkan ambient occlusion. A bounded
  queue keeps work moving while the GPU rests. Dense AO and direct lighting
  kernels trace independent rays in parallel and sum them in the original order.
- Added `-gpuduty 1..100` and Vulkan timing counters under `-profile`. New GUI
  profiles start with half the logical CPU threads, low priority and automatic
  Vulkan at 50% duty. Quality presets keep hardware settings. Existing projects
  and command-line defaults retain their previous behavior.
- Reuse PCF visibility across neighboring receivers with their own texture
  grids. Share clear paths to nearby emitters, cull distant models and skip
  repeated AO traces on flat surfaces. Sampling levels and bounce counts stay
  unchanged.
- CSG clips only the needed polygon half. BSP scores split planes in compact
  face ranges. VIS reuses portal projections and reserves space for the
  wrapping vertex when clipping a 128-point winding.
- Added [paired benchmarks](docs/PERFORMANCE_2_9.md) for the four presets,
  generated model and brush fixtures, per-lump comparisons and an optional
  NVIDIA utilization guard for benchmark runs.

## [2.8.0] - 2026-12-20

- Added final lightmap color grading to sdHLRAD and the GUI. Adjust contrast,
  saturation, exposure, temperature and vibrance, or load a trilinear 3D
  `.cube` LUT (2 to 65 points per axis).
- Grading runs during threaded lightmap finalization on both CPU and Vulkan
  builds. Neutral settings preserve the original output. Changing the grade
  can reuse the filtered face cache.

## [2.7.0] - 2026-12-18

- Major byte-exact CPU RAD speedups across Draft, Recommended, Release, and
  Cinematic presets (iterative `TestLine_r`, exact sky/sun beam proofs with
  opaque/studio Minkowski culling, exact valid-tap PCF tile/sub-tile hulls
  enabled from `-pcf 2`, thin-wall virtual single-leaf-pair AO with contiguous
  SoA rays, lazy diffuse sky tables, SBO `Winding`, and right-sized setup buffers).
- Harden Vulkan direct gather and AO against `VK_ERROR_DEVICE_LOST` on AMD
  Polaris (e.g. RX 570) and older drivers: account for diffuse sky dome rays
  and studio/opaque BVH models in `DirectGatherSchedule`, validate
  `maxStorageBufferRange` and workgroup limits in `gather_begin`/`ao_begin`,
  defensively ensure sky parent tables, and sanitize alpha texture dimensions
  and UVs in `ExportStudioBVH`.

## [2.6.0] - 2026-12-17

- Reuse exact BSP geometry, portal and extent files, and VIS lump/leaf offsets
  in all four GUI presets on compatible repeated builds.
- Index CSG's axial planes by distance while keeping original plane selection.
- Reserve disk headroom for BSP output before writing optional RAD face caches.
- Cover warm/cold equality, invalidated inputs and corrupt caches in CI.

## [2.5.2] - 2026-12-17

- Enable incremental and face caching by default in the GUI, including Draft
  and Recommended. Existing saved options, CLI defaults, and lighting
  quality remain unchanged.
- Verify every preset produces an identical BSP with cold and warm caches.

## [2.5.1] - 2026-12-17

- Package the CPU face cache on Windows. Isolate the Windows SDK from lighting
  math to prevent legacy SDK macros colliding with shader-related names.

## [2.5.0] - 2026-12-17 (source tag only)

- CPU RAD can reuse completed face and patch lighting, including when the
  selected GPU is unavailable. Compatible light-energy edits only recalculate
  affected faces; geometry-only ambient occlusion remains reusable.
- Verify the full CPU cache before applying it, and use a separate bounded
  sidecar from Vulkan. Keep animated lightstyles on the uncached CPU path.
- Enable the existing face-cache option on CPU in the GUI for new Release
  and Cinematic presets without changing saved project choices.

## [2.4.0] - 2026-12-17

- Vulkan direct lighting can recover from a slow, successful first submit.
  Dense-scene limits and failure quarantine are unchanged; no failed work
  is resubmitted.
- Batch Vulkan gather table transfers when the staging budget permits, and
  retain visible-leaf buffers between chunks when their capacity suffices.
- Includes the CPU RAD optimizations below. Fixes the Windows test invocation
  that prevented 2.3.0 from being packaged.

## [2.3.0] - 2026-12-17 (source tag only)

- CPU RAD reuses ordered ambient-occlusion ray weights for exactly matching
  normals, and skips only BSP traversal already proven common to each ray
  group.
- Soft shadows reuse the existing conservative ray-bundle proof even when
  visibility exposes only a small group of lights.
- Windows releases and CI compare the new and legacy CPU shadow paths byte
  for byte, including a tilted room and a multi-room grid.

## [2.2.0] - 2026-12-17

- BSP uses a spatial index for large coplanar face lists, keeping the same
  merge order and tolerances. On the large test grid BSP took 77% less time
  and generated identical files.
- Windows portable and AVX2 packages compare indexed and legacy geometry in
  the same build before signing. RAD and project presets are unchanged.

## [2.1.0] - 2026-12-17

- CSG indexes brush bounds per collision hull, testing nearby brushes in the
  original order instead of scanning the whole model for every brush.
- BSP indexes long T-junction edge lists and stops rescanning edges that did
  not change after inserting a point.
- VIS uses exact winding bounds for axial portals, keeps the polygon test for
  tilted portals, and assembles visibility rows without redundant leaf scans.
- Windows packages run a CSG, BSP and VIS geometry regression in addition to
  the RAD preset tests before signing. Project presets and cache formats are
  unchanged.

## [2.0.0] - 2026-12-17

- Stream validated incremental face caches through bounded I/O buffers.
- Calculate position grids on demand for partial relights.
- Reuse CPU shadow visibility across uniform tiles and compact FLOAT16 bounce memory.
- Build and validate deep Vulkan retries only when needed. Offer optional workgroup tuning.
- Preserve visibility when adaptive RAD runs on a BSP that has not passed VIS.
- Test the packaged Windows variants before publication.

## [1.0.1] - 2026-12-17

### Fixed

- Report the exact Vulkan gather failure and quarantine the backend after an uncertain completion, so CPU recovery does not reuse or reset in-flight work.
- Size Vulkan batches using measured costs without repeatedly dispatching single samples when larger groups are still viable.

### Performance

- Reuse conservative distance filtering by tile in dense CPU PCF workloads, without changing the shadow taps, light order or lighting cutoff.

## [1.0.0] - 2026-12-14

- Redesign the bilingual desktop workspace around map selection, quality, destination and progress. Add Ctrl+O and diagnostic hints.
- Merge identical direct queries, overlap Vulkan AO with CPU work and group form factors by geometry before restoring their original order.
- Reuse filtered face samples, global AO and patch lighting with -facecache. Skip position maps on full hits. Release and Cinema enable this for compatible Vulkan runs.
- Compact lightmap scratch storage by active styles and precompute filter weights and wall masks.
- Deduplicate identical AO queries and accelerate model traversal and BSP classification on Vulkan.
- Batch sparse visibility across leaves and build ordered emitter rows for CPU transfers.
- Add a regression suite for relighting, settings changes, damaged files and independent fresh solves.

## 0.27.0-beta.1

- Reuse direct samples across point/spot energy edits with dependency masks and checksummed batches.
- Add adaptive PCF on CPU and Vulkan, including diffuse sky filtering.
- Add multi-bounce Vulkan with a resident transfer graph and optional CPU/GPU convergence.
- Expose four optional controls in English and Spanish. Add three procedural regression suites.

## 0.26.0-beta.1

- Accelerate CPU studio shadows with a 3D SAH BVH and cache rotated PCF samples.
- Add Vulkan PCF and model-aware global AO with per-sample fallback. Reuse scene buffers between face batches.
- Keep compatible transfer caches after light edits. Add checksummed global AO batch caching under -incremental.
- Update Release and add Cinema, an incremental toggle, diagnostics and an optional CPU model AO launcher.
- Add procedural regression tests for PCF, transfer caching and AO reuse. See docs/FINAL_LIGHTING.md.

## [0.25.14] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD` GPU hang / AMD RX 580 TDR):**
  - Replaced infinite `~0ull` timeouts on all `vkWaitForFences` calls in
    `gpu.cpp` with a 15-second finite timeout (`GPU_FENCE_TIMEOUT_NS`), so a
    wedged GPU driver or Windows TDR can never freeze `sdHLRAD` indefinitely
    and instead cleanly falls back to CPU.
  - Reduced `AO_BATCH_SAMPLES` from `65536` to `16384` in `gpu_gather.cpp`
    (4× smaller GPU AO dispatches, keeping older GPUs like Radeon RX 580 and
    GTX 750 Ti well under Windows' 2-second TDR limit at `-aolevel 3`), and
    disabled GPU AO immediately after any failed AO dispatch instead of
    retrying remaining batches.

## [0.25.13] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD` 64-bit external `*T.mdl` studio model crash):** fixed a
  long-standing 64-bit struct-layout bug in `common/studio.h` where
  `studiohdr_t` checked `#if defined(HLRAD)` instead of `SDHLRAD`, causing
  `sizeof(studiohdr_t)` to be `256` bytes instead of the on-disk `244` bytes.
  Whenever a map loaded any GoldSrc model with an external `*T.mdl` texture
  file (such as Half-Life's `uplant1.mdl`, `uplant2.mdl`, `uplant3.mdl`,
  `barney.mdl`, `scientist.mdl`, etc.) with `-studioshadowall`, merging the
  `*T.mdl` shifted `mstudiotexture_t` by 12 bytes and caused an immediate
  Access Violation (`0xC0000005`) in `BuildFacelights` on both CPU and GPU.
  - Added `static_assert(sizeof(studiohdr_t) == 244)` to prevent regressions.
  - Relocated `textureindex`, `skinindex`, and `texturedataindex` directly from
    the `*T.mdl` header in `LoadStudioModel`.
  - Replaced 32-bit `long` pointer cast in `STRUCT_FROM_LINK` (`meshtrace.h`)
    with `offsetof`.

## [0.25.12] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD` `-studioshadowall` crashes):** hardened `LoadStudioModel`
  (`studio.cpp`) and `CMeshDesc::StudioConstructMesh` (`meshdesc.cpp`) against
  corrupt/unusual `.mdl` files:
  - Replaced fixed-size `malloc(totalVertSize * 8)` / `* 24` buffers with
    dynamically grown `std::vector`s to eliminate heap buffer overflows on
    models with heavy UV seams or triangle strips.
  - Checked `q_exists(texpath)` and header bounds before loading external
    `<name>T.mdl` texture models (warning and skipping the model instead of
    aborting/crashing).
  - Validated `IDST` header magic, version `10`, `numbones <= MAXSTUDIOBONES`,
    `numseq`, `numbodyparts`, `numtextures`, `base > 0`, `body >= 0`, bone
    parents, skin/texture/vertex indices, and cleaned up failed models instead
    of incrementing `num_models`.
- **RAD (`sdHLRAD` opaque BVH):** switched `BuildOpaqueBVH_r` to balanced
  median splits (`std::nth_element`) so tree depth is guaranteed `<= ceil(log2(N))`
  and traversal stack can never overflow.
- **Logging (Windows):** `Safe_WriteLog` now calls `fflush(CompileLog)` after
  each log write (matching Linux) so `.log` files never lose the last 4 KB if a
  tool terminates abnormally.

## [0.25.11] - 2026-12-07

### Changed
- **RAD (`sdHLRAD` 100% lossless CPU speedups):**
  - Added exact BSP sphere classification (`FindTnodeForSphere` +
    `TestLineFromNode`) in `AmbientOcclusionAlpha`: samples whose `g_ao_scale`
    sphere lies strictly inside a single non-solid BSP leaf (with no nearby
    opaque/studio geometry) return `0.0` immediately without tracing AO rays,
    and all other AO rays start from the lowest enclosing BSP node instead of
    world root `0`.
  - Built a flat binary CPU BVH over opaque brush entities in
    `BuildOpaqueBounds` (`TestOpaqueBVH` + `OpaqueSphereNearAny`), replacing
    the linear per-ray scan over all opaque models in
    `TestSegmentAgainstOpaqueListFull` and fixing `AmbientOcclusionAlpha` so
    opaque brush tests only run for samples actually within `g_ao_scale` of an
    opaque model.
  - Verified **1.86× speedup** (`27.18s → 14.59s`) with **100% bit-identical
    lightmaps** (`0` byte differences across `1,239,555` bytes) on `fh1.bsp`
    (`-extra -aoall -softsky 1`).

## [0.25.10] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD` lighting correctness):** removed five lossy approximations
  introduced in `v0.25.x` that caused severe lightmap banding, light leaks, and
  missing shadows on complex maps (reported on `fh1.bsp`):
  - Removed the 2×2 coarse-to-fine lightmap fast path in `CalcLightmap` (which
    caused striped/checkerboard luxel artifacts, stale `lmcache` style bleed,
    and skipped nudged-sample handling).
  - Removed the coarse `probe_level = 2` sky shortcut in `GatherSampleLight`
    (which silently downgraded `-skylevel 4..6` on partially occluded surfaces,
    dropped skylight through narrow openings, and skipped studio-model shadows).
  - Removed the 9-ray coarse AO probe and `qmin(g_ao_level, 2)` clamp in
    `AmbientOcclusionAlpha` (which silently downgraded `-aolevel 3+` and missed
    narrow occluders).
  - Removed the unconditional `RunClusteredRadiosity` bypass and fast IDW
    `AddPatchLights` bypass, restoring exact patch-to-patch radiosity,
    Delaunay patch triangulation (`CreateTriangulations`), and exact winding
    clipping in `AddSamplesToPatches`.
  - Removed `t_face_cull` plane/bbox light culling and the forced default
    `0.02` lightskip cutoff when `-lightskip` is `0`, and fixed direct-light
    studio shadow testing when a map has studio models without opaque brush
    entities (`g_opaque_face_count > 0 || num_models > 0`).
  - Retains all lossless speedups (analytical Lambert `CalcSightArea`, 2D
    half-space `FindFacePositions`, fast `BounceLight`, native GPU opaque brush
    raytracing, and opt-in `-extraadapt`).

## [0.25.9] - 2026-12-07

### Changed
- **GUI (Tuned Presets):**
  - *Recommended* (startup default): now enables `-lmoptimize`,
    `-blurclamp 1`, `-gpuauto`, and `ao_level = 2` for the best quality/speed
    sweet spot out of the box.
  - *Release*: now adds `-aoall -aolevel 2`, `-studioshadowall`, and
    `-gridsubdivide` (replacing the wasteful `-skylevel 7` override).
  - *Draft*: explicitly disables `-lmoptimize`, `-gridsubdivide`,
    `-ao`, and `-blurclamp` for fastest iteration.

## [0.25.8] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD` `-pcf`):** fixed broken/pitch-black lighting on brush
  entities with an `origin` (`PCFPlaneForFace` now subtracts `g_face_offset`
  projection so world-space taps match model-local `texbounds`), fixed black
  luxels on narrow trims/corners (`tested == 0` now falls back to testing the
  sample center instead of returning `0.0`), and rejected rotated PCF taps that
  cross perpendicular walls into solid geometry (`TestLine(pos, tap) !=
  CONTENTS_EMPTY`).
- **RAD (`sdHLRAD` `-pcf` performance):** added per-face `thread_local` caching
  for `PCFPlaneForFace` and 4-corner adaptive early-out in `PCFVisibility`
  (skipping interior taps when all 4 corners agree, cutting `-pcf` compile
  times dramatically in open lit and deep-shadow regions).

### Changed
- **GUI:** moved GPU acceleration out of *Avanzado* into its own dedicated card
  with clearer EN/ES documentation recommending `-gpuauto` (automatic CPU/GPU
  selection per map).

## [0.25.7] - 2026-12-07

### Changed
- **RAD (`sdHLRAD`):** extended `-extraadapt` GPU adaptive sampling to support
  `-aoall` (including AO edge detection and bilinear AO interpolation on flat
  luxels), studio models, and opaque brush entities (`ResolveStudioItems` +
  `ComputeChunkAO` in both adaptive passes), while keeping default `-gpu` /
  `-gpuauto` on the pipelined CPU+GPU overlap path.
- **RAD (`sdHLRAD`):** streamlined CPU `AmbientOcclusionAlpha` to a single
  hemisphere dot-product pass on stack (and included studio models in the
  coarse AO probe check).

## [0.25.6] - 2026-12-07

### Added
- **RAD (`sdHLRAD` GPU):** native GPU raytracing support for opaque brush
  entities (`zhlt_lightflags 2`, `func_wall`/`func_detail`/`func_door`,
  including `{` alpha-tested grates/fences) via the existing GPU BVH, plus
  per-sample CPU fallback for tinted transparent glass (`zhlt_customshadow`)
  and switchable-style opaque entities. Maps with opaque brush entities now run
  on GPU instead of falling back to CPU with the opaque-entity warning.

## [0.25.5] - 2026-12-07

### Changed
- **RAD (`sdHLRAD`):** replaced brute-force 4,098-ray sphere sampling in
  `CalcSightArea` (standard `lighting_power == 1.0`) with the exact analytical
  Lambert contour integral (Baum, Rushmeier & Winget 1989) clipped to the
  receiver hemisphere — ~10× faster GPU `near pairs` (`11.44 s → 1.14 s`) and
  faster CPU `BuildFacelights` (`15.41 s → 11.44 s`) on texlight-heavy maps,
  with higher geometric precision and zero sphere-sampling quantization noise.
- **RAD (`sdHLRAD`):** recalibrated `-gpuauto` to count only active `step == 0`
  direct lights (excluding `topatch` lights) and raised the GPU crossover to
  `400` active lights or `64` sun rays so small/medium maps stay on the fast
  CPU path while heavy maps use GPU.
- **RAD (`sdHLRAD`):** added exact 2D half-space interior/exterior fast path in
  `FindFacePositions` / `CalcSinglePosition` to avoid per-cell `Winding`
  allocations and clips, plus exact `d2` lightskip pre-rejection before
  `VectorNormalize` in `GatherSampleLight` / `GatherLightsForPVS`.

## [0.25.4] - 2026-12-07

### Changed
- **RAD (`sdHLRAD`):** parallelized `EmbedLightmapInTextures` palette
  quantization and mipmap generation across all CPU threads while keeping
  texinfo emission and deduplication deterministic (**~14× faster** embedded
  lightmap baking, bit-identical BSP output).
- **RAD (`sdHLRAD`):** added exact emitter back-face culling (against
  `l->normal`) and AABB distance culling for `emit_surface` (texlights) and
  `emit_spotlight` in `GatherLightsForPVS`, cutting `BuildFacelights` time on
  maps with hundreds/thousands of texlights with bit-identical output.

## [0.25.3] - 2026-12-07

### Changed
- **RAD (`sdHLRAD`):** enabled exact per-face AABB distance light culling on
  Phong-smoothed (`-smooth`) and translucent faces (skipping only the normal
  half-space test on those faces), accelerating `BuildFacelights` on high-light
  maps with bit-identical lighting.
- **RAD (`sdHLRAD`):** added `translucent_b` / `translucent_v` back-face
  transmission support to `RunClusteredRadiosity` so maps with translucent
  surfaces stay on the fast clustered radiosity path.

## [0.25.2] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD`):** replaced `FindPositionOnFaceFast` with
  `FindInteriorPositionFast` (strictly interior, non-nudged points only) and
  restored `FindFacePositions` grid `density = 3.0`, fixing missing
  cross-face edge smoothing and displaced shadow samples on curved/terrain
  geometry.
- **RAD (`sdHLRAD`):** bypassed the 2×2 coarse-to-fine path on Phong-smoothed
  faces (`s_face_has_smooth`), blended bounced light across smooth-edge
  neighbors (1–2 hops) in `AddPatchLights`, and restored default light-cull
  skip threshold to `0.001`.
- **VIS (`sdHLVIS`):** raised `MAX_PORTAL_VISITS` to `4096` so large
  multi-room/corridor maps preserve tight PVS and low in-game `wpoly`.

## [0.25.1] - 2026-12-07

### Fixed
- **RAD (`sdHLRAD`):** restored full `g_blur` lightmap smoothing (removed the
  `WALLFLAG_SMOOTH` blur skip) and tightened adaptive 2×2 / `-extra` thresholds
  (`interp_thresh = 4.0`, `edge_thresh = 6.0`) so shadow transitions and smooth
  gradients blur cleanly.
- **VIS (`sdHLVIS`):** raised `MAX_PORTAL_VISITS` from `16` to `256` to prevent
  inflated PVS / `wpoly` counts in corridor and multi-room maps while keeping
  ~180×–210× speedups on open maps.

### Changed
- **RAD (`sdHLRAD`):** extended hierarchical clustered radiosity to support
  `-rgbtransfers`, `-customshadowwithbounce`, and multiple light styles (shared
  RGB cluster transfers across all active styles).

## [0.25.0] - 2026-12-07

### Added
- Benchmark script `scripts/perf100x_bench.py` for end-to-end 4-stage compile
  timing, WAD resolution, and BSP lump/lightmap comparison.

### Changed
- **VIS (`sdHLVIS`):** budgeted conservative `RecursiveLeafFlow`
  (`MAX_PORTAL_VISITS = 16`) and lock-free flow worker — guarantees a valid
  superset PVS (zero HOM) while delivering up to **750× faster** `-full` VIS on
  open/complex maps.
- **RAD (`sdHLRAD`):**
  - Fused hierarchical clustered radiosity (`192 u` face clusters) with
    coplanar cluster smoothing and coplanar-neighbor IDW interpolation in
    `AddPatchLights` (seamless bounced lighting across brush seams, >100× faster
    than O(P²) patch transfers).
  - AVX2 SoA bounce kernel (`GatherLightFast`, 8-wide `FLOAT16` FMA decode) for
    legacy transfer paths.
  - 2×2 coarse-to-fine adaptive luxel lighting with sparse 3×3 `-extra`
    refinement on discontinuities, 2-stage hierarchical `-aoall` ambient
    occlusion, per-face PVS light culling, zero-allocation sample position
    lookups, `thread_local` lightmap/patch buffers, and fast 2D box-overlap
    `AddSamplesToPatches`.
- **CSG & BSP (`sdHLCSG`, `sdHLBSP`):** binary intermediate `.p0`–`.p3` /
  `.b0`–`.b3` I/O (`PBIN`/`BBIN` with automatic ASCII fallback) with 256 KB
  stdio buffers, zero-allocation in-place colinear point removal in `SplitFace`,
  parallel `CreateBrinkinfo`, and tuned `BuildSurfaceTree_r` leaf thresholds.
- **Docs:** rewrote `README.md` from scratch with up-to-date benchmarks,
  features, flags, and build instructions.

## [0.24.0] - 2026-11-27

### Added
- RAD: full Vulkan GPU raytracing for studio model shadows (`-studioshadow` /
  `-studioshadowall`), using a per-model flat binary BVH with Möller-Trumbore
  intersection and 1-bit per-pixel alpha masks for `STUDIO_NF_TRANSPARENT`
  textures. Maps with studio models no longer fall back to CPU gather.
- RAD: dedicated Vulkan compute shader (`ao.comp`) for ray-traced ambient
  occlusion under `-aoall`, unlocking GPU gather when `-aoall` is enabled.
- RAD: GPU-accelerated `BuildVisLeafs` for both normal and sparse vismatrices
  via a persistent Vulkan BSP trace session (`trace_begin` / `trace_run` /
  `trace_end`).
- RAD: optional `-extraadapt [threshold]` flag for adaptive `-extra`
  supersampling (off by default).

### Changed
- RAD: GPU gather now supports deep BSP trees up to depth 192 (`d96`, `d128`,
  `d192`) using a compact `d32` / single-style (`s1_d32`) fast path that only
  re-dispatches overflowing samples on the deeper pipeline.
- RAD: `-gpuauto` now counts `light_environment` sun-spread rays (`numsunnormals`)
  so outdoor maps with `_spread` use the GPU automatically.
- RAD: 13-probe adaptive sun-cone early-out for spread `light_environment`
  entities (CPU and GPU), 2-level coarse-to-fine sky dome for `-softsky`
  (CPU and GPU), and automatic merging of identical `light_environment` entities.
- RAD: replaced AABB-vs-AABB studio model intersection on CPU with an exact
  ray-segment slab test and global union AABB early-out.

## [0.23.0] - 2026-11-20

### Added
- VIS: `info_portal` can now target any entity with a targetname, brush entities
  included (every leaf their faces touch, offset by the entity origin), and not
  only an `info_leaf`. `target` takes several names separated by semicolons.
  `neighbor` grows layers of leaves around the `info_portal` and the new
  `targetneighbor` around the target (max 16 each). `reverse` seals those
  leaves off instead of opening them and `oneway` limits the link to the
  `info_portal` side. Ported from SDHLT v1.3.1, written by seedee.
- VIS: warning when a brush entity's bounding box overlaps more than 48 leaves,
  because the engine then falls back to a coarser visibility test for it.

### Changed
- VIS: `info_portal` links are two-way by default, the target side also sees
  the source side unless `oneway` is set. `info_leaf` is gone: use any entity
  with a targetname (for example `info_target`).

### Fixed
- VIS: several `info_portal` in one leaf no longer overwrite each other's
  `neighbor` depth, a missing target no longer links to a bogus leaf and the
  links survive `-maxdistance`.
- GUI tests: the check of the published release read the files left after
  unpacking, and on the Windows runners `resdhlt-gui.exe` sometimes was not
  there even though the zip has it. It now reads the zip index and only warns
  about a file missing after unpacking.

## [0.22.3] - 2026-11-20

### Fixed
- RAD: on Linux builds, a map with a studio model (`cycler`, `env_model` and
  similar) could crash with a segmentation fault while loading the model's
  collision mesh. The sequence group's `data` field was read at the wrong file
  offset because the structure holds a pointer, which is 8 bytes on 64-bit.
  The animation of sequence group 0 is now found from `animindex` alone, the
  way the engine does it.

## [0.22.2] - 2026-10-30

### Fixed
- RAD: builds made with clang at `-O2` or higher stopped on startup with
  "Compatability test failed", which also asked to disable a macro that no
  longer exists. Packing an RGB transfer shifted each component by its distance
  from the largest one, and a zero component needs a shift far wider than the
  value. Clang discarded the packed value. A component that far below the
  largest one is now zero.
- RAD: with that check passing, clang builds lit maps wrongly under
  `-rgbtransfers -rgbcompress 1` or `2`, because reading the top bits of a word
  also shifted by the full width. Those compiles now match GCC and MSVC byte
  for byte.
- GUI: extra parameters that start with a bare word, like the tool's name in
  `hlcsg -hullfile giant.hull`, now block the compile with a clear message.
  The tool took that word as the map and then stopped with "Unknown option" on
  the real map path.

## [0.22.1] - 2026-10-19

### Fixed
- RAD: `zhlt_embedlightmap` on water no longer leaves a dark grid on the
  surface (#6). The engine maps water textures its own way (no texture shift,
  one repeat every 64 units whatever the size, an 8 unit wave warp) and the
  bake assumed the mapping of ordinary faces, so each face's lightmap was
  drawn shrunk into 64 unit tiles, borders included. Water faces are now baked
  into a texture that repeats every 128 units, with the texinfo scaled to
  match, a margin of edge light wider than the warp, and the water texture
  sampled at its in-game scale. All the faces of a texinfo share the period,
  so the pattern and the warp carry on across their edges. Measured on a
  solid-colour copy of the map in the report, the light jump across face
  edges went from 14.4 to 0.7 (0.2 inside a face).
- BSP: the water of `zhlt_embedlightmap` entities is subdivided into 80 unit
  pieces, so RAD's period stays at 128 units and the waves warp twice as far
  as on plain water rather than five times. Other faces and water without the
  key compile to the same `.bsp` as before.

## [0.22.0] - 2026-10-19

### Added
- GUI: English interface. The GUI opens in the system language (Spanish on a
  Spanish Windows, English on anything else) and the 🌐 button in the top bar
  pins either one; the choice is saved with the projects. Spanish stays the
  source language: each text is the key into `gui/lang/<code>.json`, and
  `cargo test`, now part of CI, fails when a text has no translation, a
  translation has no text, or their placeholders differ. A new language is one
  JSON file and one line in `gui/src/i18n.rs`.

## [0.21.0] - 2026-10-09

### Changed
- RAD: samples gather light in blocks of 8x8 lightmap-cache points. A block
  drops, once, every light that each of its samples would have dropped one by
  one: behind the light's plane or the surface, outside a spot cone, or under
  `-lightskip` with the distance and both cosines bounded over the block. The
  list keeps the PVS order, so the sums are the same. On fp_squidgame_thno the
  light loop went from 1,469 million iterations to 190 million.
- RAD: shadow rays are proven in bundles. The first ray of a block toward a
  light is traced; if it gets through, the whole bundle from the block's box to
  the light is walked down the BSP, clipping it at every plane the way
  TestLine splits a ray, and when it only meets leaves of one contents no
  sample of the block traces that ray. If it is blocked, the leaf that stopped
  it is tested against the bundle's corners: when all of them cross it, so does
  every ray. On fp_squidgame_thno 25 million of 168 million rays are still
  traced, on ze_sanctorum 34 of 99 million.
- RAD: BuildVisLeafs proves patch pairs the same way, between the patches of
  one face in one leaf and a target face, when there are at least 8 pairs to
  save.
- RAD: with `-vismatrix auto` and the GPU, maps under 32,768 patches keep the
  plain matrix on the CPU. The GPU transfer factors only beat it on the largest
  maps; on fp_squidgame_thno they took 3.5 s against 1.2 s, on guard 2.1 s
  against 0.6 s. The GPU still gathers the direct light, and the result is now
  the CPU's to within a few bytes of ±1.

The `.bsp` RAD writes on the CPU is byte for byte the one 0.20.0 writes on all
eleven maps measured, among them de_inferno, de_aztec and three ZE maps.

## [0.20.0] - 2026-10-06

### Added
- RAD: the `.mdl` files for model shadows are also read from the game. After
  the folder above the map's, RAD looks in `-moddir <folder>` (for example
  `Half-Life/cstrike`), and without it in Counter-Strike in any Steam library.
  In the game it reads `<mod>_addon`, `<mod>`, `<mod>_downloads` and `valve`,
  like the engine. A map compiled outside the game no longer loses the shadows
  of its models.
- GUI: RAD gets `-moddir` from the game folder set for "Try it in the game".

### Fixed
- RAD: player spawns and other `info_`, `light` and `path_` entities no longer
  count as models. Their `model` key (gsg9.mdl on the CS spawns) only tells the
  editor what to draw; the game never shows it, so with `-studioshadowall` they
  cast shadows of players that are not there.
- RAD: a missing model gives one warning with the number of entities using it,
  then the folders it was looked for in, instead of one warning per entity.
- RAD: a model path longer than 63 characters overflowed the model's name.

## [0.19.0] - 2026-10-04

### Added
- RAD: `-studioshadowall` makes every point entity with a `.mdl` model cast a
  shadow (`cycler_sprite` and the like), without `zhlt_studioshadow 1` on each
  one. Models drawn see-through (additive, or any other non-normal
  rendermode under renderamt 255) are left out, and `zhlt_studioshadow 0` opts a
  single model out.
- RAD: a model no longer goes dark from its own shadow. The game lights a whole
  model with one lightmap texel: when the line toward the sun does not reach
  the sky, it follows that direction (straight down without a
  light_environment) and reads the first face it crosses. RAD now walks the BSP
  the same way and keeps that texel, and the samples its blur takes, out of the
  model's own shadow. In a test room a tree right under a light read 69 from its
  own shadow and now reads 159, against 160 for the same tree without shadows.
  The floor right under the model comes out lighter: 25 texels without `-extra`,
  9 with it. `-nostudiolightspot` turns it off.
- RAD: a warning for every `.mdl` the game will draw black because no lightmap
  is found along that line, saying when the origin is inside a solid. The log
  counts how many models the game lights with the sun, with a texel and black.
- GUI: "Shadows from every model" and "Let the model block its own light" in
  the RAD tab.

## [0.18.0] - 2026-10-04

### Added
- BSP: `-gridsubdivide` cuts a face by the lightmap cells it covers instead of
  every 224 units. The engine takes a face that touches 16 cells or fewer along
  each texture axis. The classic rule never counts them: it keeps anything up to
  240 units and cuts the rest every 224, safe wherever the face sits on the
  16-unit grid, but a 256 unit wall that starts on a cell boundary fits exactly
  and still came out as 224 + 32. With the flag BSP counts the cells with the
  engine's own arithmetic and only cuts past 16: on a cell boundary when the new
  vertices land on integer coordinates, through the middle of a cell otherwise.
  The count is repeated when the vertices are welded (a face that welding would
  push over keeps vertices of its own) and once more on the finished file, where
  a face over the limit stops the compile instead of leaving a map that dies
  with "Bad surface extents". Geometry, textures and lighting do not change;
  there are fewer faces to draw and to light:

  | map | faces | with `-gridsubdivide` | |
  |---|---|---|---|
  | ba_coliseum | 815 | 655 | -19.6% |
  | ze_sanctorum | 5882 | 5256 | -10.6% |
  | ba_dust_island | 653 | 576 | -11.8% |
  | ar_pokemon | 363 | 326 | -10.2% |
  | zm_eichen_v2 | 2786 | 2635 | -5.4% |
  | zm_azteca | 1789 | 1730 | -3.3% |
  | fp_squidgame_thno | 7742 | 7494 | -3.2% |

  On zm_eichen_v2 the faces a leaf's PVS sends to the renderer drop from 542 to
  504 on average and from 1090 to 999 in the worst leaf. Off by default, and
  without it BSP writes the same file as 0.17.2. It ignores `-subdivide`. Not
  checked in the game yet: try the map before publishing it.
- GUI: "Subdivide by light cells" in the BSP tab turns `-gridsubdivide` on.
- GUI: "Try it in the game" in the Compile tab. Give it the folder with hl.exe
  or cstrike.exe and it can copy the `.bsp` to `cstrike/maps` after every
  successful compile, open the game on the map, or both; "Try now" and
  "Copy only" do it by hand with the last compiled map. The folder and the
  switches are global, not per project.
- GUI: when a compile ends and the window is not in front, its taskbar button
  asks for attention. "Notify when done" turns it off.

### Changed
- RAD: each bounce is 2.4 times faster. Checking that a transfer is finite went
  through the C runtime, a call into ucrtbase per component and six per patch
  transfer; it now reads the exponent bits. GatherLight also reads each emitting
  patch from a compact array built once per bounce, with the destination style
  of every light already resolved, instead of `patch_t` plus a second array. The
  float operations and their order are the same. fp_squidgame_thno (20,623
  patches, 81.6 million transfers): 0.44 s to 0.18 s per bounce.
- RAD: a sample behind a texlight's plane, or a point light behind the sample's
  surface, is dropped before the vector to the light is normalized instead of
  after. About 7% off BuildFacelights on the CPU.
- BSP: GetEdge finds the reverse of an edge through a map keyed by its two
  vertices instead of scanning every edge of the model, and takes the same
  first match. BSP on fp_squidgame_thno: 0.88 s to 0.73 s.
- All tools: the progress line of `-estimate` (the default on Linux) is redrawn
  every 50 ms instead of once per work unit under the global lock. RAD hands
  out one unit per patch on every bounce.

RAD on fp_squidgame_thno with the GUI's arguments: 16.7 s to 14.6 s with the
GPU, 19.0 s to 16.8 s on the CPU. The `.bsp` is byte for byte the one 0.17.2
writes on the six maps checked, with the GPU and without it, and with `-aoall`,
`-pcf`, `-blurclamp`, `-rgbtransfers` and `-vismatrix sparse`.
docs/BENCHMARKS.md §10 has the measurements and what was tried and left out.

### Fixed
- VIS: running it twice on the same BSP output failed with "Corrupted leaf
  mapping". VIS rewrites the `.prt` for the editor when it finishes, so the
  second run reads portals where it expects leaf counts. The error now says
  that, and to run BSP again first.

## [0.17.2] - 2026-10-02

### Fixed
- RAD (GPU): a Vulkan driver or overlay that crashed while starting took RAD
  down with it, with exit code 0xC0000005 and nothing in the log after the
  visibility matrix. RAD now starts Vulkan without the implicit layers that
  overlays install (RivaTuner, OBS, Overwolf, Steam and the like), and if the
  driver still crashes it says so and goes on with the CPU. An already set
  `VK_LOADER_LAYERS_DISABLE` is respected, and `SDHLT_GPU_LAYERS=1` keeps the
  layers. The settings table shows why there is no GPU instead of "none found".
- RAD: the `-texchop` warning fired for every value under 32 although it talks
  about 16, and ran into the next line of the log.
- GUI: a stage that fails shows its exit code, and names the common crashes
  (0xC0000005 is an invalid memory access). A crashing tool writes nothing to
  its log, so that code was the only trace.

## [0.17.1] - 2026-09-26

### Fixed
- CSG, BSP, VIS, RAD and RIPENT: a map name with a dot of its own lost
  everything after it. `sdHLBSP pl_2.1` worked on `pl_2` and failed with the
  error in `pl_2.log`. Only `.map`, `.bsp` and `.ent` are stripped from the
  name now, in any case, so `pl_2.1`, `pl_2.1.map` and `pl_2.1.bsp` all mean
  `pl_2.1`.
- GUI: maps with a dot in the name (`pl_2.1.map`) failed at BSP with nothing
  in their log. The GUI handed BSP, VIS and RAD the bare name `pl_2.1`, the
  tools took `.1` for an extension and went looking for `pl_2.bsp`, writing
  the error to `pl_2.log`. They now get `pl_2.1.bsp`, and the GUI's own
  checks for `.bsp`, `.p0`-`.p3`, `.hsz` and `.prt` keep the dot as well.

## [0.17.0] - 2026-09-25

### Added
- RAD: `-lightskip #` (default 0.001). A point light, spotlight or texlight
  that could add less than # to a sample, on the 0-255 lightmap scale, gets no
  shadow ray. Sky light is not affected: its thousands of small rays do add up.
  On ze_elysium_b1 it skipped 19% of the shadow rays: GPU 33.7 s to 31.8 s,
  CPU 70.9 s to 65.1 s; 1% of the lighting bytes move by 1/255. `-lightskip 0`
  traces every light and gives the 0.16.0 output byte for byte. The GPU kernel
  applies the same rule.
- RAD: `zhlt_noao 1` on a brush entity keeps ambient occlusion off its faces.

### Fixed
- RAD: ambient occlusion (`-ao`, `-aoall`) no longer darkens the faces of
  entities that move: func_plat, func_door, func_train, func_rotating,
  func_pushable and the rest of that family. The occlusion was baked where the
  entity starts, a func_plat down in its shaft came out dark and stayed dark
  wherever it went.

## [0.16.0] - 2026-09-25

### Changed
- RAD (GPU): the device and the CPU no longer take turns. While the GPU
  gathers one chunk of faces, the CPU collects the next and finishes the
  previous; the texlight near pairs the kernel hands back (3.2 million on
  ze_elysium_b1) are resolved on the thread pool instead of on the single
  thread that fed the device, which had hidden them inside its time. Two
  chunks are alive at once, so each is capped at 256 MB instead of 512 MB.
- RAD: `-vismatrix auto` picks sparse when the GPU transfers are on, since the
  GPU only computes transfer factors for that matrix; the plain matrix stays
  the choice on the CPU.
- RAD: BuildVisLeafs takes the candidate faces of a leaf from the faces of the
  leaves its PVS lists instead of scanning every face of the map, for both
  matrices. 6.7 s to 4.1 s on ze_elysium_b1 with the plain matrix.

RAD on ze_elysium_b1 with the GUI's arguments: 52.4 s in 0.15.0, 33.7 s now
(31.5 s in the best run), same .bsp as 0.15.0's GPU output. On the CPU alone
the .bsp is byte for byte the one 0.14.0 wrote.

## [0.15.0] - 2026-09-25

### Added
- RAD: `-vismatrix auto` takes the plain bit matrix when it needs at most
  512 MB and sparse otherwise. On ze_elysium_b1 (43,376 patches, 112 MB)
  MakeScales went from 14.0 s to 3.4 s with the same output.

### Changed
- RAD: the plain visibility matrix builds twice as fast (9.6 s to 6.2 s on
  ze_elysium_b1): each leaf gets its patches from a list built once instead of
  scanning every patch of the map, and bits are set with an atomic OR instead
  of a global lock.
- RAD: GatherSampleLight gets the lights a PVS can see from a per-thread list
  instead of walking every leaf of the map for every sample, and only checks
  the sky leaves when a sky light asks. Same lights, same order.
- GUI: "Vismatrix" defaults to automatic and "GPU acceleration" defaults to on,
  with the automatic CPU/GPU choice per phase. Projects saved with the old
  defaults move to the new ones once; a value changed by hand stays.

RAD on ze_elysium_b1 with the GUI's arguments: 88.5 s in 0.14.0, 70.5 s now on
the CPU with the same .bsp byte for byte (same on zpa_house, zm_eichen_v2,
zm_azteca and ar_pokemon), and 49 s with the GPU (0.6% of the lighting bytes
change, by 3/255 at most). docs/BENCHMARKS.md §9 has the measurements and the
ideas that did not make it.

## [0.14.0] - 2026-09-25

### Added
- CSG: `-autonull` sets to NULL the world faces a static func_wall hides
  completely: no targetname, rendermode and renderfx 0, no zhlt_invisible or
  zhlt_noclip, every side an opaque texture, and one of its brushes covering the
  whole face plus 1 unit in front of it. They were drawn and lit for nothing.
  Off by default, and the GUI has it in the CSG tab. Without it CSG writes the
  same file as 0.13.0. On the test maps it NULLs the pillar top under a
  func_wall slab and leaves alone the same slab with a targetname or as a
  func_illusionary; the five real test maps have no such face.

### Fixed
- Analysis tab and `hiddenfaces.py`: func_illusionary no longer counts as
  covering what is behind it. It is not solid, so a player can walk into a bush
  and see the floor under it; NULLing that floor would show the void.
- Analysis tab and `holecheck.py`: a spot covered by a static func_wall is not a
  hole, and rays no longer start inside one. With `-autonull` the removed faces
  showed up as holes seen from inside the func_wall.

## [0.13.0] - 2026-09-25

### Added
- GUI: every flag this fork adds now has a control. CSG gets "Deformed brushes" (`-noconvexfix`, `-convexgap`); RAD gets "Shadows and occlusion"
  with ambient occlusion (`-ao` or `-aoall`, scale, opacity, gain, rays, minimum
  weight and color), soft shadows (`-pcf`) and `-blurclamp`. All off by
  default, and left off the command line while they sit at the tool default.
- GUI: an "Analysis" tab that checks a compiled `.bsp` in Rust, without Python:
  see-through holes (aimed at the project's `.map` faces when it matches),
  wpoly per area, faces covered by static entities or buried in world brushes,
  and broken geometry. It runs by itself after every successful compile; each
  finding has a coordinate to copy and each list saves as a pointfile. Results
  match the scripts: same wpoly figures, same geometry counts, same hidden
  faces, and the same hole count on ze_elysium.

### Changed
- CI: no tests in the build or release workflows, cargo dependencies cached,
  and the release builds the tools and the GUI in parallel jobs before a third
  one packages, signs and publishes. The signer runs prebuilt instead of
  through `cargo run`.

## [0.12.0] - 2026-09-25

### Added
- RAD: `-pcf #`, soft shadow edges. Each sample traces # x # shadow rays per
  light over a rotated grid one lightmap texel wide, kept inside the face, and
  scales the light by the share that gets through. Covers light, light_spot and
  light_environment. On zm_eichen_v2 `-pcf 3` took RAD from 2.5 to 3.6 s; on
  ze_elysium, lit by fast texlights, from 42.7 to 43.8 s. Like AO, it runs
  the direct-light gather on the CPU even with `-gpu`.
- RAD: `-blurclamp #` (0 to 1), a bilateral limit on the subsample blend
  (seedee/SDHLT, FIXXOR's idea): a neighbour brighter than the luxel keeps at
  least `1 - #` of its weight, so light no longer bleeds into thin shadows and
  the feet of walls. Each style is normalized by its own weight sum.
- `scripts/wpolymap.py`: counts the world faces each leaf's PVS sends to the
  renderer, prints the distribution and the worst areas, and writes them as a
  pointfile with `--pts`.
- `scripts/hiddenfaces.py`: lists world faces fully covered by a func_wall or
  func_illusionary, entity faces buried in world brushes, and faces no leaf
  draws, with an optional pointfile.

Both RAD flags are off by default. Without them RAD writes the same file as
0.11.0, with and without `-gpu` (checked on zm_eichen_v2 and ze_elysium).
Fast texlights are added at patch level, so neither flag changes the light
they give.

## [0.11.0] - 2026-09-25

### Added
- RAD: ray-traced ambient occlusion ported from seedee/SDHLT (`-ao`,
  `-aoscale`, `-aogain`, `-aolevel`, `-aominweight`, `-aoopacity`,
  `-aocolor`), including upstream's texlight exemption and color fixes. Not
  ported: `-aostats` and `-aostudiomode`, which need the newer studio trace
  controls this RAD does not have. With AO the direct-light gather runs on the
  CPU even under `-gpu`; transfers still use the GPU.
- RAD: `-aoall`, a ReSDHLT extension. Upstream AO only darkens light gathered
  per sample, so maps lit by texlights (fast texlights and bounces are added at
  patch level) got no visible AO. `-aoall` records the occlusion of each point,
  blends it with the same weights as the light and darkens the final light of
  every sample. On ze_elysium: 27% of faces darker, +4% RAD time.
- CSG: `-convexgap #` sets how far the editor solid and the plane solid must
  differ before a non-planar brush is rebuilt.

### Changed
- CSG: non-planar brushes are only rebuilt when the mismatch is at least 0.2
  units (was `ON_EPSILON`). Rebuilding the 1081 candidates of ze_elysium, most
  off by a few hundredths, added 17% to the faces a leaf sees; 48 rebuilds cost
  2% and still close the zpa_house seams.

Without `-ao` or `-aoall`, RAD writes the same file as 0.10.3. Maps with no
non-planar brushes (ar_pokemon, zm_azteca, zm_eichen_v2) compile byte-identical
end to end.

## [0.10.3] - 2026-09-24

### Fixed
- CSG: a map near `MAX_MAP_CLIPNODES` that compiled with 0.10.0 could exceed it
  with 0.10.2. Rebuilt non-planar brushes split bent faces into triangles, and
  every extra side became extra clipnodes (ze_elysium, 1081 rebuilt brushes,
  went from 32083 to over 32767). The clip hulls now expand from the brush as
  written; only what is drawn uses the rebuilt one. ze_elysium is back to 32038
  with `-nohull2`, and the seams stay closed.

## [0.10.2] - 2026-09-24

### Fixed
- BSP: maps that compiled with 0.10.0 could leak with 0.10.1, so no portal file
  and no VIS. The finer portal cut of 0.10.1 turned slits between brushes the
  editor meant to touch (2079.98 against 2080) into real portals, and the
  outside fill went through them. Portals narrower than `ON_EPSILON` are closed
  again for the outside fill, the leak trail and `FillInside`.
- CSG: brushes with non-planar faces left by vertex manipulation are rebuilt as
  the solid the editor shows. A `.map` face is three points, so CSG used to
  build a different solid, up to a unit off, and see-through seams opened
  between neighbouring brushes. For J.A.C.K. and Hammer maps the brush becomes
  the convex hull of the points it writes, plus any corner it never writes,
  snapped to the vertex a neighbouring brush writes when the plane intersection
  put it a fraction of a unit away. Brushes whose points fit their planes are
  untouched. `-noconvexfix` turns it off.

### Changed
- `scripts/holecheck.py` counts a spot as covered when any face the engine
  draws crosses the ray there, not only faces on the node plane, and aims at
  `func_detail` faces too. The 28 spots reported for 0.10.1 were such cases.

## [0.10.1] - 2026-09-24

### Fixed
- BSP: faces built with vertex manipulation no longer vanish in game while the
  editor shows a closed solid. Neighbouring faces left on planes that differ by
  more than CSG merges, yet stay within `ON_EPSILON` of each other, made three
  things go wrong: a node whose portal was clipped away was collapsed together
  with the visible face on it; the portal between the room and the thin empty
  leaf in front of such a face went to the wrong child, so `FillInside` filled
  that leaf; and an ambiguous leaf always became SOLID because of a CSG sliver.
  Nodes that still own faces are kept, node portals are split with a 0.001
  tolerance, and an ambiguous leaf takes the contents covering most of its
  boundary. On 32 generated vertex-manipulated maps the see-through spots went
  from 469 (13 maps) to 28 (2 maps, both with sub-unit deformation); three
  real maps compile to the same geometry as before.

### Added
- `scripts/holecheck.py`: ray-casts a compiled BSP and reports see-through
  holes, optionally aiming at every visible face of the source `.map`.

## [0.10.0] - 2026-09-24

### Fixed
- VIS: `-full` output no longer depends on thread timing. A portal pruned with
  the visbits of whichever portals other threads had finished, so two identical
  multithreaded compiles could write different `.bsp` files. Every thread count
  now writes the same `.bsp` as `-threads 1` (verified on 13 maps, Windows and
  Linux).

### Changed
- VIS: portals flow in a fixed order and a waiting thread helps finish the
  portal it waits for by running subtrees of its recursion. Near-linear scaling
  (5.98x on 12 threads for a 6334-portal map).
- VIS: separator candidates are decided without normalizing the plane when the
  result is certain within twice the rounding error bound, the degenerate-normal
  test no longer needs a `sqrt`, `ChopWinding` counts sides without branches and
  the bitset loops work 64 bits at a time. About 20% less work per flow on one
  thread; output byte-identical.
- CSG: plane lookups use a hash on the quantized normal instead of scanning
  every plane (same plane numbers), and `CSGBrush` runs on all threads with
  per-brush output buffers written in brush order (same `.p`/`.b` files).
  CSG is 1.3x to 2.4x faster on the maps measured.

## [0.9.0] - 2026-08-15
Fork of seedee/SDHLT focused on compile performance and map FPS for Counter-Strike 1.6.

### Changed
- Release security: rotated the Ed25519 signing key, updated the pinned public
  key in the GUI and signer, and stored the matching private seed only in the
  GitHub Actions secret.
- Portability: removed obsolete C++ `register` specifiers so the RAD target
  builds cleanly with Clang in C++17 mode.
- RAD/Vulkan: added a generated style-0 bounce kernel with device-local
  accumulation and a safe CPU fallback. It is enabled for one-bounce runs after
  validating opaque/style-0 inputs; RGB transfers, transparency, custom shadows,
  style remapping, GPU errors, and multi-bounce runs remain on the deterministic
  CPU path. `scripts/gen_spirv.py --only bounce` regenerates only this shader.
- Build hygiene: cleaned the first `/W4` warning tranche in the shared file,
  logging, BSP and CSG paths (assignment-in-condition, signed/unsigned loop
  bounds, shadowed locals and proven initialization cases). The opt-in
  `SDHLT_WARNINGS_AS_ERRORS=ON` build now passes all targets while keeping
  `/W4` visible in normal builds: a documented allowlist isolates the remaining
  legacy RAD/VIS/RIPENT warning debt; warnings outside that allowlist still
  fail the strict build.
- RAD/Vulkan: immutable gather and form-factor scene buffers now use host-visible
  staging plus device-local storage. Sparse form-factor dispatches have two
  independent command-buffer/fence slots, so the next pair batch is submitted
  while the previous result is collected and packed. Transfer counts remain
  identical; the known bounce fixture still has its pre-existing one-byte
  lighting delta (`191` versus `192`) outside the transfer pipeline.
- Releases/updater: every runtime and symbol ZIP now gets a detached Ed25519
  signature (`.sig`) in addition to SHA-256. The updater verifies the exact
  portable ZIP against the pinned public key before unpacking; CI refuses to
  publish if `RESDHLT_ED25519_PRIVATE_KEY_B64` is missing or mismatched.
- Build hygiene: the release signer is a small audited Rust binary and the
  signature key material is never stored in the repository; `--generate-key`
  prints a new seed/public-key pair for rotating the documented CI secret.
- Build/release: the portable build is now the default. The `portable` and
  `avx2` CMake presets use isolated output trees, RelWithDebInfo, optional
  compiler caching, separated symbols, package smoke tests, and SHA-256
  manifests. The traditional `cmake -B build -S .` layout remains available
  for map-editor integrations.
- RAD: `-gpuauto` selects CPU or Vulkan independently for direct-light gather
  and Sparse transfer-factor generation. `-gpu-gather`, `-gpu-transfers`,
  `-nogpu-gather`, and `-nogpu-transfers` expose the phases explicitly. Vulkan
  uploads the immutable form-factor scene once and reuses pair/result buffers
  across bounded dispatches. A CPU/GPU run with six transfer dispatches
  produced the same SHA-256 BSP as the CPU reference.
- GUI: preview and execution now consume the same immutable `CompilePlan`;
  preflight validates stage dependencies and missing tools, cancellation is
  reported separately, destructive controls are locked during jobs, and a
  workspace lock prevents concurrent compiles from corrupting intermediates.
- GUI updater: checks and downloads remain asynchronous, but installation now
  requires an explicit click, the exact portable Windows asset, a matching
  SHA-256 manifest, and a rollback-capable swap. The GUI also refuses a second
  instance so project state cannot be overwritten by two windows.
- RAD: `-gpu` now also computes Sparse patch transfer factors on Vulkan. The
  old path tested the full patch-pair space on the CPU even though the Sparse
  visibility matrix already named the useful pairs. The GPU path walks those
  stored pairs directly, dispatches them in bounded batches, and feeds the
  existing packed transfer lists used by every bounce. RGB transfers,
  translucent patches, custom bounce shadows, and GPU errors fall back to the
  original CPU `MakeScales`. A sealed-room parity test produced the same 95,742
  transfers and differed by one lighting byte (`191` vs `192`) out of 15,102.
- `gui/`: the launch check runs asynchronously and reports available releases,
  but installation always requires the explicit `Actualizar ahora` action.
  The menu checkbox is `Buscar actualizaciones al abrir`; updates are blocked
  while a compile is running.
- `gui/`: when idle the app now asks for a repaint every 30s while update
  checks are enabled. egui sleeps until an input event, and the reply from the
  check thread is not one, so an app left open for days would sit there having
  finished a check nobody ever drained
- RAD: `GatherSampleLight()` no longer computes the `-texlightgap` texture basis
  on every call (two cross products and two divides, ~1M calls per map) when the
  option is off, which is the default; it is built on first use
- RAD: `GatherSampleLight()` clears and scans only the light styles a sample
  actually receives, instead of memsetting 768 bytes and branching over all 64
  on every call
- RAD: `CalcSightArea()`, `CalcSightArea_SpotLight()` and
  `snap_to_winding_noedge()` take their scratch buffers from the stack instead of
  a `malloc`/`free` pair per call
- All three verified byte-identical on `ba_dust_island`. Measured gain is small
  (~1.5-2% of RAD CPU time, at the edge of this machine's noise): the compile is
  dominated by ray casting, not by these overheads
- RAD: `TestLine_r()` walks the BSP in a loop instead of recursing on its three
  tail positions. It is entered ~1.85 billion times per map, so the call
  overhead was worth removing; genuine two-way splits still recurse
- RAD: `TestSegmentAgainstOpaqueList()` first tests the ray against one box
  covering every opaque entity, instead of walking the list per ray
- RAD: samples whose PVS reaches no sky-touching leaf skip the sky loop
  entirely. An indoor luxel was firing 4098 occluded rays at `-skylevel 6`;
  the PVS is conservative, so a negative answer cannot darken anything that was
  lit before. Switches itself off if no sky face is found, rather than risk a
  black map
- `SDHLT_ARCH` (portable by default, with optional `avx2` applied to **RAD
  only**): 4-5% off RAD's CPU time with byte-identical output. RAD only because
  building CSG/BSP/VIS with
  `/arch:AVX2` changed their floating-point output and produced a `koth_sandy`
  .bsp whose vis data made RAD abort with "DecompressVis Overflow" -
  reproducible, and gone as soon as those three are built portably.
  `-DSDHLT_ARCH_ALL=ON` opts into the risky version; `-DSDHLT_ARCH=` builds a
  fully portable set. **An AVX2 build will not start on a CPU older than 2013**
- Combined, all of the above: 5-13% off RAD's CPU time depending on map and run
  (measured on `ba_dust_island` and `koth_sandy`, interleaved pairs, process CPU
  time), with every .bsp byte-identical to the unoptimised build
- `zhlt_embedlightmap` produces 24-34% less texture data. It bakes one texture
  per face, so a map using it grows enormously (measured: 673 KB to 12.5 MB on
  ba_dust_island with 190 faces). Two changes, neither touching the lighting:
  baked textures are no longer rounded up to a power of two (GoldSrc only needs
  multiples of 16, and the rounding wasted up to 4x the pixels;
  `zhlt_embedlightmappoweroftwo` restores it), and faces that bake byte-identical
  textures now share one. `zhlt_embedlightmapresolution` remains the setting that
  actually decides the size: each doubling divides it by four. See
  docs/BENCHMARKS.md
- RAD: `InterpolateSampleLight()` works out the sample's phong normal once
  instead of once per candidate patch. `CalcAdaptedSpot()` was calling
  `GetPhongNormal()` with the same (surface, position) for every patch it
  considered: 8.4 million calls for 105k samples on `ba_dust_island`, ~80
  identical recomputations per sample. `AddPatchLights` is 15.8% faster on that
  map (2.79s to 2.35s, one thread, interleaved pairs, best of five) and it is a
  quarter of RAD, so ~4% off a compile. Maps with little lerp work see less.
  .bsp byte-identical on `ba_dust_island` and `ar_pokemon`
- RAD: the sample interpolation reuses its scratch buffers per thread instead of
  allocating them per sample and per candidate patch. `CalcWeight()` and
  `CalcInterpolation()` each built a `std::vector` on every call, and every
  accepted candidate got a `new interpolation_t` carrying another one: ~1.2
  million allocations per map on `ba_dust_island`. `AddPatchLights` is 21.5%
  faster (2.37s to 1.86s) and RAD as a whole 6.4% (10.01s to 9.37s), one thread,
  interleaved pairs, best of five. Combined with the phong normal change above,
  that phase went from 2.79s to 1.86s, a third off. .bsp byte-identical on
  `ba_dust_island` and `ar_pokemon`, at one thread and at six
- CSG's `MAX_WADPATHS` raised from 128 to 512 (and `MAX_TEXFILES` with it). The
  old ceiling is easy to hit with a large texture library, and CSG aborted with
  "too many wad files" instead of ignoring the excess. Each slot is a pointer
  plus an open `FILE*`, so CSG now also raises the CRT stream limit
  (`_setmaxstdio`) on Windows to keep the handles available. Verified with a
  201-WAD compile

### Added
- CLI/package smoke coverage now exercises all five shipped tools beside
  `settings.txt`, including 71 missing-value cases across CSG, BSP, VIS, RAD,
  and RIPENT. CI runs the same checks on every push and pull request, together
  with GUI formatting, Clippy, tests, and release compilation.
- GUI RAD controls now expose automatic GPU selection, gather and Sparse
  transfer phases, GPU adapter selection, BSP `-lmoptimize`, and `-allleaks`.
- Project persistence now lives under `%LOCALAPPDATA%/ReSDHLT`, migrates the
  old executable-local files, flushes atomically, keeps a backup, and surfaces
  corrupt JSON instead of silently resetting it.
- RAD: `-raybench` captures a bounded sample of the real sky rays generated by
  the map and reports the BSP tracer's raw throughput. An optional
  `SDHLT_EMBREE` build compares those same rays against Embree without changing
  normal compilation behavior
- RAD: `-workbench` records per-face timings for `BuildFacelights` and
  `AddPatchLights`, then reports natural, sorted, and ideal scheduling bounds
  so load imbalance can be measured instead of guessed
- RAD: the lightmap atlas budget is checked before any lighting work. GoldSrc
  packs every lit face into 64 pages of 128x128 luxels and aborts the map load
  with "AllocBlock: full" if they do not fit, which used to be discovered after
  a full compile - or in game. RAD now runs the engine's own allocator up front,
  and past 95% of the budget it prints a breakdown by texture ranked by lightmap
  footprint, so the textures worth rescaling are named. Over the limit it is an
  error; `-noallocblockcheck` compiles anyway
- BSP: `-lmoptimize` reorders faces to waste fewer atlas pages. The engine packs
  in face order, first fit, and never backtracks, so feeding it the big
  rectangles first leaves less unusable space behind the small ones. Three legal
  orders are measured against the engine's allocator and the best one is kept,
  so it can never come out worse. Faces stay inside the node that owns them;
  `node->firstface` and the marksurface table are remapped to follow. Geometry,
  texture scale and lightmap resolution are untouched. Off by default: the
  default build still writes byte-identical .bsp files
- BSP: leak diagnostics point at the hole. The pointfile used to be whatever
  path the outside flood fill unwound through - it wanders, doubles back, and
  never says where the map actually opens. The trail is now built after the
  leak is proved, as a Dijkstra over the portal graph: the geometrically
  shortest way from the leaked entity to the void, simplified with
  Douglas-Peucker so the `.lin` file is a few clean segments. The hole itself -
  the first portal on that path leading into the void - gets its coordinates
  printed and a dense marker star written into the `.pts`, so it is
  unmistakable in the editor. Every hull that leaks is consolidated into one
  report instead of one warning per hull
- BSP: `-allleaks` surveys the map and reports every hole, not just the first
  one found, so a leaky map can be sealed in one pass through the editor
  instead of one hole per compile

- RAD: `-gpu` gathers direct lighting with Vulkan compute. Ported from
  speedrun-16/hltools. BuildFacelights runs twice: a collect pass records every
  `GatherSampleLight()` call as a work item, the kernel evaluates all of them,
  and the real pass replays the same code path reading the stored results.
  Everything outside the gather is the untouched CPU code, and the parts the
  kernel cannot do exactly - the texlight near branch, which needs the
  emitter's winding and a sight-area integration - come back to the CPU and are
  resolved with the reference functions. **The .bsp comes out byte-identical**
  on `ba_dust_island` and `ar_pokemon` with and without `-extra`, and on four
  of five light-count fixtures; the fifth differs by one byte in 95,982, by one
  step out of 255, because the kernel normalizes in float where the CPU does
  not. `SDHLT_GPU_FP64_NORMALIZE=1` selects the double-precision parity variant
  for comparison. It declines
  and leaves RAD on the CPU path, with a reason on the console, for opaque
  entities, studio shadows, more distinct light styles than the kernel has
  slots, a BSP deeper than its traversal stack, or no Vulkan driver.
  `-gpuadapter #` picks the device by index.

  BuildFacelights is split in two halves that each run once - the first does
  sample placement, phong normals, PVS and records the gather calls; the second
  drops the device's answers where the CPU gather would have written them and
  carries on with the blur, the patches and the lightmap. The state between
  them is carried in a `facebuild_t`, and faces are processed in memory-bounded
  batches because the lmcache is megabytes per face with `-extra`. Without
  `-gpu` the two halves run back to back and it is the same function it was

  **What decides whether it wins is how many direct lights the map has.** Same
  room, same settings, only the light count changing, GTX 1060 against 6
  threads with `-extra`: 1 light 0.66s CPU vs 1.32s GPU (half the speed), 256
  lights 1.59s vs 1.29s, 512 lights 2.27s vs **1.31s**, 1024 lights 3.91s vs
  **1.72s** - 2.27x. CPU time grows linearly with the light count because every
  sample walks the lights its PVS can see one at a time; device time barely
  moves (0.28s to 0.56s across a 1024x increase), which is the thing a GPU is
  for. The crossover is around 150-200 lights.

  That is why `ba_dust_island` looks bad and always will: it marshals to a
  single light in a single leaf, the worst possible case. It is also why
  hltools measures 2.96x on a map whose CPU RAD takes 115s - same curve,
  different point on it. Off by default because the answer depends on the map;
  `-gpu` prints the light count and a collect/device/finish breakdown so the
  call can be made from numbers. docs/BENCHMARKS.md §4.8
- The Vulkan headers and the compiled SPIR-V kernels are in the tree, so
  building needs no Vulkan SDK; `scripts/gen_spirv.py` regenerates them after a
  shader edit. `-DSDHLT_GPU=OFF` leaves the backend out entirely

### Tried and rejected
- Sampling the sky once per lightmap pixel instead of once per `-extra`
  subsample (`-fastsky`): measured **slower** than not doing it (12.0% vs 13.6%
  on `ba_dust_island`, 7.1% vs 9.2% on `koth_sandy`) because the luxel centre
  then walks the light list twice, and it changed the lighting on top of that.
  Removed

### Fixed
- Packaging: `settings.txt` now matches the actual `sdHL*` selectors, never
  injects RIPENT's unsupported `-low`, and no longer adds the nonexistent
  `-wadautodetect` option. CSG value options and `-worldextent` reject missing
  values cleanly instead of reading past `argv`; BSP `-threads` now updates the
  global thread count instead of a shadowing local.
- GUI: project renames preserve the active identity, MAP warnings refer to the
  selected project, renamed maps update `map_path`, stale checks refresh, paths
  are trimmed consistently, and status/cancel/update states are reported with
  the correct outcome. The custom toggle has keyboard and accessibility
  semantics, and the faint command text now meets the 4.5:1 AA contrast target.
- CSG: the `BEVELHINT` tool texture never did anything. `ParseBrush()` tested
  for `BEVEL` first, comparing only the first five characters, so `BEVELHINT`
  matched it, had its texture name overwritten with `NULL`, and never reached
  the test right below meant for it. The name was already gone by the time it
  was stored on the side, so all eight later `BEVELHINT` checks in CSG and BSP
  were unreachable and a mapper using it silently got a plain `BEVEL`. The test
  now runs before `BEVEL`, the way `BEVELBRUSH` already does - that one only
  survived the collision because it is ten characters long. Measured on a face
  buried inside a solid brush, which is the case the texture exists for: the
  surface file went from 361 lines (identical to `NULL`, i.e. the face was
  discarded) to 373 (identical to `SOLIDHINT`), with `NULL` unchanged
- `tools/sdhlt.fgd`: documented `SOLIDHINT` and `BEVELHINT`, including the trap
  that they turn into `NULL` on a face that is not solid on both sides, which
  leaves a hole in the wall with no warning
- `gui/`: updating the app left the compile running old binaries whenever the
  tools folder pointed somewhere else - a mapper using their editor's copy
  (`...\JACK\tools_sdhlt\`) got a new GUI over July's compilers, and the first
  sign of it was a compile dying on `Unknown option "-mergeentities"`. The
  updater only replaces the `tools` beside the executable, and it should not go
  writing into folders the user chose, so the fix is to notice instead: the
  folder in use is compared against the shipped one and, when the shipped one is
  newer, a warning offers to switch to it or to copy the new binaries over
- `zhlt_embedlightmap` on a `func_water` turned the water into an ordinary
  surface: no waves, no fog. The baked texture was renamed from `!leanwater_w5`
  to `__rad...`, and GoldSrc decides a surface is water by that leading `!`. The
  requantised palette also destroyed entries 3 and 4, where the engine keeps the
  water's fog colour and density. Both paths existed in the upstream source but
  were commented out; they are enabled and verified against a real map
- `zhlt_embedlightmap` broke every other surface GoldSrc recognises by texture
  name, not just water. The engine reads the name at load time, so renaming the
  baked texture turns the surface into an ordinary one: a `func_conveyor`
  (`scroll*`) stopped scrolling, and `water*`, `laser*` and `*` stopped being
  water. All four water spellings now bake as `!`, which is the same flag in one
  character. `scroll` needs six, so baked names have a second layout,
  `scroll_radTTTcc`, with the texinfo in base 62; the character after `_rad`
  tells them apart (digit = the old layout, letter = the new one), so a .bsp
  from an earlier version still reads. `{scroll` is seven characters and cannot
  keep both halves of its meaning, so those faces are left unbaked with a
  warning instead of silently losing one. Verified on a test map with all five
  cases; maps without them, maps baking an ordinary texture, and `func_water`
  with the key all compile byte-identical. See docs/BENCHMARKS.md
- `SDHLT_ARCH=avx2` produced `/arch:avx2`, which MSVC ignores with "command line
  warning D9002": every release so far was built without the vectorisation it
  claimed. The flag is upper-cased now
- `gui/`: "Folder per project" did nothing when no output folder was set, and
  the hint explaining the layout was hidden in that case, so the toggle looked
  active while every intermediate still landed next to the .map. With no output
  folder the layout now applies where the map lives: no per-project subfolder
  (the .bsp stays where it is expected, beside the source), but the compile runs
  in `intermedios/` there and the .bsp is moved back up when it succeeds
- `gui/`: the executable's version resource was hardcoded in `assets/icon.rc`
  and kept reporting 0.1.0 in the file properties no matter what was released.
  `build.rs` now generates the whole resource script from `CARGO_PKG_VERSION`
- `gui/`: toolbar buttons pinned to the right edge of a row were drawn on top of
  the ones next to them once the panel got narrow ("Clean intermediate files" over
  "Refresh", the delete button over the project actions, the status line
  under the footer buttons). A label that truncates claims the whole row, so
  everything now shares one left-to-right flow that wraps instead
- Linux builds no longer compile single-threaded by default. `DEFAULT_NUMTHREADS`
  was `1` on POSIX, which made the autodetection branch in `ThreadSetDefault()`
  dead code
- Windows machines with more than 32 logical processors no longer fall back to a
  single thread
- Stack buffer overflow when `-threads` is given a value above `MAX_THREADS`
  (e.g. `-threads 5000` crashed with SIGSEGV); the count is now clamped with a
  warning
- CMake Release builds are no longer silently downgraded from `-O3` to `-O2` by a
  hardcoded `add_compile_options(-O2)`
- CMake no longer produces unoptimised binaries when `CMAKE_BUILD_TYPE` is unset
  with single-config generators
- CI ran `ctest` with no registered tests and always failed that step

### Added
- `gui/`: `-texchart` has a toggle under CSG, "Texture cost report",
  with the explanation aimed at the decision rather than the mechanism: what
  the `oversampled` column means and what to do at each value (4x or more,
  halve it; around 1x, leave it; below 1x, it tiles and halving will show).
  It also carries the reason the column exists at all, since reading the size
  column alone suggests savings that are not there
- CSG: `-texchart` reports what each texture costs the bsp. On a map compiled
  with `-nowadtextures` the texture lump is most of the file - measured at
  82.8% on `zm_azteca` and 69.9% on `zm_eichen`, against 8.7% and 15.4% for
  lighting - and `-chart` stops at a single `texdata` total, which is where the
  question starts. The report lists textures by bytes, flags any whose pixels
  are byte for byte identical, and crosses each one against the surface area it
  actually paints: the texture axes carry the texels-per-unit scale, so the
  pixels a texture ever displays is a number, not a guess. Anything with 4x
  more pixels than it displays can lose half its resolution in each axis and
  still have a pixel per pixel on screen. That distinction matters - a naive
  "halve everything 256px and up" projection claimed 70% off `zm_azteca`, and
  the real answer there is that nothing is oversampled at all, because those
  textures tile across very large surfaces. On `zm_eichen` it finds 3 textures
  worth halving (6.1%) and one duplicated pair. Off by default and it only
  reads back the lump CSG has already written
  field of 200 identical `func_illusionary` bushes costs one BSP model instead
  of 200. Models are the scarce resource here: the engine precache table they
  live in is shared with studio models and sprites. Entities are only folded
  when they carry the exact same keyvalues, have no name/target/origin of any
  kind, belong to a whitelist of purely static classes (`func_illusionary`,
  `func_wall`) and use a render mode the engine does not depth sort. Groups are
  clustered by proximity and capped at `-mergesize` units (1024 by default) so
  the merged model does not end up with a map-sized bounding box that defeats
  culling; `-mergeblend` lifts the render mode restriction, and `zhlt_nomerge`
  `1` opts a single entity out. Off by default, ignored under `-onlyents`.
  See `docs/MERGE_DE_ENTIDADES.md`
- `gui/`: updates from GitHub Releases. Checks once a day, offers the update in
  a window with the release notes, and swaps the executable and `tools/` with a
  helper script once the GUI has exited. Only releases count, so pushing to
  master does not nag anybody. No new crates: `curl.exe` plus the `serde_json`
  that was already there, and downloads are only accepted from `github.com`
- `.github/workflows/release.yml`: builds the tools and the GUI on a Windows
  runner when a `v*` tag is pushed, refuses to publish a package missing any of
  the executables or `sdhlt.wad`, and checks the tag against `gui/Cargo.toml`
- `gui/`: dark-theme map compiler front-end in Rust/egui, with per-option
  explanations and Draft/Recommended/Release presets built from the measured
  results. Not compiled or tested - see `gui/README.md`
- RAD `-skylevel N` (4-8): controls how finely the sky hemisphere is sampled.
  Measured, the skylight loop is ~96% of all rays RAD casts
- RAD `-profile`: reports where RAD spends its time, with no external profiler.
  Inner ray-casting counters behind `-DSDHLT_PROFILE=ON` (off by default because
  `TestLine_r` is entered ~1.8 billion times per map)
- `docs/PERFILAR_RAD.md`: how to profile RAD on real hardware
- Reproducible compiles: CSG's parallel phases now run single-threaded by
  default, because `FindIntPlane` numbered planes and `WriteFace` ordered faces
  by thread timing. Costs ~0.1% of total compile time. `-nodeterministic` opts out
- `scripts/bspcheck.py`: geometric BSP validation (planarity, convexity,
  degenerate faces, surface area, residual merge opportunities)
- `scripts/compilebench.py`: times a full compile and fingerprints every BSP lump
  for regression checking
- `install` target and CPack packaging (ZIP on Windows, TGZ elsewhere)
- Opt-in `SDHLT_LTO` CMake option
- `docs/FPS_Y_TOOL_TEXTURES.md` and `docs/BENCHMARKS.md`

### Changed
- **RAD defaults to `-skylevel 6` instead of 7: ~1.65x faster RAD** (ba_dust_island
  10.09s to 6.21s) for a maximum per-luxel difference of 1/255. This is the one
  deliberate change to lighting output in this fork; `-skylevel 7` reproduces
  upstream's lighting byte for byte
- Threading unified on `std::thread`, replacing the separate Win32 and pthread
  backends (723 lines to 448). Worker handles are now a `std::vector` sized by
  the real thread count instead of stack arrays sized by `MAX_THREADS`
- `MAX_THREADS` raised from 64 to 256
- Work units are claimed with an atomic instead of the global thread lock
- Added opt-in `SDHLT_LTO` CMake option
- CI now smoke tests all five tools instead of running an empty test suite

### Verified
- Upstream and ReSDHLT produce a byte-identical BSP on koth_sandy and
  ba_coliseum with `-threads 1`, lump for lump: all changes preserve output
- Compiling koth_sandy went from 2.88s to 1.71s by actually using both cores

### Known limitations
- The tools are nondeterministic when multi-threaded: two runs of the same
  binary can differ by a few clipnodes/marksurfaces. Use `-threads 1` for
  reproducible output
- Sky visibility culling and the iterative `TestLine_r` were both measured as
  no-gain earlier in this fork's life and are now in the tree anyway (see
  Changed). They were re-measured together with the other RAD work as a 5-13%
  win with byte-identical output; on their own, on outdoor maps, the earlier
  reading of "no measurable difference" may well still hold. Neither has been
  measured on an indoor-heavy map, which is where the sky cull should pay
- The cost of RAD is the number of rays cast, not the price of each. Anything
  much better than a few percent has to be algorithmic
- Face merging was investigated and left unchanged: residual merge candidates
  are 0.7% of faces, and `MAXEDGES` is never the binding constraint

## [1.2.0] - Jul 11 2024
### Changed
- Add studiomodel shadows with 3 shadow modes and `-nostudioshadow`
- Add *info_portal* and *info_leaf*
- Add *info_minlights* and `%` texture flag
- Add `-pre25`, increase `-limiter` default to `255`
- Increase `-bounce` to min `12` if using `-expert`
- Enable `-wadautodetect` by default
- Reformatted texture-related logging to look like resgen
- Add CMake config and Makefile

### Fixed
- Potential buffer overrun in `PushWadPath`

## [1.1.2] - Sep 09 2022
### Changed
- Reasons for skipping portal file optimisation process are more detailed

### Fixed
- Fatal errors replaced with generic log messages when skipping optimisation of portal file

## [1.1.1] - Aug 27 2022
### Changed
- Portal file optimisation process more streamlined. Separate .prt file is no longer created, instead the same one is optimised after VIS compilation
- Automatic embedding of tool texture WAD file is hard-coded again due to lazy mappers
- -chart parameter now enabled by default

### Fixed
- Bug with -worldextent CSG parameter, where the default map size was +/-2048

## [1.1.0] - Jul 04 2020
### Added
- -worldextent CSG parameter. Extends map geometry limits beyond +/-32768
- Optimised portal file workflow for J.A.C.K, allowing import of .prt file into the editor directly after BSP compilation
- Higher resolution image textures to tool texture WAD file

## 1.0.0 - Mar 09 2020
### Added
- BEVELHINT tool texture, which acts like SOLIDHINT and BEVEL. Eliminates unnecessary face subdivision and bevels clipnodes at the same time
- SPLITFACE tool texture. Brushes with this texture will subdivide faces they touch along their edges
- !cur_ tool textures, which act like CONTENTWATER and func_pushable with a speed of 2048 units/s
### Changed
- Automatic embedding of tool texture WAD file can now be controlled in settings.txt

[1.1.2]: https://github.com/seedee/SDHLT/compare/v1.1.1...v1.1.2
[1.1.1]: https://github.com/seedee/SDHLT/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/seedee/SDHLT/releases/tag/v1.1.0
