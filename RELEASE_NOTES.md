# Hyperion v1.3.0-pre-alpha (2026-12-28) - prerelease

Minor prerelease consuming **Harmonia v1.3.0-pre-alpha** and **Aether v1.3.0-pre-alpha** (both
`FetchContent` `GIT_TAG` pins bumped in the release commit; slang-math `v1.0.0-pre-alpha` via
Harmonia). Project version is `1.3.0`. Inherits Harmonia's GPU memory reductions (static BLAS
compaction, VMA budget-aware pool sizing, opt-in non-crash budget guards; level-0-only material
textures in `--output` captures — Hyperion samples material textures at explicit LOD 0 only).
Estimator behavior is unchanged; repeat captures of `cornell_classic` and `shaderball_specular`
are byte-identical (measured below). Also includes documentation consolidation and roadmap updates. GitHub Release published as a prerelease only after
hosted `Build` CI passes on Windows and Linux on the exact release commit.

## Verification (local Windows, validation layers on)

- Release non-long selection (owner policy 2026-12-19; slow `Sms`/`Photon` families on demand
  only, never a release gate): `ctest -E "Sms|Photon"` **24/24 entries pass**
  (43.1 s, exit 0; `test_tidy` and `test_arch` included), plus direct
  `hyperion_unit_tests.exe --gtest_filter=SamplingPlan.*` **5/5** → **26 unique non-long tests pass, 0 fail**
  (the 2 `SamplingPlan.Photon*` tests added by the direct run; 3 `SamplingPlan` overlap).
- 15-scene manifest parity against Theia with unchanged limits (120 / 250 / 0.6 / 0.8): **15/15 pass**
  (max mean_diff 71.671, max Rel-MSE 34.6357, min SSIM 0.6987, min histogram 0.9407);
  `shaderball_transmission` mean 43.336, Rel-MSE 29.7337, SSIM 0.879, histogram 0.9685.
- Official check_vulkan_validation.py default gate: **60/60 runs clean** (0 Vulkan validation
  warnings/errors and 0 app warnings/errors in those 60 runs).
- README screenshots: 36/36 PNGs exit 0 and valid 1280x720 at 64 samples per pixel with validation layers on; **0 Vulkan validation lines, 0 app error lines, 0 unexpected warnings** (only 0 app warning lines); baseline comparison 0 metric flags, 0 structural errors. Repeat captures of
  `cornell_classic` and `shaderball_specular`: byte-identical = `True` and
  `True`. Visually inspected on contact montages.
- Builds and static/lint: warning-free `cmake --build` (`0` warning lines); `clang-format` 22.1.3
  CI-exact on src, include and tests, CMake `cppcheck` target, clean-export `ruff` and `bandit`,
  `actionlint`, `yamllint -d relaxed` (LF copies) and `docs-refs --strict` all pass.
- Local WSL Linux CI cross-check (clean index export, CI SDK `1.4.370.0` / Slang `2026.23.1`): build `rc=0` with 0 non-minizip warnings, `cppcheck` CI errors/warnings `0`/`0`, `ruff` CI exit `0`; family summary: all four WSL legs verified green (`hyp4` Cycles re-sweep not run; pre-v1.2.3 Cycles numbers remain historical.)

# Hyperion v1.2.3-pre-alpha (2026-12-26) - prerelease

Prerelease consuming **Harmonia v1.2.3-pre-alpha** and **Aether v1.2.3-pre-alpha** (both
`FetchContent` `GIT_TAG` pins move in the release commit; slang-math `v1.0.0-pre-alpha`
arrives via Harmonia). Project version is `1.2.3`. Local verification built against the
local sibling checkouts via `FETCHCONTENT_SOURCE_DIR_*` overrides matching the tagged
release commits.

## Changes
- Adapts to Harmonia's per-channel AOV pass weights (`float3` diffuse/glossy weights in
  `shaders/raygen.slang`, `shaders/miss.slang`, `shaders/common.slang`) and shared effective BSDF:
  `shaders/closesthit.slang` populates `SurfaceHit.meshNormal` (`f.meshNormal` for surfaces,
  smooth exit normal at bulk-SSS exits), and `shaders/photon_closesthit.slang` forwards
  `meshNormal` into importance sampling and removes the outer Chiang continuation factor.
- Retires the stale C++ BSDF mirror unit tests (formerly tests/unit/test_bsdf.cpp);
  OpenPBR BSDF conformance is now tested on the shipped Slang shaders in Harmonia's
  real-shader GPU suites (for example Harmonia's test_openpbr_conformance component suite).
- Regenerates all 36 README screenshot PNGs in `screenshots/` at 1280x720, 64 samples per pixel
  with validation layers on: the 30 gallery scenes, the 4 Shader Playground views (from the
  source-faithful `final_four_view_v1_1_0` TOMLs) and the 2 Bistro views (static, zero analytic
  light TOMLs: `BistroExterior_static_envonly` and `BistroInterior_Wine_rt` - non-animated so
  no ANI7 single-tick reset warning). Updates `README.md` and `AGENTS.md` terminator/budget text.

## Verification (local Windows, validation layers on)
- Release test class per owner policy 2026-12-19 (slow SMS/photon fixture families are not
  executed for releases; on-demand only):
  `ctest -E "Sms|Photon"` (serial) **24/24 entries passed, 0 failed, 0 skipped** (exit 0,
  2423.48 s; includes `test_tidy` 36.19 s and `test_arch` 0.12 s). Direct
  `hyperion_unit_tests.exe` **5/5 `SamplingPlan` tests passed**, adding the 2 pure-CPU
  photon-budget tests whose names match `Photon` (`PhotonBatchesPreserveTheExactCameraSampleBudget`,
  `PhotonBatchRejectsZeroNonDivisibleAndOversizedBudgets`) that the ctest name filter excludes
  (the other 3 `SamplingPlan` tests are already among the 24 ctest entries) ->
  **26 unique non-long tests pass, 0 fail**. The slow SMS/photon families themselves were not
  run to completion for release (an earlier partial unfiltered run had 41/41 completed entries
  pass before switch-over to the release selection).
- 15-scene manifest parity against Theia (Harmonia's render_and_validate manifest tool,
  unchanged limits): **15/15 pass**; Harmonia's Vulkan validation check default gate:
  **60/60 runs clean**.
- README screenshots: all 36 promoted PNGs exit 0, valid 1280x720 RGB PNGs, **0 Vulkan
  validation lines and 0 app error lines** in their logs. Versus prior tracked PNGs: **0 metric
  flags, 0 structural errors**, scene mean luma ratios within **0.9927 to 1.0166** (`cornell_classic`
  mean abs diff 0.001/255, PSNR 66.78 dB). Repeat captures of `cornell_classic` and
  `shaderball_specular` are **byte-identical**. Side-by-side contact sheets visually inspected
  (camera poses and composition match; no veil/black/NaN regressions). Per-pixel MAD on the two
  Bistro views is larger (`bistro_wine` mean abs diff 49.412/255, PSNR 9.60 dB, but mean luma
  40.37 -> 41.04 and luma ratio 1.0166; `bistro_exterior` mean abs diff 16.802/255, luma ratio
  1.0155) on high-variance indirect lighting at 64 spp; metric flags remain 0.
- Static/lint: warning-free build, `format-check` (22.1.3), `cppcheck` target, `ruff`, `bandit`,
  `actionlint`, `yamllint -d relaxed`, `docs-refs --strict` (0 findings, 0 warnings), `check_dead`
  all pass (exit 0). Shared C++ parity/bump estimator regressions are covered by Harmonia's
  real-shader suites (`BumpTerminatorFixture` measured pointwise f to Cycles to 0-1.1e-7).
- Linux CI cross-check in WSL2 Ubuntu (g++ 15.2.0, exact CI Linux configure flags): Linux
  `cppcheck` CI and `ruff` CI legs **PASS**; Linux configure **OK** and Ninja compiled/linked
  `libharmonia_app.a`, `libhyperion_scene.a`, `libhyperion_renderer.a` and `hyperion_unit_tests`
  cleanly under `-Werror` (reaching 254/295 steps before host WSL2 session drops). Journal
  showed `init.scope` reaching 14.9 GB RAM plus 3.9 GB swap peak from overlapping heavy
  `slangc` processes (OOM kill of one 7.8 GB-RSS `slangc`, then systemd scope SIGKILL and
  Wsl/Service/E_UNEXPECTED during recovery). Full Linux build completion is verified by
  hosted `ubuntu-26.04` CI on this release commit, and the GitHub Release is published only
  after hosted CI passes on Windows and Linux (not claimed green from local WSL).

# Hyperion v1.2.2-pre-alpha (2026-12-20) - prerelease

Patch release (fixes only). Consumes **Harmonia v1.2.2-pre-alpha** (the Cycles light-pass
routing for AOV light-source hits) and **Aether v1.2.2-pre-alpha**.

## Changes

- The light-path AOV's light-hit routing follows the shared Cycles rule (`miss.slang` routes
  rect-light and environment continuation hits through `aovAccumLightHit` — one shared rule,
  no private classification copy).
- The 2026-12-20 reference-comparison resolutions are recorded in `PLAN.md`: the nook
  "deficit" was reference content (flag-hidden elements + UDIM mapping) plus the AOV
  instrument defect — on the flag-derived, UDIM-faithful comparison the nook reads
  0.9887 ± 0.0135 (256 spp) / 0.9894 ± 0.0102 (1024 spp); and the jar's measured state
  (median 0.724 ± 0.014, carrier = the thin-wall transmission lobe in the narrow-α regime,
  divergences D-A..D-D recorded in the external record §34).
- `tools/check_arch.py` vendored at 1.5.2 (the architecture gate re-run clean).

## Verification

- Harmonia suite 448/448 (fresh builds); Hyperion fast remainder 66/66 (`ctest -E
  "Sms|Photon"`). The slow SMS/photon fixture families are not executed for releases (owner
  policy 2026-12-19); see the v1.2.1 erratum for the stale-shader caveat that applies to
  that release's numbers.

# Hyperion v1.2.1-pre-alpha (2026-12-19) — prerelease

Consumes **Harmonia v1.2.1-pre-alpha + Aether v1.2.1-pre-alpha**. It fixes the reported
rendering regressions; it is a prerelease: the recorded parity gaps (the concave nook, the
jar) are measured, not claimed fixed.

## Changes

- The shared presence gate rolls once per (surface point, sample) — `rng.slang::presenceRoll`
  in Harmonia v1.2.1-pre-alpha — so one cutout decision applies to the camera and every traced
  ray (a cutout casts a cutout shadow). The estimator stays unbiased (the roll varies per
  sample); the noise pattern changes at equal signal.
- The dragon-class asset migration lands in Aether v1.2.1-pre-alpha (`dragon_teapot`
  `transmission_depth` 0.35 → 35.0 cm, `openpbr_advanced` 0.60/0.40 → 60.0/40.0 cm): the
  black dragon renders emerald again (green-excess +41.2 against the broken −11.7).
- The 30-scene gallery and the four Shader Playground views are regenerated, sequentially, on
  the fixed renderer and the source-faithful four-view data.

## Verification

- Test suites: 104 of 104 pass. Erratum (2026-12-20): the release-time run used shader
  binaries that predated the shared presence-gate change (stale `.spv`; dependency tracking
  does not rebuild on shared-module edits), so the "with the shared presence-gate change"
  attribution was wrong; the fresh-build fast remainder re-verified on 2026-12-20 passes 66/66
  (`ctest -E "Sms|Photon"`), and the slow SMS/photon fixture families are on-demand only per
  the owner's test policy (2026-12-19).
- The Theia-side playground glitch class ("objects partly not visible": the veil, the mug
  showing pencils through it) is fixed at its root — a duplicated `GpuMaterial` struct in
  Theia's task shader lagged the shared definition (20 vs 25 fields), so its material reads
  mis-strided and the transparent routing read garbage. Hyperion (no task shader) was
  unaffected; the shared `Harmonia/shaders/gpu_types.slang` now carries compile-time size checks pinned to the
  CPU `static_assert` values.
- The four-view data provenance is audited against the Adobe `.mtlx` authoring: the package is
  source-faithful in OpenPBR's units and unchanged; an audit sweep that "fixed" 12 of its
  materials against a wrong default-value hypothesis was disproven by the source and reverted.
- Same-data parity with Theia is measured and recorded (scissors/mug raw 17.4 / blurred 14.2
  mean|Δ| against a 1.8 / 1.3 Theia repeat-run noise floor; the residual is Theia's
  known-limitation veil/softness class, out of regression scope).

# Hyperion v1.2.0-pre-alpha (2026-12-18) — prerelease

Consumes the shared OpenPBR BSDF fix set of **Harmonia v1.2.0-pre-alpha** (the Aether pin stays
at v1.1.0-pre-alpha; the pins move in the release commit). It is a prerelease: the recorded
parity gaps (the concave nook, the jar) are measured, not claimed fixed.

## Changes

- Coated thin-wall directional energy is conservative and the smooth absorbing sheet uses exact
  two-interface transport, both in shared Harmonia: the thin-glass transmission follows the
  reference Kulla-Conty transmission-alpha remap with its 1/E energy scale, the thin-sheet
  ladder tints only the initial reflection, the reflection-side Kulla-Conty darkening keys on
  the closure color, the GGX directional albedo takes its exact smooth-mirror limit, and the
  coat's base attenuation (1-Ecoat) is modelled by the evaluated coat lobe itself.
- The ordinary-PT SMS-off queue allocates one 256-byte dummy record instead of 256 bytes per
  pixel: at native top-down this removes a 1,194,393,600-byte allocation and the raw EXR is
  bit-identical (0 differing components).
- The README gallery is regenerated with the corrected renderer: 30 of 30 scenes at 1280x720
  with 64 samples per pixel.

## Verification

- Test suites: 104 of 104 pass.
- Harmonia's shared-BSDF suite: 171 of 171 pass (one opt-in DN3M4 skip).
- Two independent no-hacks audits of the full working tree find no hacks; the architecture
  gate (all four repositories) and the dead-code gates are clean.
- The Adobe Eclair case-13 coated row matches the Cycles f93 parity target to 0.1%, measured
  with the goniometric probe (the Adobe convention itself sits 7.44% off that target there).
- Gallery: 30 of 30 regenerated at 1280x720/64spp.

---

# Hyperion v1.1.0-pre-alpha (2026-12-07) — prerelease

Consumes **Harmonia v1.1.0-pre-alpha + Aether v1.1.0-pre-alpha**: a material is OpenPBR Surface
1.1.2 exactly, and OpenPBR's lengths are converted when the scene is loaded. It is a prerelease:
the Shader Playground alignment is not complete.

## Changes

- Scenes whose libraries were authored in OpenPBR's units render as authored: the thin-film
  scenes show their film, `dragon_teapot` and the transmission probes their absorption. Before,
  centimetres were read as metres and micrometres as nanometres.
- Every emitter is a light source; a map of `specular_roughness` or `base_metalness` itself is
  read, and an authored `geometry_normal` or `geometry_tangent` is honoured.
- The README gallery is regenerated, and it gains the four Shader Playground views and the two Bistro scenes (exterior and wine cellar).

## Verification

- Test suites: 103 of 103 pass.
- Vulkan validation over the complete gallery: 60 of 60 runs without a message (with Theia).
- Parity with Theia: 14 of 15 scenes pass; `shaderball_transmission` fails Rel-MSE with 286.19
  against 250, the same value as before this release (known variance; the limit is not changed).

---

# Hyperion v1.0.0-pre-alpha (2026-11-28) — prerelease

Pre-alpha development snapshot and GitHub backup. Consumes the shared OpenPBR/color-management
corrections in Harmonia v1.0.0-pre-alpha and applies the shared medium-exit radiance transport in
the ray-tracing adapter. Verification: **84/84** tests pass. The README gallery is regenerated for
this snapshot: 30/30 renders complete and all 30 tracked/staged/diff triplets are reviewed.
Selected native title official-pixel SSIM is **0.708761**; the optional agent-initiated native
top-down Hyperion experiment scores **0.436860**. Detailed OpenPBR Shader Playground validation
continues after the prerelease.

---

# Hyperion v1.0.0 (2026-11-26) — stable release

First stable release. It is released together with Harmonia v1.0.0 and Aether v1.0.0, the
versions it pins.

## Changes

- Aether is declared as an external include boundary in the architecture contract.
- Static-analysis findings in the manifold-sampling and BSDF tests are removed.
- The documentation-reference check runs in strict mode: every path that a document mentions
  must exist.

## Verification

- Test suites: 79 of 79 pass.
- `verify-full`, the architecture check, the dead-code check and the strict
  documentation-reference check report no finding.

---

# Hyperion v0.12.0 (2026-11-24)

Consumes Harmonia v0.12.0 and Aether v0.12.0.

## Changes

- The camera is assembled by Harmonia's shared `CameraAssembly`. The rendered image is unchanged.

## Verification

- Test suites: 79 of 79 pass. Harmonia's camera-assembly tests: 7 of 7 pass.
- A direct capture is identical before and after the change: `mean_diff` 0, `rel_mse` 0, SSIM 1.0,
  PSNR infinite.
- Parity comparison: 14 of 14 scenes pass. Vulkan validation over the full gallery: 60 of 60 runs
  without a message.

## Gallery

- README gallery regenerated at 1280×720 with 64 samples per pixel: 30 of 30 images byte-identical
  to the tracked gallery.

---

# Hyperion v0.9.0 (2026-11-16)

Consumes Harmonia v0.9.0 and Aether v0.9.0.

## Changes

- Deformation: skinned and morphed meshes are rendered through Harmonia's shared `DeformPass`
  (linear-blend and dual-quaternion skinning, morph targets). The estimator is unchanged.
- Parity thresholds recalibrated in Harmonia's scene manifest: `mean_diff` ≤ 120, Rel-MSE ≤ 250,
  SSIM ≥ 0.6, luminance-histogram correlation ≥ 0.8. A fresh run passes 14 of 14 scenes.
- Camera bound to an animated node (`[camera] node`): the camera is placed once per animation
  time. `--frame N` starts the animation at frame N; `--sequence-frames 1 --frame N` renders one
  accumulated image at animation frame N.
- One animation clock and time-based sequence capture: `--capture-every-ms` and `--start-seconds`
  together with `--sequence-frames`.

## Verification

- Unit suite: 43 of 43 pass.
- Sequence renders of the skin, morph and dual-quaternion fixtures: exit code 0 and no
  validation message; motion is visible (frame 0 against frame 2: `mean_diff` 10.1 to 10.3).
- `camera_orbit` rendered at `--frame 0` and `--frame 58` (Hyperion 256 samples per pixel, Theia
  64): the difference between the two frames is `mean_diff` 122.9 for Hyperion, within 1.7% of
  Theia's 124.9.
- An interval capture (`--capture-every-ms 33.33`) and a frame-grid capture at t = 1/30 s give the
  same image up to noise: mean difference 0.000, SSIM 1.000.
