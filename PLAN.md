# PLAN — Hyperion

Hyperion is the offline path tracer and the unbiased reference renderer of a five-repository
family (slang-math → Aether → Harmonia → Hyperion and Theia). Theia is aligned to Hyperion: the
parity comparison measures a Theia image against a Hyperion reference image. This file lists the
known limitations, what follows next, the numbers a change must not regress, the release process
and the release history. How the renderer works and how it is used is in [README.md](README.md).

## Status

Hyperion's published release is v1.1.0-pre-alpha (2026-12-07), which pins Harmonia and Aether
v1.1.0-pre-alpha. The `v1.0.0-pre-alpha` tags remain as the earlier backup and are not moved. Exact
textured/coated-glass to bulk-volume caustic sampling remains open. The opt-in photon implementation is consolidated on
Hyperion main, but remains experimental and off by default because it has not met adoption criteria.
Detached baseline/debug worktrees have been removed after archiving their evidence; the paused
textured-NEE stash in Harmonia is unchanged.

The 15-scene Theia/Hyperion manifest passes 14 of 15 with unchanged limits: `shaderball_transmission`
fails Rel-MSE with 286.19 against 250, the variance of the sun seen through rough glass, recorded and
not waived. Both 30-scene README galleries are regenerated for v1.1.0-pre-alpha, with the four Shader
Playground views and the two Bistro scenes (exterior and wine cellar) added. The release is a prerelease: the remaining coat-furnace,
Adobe case-13 and official-scene alignment limits are not waived by those results.

The uncommitted combined candidate also corrects coated thin-wall directional energy and exact smooth
absorbing-sheet transport in shared Harmonia. Hyperion's ordinary-PT SMS-off queue now uses zero
capacity and one 256-byte dummy record instead of allocating 256 bytes per pixel. At native top-down
this removes a 1,194,393,600-byte allocation, clears the previous 96% heap warning and leaves the raw
EXR bit-identical (`0` differing components). Full-suite and fresh all-view validation belong to this
candidate before retention; no official-image agreement is inferred from the memory optimization.

## Known limitations

| Limitation | Detail |
|------------|--------|
| Specular manifold sampling covers two cases | It is verified for a planar mirror and for closed, untextured, uncoated smooth glass whose interior is a pure absorber. Ordinary path tracing handles everything else: scattering media, dispersion, rough or textured/coated specular surfaces, chains with more than one specular vertex, and receivers that follow a diffuse bounce. Bulk-subsurface receivers are explicitly outside `smsOpaqueReceiver`. On the Shader Playground MeetMAT view, SMS local and off are bit-identical; extending it to the jar requires textured/coated casters and an unbiased volumetric suffix, not a classifier relaxation. Reservoir reuse does not exist in Hyperion. |
| Experimental volume photons | `--photon-mode volume` is a static-scene vertical slice with resumable medium paths and deterministic storage. Environment, point/spot/rect/directional, constant-emissive and textured-emissive sources share explicit selection PDFs on supported fixtures. Unsupported range/sky/coated/textured-sphere/ellipsoid and nested, texture-varying or overlapping source-media cases, and animated/sequence captures, fail explicitly. The assembled MeetMAT smoke completes after per-sample TLAS source-medium classification; sources with multiple containing media still fail explicitly. Separate RT pipelines restore bit-exact photon-off output. Hollow-shell split and textured-furnace controls show equal-time improvement, but shell-free and official-scene acceptance remain open. The measured evidence remains external under `post_prealpha_photon_slice`. |
| Experimental single-volume SMS | `--sms-volume` adds an opt-in finite-emitter connection from the first captured scattering event through one refractive bulk exit. The non-grazing known-answer gate is nonzero, three-seed direct residuals shrink through 16,384 samples, and default-off output is bit-identical. Equal-time quality is mixed and SMS is slower, so it is not adopted or enabled by default. Index-matched/environment paths, additional interfaces, textured/coated casters and Theia remain outside the supported domain. Independent review findings are closed and the fixed-tree suite passes 102/102, but the separate small-emitter control remains bit-identical to PT through 4096 samples and is slower, so no domain extension is justified. Evidence is external under `volumetric_mnee_single` and `volumetric_mnee_small`. |
| Cross-mode captures agree only up to noise | Two captures of the same animation time made by different routes (an output frame of `--sequence-frames`, and a single capture with `--frame`) use different sample indices, so their pixels differ at noise level. Repeating the same route reproduces the pixels exactly. |
| Distance haze is a sky-blend model | The in-scattered light of a `[haze]` scene is the environment map blurred to six degrees, the sun disc included. A sun disc with a physical radiance would make everything white in its direction where haze is present. The maps in use have their sun disc clipped, so the model is right for them (Harmonia's `PLAN.md` has the number). |
| Cycles OpenPBR raw-parity SSIM gate is not met | Against the Blender 5.4 f93 OpenPBR reference (meetmat, 320×180/256spp/seed 305419896/depth 12), raw SSIM is 0.496163 vs the 0.6 gate; `mean_diff`/`rel_mse`/`lum_hist_corr` pass, SSIM alone fails. The dominant defect is a concave nook at ~0.36× Cycles (env-driven first bounce; estimator proven unbiased — a model/geometry difference on the `nook→adjacent→window→env` path), plus a jar at ~0.68×. Separately, two renders of the same signal at 256spp score SSIM 0.5758 against each other (Monte-Carlo noise floor, single-seed-pair estimate), so a fixed 256spp reference caps a correct shader near 0.57 — the 0.6 threshold needs calibration against that floor. Full evidence + plan: the external `SESSION_HANDOFF_20261203.md` and `PARITY_SPECULAR_CLOSURE_AND_NOISE_CEILING_20261203.md`. |

## What follows next

The immediate work is the shared Shader Playground transport plan in Harmonia's `PLAN.md`.
Hyperion's order is:

1. The opt-in photon slice traces and gathers real environment light and resumes bounded medium
   chunks without dropping paths. Separate light/camera RT pipelines make photon-off output
   bit-identical to baseline; matching position-fetch hit shaders also preserves the photon image
   bit-for-bit. Camera batching to 16 samples/map with 65,536 paths/map reduces equal-work inner
   RMSE from 0.35636 to 0.29986 and frame time from 9.80 s to 2.66 s. However, a time-matched
   3400-spp ordinary PT capture has RMSE 0.02320 to the 16,384-spp oracle in 2.62 s. Moving the
   unique camera split to collision 96 lowers default-seed RMSE to 0.021802 in 2.807 s versus
   0.023627 for time-matched PT3600 in 2.782 s. At seed 123, target 128 gives 0.180081 versus
   PT3600's firefly-dominated 0.204767 at the same 2.768 s. The hollow-shell criterion now passes
   on those controls, but the shell-free case remains slower and the feature is still experimental.
2. Resolve photon convergence/variance on mixed-source scenes. Generic source primitives cover
   environment, point/spot/rect/directional lights and constant/textured emissive geometry through
   normalized source PDFs on supported fixtures. Per-sample TLAS containment resolves the assembled
   MeetMAT overlap flags and its smoke capture completes; sources with multiple containing media still
   fail closed. Do not add transparent-shadow shortcuts, clamps, object exceptions or an authored-radius change.
   Keep `--sms-mode off` and `--photon-mode off` as the ordinary exact PT reference.
3. After those acceptance checks pass, rerender the native four-view baseline, rerun the full
   Hyperion suite and Vulkan validation, and compare Theia against the resulting EXR. The current
   native SSIM/MAE baseline and parity failures are recorded in Harmonia's `PLAN.md`; no screenshot
   metric is accepted as a substitute for an energy or sampling oracle.

Separately, the **OpenPBR Cycles-parity thread** (aligning Hyperion's raw OpenPBR output to the
Blender 5.4 f93 reference) is active and tracked in `SESSION_HANDOFF_20261203.md`. Its order is:
(1) build the shared **light-path AOV** — spec in Harmonia's `LIGHT_PATH_AOV_DESIGN.md` — so the
`diffuse_indirect` deficit is visible deterministically instead of by noisy ON/OFF differencing;
(2) export the matching Cycles passes and localize the nook's `f_adjacent`/form-factor difference
on the `nook→adjacent→window→env` path, then fix it in shared Harmonia and address the jar;
(3) calibrate the SSIM threshold against the measured noise floor (K seed-pair + a broken-render
control) rather than lowering it by eye. The AOV reuses the diffuse/glossy lobe identity that NRD
needs, so it also feeds the Theia/RTXPT + NRD GPU-validation work.

Other shared and renderer-specific work retains the following ownership.

| Area | Where the work happens | What Hyperion has to keep |
|------|------------------------|---------------------------|
| BSDF, surface estimator, sampling | Harmonia | The result stays unbiased: no clamp, no special case, no loosened tolerance. The OpenPBR conformance tests in `tests/unit/test_bsdf.cpp` are updated together with a change to the shared BSDF. |
| Manifold sampling and reservoir reuse | Harmonia (shared solver and classifier), Theia (reuse) | `--sms-mode off` stays the plain path-traced reference. Hyperion holds only payload and scene adapters. |
| Parity comparison and thresholds | Harmonia | A reference image is rendered with 256 samples per pixel at 320×240. The budget changes only together with a newly measured set of thresholds. |
| Scene format, animation and deformation data | Aether | The scene loader contract (a camera placement is mandatory) and the shared scene hooks that `hyperion::Scene` implements. |
| Application host, capture and presentation | Harmonia | One owner of the frame history; a capture is the raw estimator result. |

Out of scope: multi-node and multi-GPU rendering. Hyperion runs on one local GPU, no such
infrastructure exists or is planned, and the idea is revisited only if a multi-GPU setup is
adopted.

## Numbers a change must not regress

| Measurement | Value | What it measures |
|-------------|-------|------------------|
| Test suites | 103 of 103 pass (current working tree) | Unit, module and integration suites of this repository |
| Parity comparison | 15 of 15 scenes pass: `mean_diff` ≤ 120, Rel-MSE ≤ 250, SSIM ≥ 0.6, luminance-histogram correlation ≥ 0.8 (320×240; Hyperion 256 samples per pixel, Theia 256 frames) | Agreement between Theia and the Hyperion reference under Harmonia's thresholds; these thresholds belong to this budget |
| Gallery | 30 of 30 PNGs byte-identical when regenerated at 1280×720 with 64 samples per pixel | Reproducibility of a capture and stability of the rendering path |
| Vulkan validation over the full gallery | 60 of 60 runs without a validation message or application warning | Valid Vulkan usage on every scene |
| Capture reproducibility | Same seed and settings: identical EXR pixels. Seeds 123 and 456: 13,556 of 19,200 Cornell pixels differ | The seed selects the sample stream; a capture is replayable |
| Progressive samples | 8 accumulated single samples differ from the first sample in 13,289 of 19,200 pixels | A capture does not repeat its first sample |
| Manifold-sampling references | Rendered with 4096 samples per pixel and split seeds; uncertainty at most 0.5% | Reference images for comparisons that involve manifold sampling |
| Sequence capture | Output frame 0 is bit-identical to a single capture of the same pose with the same seed; all frames of a sequence are bit-identical across runs | Pinning the animation time per output frame does not change the sampling |

## Sequence rendering

`--sequence-frames <N>` together with `--output` renders N animation frames to disk, one
accumulated image per animation frame, with the animation time pinned per output frame. Static
scenes are captured the same way; the frames are independent captures. The flags and the file
naming are described in [README.md, Sequence capture of an animated scene](README.md#sequence-capture-of-an-animated-scene).

Motion blur comes from Harmonia's `--shutter` and `--time-samples`: each sample of an output frame
is rendered at its own time inside the open shutter, and the output frame is the mean of its
samples. That makes a shuttered Hyperion frame the reference for the motion blur of Theia. On the
Aether scene `motion_blur`, a shuttered frame agrees with the mean of its instants rendered one
by one to 0.2 % of the luminance in the mover's trail.

## Release process

A change is done when the test suites pass, a representative headless render runs without a
validation message, and the build is warning-clean.

A release additionally needs:

- `verify-full`: build, test suites, `format-check`, clang-tidy and cppcheck.
- The parity comparison over Harmonia's scene manifest
  (`Harmonia/tools/render_and_validate.py` with `Harmonia/tools/validation_manifest.toml`).
- A Vulkan validation run over the full 30-scene gallery (`Harmonia/tools/check_vulkan_validation.py`).
- Regenerated screenshots for the README gallery at 1280×720 with 64 samples per pixel; they
  must be byte-identical to the tracked ones when nothing in the rendering path changed.

Before a release push, reproduce the CI build and lint legs locally on Windows and Linux
(WSL is the local Linux path); a Windows-only result does not prove the Linux CI leg. Fix any
failure locally before pushing rather than using CI as the first build check.

The release order follows the dependency direction: slang-math, Aether, Harmonia, Hyperion. The
Aether and Harmonia pins in `CMakeLists.txt` move in the release commit, and only in a
coordinated release of the family. Work is committed in the repository it belongs to; a push
happens only on request. Tags are pushed together with the commits, so
`git ls-remote --tags origin` equals `git tag -l`.

## Release history

The notes of the most recent releases are in [RELEASE_NOTES.md](RELEASE_NOTES.md). Releases
before v0.6.19 are recorded only in the git history.

| Version | Date | Content |
|---------|------|---------|
| v1.1.0-pre-alpha | 2026-12-07 | Consumes Harmonia and Aether v1.1.0-pre-alpha: OpenPBR's lengths are converted at load, every emitter a light source; gallery regenerated with the Shader Playground views and the two Bistro scenes. 103/103 tests; parity 14/15 (`shaderball_transmission` known); validation gate 60/60 |
| v1.0.0-pre-alpha | 2026-11-28 | Pre-alpha snapshot and GitHub backup; shared Harmonia medium-exit radiance transport is consumed by the ray-tracing adapter and the README gallery is regenerated. The OpenPBR conformance mirror covers fractional transmission and verifies with the real ray tracer that emission adds to the coexisting BSDF and that an opacity pass-through emits nothing. Motion blur in sequence captures through Harmonia's `--shutter` and `--time-samples`: the accumulation is kept across the time samples of an output frame. Distance haze of a scene with a `[haze]` section: the ray-generation shader composites each sample through the shared `haze.slang` and the ray payload carries the distance to the primary surface. At 1024 samples per pixel on `haze`, the transmittance read back from five cubes matches the formula within 0.006. The lens glare of Harmonia (`--glare`) is in the PNG of a capture and leaves the EXR untouched, which is exact in Hyperion because a capture repeats exactly. An anisotropic material without a tangent map stretches its highlight along the texture coordinates (Harmonia's shared `surface.slang`); the gallery screenshots of `openpbr_specular` and `openpbr_metals` are rendered with the new frame |
| v1.0.0 | 2026-11-26 | Stable baseline, released with Harmonia v1.0.0 and Aether v1.0.0. Aether declared as an external include boundary in the architecture contract; static-analysis findings in the manifold-sampling and BSDF tests removed; documentation-reference check in strict mode |
| v0.12.0 | 2026-11-24 | Camera assembled by Harmonia's shared `CameraAssembly`; the rendered image is unchanged |
| v0.11.0 | 2026-11-23 | Documentation aligned with the code; static-analysis repairs |
| v0.10.0 | 2026-11-20 | Camera placement required: the private default view for Cornell scenes is deleted, and the shared scene loader rejects a scene without a camera |
| v0.9.0 | 2026-11-16 | Deformation (linear-blend and dual-quaternion skinning, morph targets) through Harmonia's shared `DeformPass`; camera bound to an animated node; frame seek and time-based sequence capture; one animation clock |
| v0.7.21 | 2026-11-07 | Pipeline binary cache applied to the ray-tracing pipeline: a pipeline without a usable driver key is built from its shaders; gallery re-rendered with the cache enabled, byte-identical |
| v0.7.20 | 2026-11-06 | Harmonia's Vulkan capability wave taken over through the dependency pin; no change to the renderer |
| v0.7.19 | 2026-11-05 | Specular manifold sampling with the shared compute sampler and the path classifier, and the reference mode without it (`--sms-mode off`) |
| v0.7.18 | 2026-11-03 | Sampling, seed and accumulation correctness: `--spp N` accumulates N single-sample captures, the seed reaches the shaders, the shared accumulation is the only history owner |
| v0.7.17 | 2026-10-30 | Dead-code check; one CMake target per module; gallery refreshed |
| v0.7.16 | 2026-10-27 | Dependency pins |
| v0.7.15 | 2026-10-17 | Lint configuration of the family (blocking lint job in CI); coverage script fixed |
| v0.7.14 | 2026-10-16 | `Scene` implements Harmonia's ray-tracing scene hooks and owns its TLAS; coverage lane; architecture contract replaces the earlier layering check |
| v0.7.13 | 2026-10-15 | Translation units open `namespace hyperion`; layering check |
| v0.7.12 | 2026-10-11 | Hyperion's classes move into `namespace hyperion`; gallery regenerated, byte-identical |
| v0.7.11 | 2026-10-09 | Continuous integration on Windows and Linux; descriptor ranges use the buffers' real sizes; gallery regenerated, pixel-identical |
| v0.7.10 | 2026-09-28 | Consistency tests between sampler and density for the bounded visible-normal sampling of the shared BSDF |
| v0.7.9 | 2026-09-26 | `--depth` honored; pipeline recursion depth corrected to the constant 2 |
| v0.7.8 | 2026-09-23 | OpenPBR 1.1.2 conformance of the shared BSDF (`specular_weight` above 1, transmission gray-shift) and new specification defaults, taken over through the dependency pins; conformance test added |
| v0.7.7 | 2026-08-02 | OpenPBR opacity cut-out with a shadow any-hit pair; four hit groups in the pipeline; opacity micromaps |
| v0.7.6 | 2026-08-02 | Harmonia's Vulkan capability adoption taken over; no change to Hyperion |
| v0.7.5 | 2026-08-01 | Next-event estimation for emissive analytic spheres; `--no-postfx`; unknown command-line arguments are errors; `VK_KHR_ray_tracing_maintenance1` becomes a hard requirement |
| v0.7.4 | 2026-07-30 | Denoiser switched off for `--output` captures |
| v0.7.3 | 2026-07-29 | Refactoring; 29-scene gallery regenerated; no change to the rendering |
| v0.7.2 | 2026-07-29 | Refactoring; no change to the behavior |
| v0.7.1 | 2026-07-26 | Fixes: emission added on the correct side of an emitter; reprojection |
| v0.7.0 | 2026-07-25 | v0.6.19 to v0.7.0: OpenPBR conformance of the shared BSDF checked against MaterialX |
