---
name: gpu-profiling
description: Workflow for profiling and optimizing GPU performance in Sculptor with RenderTests - writing perf tests, reading Perf.json scopes, telling views apart (main view, sun World Shadow Cache cascades, point light faces), normalizing cost per unit of work to spot systematic overhead, A/B experiments with minimal rebuilds, separate counting vs timing runs, measuring culling effectiveness (drawn meshlets per view) and verifying that culling changes stay conservative with Hashes.json. Use whenever a scene or pass is slow, when investigating GPU idle / low throughput, geometry pipeline / shadow / occlusion culling cost, or when measuring the effect of a renderer optimization.
---

# GPU profiling in Sculptor

Profile with RenderTests, not by guessing from code. Every claim ("this pass is slow because X") must come from an experiment that changes X and measures the result.

## 1. Perf test

For a whole-scene baseline, run the `NeonBeach*` tests of the suite (`RunRenderTests.bat run --tag Perf --filter "NeonBeach*"`): they track perf across runs in the report. `--filter` takes any glob on test names, so a single suite test is `--filter Grass`. Only tests tagged `Validation` run by default, so tests without that tag need `--tag`. Write experiment-specific perf tests in the scratchpad (camera bookmarks are in `Content/Private/NeonBeach/Generator/Shots/`); don't add more scene shots to `Tests/GoldenImages/Scenes` (see the `render-tests` skill).

```json
{ "Type": "Scene", "Scene": "Private/NeonBeach/NeonBeachScene.sptasset",
  "Camera": { "Location": [95, -75, 6], "Rotation": [0, -0.127, 2.45], "FOV": 70, "Near": 0.1, "Far": 2000 },
  "WarmupFrames": 16, "PerfFrames": 1,
  "ViewSettings": { "exposure": { "manualEV100": 18 }, "shading": { "enableStochasticLighting": true } } }
```

```sh
Binaries/Development_windows_x86_64/RenderTests.exe -EnableRayTracing -Test=<test.json> -Output=<outDir>
```

- Run from the repo root. `-Test=` also takes a suite test directly (`Tests/GoldenImages/Scenes/Grass.json`). In Git Bash use forward slashes in paths: backslashes get stripped and the test fails to load.
- Scene settings (fog, clouds, DDGI, local shadows) come from the scene asset. For an A/B on them, copy the scene asset next to the original (gitignored under `Private/`) and edit its `SceneSettings`.
- `PerfFrames: 1` is enough for one sample; use more frames (or repeat the run) to reduce noise.
- Run one test per process when the frame index matters (see cascades below). `-TestsList` keeps a shared frame timeline.
- Output: `<outDir>/<test>/Perf.json` (scope tree with `DurationMs`, `FSInvocations`, `CSInvocations`, optionally `TSInvocations`; `Path` is `/`-joined), `Hashes.json` (per pass output hashes), `Result.png`, `Settings.json`.
- Warmup matters. Occlusion culling uses history HiZ, temporal passes accumulate, and frames with index < 2 do full resets (all cascades). Use at least ~8 warmup frames.

Use `scripts/perf_summary.py <Perf.json> [minMs]` for the top scopes, and `scripts/view_breakdown.py <outDir>` for the per-view geometry cost.

## 2. Know which view a scope belongs to

Scopes appear in execution order:
- **Sun World Shadow Cache** (`WorldShadowCacheRenderSystem`): two ortho 2048² cascades (extent 100 m and 400 m). After the reset frames, only **one cascade is rendered per frame**, `cascadeIdx = engineFrameIdx % 2`. The engine frame index is loop index + 1, so `WarmupFrames: W` profiles cascade `(W + 1) % 2`: W=15 is cascade 0, W=16 is cascade 1. Structure: `Geometry Rendering (Depth Only)`, then Visible + Disoccluded Geometry + Disoccluded Meshlets passes (the CSM path with HiZ).
- **Point light shadow faces** (DPCF): `Geometry Rendering (Depth Only)` plus only a Visible Geometry Pass, 6 per updated light, with no HiZ. They are updated only when assigned or upgraded.
- **Main view**: under `Geometry Rendering/` (vis buffer: Visible, Disoccluded, Disoccluded Meshlets, Hi-Z, Material Depth, Materials Pass).

When unsure which view or cascade a scope is, add a temporary `std::printf` (frame index, view parameters) in the render system, run, and remove it. Don't infer from scope order alone.

## 3. Normalize cost per unit of work

Raw ms tells you where time goes, not why. Divide by work (ms per TS/CS/FS invocation, per meshlet, per pixel) and compare across passes, views and scenes (including runs under `Saved/RenderTests/Runs/*/*/Perf.json`).
- A constant cost per unit across very different work shapes (e.g. one indirect draw vs 20k draws, small vs huge scenes) points at systematic overhead: serialization, queries, barriers, profiler instrumentation. It's not the workload.
- Cost tracking a geometry quantity (meshlets, triangles, texels) points at the workload. Reduce the work (culling, LOD, resolution) instead of tuning shaders.
- Throughputs < 10% in Nsight with long passes means something is serializing the GPU. Check what the profiling path itself injects (queries, timestamps, pipeline statistics) before blaming the renderer. The editor (`SandboxRenderer::ProcessView`) and RenderTests always bind a `GPUStatisticsCollector`.

## 4. A/B experiments

1. Form one hypothesis, make the minimal temporary change, and rebuild only what's needed.
2. Rerun the same test and compare the same scopes.
3. Revert the change, or keep it only if it's the actual fix.

Builds (one target per MSBuild call):
```sh
MSB="/c/Program Files/Microsoft Visual Studio/2022/Community/MSBuild/Current/Bin/MSBuild.exe"
for t in 'Engine\Graphics\Rendering\RendererCore' 'Engine\Scene\SceneRenderer' 'Tools\RenderTests'; do
  "$MSB" Sculptor.sln -t:"$t" -p:Configuration=Development -p:Platform=x64 -m -p:BuildProjectReferences=false -v:m -nologo 2>&1 | grep -E " error |->"
done
```
- Solution target paths: `Engine\Graphics\Rendering\{RendererCore,RenderGraph}`, `Engine\Scene\SceneRenderer`, `Tools\RenderTests`, `Editor\SculptorEd`.
- `RendererCore` and `RenderGraph` are static libs. After changing them, relink both `SceneRenderer.dll` and `RenderTests.exe` (and `SculptorEd` for the editor).
- Shaders compile at runtime (cached in DDC), so a shader-only change needs no C++ rebuild. Keep variants as files in the scratchpad and `cp` them over the real shader between runs. Restore the final version at the end.
- Before reverting, check `git diff` on the file. Many files carry the user's own uncommitted changes, so remove only your hunks (no `git checkout` on such files). If `.git/index.lock` exists, it's held by the IDE: don't delete it, restore by editing.

## 5. Counting runs vs timing runs

Some counters (task/mesh shader pipeline statistics) are useful for sizing work, but enabling them distorts timings heavily. Do two kinds of runs:
- **Counting run**: temporarily enable the needed statistics (`consts::queryFlags`, `statisticsNum`, index assignment in `GPUStatisticsCollector.cpp`; export extra fields in `AppendScopeStatistics` in `RenderTests.cpp`). Vulkan returns results in statistic bit order (FS, CS, TS, MS). Use only the counts; ignore ms.
- **Timing run**: default collector, at least 2 repetitions per variant.

Useful counts: TS invocations are threads (32 per task group, one meshlet slot each, including idle lanes). Drawn meshlets = MS invocations / 32. CS invocations are threads. For culling effectiveness, sum drawn meshlets over all geometry passes of one view (`scripts/view_breakdown.py`).

## 6. Verify that culling and visibility changes are correct

A culling change must not change what's rendered:
1. Run the baseline twice to learn the noise floor. Some views are nondeterministic (stochastic lighting, light lists).
2. Compare `Hashes.json` with `scripts/compare_hashes.py <baseOut> <newOut> <test>`. Check the **final** outputs: depth after `Geometry Pass (Disoccluded Meshlets Pass)`, G-buffers from `Materials Pass`, and shadow maps after their last pass. First-pass depth is expected to differ when occlusion changes.
3. Use `scripts/image_diff.py` (base / new / amplified diff stacked) to tell noise from missing geometry.
4. Any change in the final depth or G-buffer means something visible was culled: the change isn't conservative.

## 7. Known facts (NeonBeach, 2026-11-12, RTX 4080, 1080p)

- Frame ~26 ms. Sun cascade 1 (800 m) is ~4.3 ms: ~770k drawn meshlets into 2048² at ~0.39 m per texel. Cascade 0 is ~0.6–1.3 ms. Main view geometry is ~0.75 ms (~140k meshlets). RT reflections / Sharc ~6.8 ms, DDGI ~5.5 ms, Stochastic DI ~3.4 ms.
- Occlusion culling in sun cascades removes only a few %. From a near-vertical sun almost everything drawn is lit, so it's genuinely visible. Even sampling HiZ 2 mips finer gains ~3%. Cutting cascade cost needs projected-size culling or LODs, not better occlusion.
- `Culling.hlsli` `SampleHiZFurthestDepth` picks the finest mip where the rect overlaps ≤ 2×2 texels and reads them with one min-sampler fetch on their shared corner.
- Main view HiZ mip 0 is `PreviousPowerOf2` of the render resolution (1024² for 1080p), built in `BuildHiZ.hlsl` with one 2×2 min sample. That isn't conservative when the ratio is above 1 (1.875 horizontally), so testing at very fine mips culls visible geometry. Power-of-two shadow maps (ratio 1) are exact.
