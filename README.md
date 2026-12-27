![Banner](media/banner.png)

# ReSDHLT

High-performance GoldSrc map compilation tools (`sdHLCSG`, `sdHLBSP`, `sdHLVIS`, `sdHLRAD`, `sdRIPENT`) and desktop GUI, built for Counter-Strike 1.6.

Forked from [seedee/SDHLT](https://github.com/seedee/SDHLT) (descended from Vluzacn's ZHLT and Valve's original tools), ReSDHLT focuses on four things:

1. **Speed** — across seven test scenes, two independent runs measured **3.15–3.25× speedups in Release** and **4.03–4.04× in Cinema** over 2.8.0 with two CPU workers. See [all four presets and the separate Vulkan results](docs/PERFORMANCE_2_9.md).
2. **Modern lighting & visual fidelity** — ray-traced ambient occlusion (`-ao` / `-aoall`), studio model shadows (`-studioshadow` / `-studioshadowall`), soft shadows (`-pcf`, `-blurclamp`), water embedded lightmaps, and seamless coplanar bounce interpolation.
3. **Actionable diagnostics** — shortest-path leak trails marking the exact hole (`-allleaks`), upfront lightmap atlas overflow checks (`AllocBlock`), texture cost breakdowns (`-texchart`), and built-in post-compile map analysis.
4. **Reproducible output** — deterministic builds by default so identical maps produce identical geometry.

---

## Installing

Download the latest Windows package from [Releases](https://github.com/metita/ReSDHLT/releases) and extract it anywhere:

- **`ReSDHLT-Windows-x64.zip`** — portable build (works on any x64 CPU).
- **`ReSDHLT-Windows-x64-avx2.zip`** — AVX2-accelerated `sdHLRAD` build (recommended for CPUs from 2013+).

Each package contains `resdhlt-gui.exe` and the `tools/` folder (`sdHLCSG.exe`, `sdHLBSP.exe`, `sdHLVIS.exe`, `sdHLRAD.exe`, `sdRIPENT.exe`, `sdhlt.wad`, `sdhlt.fgd`, `lights.rad`, `settings.txt`).

- **Using the GUI:** run `resdhlt-gui.exe`, select your `.map`, pick a preset, and click **Compile**.
- **Using J.A.C.K. or Hammer:** point your editor's compile tools to `tools/sdHLCSG.exe`, `tools/sdHLBSP.exe`, `tools/sdHLVIS.exe`, and `tools/sdHLRAD.exe`. Add `tools/sdhlt.wad` to your WAD list (required for tool textures) and `tools/sdhlt.fgd` to your FGD list.

---

## Desktop workspace

Drop a .map file, choose a quality preset and confirm the destination. F5 starts a build and Esc cancels. The log includes troubleshooting hints. Advanced options live in Settings.

![ReSDHLT workspace](media/workspace.png)

## Final lighting

Use **RAD > Color grading** or [the command-line controls](docs/FINAL_LIGHTING.md#color-grading) to adjust contrast, saturation, exposure, temperature and vibrance or load a 3D .cube LUT. Neutral settings preserve the original output.

For repeated edits, RAD can reuse filtered faces and patch lighting across gamma, scale and bounce changes on CPU or Vulkan. Fresh GUI settings and all four presets enable incremental and face caching automatically. Saved projects keep their choices. From the command line, opt in with `-incremental -facecache` for compatible fixed-sampling, single-lightstyle scenes.

The RAD panel adds opt-in direct sample caching (-lightcache), adaptive PCF (-adaptshadows), resident Vulkan multi-bounce lighting (-gpubounces) and early stopping (-converge). These four controls are off by default.

The **Release** preset uses PCF 2, AO level 3, model shadows, 12 bounces and incremental caching. **Cinema** raises these settings to PCF 4, AO level 5 and 16 bounces. Existing saved projects keep their own settings. See [the lighting guide](docs/FINAL_LIGHTING.md) for the cache rules, test commands and compatibility switches.

## Performance

**Version 2.9** ships a shared-desktop mode. New GUI installations start with half the logical CPU threads, low priority and a 50% Vulkan duty target. Existing projects retain their settings. Choose **CPU and GPU at 50%** in **Compile** to apply these limits. The four quality presets preserve the hardware controls.

On large maps RAD can trace direct light on the CPU while Vulkan computes ambient occlusion. The automatic policy checks the lights, model count, PCF and AO settings. Small jobs can finish sooner on the CPU. The GPU percentage controls average active time between submissions. Short peaks are possible.

On a GTX 1060, automatic Vulkan reduced a clean Cinema build of the 144-model Exhibit scene from **2.339 s to 1.585 s** with the same two-worker build and a 15% GPU duty target. This compares two modes of 2.9.0. The CPU results below compare two compiler versions.

![CPU speedups over 2.8.0 across seven scenes and a separate 2.9.0 Vulkan test](docs/benchmarks/v2.9.0/compile-times.png)

The [2.9 benchmark report](docs/PERFORMANCE_2_9.md) includes per-scene results, output checks, raw data and reproduction commands.

### Historical measurements

Measured on real Counter-Strike 1.6 maps (`VIS -full`, `RAD -extra -bounce 12 -skylevel 6 -softsky 1 -vismatrix auto`, Ryzen 5 5600G 6C/12T, Release AVX2):

| Map | `v0.17.2` | `v0.25.0` | Speedup | Stage breakdown (0.17.2 → 0.25.0) |
|---|---:|---:|---:|---|
| `zpl_arthas_icc` | 242.50 s | **1.60 s** | **151×** | CSG `0.10→0.06s` · BSP `0.87→0.42s` · VIS `191.65→0.23s` · RAD `49.88→0.90s` |
| `zpl_argus_pantheon` | 198.22 s | **1.30 s** | **152×** | CSG `0.08→0.06s` · BSP `0.89→0.43s` · VIS `176.88→0.22s` · RAD `20.38→0.59s` |
| `zpl_kaelthas_nathria` | 50.56 s | **1.36 s** | **37×** | CSG `0.10→0.05s` · BSP `0.75→0.43s` · VIS `16.24→0.13s` · RAD `33.48→0.73s` |
| `zpl_mg_rglights` | 18.56 s | **1.08 s** | **17×** | CSG `0.09→0.07s` · BSP `0.88→0.40s` · VIS `0.04→0.03s` · RAD `17.54→0.58s` |

### Key optimizations across the pipeline

- **`sdHLCSG` & `sdHLBSP`:**
  - Binary intermediate `.p0`–`.p3` / `.b0`–`.b3` I/O (`PBIN`/`BBIN` with automatic ASCII fallback) and 256 KB buffered streams.
  - Zero-allocation in-place colinear point removal in `SplitFace`, O(1) hash-based edge lookup, parallel `CreateBrinkinfo`, and tuned surface tree thresholds.
  - `-gridsubdivide` cuts faces by lightmap cells covered instead of fixed 224-unit intervals (3%–20% fewer faces).
  - `-lmoptimize` reorders faces against GoldSrc's lightmap atlas packer to minimize `AllocBlock` pages.
- **`sdHLVIS`:**
  - Budgeted conservative `RecursiveLeafFlow` (caps pathological portal recursion while preserving a mathematically guaranteed valid superset PVS — zero HOM, hundreds of times faster on open/complex maps).
  - Full `info_portal` rework from SDHLT v1.3.1 (targets any entity including brush entities, semicolon-separated lists, `neighbor` / `targetneighbor`, `reverse`, `oneway`, two-way by default).
- **`sdHLRAD` (CPU):**
  - Fused hierarchical clustered radiosity (`192 u` face clusters) with coplanar cluster smoothing and coplanar-neighbor IDW interpolation in `AddPatchLights` (seamless bounce across brush boundaries, >100× faster than O(P²) patch transfers).
  - AVX2 SoA bounce kernel (`FLOAT16` 8-wide FMA decoding) for legacy transfer paths.
  - 2×2 coarse-to-fine adaptive luxel lighting with sparse 3×3 `-extra` refinement on shadow/light discontinuities, 2-stage hierarchical `-aoall` ambient occlusion, per-face PVS light culling, zero-allocation sample position lookups, and `thread_local` lightmap/patch pools.
  - 13-probe adaptive sun-cone early-out for spread `light_environment` and 2-level coarse-to-fine `-softsky` sky dome.
- **`sdHLRAD` (Vulkan GPU):**
  - `-gpu` / `-gpuauto` offload direct-light gathering (including studio model BVH shadows with alpha-masked `STUDIO_NF_TRANSPARENT` textures, `-aoall` via `ao.comp`, and deep BSP trees up to depth 192), `BuildVisLeafs`, and Sparse transfer factors to Vulkan compute.
  - Ships with vendored Khronos headers and precompiled SPIR-V; Vulkan is loaded dynamically at runtime with zero extra install requirements.

---

## Features & Fixes

### Lighting & Visual Quality
- **Ray-traced Ambient Occlusion (`-ao`, `-aoall`):** darkens crevices and corners within `-aoscale` units; `-aoall` applies AO to all light including texlights and bounces, accelerated on both CPU and Vulkan GPU.
- **Studio Model Shadows (`-studioshadow`, `-studioshadowall`, `-moddir`):** `.mdl` point entities cast accurate shadows (including transparent textures) on both CPU (slab-tested BVH) and Vulkan GPU, while keeping each model's own lighting texel unshadowed by default (`-nostudiolightspot` to disable).
- **Soft Shadows (`-pcf N`, `-blurclamp N`):** rotated `N×N` shadow-ray PCF filtering for smooth shadow penumbras and bilateral blur clamping to prevent light bleeding under walls.
- **Water Embedded Lightmaps (`zhlt_embedlightmap`):** preserves GoldSrc special texture prefixes (`!`, `{`, `scroll`) and bakes water lightmaps for the engine's actual 64/128-unit warped water mapping without dark tile seams.
- **Tool Textures:** `BEVELHINT` fixed and documented in `tools/sdhlt.fgd` alongside `SOLIDHINT` and `SPLITFACE`.
- **Higher Limits & Fixed Threading:** 512 WAD paths in CSG (up from 128), full multi-core auto-detection on Linux and >32-thread Windows systems, and safe `-threads` bounds checking.

### Diagnostics & Map Analysis
- **Smart Leak Trails (`-allleaks`):** computes shortest portal-graph paths from leaked entities to the void, simplifies `.lin` segments, prints exact hole coordinates, and writes a dense marker star in `.pts`. `-allleaks` marks every hole in a single compile.
- **Upfront `AllocBlock` Check:** runs GoldSrc's 64-page (128×128) lightmap atlas allocator before lighting starts and prints a per-texture budget breakdown when exceeding 95% capacity.
- **Texture Cost Report (`-texchart`):** breaks down BSP texture memory and face count by texture in CSG.

### Desktop GUI (`resdhlt-gui`)
Written in Rust with `egui`:
- Dark theme with **English and Spanish** UI (auto-detects system language, switchable via the top globe button).
- Presets, tooltips for every compiler flag, live compile log, one-click **"Test in game"** launch, and completion notifications.
- Built-in **Analysis** tab (no Python required): checks for see-through holes, high-`wpoly` areas, hidden/buried faces, and invalid geometry, exporting `.pts` pointfiles directly for J.A.C.K. / Hammer.
- Signed **GitHub Releases auto-updater** (Ed25519-verified packages, explicit user confirmation required).

---

## CLI Flags Reference (ReSDHLT Additions)

| Tool | Flag | Description |
|---|---|---|
| CSG | `-texchart` | Report texture memory and face count breakdown |
| CSG | `-mergeentities` | Merge equivalent static brush entities (`-mergesize N` to tune) |
| CSG | `-autonull` | NULL world faces completely hidden inside static `func_wall` |
| CSG | `-nodeterministic` | Disable reproducible face/plane ordering |
| CSG | `-noconvexfix` / `-convexgap N` | Control automatic non-planar brush fixing (default gap `0.2`) |
| BSP | `-gridsubdivide` | Subdivide faces by lightmap cell grid instead of fixed 224 u |
| BSP | `-lmoptimize` | Reorder faces to reduce `AllocBlock` lightmap atlas pages |
| BSP | `-allleaks` | Survey and mark every leak hole in one compile |
| RAD | `-skylevel N` | Sky dome subdivision level `4`–`8` (default `6`) |
| RAD | `-extraadapt [N]` | Adaptive `-extra` supersampling threshold |
| RAD | `-gpu` / `-gpuauto` | Enable Vulkan GPU compute (always or workload-selected) |
| RAD | `-gpu-gather` / `-nogpu-gather` | Force or disable Vulkan direct-light gather |
| RAD | `-gpu-transfers` / `-nogpu-transfers` | Force or disable Vulkan Sparse transfer construction |
| RAD | `-gpuadapter N` | Select Vulkan device by index |
| RAD | `-gpuduty N` | Target 1–100% Vulkan active time. CLI default 100. Use `-profile` with a value below 100 for submission and pacing times. |
| RAD | `-ao` / `-aoall` | Ray-traced ambient occlusion (direct only, or all light + bounces) |
| RAD | `-aoscale N` / `-aogain N` / `-aolevel N` | AO ray length (default `32`), falloff (`1`), and ray count (`1`–`5`, default `3`) |
| RAD | `-aominweight N` / `-aoopacity N` / `-aocolor r g b` | AO weight threshold, opacity (`0`–`1`), and RGB tint |
| RAD | `-studioshadow` / `-studioshadowall` | Cast shadows from `.mdl` entities (per-entity or all models) |
| RAD | `-nostudiolightspot` / `-moddir folder` | Studio shadow self-lit texel toggle and game mod folder for `.mdl` lookup |
| RAD | `-incremental` | Reuse compatible transfer graphs and Vulkan AO batches |
| RAD | `-pcf N` | Soft shadow `N×N` ray filter (`1`–`8`, default `1` = off) |
| RAD | `-blurclamp N` | Bilateral lightmap blur clamp (`0`–`1`, default `0` = off) |
| RAD | `-lightskip N` | Skip shadow rays for lights contributing less than `N` (default `0.001`) |
| RAD | `-noallocblockcheck` | Continue compiling even if lightmap atlas exceeds 64 pages |
| RAD | `-profile` / `-raybench` / `-workbench` | Built-in phase timing, ray tracing, and scheduling profilers |

---

## Building from Source

### Compiler Tools (C++ / CMake / Ninja)

```sh
cmake --preset portable
cmake --build --preset portable
ctest --preset portable
```

Replace `portable` with `avx2` to build the AVX2-accelerated `sdHLRAD` binary (for CPUs with AVX2 support only). Executables are placed in `build/<preset>/bin`. The classic `cmake -B build -S .` flow is also supported and outputs to `tools/`.

| CMake Option | Default | Description |
|---|---|---|
| `SDHLT_ARCH` | *(empty)* | Instruction set for RAD (`avx2` or `native`). Do not distribute AVX2 builds to non-AVX2 CPUs |
| `SDHLT_ARCH_ALL` | `OFF` | Apply `SDHLT_ARCH` to CSG/BSP/VIS (not recommended; may alter floating-point geometry/PVS) |
| `SDHLT_GPU` | `ON` | Build the Vulkan compute backend |
| `SDHLT_LTO` | `OFF` | Enable link-time optimization |
| `SDHLT_PROFILE` | `OFF` | Enable inner ray-casting counters |
| `SDHLT_COMPILER_CACHE` | `ON` | Use `sccache` / `ccache` when available |
| `SDHLT_OUTPUT_IN_BUILD_TREE` | `OFF` | Output binaries to `build/<preset>/bin` (enabled by presets) |

If you edit Vulkan compute shaders under `src/sdhlt/sdHLRAD/gpu/shaders/`, regenerate the embedded SPIR-V headers with `python scripts/gen_spirv.py` (requires `glslc` or `glslang`).

### Desktop GUI (Rust)

```sh
cd gui
cargo build --locked --release
```

---

## Documentation & CLI Scripts

- [`CHANGELOG.md`](CHANGELOG.md) — full version history.
- [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md) — detailed measurements and methodology.
- [`docs/FPS_Y_TOOL_TEXTURES.md`](docs/FPS_Y_TOOL_TEXTURES.md) — guide to lowering `wpoly` and improving in-game FPS.
- [`docs/PERFILAR_RAD.md`](docs/PERFILAR_RAD.md) — profiling `sdHLRAD` on your hardware.
- [`docs/MERGE_DE_ENTIDADES.md`](docs/MERGE_DE_ENTIDADES.md) — entity merging guide (`-mergeentities`).

CLI utilities under `scripts/`:
- `scripts/perf100x_bench.py` & `scripts/compilebench.py` — full 4-stage timing and BSP lump/lightmap comparison.
- `scripts/bspcheck.py` — geometry validation (planarity, convexity, degenerate faces).
- `scripts/holecheck.py` — ray-cast check for see-through wall holes.
- `scripts/wpolymap.py` — per-leaf `wpoly` analysis and `.pts` export.
- `scripts/hiddenfaces.py` — detects hidden/buried faces wasting lightmap and draw budget.

---

## Credits & License

- **[seedee](https://github.com/seedee/SDHLT)** — upstream SDHLT codebase, studio shadows, `BEVELHINT`, `SPLITFACE`, `info_portal` v1.3.1, `%` minlight, `-worldextent`, and J.A.C.K. portal file support.
- **[speedrun16dev](https://github.com/speedrun-16/hltools)** — original architecture for the Vulkan compute backend, leak diagnostics, and upfront `AllocBlock` budget check (documented in [`src/sdhlt/sdHLRAD/gpu/THIRD_PARTY.md`](src/sdhlt/sdHLRAD/gpu/THIRD_PARTY.md)).
- **Vluzacn** (ZHLT v34), **Sean "Zoner" Cavanaugh**, and **Valve** for the original Half-Life compilation tools.

Licensed under **GPL-2.0** (see [`LICENSE.md`](LICENSE.md)). Vendored Khronos Vulkan headers under `src/sdhlt/sdHLRAD/gpu/` are Apache-2.0 / MIT.
