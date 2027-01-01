# AGENTS.md — Hyperion

Short orientation for coding agents. The reference for people is [README.md](README.md); each
section below points into it.
Outstanding work and the release history are in [PLAN.md](PLAN.md).

## What this repository is

Hyperion is the offline path tracer and the reference renderer of a five-repository family
(slang-math → Aether → Harmonia → Hyperion and Theia). Its images are the ground truth that Theia
is aligned to. Summary: [README.md, Architecture](README.md#architecture).

- Code that both renderers use unchanged lives in Harmonia: the OpenPBR BSDF
  (`Harmonia/shaders/bsdf.slang` entry points, re-exporting `Harmonia/shaders/bsdf_shared.slang`
  layer and bump/terminator primitives), the surface estimator
  (`Harmonia/shaders/path_integrator.slang`), the medium-walk mathematics
  (`Harmonia/shaders/medium_walk.slang`) and the application host `harmonia::app::App`.
- Hyperion contributes the ray-tracing shaders in `shaders/`, its GPU scene layout in
  `src/hyperion/scene/`, the per-frame recording in `src/hyperion/renderer/` and the host
  subclass in `src/demo/`. Its classes live in `namespace hyperion`.
- Hyperion never depends on Theia. Code that both renderers need moves down into Harmonia.
- The OpenPBR conformance tests of the shared BSDF live in Harmonia and execute the
  shipped Slang shaders on GPU (`Harmonia/tests/component/test_openpbr_conformance.cpp`
  with `Harmonia/tests/shaders/openpbr_conformance_test.slang`, `bsdf_sampler_consistency_test`, and
  `aov_light_pass_test`). Hyperion keeps no mirrored C++ copy of the BSDF.

## Running

```powershell
build/hyperion.exe --scene cornell_classic --output out.exr           # headless: EXR + PNG
build/hyperion.exe --scene dragon_teapot --spp 256 --output ref.exr   # clean reference
build/hyperion.exe shaderball_base                                     # interactive window
```

Key flag rules (full table of `--spp`, `--depth`, `--sms-*`, `--photon-*` and shared flags:
[Command-line flags](README.md#command-line-flags)):

- `--output` selects headless capture (no `--offscreen` flag). `--spp N` is **N total samples** per
  pixel (default 1-sample dispatches accumulated over N frames; default `--spp` is scene
  `samples_per_pixel`, else 4); interactive traces 1 sample per dispatch progressively. `--depth`
  defaults to scene `max_depth`, else 8.
- `--sms-mode off` is the plain-PT reference for SMS comparisons; `--sms-volume` and
  `--photon-mode volume` are experimental and off/not adopted as default reference paths.
- Shared flags come from Harmonia: `--glare` affects only a capture's PNG, never its EXR, and
  `--no-postfx` turns off denoiser and glare; `--aov` writes `<stem>_aov.exr` alongside the raw EXR.
- Shaders are loaded from the compiled-in `HYPERION_SHADER_DIR`, never from the working directory.

## Gotchas

- **Blender for any Cycles/Blender reference work is 5.4 Alpha or newer — never 5.3 or earlier.**
  Every Blender-side step (reference EXR, Cycles AOV exports, adapt-and-render) runs on the active
  5.4-alpha+ build recorded in `C:\Temp\Pathtracing\work\blender54\blender_runtime.json`, never
  system Blender 5.3. If a tool resolves to 5.3 or earlier, stop and switch builds. Cycles `hyp4`
  has not been run after v1.2.3 — pre-v1.2.3 Cycles numbers are historical only
  ([Producing a reference render](README.md#producing-a-reference-render)).
- Assets come from the Aether checkout CMake resolved (`build/_deps/aether-src/` or
  `FETCHCONTENT_SOURCE_DIR_AETHER`), never another working tree ([Scenes](README.md#scenes)).
- A scene needs a camera placement (translation and rotation, inline or through a preset). The
  scene loader rejects a scene without one and has no default view.
- OBJ faces must be wound outward. Emissive-triangle normals derive from the winding, so an
  inward-wound emitter renders black.
- Reference renders use 256 samples per pixel and are compared as EXR, never as PNG. A
  low-sample reference measures its own noise. Details:
  [README.md, Producing a reference render](README.md#producing-a-reference-render).
- A capture of an animated scene needs `--sequence-frames`. Without it the accumulation restarts
  at every sample and the image is a single-sample snapshot of the last animation time.
- A scene with a `[haze]` section renders with its distance haze: the ray-generation shader
  composites each sample through the shared `Harmonia/shaders/haze.slang`, and the ray payload
  carries the distance to the primary surface for it (`primaryT` in `shaders/common.slang`).
  Shadow and secondary rays do not pass through the medium. Theia applies the same module, so
  the haze is compared like every estimator change.
- With `--glare` the PNG of a capture carries Harmonia's lens glare and the EXR does not; `--no-postfx`
  disables both glare and denoiser. A reference render is an EXR and is never affected by either.

## Test scenes

Cheap for iteration: the Cornell scenes (`cornell_classic` is the default scene). Material
fixtures: `openpbr_*` and `shaderball_*`. Do not use `ABeautifulGame` for iteration; it is
reserved for gallery renders. Table: [README.md, Test scenes](README.md#test-scenes).

## Build and test

```powershell
cmake --preset win              # or the explicit configure in README.md, Building
cmake --build --preset win
cd build; ctest -E "Sms|Photon" --output-on-failure   # non-long selection
```

- **Owner test policy (2026-12-19).** The slow `Sms`/`Photon` families are **on demand only** (bug
  investigation or owner request) and **never a release gate**. The non-long selection is
  `ctest -E "Sms|Photon"` plus `SamplingPlan` run directly (the 2 `SamplingPlan.Photon*` tests are
  excluded by the name filter). Its size depends on the checkout, because the check entries
  `test_tidy`, `test_arch`, `test_docs_refs`, `test_seams`, `test_check_seams`, `test_check_dead`, `test_mermaid` (Node and the Mermaid install present) and, with sibling checkouts, `test_dead` sit next to
  the gtest entries; the counts live in one place: [Test suites](README.md#test-suites). Plain
  `ctest` and `verify`/`verify-full` run unfiltered `ctest` and include slow tests.
- **Validation stays on.** `VK_LAYER_KHRONOS_validation` is on by default; `--no-validation` is
  interactive-only and never used in tests, captures or gates. A VUID is a defect to fix.
- `ctest -LE analysis` runs the test suites only; `ctest -L analysis` runs the source checks
  ([Static analysis](README.md#static-analysis)). All tests are `RUN_SERIAL`, and **one GPU job
  at a time**: never overlap two test suites, renders, or repositories.
- Before a push: a warning-clean build, the non-long tests, a representative render without
  validation messages, and for a lint-affecting change the CI lint commands.

## Conventions

- The estimator is unbiased: no clamp, special case or scene-specific behavior in the render
  path. Denoiser and lens glare are presentation stages (off on capture by default, never
  converging); `[haze]` distance haze is scene transport, not postfx.
- The shared accumulation pass is the only owner of the frame history. The ray-generation
  shader writes the current dispatch only.
- Defects are fixed in the code that owns them. A tolerance is never loosened to pass a test.
- GPU-driven, latest standard Vulkan, cross-vendor only: core and `KHR`/`EXT` extensions, no
  vendor extension, no fallback path. The working color space is scene-referred and linear.
- Commits stay in the repository they belong to. Nothing is pushed unless requested.

## Rules when changing the renderer

- `PathTracer::render()` records bounded work. Before an image is read, accumulated or exported,
  the caller submits it, waits, and repeats `frameReady()` and `recordContinuation()` until the
  frame is ready. The host does this through its `IFrameCompletion` interface; a failed check
  fails the frame instead of accumulating a partial result.
- The ray dispatch is indirect (`vkCmdTraceRaysIndirect2KHR`); `VK_KHR_ray_tracing_maintenance1`
  is a hard device requirement. The indirect command buffer is written at creation and on resize
  only. Acceleration structures are built with device-side commands only.
- The ray-tracing pipeline is created by Harmonia (`Harmonia/src/harmonia/renderer/Pipeline.cpp`)
  with four hit groups in a fixed order: triangle radiance, triangle shadow, sphere radiance,
  sphere shadow. Only the shadow hit groups carry an any-hit shader.
- Shared BSDF calls forward unperturbed `meshNormal` and `geoNormal` to
  `evalBSDF`/`pdfBSDF`/`sampleBSDF` (per-lobe Cycles fd544 `M_c` inside the BSDF; `pdfBSDF` exact
  proposal pdf; zero `meshNormal` default = bit-identical legacy BSDF). Never multiply an outer
  Chiang/terminator scalar after MIS.
- The manifold-sampling sampler is shared: `shaders/sms_sample.slang` includes
  `Harmonia/shaders/sms_compute.slang`, and the path classifier is
  `Harmonia/shaders/sms_path.slang`. Hyperion holds only the payload and scene adapters; a second
  sampler must not be added. The first receiver after a specular prefix, the relative depth and
  the pure-absorber exit are classification rules that new consumers must preserve.
- `ARCHITECTURE.md` is machine-checked. Never hand-edit its `arch` block or the generated diagrams
  between the `check_arch` markers; change the contract only deliberately and regenerate diagrams
  with `--diagram`. Details: [ARCHITECTURE.md](ARCHITECTURE.md), which also holds Hyperion's
  detailed design (the frame, the GPU scene, the host wiring). The architecture of the whole
  engine (system, software; static and dynamic views) is described once in
  [Harmonia's ARCHITECTURE.md](https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md).
