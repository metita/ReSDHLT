# RAD 2 validation

This document records candidate scope and how to test it. It is not a
release announcement and does not claim general GPU performance.

## Result invariants

- Face-cache records keep their byte layout. Bounded streaming input and
  output replace a second full-size serialized buffer. Reads commit only
  after the payload and checksum pass; interrupted or invalid results
  are not published.
- After a partial relight, position grids are built only when a face or
  its neighbours need them. On GPU failure the CPU path fills in missing
  grids before the normal gather. A full cache hit still skips position
  grids entirely.
- Compact bounce storage changes only the eligible FLOAT16 style-zero
  CPU path. Other compressors, styles, convergence and explicit GPU
  bounce modes retain their previous paths.
- CPU shadow tiles skip a group only with a conservative visibility proof.
  Adaptive supersampling initializes visibility on a BSP without a VIS lump.
- The optional `SDHLT_GPU_GATHER_WG=16` or `32` changes workgroup size
  for both the initial and deep retry shaders. The default remains
  64. This switch does not change the adaptive batch policy or a quality
  parameter.

## Reproduce

From a CMake build of the toolchain, for example in `tools`:

```sh
python3 tests/lightmap_output.py --tools-dir tools
python3 tests/rad_presets.py --tools-dir tools --dense
python3 tests/incremental_rad.py --tools-dir tools
SDHLT_GPU_GATHER_WG=16 python3 tests/pcf_gpu.py --tools-dir tools
```

Pass `--reference-rad` to the first two scripts to compare against a
version 1.0.1 RAD built with the same compiler and tool options. The
PCF test accepts `--reference-dir` to compare its CPU lightmaps with
1.0.1. Test GPU correctness separately at widths 16, 32 and 64. A
software Vulkan device is useful for correctness, not hardware timing.
The release workflow must exercise both packaged Windows variants.

## Measured bounds

- A controlled light edit in Tides geometry: 6.42 to 4.37 seconds median
  (32% less wall time), 2,920 of 9,554 position grids built, identical
  BSP and cache to a clean edited solve. This was not the original
  complete Tides lighting configuration.
- The Tides geometry cache streamed approximately 12 MB of encoded data
  through a 64 KiB buffer; that is not a total process memory measurement.
- Eligible FLOAT16 bounces on the dense transfer fixture used about
  66% less temporary bounce storage. No across-the-board speedup claimed.
- The dense Linux preset fixture produced identical BSPs for all four CPU
  presets. In Cinema, the two-pair median was about 1.32 to 1.07 seconds.
  Other timings vary; no uniform speedup claimed.
- Original Tides on GTX 1060, bounded same-work samples: optional width
  16 used 17.5–20.5% less time than width 64 in reversed test orders.
  A complete original-map run and RX 580 performance are not verified.

The standalone deep-gather regression forces a 49-node stack overflow,
exercises a partially filled workgroup, and confirms exact radiance,
near-light remapping and reuse of the compiled deep pipeline:

```sh
gpu=src/sdhlt/sdHLRAD/gpu
c++ -std=c++17 -O2 -I "$gpu" tests/vulkan_deep_gather.cpp "$gpu/gpu.cpp" -ldl -o /tmp/rad-deep
for width in 16 32 64; do SDHLT_GPU_GATHER_WG=$width /tmp/rad-deep || exit; done
```

To run the Windows package builds before publishing, dispatch the release
workflow from the candidate branch. Only version-tag runs may publish.
