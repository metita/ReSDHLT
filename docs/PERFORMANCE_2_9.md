# Measuring ReSDHLT 2.9

## Results

### Clean builds on CPU

[Windows run 52162913570](https://github.com/metita/ReSDHLT/actions/runs/52162913570) built both [2.8.0](https://github.com/metita/ReSDHLT/commit/37f683f399513c24c5e80027177ea06532c96b93) and [the 2.9 compiler](https://github.com/metita/ReSDHLT/commit/3e7ec26fa8ba11cb771f7f81f023a02dee45fd80) as x64 AVX2. Each process used two of the four logical CPUs on the same AMD EPYC 7763 runner. Every build started with an empty directory and ran CSG, BSP, VIS and RAD. The seven generated scenes cover both small rooms and maps with many occluders.

| Preset | 2.8.0 (s) | 2.9.0 (s) | Time saved | Speedup | Geometric mean¹ | Faster scenes |
|---|---:|---:|---:|---:|---:|---:|
| Draft | 2.257 | 1.448 | 35.8% | 1.56× | 1.36× | 7/7 |
| Recommended | 17.467 | 11.017 | 36.9% | 1.59× | 1.37× | 6/7 |
| Release | 41.070 | 12.649 | 69.2% | 3.25× | 2.05× | 7/7 |
| Cinema | 97.180 | 24.056 | 75.2% | 4.04× | 2.86× | 7/7 |

¹ The first two columns sum the seven scene medians for each build. Speedup divides those totals, so long jobs have more weight. The geometric mean gives each scene equal weight. Each median uses four runs per build, with the order reversed on alternate pairs. The [raw data](benchmarks/v2.9.0/cpu) includes every timing, tool hash and output check.

| Scene | Draft | Recommended | Release | Cinema |
|---|---:|---:|---:|---:|
| [Arcade](benchmarks/v2.9.0/cpu/arcade.json) | 1.34× | 1.85× | 2.28× | 4.50× |
| [Atrium](benchmarks/v2.9.0/cpu/atrium.json) | 2.73× | 1.27× | 4.28× | 4.53× |
| [Exhibit](benchmarks/v2.9.0/cpu/exhibit.json) | 1.16× | 1.32× | 2.05× | 4.08× |
| [Gallery](benchmarks/v2.9.0/cpu/gallery.json) | 1.18× | 1.22× | 1.36× | 2.09× |
| [Grid](benchmarks/v2.9.0/cpu/grid.json) | 1.31× | 1.23× | 1.33× | 1.71× |
| [Studio](benchmarks/v2.9.0/cpu/studio.json) | 1.22× | 1.95× | 3.92× | 4.29× |
| [Sun](benchmarks/v2.9.0/cpu/sun.json) | 1.04× | 0.99× | 1.07× | 1.23× |

All 224 builds matched their CPU references in the lighting bytes and the 14 other BSP lumps after normalizing the compiler stamp. Release kept PCF 2, AO 3 and 12 bounces. Cinema kept PCF 4, AO 5 and 16 bounces. Both included model shadows.

Short runs are sensitive to launch time and other jobs on a hosted runner. In Sun, Recommended took 0.111 s on 2.8.0 and 0.112 s on 2.9.0. Draft in Atrium also showed a wide spread. The sums of median CPU seconds fell from 2.19 to 1.62 in Draft, 31.84 to 18.23 in Recommended, 78.80 to 23.55 in Release and 189.80 to 45.94 in Cinema.

### Repeat on a second Windows runner

[Run 52165566978](https://github.com/metita/ReSDHLT/actions/runs/52165566978) rebuilt the same commits and repeated all 224 builds on another EPYC 7763 runner. The [second set of raw measurements](benchmarks/v2.9.0/cpu-repeat) is separate so the effect of run-to-run variation stays visible.

| Preset | 2.8.0 (s) | 2.9.0 (s) | Speedup | Faster scenes |
|---|---:|---:|---:|---:|
| Draft | 1.848 | 1.518 | 1.22× | 7/7 |
| Recommended | 17.813 | 10.859 | 1.64× | 6/7 |
| Release | 40.837 | 12.984 | 3.15× | 7/7 |
| Cinema | 97.692 | 24.250 | 4.03× | 7/7 |

Both runs agreed on all input and lightmap hashes. Sun on Recommended was again the exception, at 0.126 s versus 0.129 s. The published chart shows the first run.

### Vulkan in the same 2.9.0 build

The [Exhibit test](benchmarks/v2.9.0/gpu/exhibit.json) changes one setting between arms. The CPU control uses the same four executables as automatic Vulkan. Both run Cinema with two workers, 144 model occluders spaced 64 units apart, AO level 5 and PCF 4. See the [local hardware and controls](benchmarks/v2.9.0/gpu/runner.json).

| Mode | Four full builds (s) | Median (s) | Median CPU seconds | GPU mean / max during RAD |
|---|---|---:|---:|---:|
| CPU | 2.523, 2.327, 2.328, 2.349 | 2.339 | 4.438 | 1.4% / 2% |
| CPU + Vulkan, 15% duty | 1.586, 1.618, 1.584, 1.575 | 1.585 | 2.781 | 7.3% / 12% |

Automatic Vulkan cut elapsed time by **32.2% (1.48×)** on this scene. Each GPU run submitted 199–202 batches. The device evaluated 31,180–31,315 AO samples near models while CPU workers traced direct light and the remaining AO. The number of duplicate samples combined in a batch varies with scheduling. Each mode produced the same lighting over all four runs. Between modes, 45 of 49,077 lighting bytes changed by one level on a 0–255 scale. All other lumps matched. This is a separate comparison from the CPU version upgrade. The factors should not be multiplied.

The local host used Windows x64, a Ryzen 5 5600G and a GTX 1060 3 GB. The test processes shared an affinity mask of two logical processors out of 12. In addition to the GPU guard below, the harness waited for low background CPU load outside the timer. It discarded series interrupted by GPU activity or substantial CPU contention. The GPU percentages cover the entire board, including the desktop, with 72 readings for CPU and 47 for Vulkan. They are sampled values. They cannot establish an instantaneous utilization cap.

The [functional checks](benchmarks/v2.9.0/validation.txt) cover masked meshes, PCF, AO, cache invalidation and GPU bounces. A separate 144-model validation reused 202 of 202 faces on the warm run without submitting more Vulkan work. That cache hit contributes nothing to the clean-build timings above.

Run these checks from a source checkout to recalculate the tables and verify the stored pairs, including the stage times and lighting hashes.

```powershell
python tests/preset_summary.py docs/benchmarks/v2.9.0/cpu
python tests/preset_summary.py docs/benchmarks/v2.9.0/cpu-repeat
python tests/preset_summary.py --vulkan docs/benchmarks/v2.9.0/gpu
```

## What gets faster

CSG clips the side of a polygon it keeps. BSP avoids creating a second brush when only one half is needed and uses cached face bounds for axial splits. VIS shares portal coordinates across both clipping passes.

RAD shares visibility tests across neighboring receivers and emitters. If a test cannot establish the result for the whole group, RAD traces the individual rays. PCF keeps the four-corner early exit and the original sampling grid, even for points that move onto a neighboring face. A spatial index rejects studio meshes outside the ray or bundle. In areas without model or brush occluders, RAD can reuse AO along a row if a traversal proves that no relevant BSP plane depends on that coordinate.

For dense scenes, CPU workers can trace direct light while Vulkan evaluates ambient occlusion. On a shared desktop, small scenes can cost more to upload than to calculate. The automatic policy can keep those on the CPU. Compatible Vulkan workloads use a group of lanes to evaluate multiple rays or lights for one sample, preserving the original accumulation order. A failed AO job falls back to CPU and prevents the hybrid face cache from being written.

With model shadows and a target of 50% or below, hybrid mode leaves BSP-only samples on the CPU. With fewer than 128 active lights and a target up to 20%, the CPU shares the model work too. A sample's position and surface determine its assignment. Repeated runs take the same path even if a thread wakes up late. Switching between partitions invalidates incompatible face data.

When a model blocks one light, the next receiver in the same tile can test the same group of triangles first. Each ray still checks the bounds, intersection depth and texture opacity. A miss resumes the full search. The PCF and patch tracers can also keep four rays together across a partial BSP split, tracing only the separated segments individually. Sky rays retain their original first-hit order.

Draft lights patches directly. When a face grid would contain only zeros, even a forced Vulkan gather skips it. Small automatic builds can look up an incremental face cache without opening Vulkan. The cache key for device work still distinguishes the adapter and the visibility and transfer paths.

## How to compare two builds

Use two Windows x64 tool directories containing the same build flavor. The examples assume a checkout of this version, an AVX2 build of v2.8.0 in `../reference` and the new build in `../candidate`. For release archives, point the arguments at the extracted `tools` directories.

```powershell
python tests/preset_benchmark.py --reference-dir ../reference --tools-dir ../candidate --device cpu --threads 2 --repeats 4 --scene studio --size 3 --json studio.json
```

Each run starts in a fresh directory. The timer covers all four child processes from launch to exit, including initialization and cache creation. Generating the input, copying files and checking output are outside the timer. The script alternates A/B and B/A. Four pairs give four observations per build and preset. Compare the medians of the full compilation times. Process CPU seconds add work across threads and may exceed wall time. GPU and CPU phases overlap.

Every comparison requires a GoldSrc BSP with a nonempty, nonblack lighting lump. The test hashes each of the 14 other lumps separately, ignoring only the ReSDHLT version and build date in the worldspawn `compiler` value. It requires the same lighting length, counts differing channel bytes and records the maximum absolute channel difference. The default tolerance is zero. Raw BSP hashes remain in the report even when the compiler version differs.

| Scene | Generated workload |
|---|---|
| `atrium --size 3` | Texture-lit ceiling, raised ledges, columns and short walls |
| `studio --size 3` | Same atrium with 36 rotated, 108-triangle studio meshes |
| `arcade --size 6` | Point lights and 144 meshes spaced 128 units apart |
| `exhibit --size 3` | Point lights and 144 meshes spaced 64 units apart |
| `gallery --size 8` | 64 opaque brush entities and 16 lights |
| `grid --size 6` | Partitioned grid with point lights and full visibility for the final presets |
| `sun --size 1` | Small room with a sky opening and environment light |

The test suite generates all inputs, including the WAD and the studio mesh. No game files are required. To time a local map, pass `--map path/to/name.map` with its WADs alongside and, if needed, `--moddir path/to/game`. Do not compare builds with missing models or WADs.

### Checking shadows

```powershell
python tests/rad_presets.py --dense --tools-dir ../candidate --reference-rad ../reference/sdHLRAD.exe
python tests/studio_shadows.py --tools-dir ../candidate --reference-rad ../reference/sdHLRAD.exe
python tests/rad_cpu_shadows.py --tools-dir ../candidate
```

These tests enable `SDHLT_CPU_VERIFY_PACKETS=1`, which checks every SIMD visibility mask in the test against four independent scalar traces. The studio test compares one worker walking the complete model hierarchy with two workers using the tile optimization. It exercises all three shadow modes, a texture with transparent holes and the reference renderer. The verification controls are off during timing runs.

## Isolating Vulkan

Version 2.8.0 has no Vulkan duty control. Use it for CPU comparisons. For a like-for-like test of automatic GPU routing, the pacing-only control is [faf189f](https://github.com/metita/ReSDHLT/commit/faf189f22af63f5696679180b616995a037e0f6e). That build includes queue pacing and batch bounds on the old code. It is a separate baseline from the stock release.

```powershell
python tests/preset_benchmark.py --reference-dir ../paced --tools-dir ../candidate --device auto --threads 2 --duty 12 --repeats 2 --scene atrium --size 2 --presets release --json routing.json
python tests/preset_benchmark.py --reference-dir ../candidate --tools-dir ../candidate --device auto --reference-device cpu --threads 2 --duty 15 --repeats 4 --scene exhibit --size 3 --presets cinematic --max-delta 1 --nvidia-limit 34 --json device.json
python tests/rad_hybrid.py --tools-dir ../candidate --duty 12
```

Use `--serial-reference` with two Vulkan builds to disable the cooperative kernels on A. Check the reported kernel and AO counts to confirm that the scene exercised the intended path. `-gpuauto` can choose CPU work independently in each phase. A speedup from selecting a cheaper path does not measure shader throughput.

`-gpuduty` paces queue submissions. A target of 12 means that each millisecond charged requires another 7.33 ms before the next submission, including intervening CPU work. AO uses the queue clock plus 10% and 50 microseconds of headroom when supported, capped at the submission-to-fence time. Other submissions and invalid readings use the entire interval. A single submission can temporarily occupy the device. Use the device's own monitoring tools for whole-GPU utilization. The target is independent of VRAM use.

Use `--cooldown 2` to leave two untimed seconds between builds on a shared desktop. A nonzero `--max-delta` permits differences between A and B. Repeated builds of the same preset on each side must still have identical lighting.

On a machine with one NVIDIA GPU, add `--nvidia-limit 34` to record whole-device utilization in each RAD row. This optional test guard needs `nvidia-smi` on PATH. It samples every 125 ms and waits up to four minutes for 16 quiet readings before launching RAD in either arm. That wait is reported separately and excluded from the timer. The guard stops the benchmark's RAD child if it sees a reading at or above the requested percentage, or if telemetry fails. Other processes can trigger the stop. The driver may repeat readings or miss a short burst. Very short runs can have no readings. This monitor is independent of the compiler's `-gpuduty` target.

For cache behavior and command-line controls, see [Final lighting](FINAL_LIGHTING.md).
