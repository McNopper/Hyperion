# PLAN — Hyperion

Hyperion is the offline path tracer and the unbiased reference renderer of a five-repository
family (slang-math → Aether → Harmonia → Hyperion and Theia). Theia is aligned to Hyperion: the
parity comparison measures a Theia image against a Hyperion reference image. This file lists the
known limitations, what follows next, the numbers a change must not regress, the release process
and the release history. How the renderer works and how it is used is in [README.md](README.md).

## Status

Hyperion's current released version is **v1.3.0-pre-alpha** (2026-12-27; tag `v1.3.0-pre-alpha`;
project version `1.3.0`), consuming **Aether and Harmonia v1.3.0-pre-alpha** (`FetchContent`
`GIT_TAG` pins in the release commit; slang-math `v1.0.0-pre-alpha` via Harmonia). Tag
`v1.0.0-pre-alpha` remains an earlier backup tag and is not moved. Local commits on `main` made
after the release commit are not part of the `v1.3.0-pre-alpha` tag.

The 15-scene Theia/Hyperion manifest passes **15/15** with unchanged limits (`mean_diff` ≤ 120,
Rel-MSE ≤ 250, SSIM ≥ 0.6, `lum_hist_corr` ≥ 0.8; 320×240, Hyperion 256 spp, Theia 256 frames), and
all **36 README screenshots** (30 gallery + 4 Playground + 2 static Bistro views) are regenerated
at 1280×720 and 64 samples per pixel with validation layers on. The release is a prerelease:
official Shader Playground and Cycles alignment is not claimed complete, and Cycles `hyp4` has not
been run after the v1.2.3 transport changes.

Exact textured/coated-glass to bulk-volume caustic sampling remains open. The opt-in photon
implementation and `--sms-volume` are consolidated on `main` but remain experimental and off by
default because they have not met adoption criteria (see Known limitations).

## Known limitations

| Limitation | Detail |
|------------|--------|
| Specular manifold sampling covers two cases | It is verified for a planar mirror and for closed, untextured, uncoated smooth glass whose interior is a pure absorber. Ordinary path tracing handles everything else: scattering media, dispersion, rough or textured/coated specular surfaces, chains with more than one specular vertex, and receivers that follow a diffuse bounce. Bulk-subsurface receivers are explicitly outside `smsOpaqueReceiver`. On the Shader Playground MeetMAT view, SMS local and off are bit-identical; extending it to the jar requires textured/coated casters and an unbiased volumetric suffix, not a classifier relaxation. Reservoir reuse does not exist in Hyperion. |
| Experimental volume photons | `--photon-mode volume` is a static-scene vertical slice with resumable medium paths and deterministic storage. Environment, point/spot/rect/directional, constant-emissive and textured-emissive sources share explicit selection PDFs on supported fixtures. Unsupported range/sky/coated/textured-sphere/ellipsoid and nested, texture-varying or overlapping source-media cases, and animated/sequence captures, fail explicitly. The assembled MeetMAT smoke completes after per-sample TLAS source-medium classification; sources with multiple containing media still fail explicitly. Separate RT pipelines restore bit-exact photon-off output. Hollow-shell split and textured-furnace controls show equal-time improvement, but shell-free and official-scene acceptance remain open. The measured evidence remains external under `post_prealpha_photon_slice`. |
| Experimental single-volume SMS | `--sms-volume` adds an opt-in finite-emitter connection from the first captured scattering event through one refractive bulk exit. The non-grazing known-answer gate is nonzero, three-seed direct residuals shrink through 16,384 samples, and default-off output is bit-identical. Equal-time quality is mixed and SMS is slower, so it is not adopted or enabled by default. Index-matched/environment paths, additional interfaces, textured/coated casters and Theia remain outside the supported domain. Independent review findings are closed but the separate small-emitter control remains bit-identical to PT through 4096 samples and is slower, so no domain extension is justified. Evidence is external under `volumetric_mnee_single` and `volumetric_mnee_small`. |
| Cross-mode captures agree only up to noise | Two captures of the same animation time made by different routes (an output frame of `--sequence-frames`, and a single capture with `--frame`) use different sample indices, so their pixels differ at noise level. Repeating the same route reproduces the pixels exactly. |
| Distance haze is a sky-blend model | The in-scattered light of a `[haze]` scene is the environment map blurred to six degrees, the sun disc included. A sun disc with a physical radiance would make everything white in its direction where haze is present. The maps in use have their sun disc clipped, so the model is right for them (Harmonia's `PLAN.md` has the number). |
| Cycles OpenPBR raw-parity SSIM gate (historical pre-v1.2.3 measurement) | Pre-v1.2.3 measurement against the Blender 5.4 f93 OpenPBR reference (predates v1.2.3 bump/terminator and AOV changes; not re-run by `hyp4` yet) (meetmat, 320×180/256spp/seed 305419896/depth 12), raw SSIM is 0.496163 vs the 0.6 gate; `mean_diff`/`rel_mse`/`lum_hist_corr` pass, SSIM alone fails. The dominant defect is a concave nook at ~0.36× Cycles (env-driven first bounce; estimator proven unbiased — a model/geometry difference on the `nook→adjacent→window→env` path), plus a jar at ~0.68×. Separately, two renders of the same signal at 256spp score SSIM 0.5758 against each other (Monte-Carlo noise floor, single-seed-pair estimate), so a fixed 256spp reference caps a correct shader near 0.57 — the 0.6 threshold needs calibration against that floor. Full evidence + plan: the external `SESSION_HANDOFF_20261203.md` and `PARITY_SPECULAR_CLOSURE_AND_NOISE_CEILING_20261203.md`. |

## What follows next

**Program order after v1.2.3-pre-alpha (updated 2026-12-27):** v1.2.2-pre-alpha and
v1.2.3-pre-alpha are released; the v1.2.2/v1.2.3 release slices are closed. Feature work
below keeps the 2026-12-20 dependency order (the jar/view-transform calibration chain and
the larger features follow the active transport work, and view-transform calibration
must precede any threshold or official-alignment numbers because a transform change moves
every image). Historical 2026-12-20 release-slice ledger (R1-R6): external
`AOV_NOOK_LOCALIZATION_20261218.md` section 33.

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
   Keep `--sms-mode off` and `--photon-mode off` as the ordinary exact PT reference. The hard
   constraints are gated in `tests/module/test_photon_frame.cpp` (2026-12-18):
   `InteriorPhotonFrameFixture.PhotonRecordOverflowFailsTheFrameClosed` (a record-domain overflow
   fails the frame closed with GPU error bits - no truncation; the domain counts scatter EVENTS, and create() already rejects count > capacity, so the runtime overflow can only come from event records) alongside the multiple-containing-media
   fail-through-completion checks. Still open: the equal-time convergence claim on the
   shell-free case and on the official scenes (the recorded analysis numbers live in the
   session handoff; no screenshot metric substitutes for an energy or sampling oracle).
3. After those acceptance checks pass, rerender the native four-view baseline, rerun the full
   Hyperion suite and Vulkan validation, and compare Theia against the resulting EXR. The current
   native SSIM/MAE baseline and parity failures are recorded in Harmonia's `PLAN.md`; no screenshot
   metric is accepted as a substitute for an energy or sampling oracle.

> Historical investigation log below (December 2026): inline AOV/lobe classifications and nook/jar ratios predate v1.2.3 per-channel pass weights and per-closure `M_c`; current Cycles parity awaits `hyp4` (see Open verification items below).

Separately, the **OpenPBR Cycles-parity thread** (aligning Hyperion's raw OpenPBR output to the
Blender 5.4 f93 reference) is active and tracked in `SESSION_HANDOFF_20261203.md`. Its order is:
(1) build the shared **light-path AOV** — spec in Harmonia's `LIGHT_PATH_AOV_DESIGN.md` — so the
`diffuse_indirect` deficit is visible deterministically instead of by noisy ON/OFF differencing;
(2) export the matching Cycles passes and localize the nook's `f_adjacent`/form-factor difference
on the `nook→adjacent→window→env` path, then fix it in shared Harmonia and address the jar
[export + comparison DONE 2026-12-18: the Cycles light passes on 5.3/5.4-alpha are non-additive
(pass = beauty / first-hit lobe albedo) and must be corrected by the Color passes before use -
external `AOV_NOOK_LOCALIZATION_20261218.md`; the deficit is confined to the window-screen
footprint and its INDIRECT term there (0.276x vs direct 0.956x), matching the 8b env-driven
first bounce; the 9c BSDF probe (2026-12-18) EXONERATES f_adjacent: evalBSDF vs the Cycles OpenPBR BSDF agrees exactly on diffuse (1.000), within 1.7% on walls-like, within 10% on coat/fuzz at extreme grazing - never low - and the grazing-wedge G probe (2026-12-18) exonerates the form factor too (two-surface transport ratio-of-ratios 0.998-1.006 across 12 grazing/edge-occlusion configurations) - and the aperture/ORM probes (2026-12-18) clear the small-solid-angle MIS composition (<=0.4%) and the texture channel mapping (identical) - and the extended probe FOUND THE FACTOR (2026-12-18): thin-wall SPECULAR TRANSMISSION - the backlit half of evalBSDF (wi in the lower hemisphere) reads 0.127-0.384x Cycles at the specular transmission peak (the nook path: env through thin glass to camera) and 1.7-3.5x high off-peak - the ~4x deficit is f_nook thin-wall transmission; and A1 is IMPLEMENTED (2026-12-18: the Kulla-Conty transmission-alpha remap + 1/E energy scale in bsdf.slang; the backlit thin-transmission rows go 0.127-3.524 -> 0.982-1.003, 32/32) - but the parity re-render shows the nook ratio UNCHANGED (0.373) while the center moves 4-12%, proving the nook carrier is the SMOOTH/delta thin-wall branch: and A2/A3 + the reflection darkening are IMPLEMENTED (2026-12-18: the tint inside the ladder, the modulated absorption eta, the KC darkening keyed on the ladder R) - the constant-jar triangulation (Cycles flat-quad furnace 0.93 vs evalBSDF 0.92-1.01x at 32 directions vs the SAMPLED integral 1.015-1.063) proves the red energy gate is the KNOWN eval/pdf throughput inconsistency (the plan spike-generator item), and the defect is PINPOINTED (2026-12-18): the thin-glass 1/E scale uses the mx_ggx_dir_albedo fit whose smooth/grazing corner reads 0.9155 where the exact mirror limit is 1.0 (the G-channel conservation map proves it to 3 digits); the fix set = the limit-correct E + the missing reflection-side energy scale + the coat-off grazing gap; and THE FIX SET IS COMPLETE (2026-12-18): the limit-corrected directional albedo (the smooth-mirror limit E(mu,0)=1; worst gate failure 1.0631 -> 0.9845), the reference-exact two-closure reflection split (the Kulla-Conty Fss keyed on the closure color, bsdf_microfacet.h:1648->1533), the exact initial-reflection-only specular_color ladder (:1502-1513), the mode-65 pdf and mode-72 expectations re-derived with recorded arithmetic (the mode-65 pdf float32-bit-exact), and the coat estimate (1-Ecoat) rebuilt to model the EVALUATED coat lobe (the MaterialX Schlick-fit estimate was +7/-22/+7% off the validated lobe integral at 0/60/85 deg): the energy gate is GREEN (full-jar G at 60 deg 1.0155 -> 0.9954 vs Cycles 0.9919), the full Harmonia suite is green (172 ran, 171 passed, 1 opt-in skip), and the corrected estimate matches the Cycles f93 parity target to 0.1% on an independent multi-lobe row (the Adobe Eclair case-13 material). Two independent no-hacks audits return NO HACKS; details in external AOV_NOOK_LOCALIZATION_20261218.md sections 14-18]. the end-to-end re-render is DONE (2026-12-19): the nook ratio is 0.384 after the full fix chain (0.372/0.373 before) with the center at 1.003 - the BSDF fix chain does NOT close the nook gap, and Cycles's TransInd pass (81% of the nook mean) against Hyperion's 0.324x indirect ratio localizes the residual in the INDIRECT TRANSPORT on the nook->adjacent->window->env path (the AOV buckets are v1 dominant-lobe classified and cross-renderer confounded); the derived roadmap item is to probe that indirect path (the env-sampling term through the window at the nook geometry, the adjacent-surface bounce radiance, shadow rays through thin walls) against the Cycles TransInd pass and to repeat the capture at higher spp to separate the 0.373->0.384 movement from the 256spp noise, and the recorded roadmap keeps the jar deficit (~0.68x), the photon equal-time claim and the view-transform calibration;
(3) calibrate the SSIM threshold against the measured noise floor (K seed-pair + a broken-render
control) rather than lowering it by eye. The AOV reuses the diffuse/glossy lobe identity that NRD
needs, so it also feeds the Theia/RTXPT + NRD GPU-validation work.

**Resolved 2026-12-20 (the nook is not a transport defect).** A Cycles Object Index pass of the
pinned blend shows the nook box is dominated by a glass of orange juice (`glass_geo_smoothed`,
OJglass, 794 of ~1050 px) that the Hyperion scene does not contain: the pinned reference was
exported from the source stage before the adapter's hide rule (331 objects rendered vs the 289
author-visible meshes in the TOML) and `adapt_and_render.py` maps every USD material to its
first UDIM tile (the dresser frame renders with the drawers' textures). The AOV instrument also
misrouted every BSDF-continuation light hit to `indirect`; it now follows Cycles' light-pass
rule (`kernel/film/light_passes.h`: `bounce == 1` at a light hit is `*_direct`; transparent
bounces do not increment the counter) in the shared `aov_types.slang`, used by Hyperion's miss
shader and Theia's AOV pass alike. On the object-matched, UDIM-matched pair the nook reads
**0.9887 ± 0.0135 at 256 spp and 0.9894 ± 0.0102 at 1024 spp** (center 1.0005 ± 0.0035; noise
floors 1.91%/0.03% Hyperion, 1.22%/2.79% Cycles). Open for the thread: re-pin the reference
(`meetmat_aov_export_faithful.py` applies the hide set and per-object UDIM materials and
refuses to overwrite pinned files — the owner's call); the residual −6.6% indirect (mostly
`towel_005` at 0.947, start with the fuzz lobe); the jar with the corrected AOV; and
reference-side object gaps (paintBrushes 1.855x, cardboardSeat1 1.446x, pacifierRubber 1.152x).
Detail: external `AOV_NOOK_LOCALIZATION_20261218.md` section 31. **Jar (2026-12-20, section
34):** measured on the flag-derived UDIM-faithful reference — median H/C **0.724 ± 0.014**
(a real deficit; the old 1.448 mean is a coat-glint tail), carrier localized to the thin-wall
transmission lobe in the narrow-α regime (≈0.954 per wall crossing at α_t 1.8e-4, fireflies
below), with four recorded reference divergences (D-A the α_t delta classification —
citation-audited; D-B the continuous narrow-α lobe mechanism, open; D-C the
shadow-terminator branch; D-D the reference's caustics trick). The fix round (R1b: unit
probe → D-A → water SSS re-measure) is queued. **Visibility contract (owner,
2026-12-20; record section 32):** the official web render is the authority for what is
visible — the source USD carries more elements, disabled by proprietary flags (e.g.
`primvars:arnold:visibility = 0`), so the adapter's hide rule is faithful to author intent
and the pinned blend's extra elements are the deviation. Reference comparisons use the
flag-derived element set; a "missing element" that is flag-hidden is correct behavior.

Other shared and renderer-specific work retains the following ownership.

| Area | Where the work happens | What Hyperion has to keep |
|------|------------------------|---------------------------|
| BSDF, surface estimator, sampling | Harmonia | The result stays unbiased: no clamp, no special case, no loosened tolerance. The real-shader GPU OpenPBR conformance tests in Harmonia (`test_openpbr_conformance.cpp`, `test_bsdf_sampler_consistency.cpp`) are updated together with a change to the shared BSDF. |
| Manifold sampling and reservoir reuse | Harmonia (shared solver and classifier), Theia (reuse) | `--sms-mode off` stays the plain path-traced reference. Hyperion holds only payload and scene adapters. |
| Parity comparison and thresholds | Harmonia | A reference image is rendered with 256 samples per pixel at 320×240. The budget changes only together with a newly measured set of thresholds. |
| Scene format, animation and deformation data | Aether | The scene loader contract (a camera placement is mandatory) and the shared scene hooks that `hyperion::Scene` implements. |
| Application host, capture and presentation | Harmonia | One owner of the frame history; a capture is the raw estimator result. |

Out of scope: multi-node and multi-GPU rendering. Hyperion runs on one local GPU, no such
infrastructure exists or is planned, and the idea is revisited only if a multi-GPU setup is
adopted.

**Open verification items after v1.2.3-pre-alpha (2026-12-27):**

| Item | Trigger / policy | What to run and acceptance |
|------|------------------|----------------------------|
| Post-bump Cycles OpenPBR re-sweep (`hyp4`) | Open — not run yet on the v1.2.3 transport | Render Hyperion against **Blender 5.4-alpha** (never 5.3 or earlier) on the four Shader Playground views and official OpenPBR scenes (jar, MeetMAT, Scotch-tape checks included) into scene-referred EXRs after v1.2.3's per-closure bump/terminator and per-channel AOV changes. Cycles comparison numbers in this file predate v1.2.3 and are historical only. Acceptance: recorded `hyp4` metrics per scene/AOV, updated Known limitations rows, and any SSIM noise-floor recalibration recorded as a calibration study (never lower limits by eye). Shared roadmap entry: Harmonia `PLAN.md` section 3 |
| SMS/photon full-class run | On demand only (owner policy 2026-12-19) — never a release gate | Only on bug investigation in SMS/photon code or explicit owner request: run `ctest` unfiltered (or `Sms`/`Photon`-selected) with validation layers on to completion and record entry/skip/fail counts and runtime. Release class (24/24 `ctest -E "Sms\|Photon"` entries plus 2 photon-budget `SamplingPlan` tests = 26 unique non-long tests) is already green on v1.2.3-pre-alpha |
| Local WSL Linux build (one-time local environment follow-up) | Open locally; hosted `ubuntu-26.04` CI already `success` on v1.2.3-pre-alpha commit `0036144` | Run one foreground WSL session at a time with exact CI Linux configure flags and `--parallel 1`, after confirming no orphaned `ninja`/`slangc` processes from earlier sessions remain (prior local attempts OOM'd `slangc` from overlapping compiles in the 15 GiB WSL VM). Acceptance: `cmake --build` exits 0 with no first-party warnings; delete this row once recorded green |

## Numbers a change must not regress

| Measurement | Value | What it measures |
|-------------|-------|------------------|
| Test suites (release class) | 24/24 ctest entries pass (`ctest -E "Sms\|Photon"`, includes `test_tidy` and `test_arch`) plus 5/5 `SamplingPlan` unit tests run directly (26 unique non-long tests, 0 fail); slow SMS/photon families on demand only per owner policy 2026-12-19; stale C++ mirror `test_bsdf.cpp` retired in favour of Harmonia's GPU real-shader BSDF suites | Measured 2026-12-26 on v1.2.3-pre-alpha (not all historical unit cases, which retired with the C++ mirror) |
| Parity comparison | 15 of 15 scenes pass: `mean_diff` ≤ 120, Rel-MSE ≤ 250, SSIM ≥ 0.6, luminance-histogram correlation ≥ 0.8 (320×240; Hyperion 256 samples per pixel, Theia 256 frames) | Agreement between Theia and the Hyperion reference under Harmonia's thresholds; these thresholds belong to this budget |
| Gallery | 30 gallery scenes rendered at 1280×720 with 64 samples per pixel; repeat captures are byte-identical on samples (verified `cornell_classic` and `shaderball_specular`). Byte-identical to tracked PNGs is expected only when the rendering path is unchanged since those PNGs were captured | Capture reproducibility; all 36 README PNGs (incl. 4 Playground and 2 Bistro) regenerated 2026-12-26 |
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

A release additionally needs (validation layers on; owner policy 2026-12-19 — slow `Sms`/`Photon`
families are on demand only and never a release gate, so do not use unfiltered `ctest`, `verify`
or `verify-full` for the release test run because they invoke unfiltered `ctest`):

- The non-long test selection: `ctest -E "Sms|Photon"` plus `SamplingPlan` run directly
  (`hyperion_unit_tests.exe --gtest_filter=SamplingPlan.*`; on v1.2.3-pre-alpha 24/24 + 5/5 = 26
  unique non-long tests after accounting for the 3 overlapping `SamplingPlan` tests).
- Static checks run as targets without unfiltered `ctest`: `format-check`, `tidy` and `cppcheck`
  targets plus the CI lint legs (including `ruff`, `bandit`, `actionlint`, `yamllint`).
- The parity comparison over Harmonia's scene manifest
  (`Harmonia/tools/render_and_validate.py` with `Harmonia/tools/validation_manifest.toml`,
  15/15 at unchanged limits).
- Vulkan validation: `Harmonia/tools/check_vulkan_validation.py` default gate (60 runs = 15
  manifest scenes × 2 renderers × plain and glare, zero validation and zero `][WARNING`/`][ERROR`
  tags) and zero Vulkan validation lines across gallery captures with validation on.
- Regenerated screenshots for the README gallery at 1280×720 with 64 samples per pixel (all 36
  README PNGs including the 4 Playground views and 2 static Bistro views); they must be
  byte-identical to the tracked ones when nothing in the rendering path changed.

Before a release push, reproduce the CI build and lint legs locally on Windows and Linux
(WSL is the local Linux path); a Windows-only result does not prove the Linux CI leg. Fix any
failure locally before pushing rather than using CI as the first build check.

The release order follows the dependency direction: slang-math, Aether, Harmonia, then Hyperion
and Theia. The Aether and Harmonia `FetchContent` `GIT_TAG` pins and project version in
`CMakeLists.txt` move in the release commit, and only in a coordinated release of the family.
Work is committed in the repository it belongs to; a push happens only on request. Annotated tags
are pushed together with the release commits, so `git ls-remote --tags origin` matches
`git tag -l`. GitHub Releases are published as **prereleases only after hosted `Build` CI passes
on both `windows-latest` and `ubuntu-26.04` on the exact release commit** (`.github/workflows/build.yml`
triggers on pushes to `main`, not on tags).

## Release history

The notes of the most recent releases are in [RELEASE_NOTES.md](RELEASE_NOTES.md). Releases
before v0.6.19 are recorded only in the git history.

| Version | Date | Content |
|---------|------|---------|
| v1.3.0-pre-alpha | 2026-12-28 | Consumes Harmonia v1.3.0-pre-alpha and Aether v1.3.0-pre-alpha (pins bumped; inherits Harmonia GPU memory reductions and non-crash budget guards; estimator unchanged, repeat captures byte-identical). Release tests: 24/24 `ctest -E "Sms\|Photon"` entries plus 5/5 `SamplingPlan` (26 unique non-long tests, 0 fail); slow SMS/photon on demand only per owner policy. Parity 15/15 unchanged limits; validation gate 60/60; all 36 README PNGs regenerated at 1280x720, 64 spp and promoted |
| v1.2.3-pre-alpha | 2026-12-26 | Consumes Harmonia v1.2.3-pre-alpha and Aether v1.2.3-pre-alpha (per-channel AOV pass weights, shared Cycles per-closure bump/terminator model with `meshNormal` forwarded from closesthit and photon continuation, outer Chiang scalar removed). Retires the C++ BSDF mirror `test_bsdf.cpp` in favour of Harmonia's GPU real-shader suites. All 36 README PNGs regenerated at 1280x720, 64 spp, 0 Vulkan validation hits. Release tests: 24/24 `ctest -E "Sms\|Photon"` entries plus 5/5 `SamplingPlan` (26 unique non-long tests, 0 fail); slow SMS/photon families on demand per owner policy 2026-12-19. Parity 15/15 unchanged limits; validation gate 60/60 |
| v1.2.2-pre-alpha | 2026-12-20 | Consumes Harmonia v1.2.2-pre-alpha (the Cycles light-pass AOV routing: a continuation's light hit is direct while no surface intervenes) and Aether v1.2.2-pre-alpha. Both galleries and the four Shader Playground views regenerated on the fixed renderer and the source-faithful four-view data (rendered sequentially); the nook and jar comparison resolutions recorded (the visibility contract: the USD proprietary flags + the web renders define the visible element set). 104/104 tests (the slow SMS/photon families on demand only per owner policy) |
| v1.2.1-pre-alpha | 2026-12-19 | Consumes Harmonia v1.2.1-pre-alpha (the shared presence-gate roll: one cutout decision per surface point and sample for the camera and every traced ray) and Aether v1.2.1-pre-alpha (the dragon-class length migration, `dragon_teapot` 0.35 → 35.0 cm: the black dragon is emerald again). Both galleries and the four Shader Playground views regenerated on the fixed renderer and the source-faithful four-view data (rendered sequentially); same-data Theia parity recorded against the noise floor. 104/104 tests |
| v1.2.0-pre-alpha | 2026-12-18 | Consumes Harmonia v1.2.0-pre-alpha: the shared BSDF fix set (the Kulla-Conty thin-glass transmission-alpha remap and 1/E energy scale, the initial-reflection-only ladder tint, the closure-color Kulla-Conty key, the limit-corrected directional albedo, the evaluated-lobe coat estimate) makes the coated thin-wall energy gate green and matches the Cycles f93 parity target to 0.1% on the Eclair case-13 row; the ordinary-PT SMS-off queue drops its per-pixel allocation (1,194,393,600 bytes at native top-down, raw EXR bit-identical); the 30-scene README gallery is regenerated |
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
