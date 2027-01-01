# Hyperion

[![Build](https://github.com/McNopper/Hyperion/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/McNopper/Hyperion/actions/workflows/build.yml)

Vulkan path tracer for OpenPBR.

> *[Hyperion](https://en.wikipedia.org/wiki/Hyperion_(mythology)) — Titan of heavenly light, father of Helios, Selene and Eos.*

Hyperion is a GPU path tracer built on Vulkan 1.4 KHR ray tracing. It implements the
[OpenPBR Surface 1.1.2](https://academysoftwarefoundation.github.io/OpenPBR/) material model and
renders a physically correct, linearly encoded HDR image. It is the reference renderer of the
family it belongs to: the images it produces are the ground truth that the real-time
renderer Theia is measured against.

This page is the entry point to the documentation.

| Document | Content |
|----------|---------|
| [README.md](README.md) | The reference for people: what Hyperion is, how it works, how to build, run, test and change it |
| [ARCHITECTURE.md](ARCHITECTURE.md) | The detailed design and the module contract: Hyperion's layers, the frame, the GPU scene and the host wiring, and the contract that `tools/check_arch.py` checks the code against. The architecture of the whole engine is in [Harmonia's ARCHITECTURE.md](https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md) |
| [PLAN.md](PLAN.md) | Open work, known limitations, the release process, the release history |
| [RELEASE_NOTES.md](RELEASE_NOTES.md) | Notes of the most recent releases |
| [tools/README.md](tools/README.md) | Every tool in `tools/`: purpose, invocation, output |
| [AGENTS.md](AGENTS.md) | The orientation for coding agents |

---

## Screenshots

All 30 gallery scenes, rendered at 64 samples per pixel and 1280×720 with validation layers on,
plus the 4 OpenPBR Shader Playground views and 2 static Bistro views below (36 README PNGs in all).
The sample count is kept low so that the whole set can be rendered in one pass; the remaining
fireflies are the expected noise at 64 samples per pixel. Repeat captures with the same seed and
settings are byte-identical.

| cornell_classic | cornell_classic_rec709 | cornell_empty |
|:---:|:---:|:---:|
| ![cornell_classic](screenshots/cornell_classic.png) | ![cornell_classic_rec709](screenshots/cornell_classic_rec709.png) | ![cornell_empty](screenshots/cornell_empty.png) |

| cornell_spheres | cornell_suzanne | cornell_textured_cube |
|:---:|:---:|:---:|
| ![cornell_spheres](screenshots/cornell_spheres.png) | ![cornell_suzanne](screenshots/cornell_suzanne.png) | ![cornell_textured_cube](screenshots/cornell_textured_cube.png) |

| openpbr_metals | openpbr_dielectrics | openpbr_coat |
|:---:|:---:|:---:|
| ![openpbr_metals](screenshots/openpbr_metals.png) | ![openpbr_dielectrics](screenshots/openpbr_dielectrics.png) | ![openpbr_coat](screenshots/openpbr_coat.png) |

| openpbr_fuzz | openpbr_specular | openpbr_organics |
|:---:|:---:|:---:|
| ![openpbr_fuzz](screenshots/openpbr_fuzz.png) | ![openpbr_specular](screenshots/openpbr_specular.png) | ![openpbr_organics](screenshots/openpbr_organics.png) |

| openpbr_thinfilm | openpbr_advanced | shaderball_base |
|:---:|:---:|:---:|
| ![openpbr_thinfilm](screenshots/openpbr_thinfilm.png) | ![openpbr_advanced](screenshots/openpbr_advanced.png) | ![shaderball_base](screenshots/shaderball_base.png) |

| shaderball_coat | shaderball_fuzz | shaderball_metal |
|:---:|:---:|:---:|
| ![shaderball_coat](screenshots/shaderball_coat.png) | ![shaderball_fuzz](screenshots/shaderball_fuzz.png) | ![shaderball_metal](screenshots/shaderball_metal.png) |

| shaderball_opacity | shaderball_specular | shaderball_subsurface |
|:---:|:---:|:---:|
| ![shaderball_opacity](screenshots/shaderball_opacity.png) | ![shaderball_specular](screenshots/shaderball_specular.png) | ![shaderball_subsurface](screenshots/shaderball_subsurface.png) |

| shaderball_thinfilm | shaderball_transmission | shaderball_emission |
|:---:|:---:|:---:|
| ![shaderball_thinfilm](screenshots/shaderball_thinfilm.png) | ![shaderball_transmission](screenshots/shaderball_transmission.png) | ![shaderball_emission](screenshots/shaderball_emission.png) |

| shaderball_checker | shader_ball | bunny_shaderball |
|:---:|:---:|:---:|
| ![shaderball_checker](screenshots/shaderball_checker.png) | ![shader_ball](screenshots/shader_ball.png) | ![bunny_shaderball](screenshots/bunny_shaderball.png) |

| camera_suzanne | ABeautifulGame | dragon_teapot |
|:---:|:---:|:---:|
| ![camera_suzanne](screenshots/camera_suzanne.png) | ![ABeautifulGame](screenshots/ABeautifulGame.png) | ![dragon_teapot](screenshots/dragon_teapot.png) |

---

| playground_meetmat | playground_scissorsmug |
|:---:|:---:|
| ![playground_meetmat](screenshots/playground_meetmat.png) | ![playground_scissorsmug](screenshots/playground_scissorsmug.png) |

| playground_topdown | playground_title |
|:---:|:---:|
| ![playground_topdown](screenshots/playground_topdown.png) | ![playground_title](screenshots/playground_title.png) |

| bistro_exterior | bistro_wine |
|:---:|:---:|
| ![bistro_exterior](screenshots/bistro_exterior.png) | ![bistro_wine](screenshots/bistro_wine.png) |

Two external scenes, converted to Aether TOML and loaded like any other scene: the **OpenPBR Shader
Playground** in its four camera views, and **Amazon Lumberyard Bistro** (ORCA core) as static scenes
without analytic lights — the environment and the emissive surfaces light them — in the exterior and
wine cellar views. Both TOML packages are a separate download from the Aether repository
(`scenes-v1.1.0-pre-alpha`), as TOML only. The 30 gallery scenes are rendered by
`tools/generate_gallery.ps1`; these six external-scene screenshots are rendered from their converted
scene TOMLs at the same gallery budget (1280×720, 64 samples per pixel, validation layers on).

OpenPBR Shader Playground Copyright 2024 Adobe. All rights reserved.

*Amazon Lumberyard Bistro* by Amazon Lumberyard, distributed through NVIDIA's Open Research Content
Archive (ORCA), licensed under CC BY 4.0.

## Architecture

Hyperion is one of five repositories that form the engine: slang-math (the header-only math
library), Aether (the file-format library), Harmonia (the shared Vulkan library), Hyperion (this
repository, the offline path tracer and the reference renderer) and Theia (the real-time
renderer). Dependencies point one way only, slang-math → Aether → Harmonia → Hyperion and Theia;
the two renderers never depend on each other. The whole engine — its system architecture, software
architecture and the host contract a renderer plugs into — is described once, top-down with static
and dynamic views, in
[Harmonia's ARCHITECTURE.md](https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md).
Hyperion's own detailed design (layers, what a frame records, the GPU scene, the host wiring) is
in [ARCHITECTURE.md](ARCHITECTURE.md).

### Why Hyperion is the reference renderer

A path tracer estimates the color of each pixel by simulating light transport with random
samples: for every pixel it follows light paths through the scene and averages the radiance they
collect. The estimate is noisy at low sample counts and converges to the physically correct image
as the sample count grows. Hyperion is an offline renderer: it takes the time a clean image
needs, and it uses none of the approximations a real-time renderer needs to stay interactive:

- The estimator has no clamp on bright values. A firefly clamp would bias bright contributions;
  the only guards set a negative or non-finite sample to zero, so that one broken path cannot
  contaminate the accumulation.
- Russian roulette (the random early termination of dark paths) is always active. It shortens
  paths without changing the expected result.
- A capture's EXR never passes through the denoiser. By default the denoiser runs in the
  interactive window only; `--denoise-capture` opts only presentation outputs (PNG and a
  separate `<stem>_denoised.exr`) into it, never the primary EXR.
- A capture is reproducible: the same `--rng-seed` and settings produce the same pixels.

The output is therefore an unbiased estimate of the true image. Theia is aligned to it: a
correction to the shared shading code lands in Hyperion first, the reference images are
regenerated, and Theia is then updated to match.

### Host and renderer

Hyperion consumes Aether and Harmonia through CMake `FetchContent`, pinned to release tags in
`CMakeLists.txt`. The current released version is **`v1.3.0-pre-alpha`**
(`project(hyperion VERSION 1.3.0)`); its release commit pins Aether and Harmonia `GIT_TAG` to
`v1.3.0-pre-alpha` (slang-math `v1.0.0-pre-alpha` via Harmonia; GoogleTest `v1.15.2`). The
executable is a thin subclass of Harmonia's application host
`harmonia::app::App`. The host owns the window, swapchain, HDR target, accumulation, tone mapping,
presentation and scene loading; Hyperion plugs its renderer in through the
`harmonia::app::IRenderer` interface.

Hyperion provides its own GPU scene layout for ray tracing: index buffers, one bottom-level
acceleration structure (BLAS) per mesh and one top-level acceleration structure (TLAS) for the
scene. Theia uses a different, meshlet-based layout. Only code that is identical for both
renderers lives in Harmonia, and Hyperion never includes Theia's code.

---

## Features

- Vulkan 1.4 ray-tracing pipeline with ray-generation, closest-hit, miss and intersection
  shaders, dispatched indirectly through `vkCmdTraceRaysIndirect2KHR`.
- Unidirectional path tracing with configurable bounce depth and sample count, converging
  without bias.
- Next-event estimation for emissive triangles, emissive analytic spheres, the environment map,
  and the scene's analytic point, spot, directional and rectangular lights, with multiple
  importance sampling between light sampling and BSDF sampling.
- OpenPBR Surface 1.1.2 through the shared Harmonia BSDF: thin-film iridescence, dispersion,
  coat, fuzz, and subsurface and transmission rendered as a volumetric random walk.
- Image-based lighting with importance sampling of the environment map.
- Analytic spheres traced by a procedural intersection shader.
- Cut-out opacity with matching transparent shadows; opacity micromaps
  (`VK_KHR_opacity_micromap`) when the device supports them.
- Specular manifold sampling for caustics of planar mirrors and closed smooth glass.
- Headless capture to a scene-referred EXR plus a tone-mapped PNG; interactive window with
  progressive accumulation.
- Animation: per-frame deformation (skinning, morph targets), TLAS refit, a camera bound to an
  animated node, and sequence rendering.

---

## How the path tracer works

### Ray generation and the path loop

For every pixel, the ray-generation shader (`shaders/raygen.slang`) traces
`samplesPerPixel` samples. Each sample does the following:

1. It picks a jittered position inside the pixel and generates a primary ray through it (see
   [Camera model](#camera-model)).
2. It follows the path in a loop. Each iteration traces one ray; the closest-hit or miss shader
   updates the path state carried in the ray payload (`shaders/common.slang`): accumulated
   radiance, throughput, the next ray, the random-number state, the distance to the primary
   surface and the medium state.
3. It multiplies the radiance by the camera exposure, limits the sample at zero from below,
   replaces a non-finite value by zero, and composites it with the distance haze of a scene that
   has a `[haze]` section: the shared module `Harmonia/shaders/haze.slang` fades the exposed
   radiance of the camera ray with the transmittance from the camera to the primary surface and
   adds the exposed sky in the direction of the ray, read from a strongly blurred level of the
   environment map. A sample whose primary ray reaches the sky is left as it is. Shadow and
   secondary rays do not pass through the medium. It adds the result to the pixel sum.

The loop ends when the path terminates, when the maximum number of surface interactions
(`--depth`) is reached, or when a path has traced `max_depth + 131072` rays (`kMaxMediumWalk`).
The extra 131072 leave room for medium segments and opacity pass-throughs, which do not count as
surface interactions (a cap of 256 truncated dense diffusive walks and biased the white furnace;
131072 does not). The ray-tracing pipeline has a constant recursion depth of 2 (ray-generation →
hit shader → shadow
ray → any-hit or shadow-miss shader); the path itself is iterated in the ray-generation shader,
so the bounce depth does not change the pipeline.

The depth counts surface interactions, starting with the camera ray's first hit. Depth 1 gives
direct lighting only; each further level adds one bounce of indirect light.

Random numbers come from an Owen-scrambled Sobol' sequence
(`Harmonia/shaders/rng.slang`): the scramble key depends on the pixel and on `--rng-seed`, and
the sample index is `frameIndex × samplesPerPixel + sample`. The first two random numbers of a
sample are always the pixel jitter and the next two the lens position (drawn only when the lens
radius is above zero), so the same seed always produces the same samples.

The shader writes the mean of its samples to the HDR target and keeps no history. Harmonia's
accumulation pass is the only stage that blends frames; blending twice would leave a permanent
variance floor.

### Camera model

The camera comes from the scene's `[camera]` table, assembled by Harmonia's `CameraAssembly`.

| Property | Source | Behavior |
|----------|--------|----------|
| Projection | `vertical_field_of_view` in the camera table or camera preset | Vertical field of view in degrees; 39.1° when the scene sets none. Near and far planes are derived from the camera-to-target distance. |
| Exposure | `ev100` in the camera table or preset | Every sample's radiance is multiplied by `1 / (1.2 × 2^EV100)`. Without `ev100` the default physical camera applies: f/8, 1/100 s, ISO 100. |
| Thin lens | `lens_radius` and `focus_distance` in the `[camera]` table or a camera preset | A positive `lens_radius` (meters) samples a point on a disk of radius `lensRadius` and aims the ray at the focal point at distance `focusDistance` (`focus_distance`, default camera-to-target distance). `lens_radius` 0 or absent keeps the pinhole camera. The Blender exporter writes both keys when Blender's depth of field is enabled with a positive f-stop. |

### Direct lighting

At every surface hit the estimator samples the lights explicitly instead of waiting for a path
to reach them by chance (next-event estimation, NEE):

| Light | Sampling | Density |
|-------|----------|---------|
| Emissive triangles | One triangle is selected proportionally to its power (area × luminance). Harmonia's `scene_rt::buildEmissiveData` builds the emissive inventory and `scene_rt::buildEmissiveCdf` its cumulative distribution; `hyperion::Scene` uploads both (the photon path holds a second inventory and CDF of its own). A point on the triangle is drawn uniformly with Shirley's square-root folding of the barycentric coordinates. | The selection probability is folded into the area density, which is converted to a solid-angle density. |
| Emissive analytic spheres | A direction is drawn uniformly in the cone the sphere subtends. | The selection probability is multiplied into the uniform cone density. |
| Environment map | A direction is drawn from the 256×128 separable CDF that Harmonia builds from the panorama's luminance weighted by sin(θ). | The CDF density. |
| Analytic lights (`[[light]]`) | Point at its position, spot at its position with cosine-cone falloff and `range` cutoff, directional along `-direction`, rectangular uniformly over its rolled area (`evalAnalyticLightNEE` in `Harmonia/shaders/path_integrator.slang`). | Point, spot and directional are single-direction samples (weight 1). Rectangular uses solid-angle density `cos(θ_L)·area / dist²` (inverted in weight) with balance-heuristic MIS against `pdfBSDF`; continuation rays also test analytic panel hits (`evalAnalyticRectLightHits` in `shaders/miss.slang` and `shadeAnalyticRectLightBeforeGeometry` in `shaders/closesthit.slang`) with matching MIS weights. |

A shadow ray tests the visibility of each sample. It returns the transmittance: 0 when blocked,
1 when free, and the product ∏(1 − α) over cut-out surfaces it passes (see
[Opacity and cut-outs](#opacity-and-cut-outs)).

Multiple importance sampling (MIS) with the balance heuristic combines the two ways of reaching
the environment: the light-sampled contribution is weighted `envPdf / (envPdf + bsdfPdf)`, and a
path that escapes to the sky after a BSDF sample is weighted `bsdfPdf / (bsdfPdf + envPdf)`
(`shaders/miss.slang`), which adds continuation environment light with that MIS weight when
environment importance sampling is active and no delta bounce or camera ray is involved.
Emissive mesh hits are guarded against double-counting with NEE (`evalEmissionGuarded`): for an
untextured sampled emitter, direct-hit emission is added only on camera rays (`depth == 0`), after
specular/delta bounces, or when no emissive triangles are sampled (`emissiveTriangleCount == 0`).
Textured emitters are excluded from constant-radiance triangle NEE and carry their textured
emission on BSDF hits at every depth (see [Surface shading](#surface-shading)).

### Surface shading

At a surface hit, `shaders/closesthit.slang` rebuilds the hit (position, raw geometric normal
from the winding, shading normal, tangent, UV), applies the OpenPBR texture maps and calls
Harmonia's `integrateSurface` in `Harmonia/shaders/path_integrator.slang`, the surface
estimator that Theia uses as well. The texture maps (`map_base_color`, `map_geometry_normal`, `map_orm`
with roughness in G and metalness in B, `map_emission_color`, `map_geometry_opacity`) are read through a
bindless array of combined image samplers (set 1, binding 4, up to 1024 entries). The
estimator traces its shadow rays through the `ITracer` interface; Hyperion's implementation in
the same shader traces them with `TraceRay` against the shadow hit groups. `SurfaceHit` carries
the raw outward-winding `geoNormal` and the unperturbed smooth `meshNormal` (before normal maps).
In order, the shared `integrateSurface`:

1. applies the stochastic opacity gate: with probability 1 − α (`geometry_opacity`, textured)
   using one shared `presenceRoll` per surface point and sample, the ray continues straight
   through — a null interaction that consumes no surface bounce and evaluates no emission or BSDF;
2. applies an opaque matte holdout at `depth == 0` (black, path terminated);
3. adds front-facing emission through `evalEmissionGuarded` (see
   [Direct lighting](#direct-lighting) for when the emission is counted). Emission never
   terminates the path and never replaces NEE or the BSDF;
4. samples NEE: emissive triangles and spheres, analytic point/spot/directional/rectangular
   lights (`evalAnalyticLightNEE`), and the environment (`evalEnvNEE`), with MIS;
5. samples the BSDF with `sampleBSDF` (passing `meshNormal` and `geoNormal`) and multiplies the
   throughput by `bsdfSample.weight` — which already contains the per-lobe Cycles fd544
   bump/terminator multiplier `M_c` computed inside shared `evalBSDF`/`sampleBSDF`, while `pdfBSDF`
   stays the exact proposal pdf in the matching microfacet frames and no outer scalar factor is
   applied — and spawns the continuation ray (with medium state when entering a medium);
6. applies Russian roulette once `depth` reaches `kRRMinDepth` (3).

The BSDF entry points (`evalBSDF`, `pdfBSDF`, `sampleBSDF`, `evalBSDFPassWeights`) are defined in
`Harmonia/shaders/bsdf.slang`, which re-exports `Harmonia/shaders/bsdf_shared.slang` (layer
primitives, VNDF helpers and the `M_c` bump/terminator helpers). The material model is documented
once in the
[Harmonia README](https://github.com/McNopper/Harmonia/blob/main/README.md#material-model--openpbr-surface-v112).
The OpenPBR conformance tests live in Harmonia and execute the shipped Slang shaders on GPU
via `ShaderDispatchFixture` (`Harmonia/tests/component/test_openpbr_conformance.cpp` with
`Harmonia/tests/shaders/openpbr_conformance_test.slang`, plus `bsdf_sampler_consistency_test` and
`aov_light_pass_test`): energy conservation, white-furnace limits, sampler/density
consistency with statistical standard errors and negative controls, and AOV pass routing.
A change to the shared BSDF is verified there first. Hyperion keeps no C++ mirror of the
BSDF formulas (a mirror can silently drift from the shader).

### Volumetric subsurface and transmission

Subsurface scattering and transmission through a medium are simulated as a random walk inside
the object, not with a diffusion approximation. When a BSDF sample makes the path enter a
medium, every following ray is a medium segment until the path leaves the object:

- The ray is limited to a sampled free-flight distance.
- If it reaches that distance without hitting geometry, the miss shader (`shaders/miss.slang`)
  performs a scattering event: a Henyey–Greenstein phase function whose mean cosine is
  `subsurface_scatter_anisotropy`, with Russian roulette on the walk's throughput.
- If it hits geometry, the closest-hit shader resolves a boundary crossing: Beer–Lambert
  transmittance for the distance traveled, then a Fresnel-weighted choice between leaving the
  object (refraction with the inverted relative IOR) and internal reflection, including total
  internal reflection.

The per-event mathematics is shared with Theia through `Harmonia/shaders/medium_walk.slang`.
Extinction is per color channel. The free-flight distance is sampled on one channel chosen
proportionally to its extinction, and the other channels are reweighted (a hero-wavelength
estimator). A medium that only absorbs (single-scattering albedo of zero) skips the walk
altogether and receives the exact deterministic Beer–Lambert transmittance at the boundary,
which adds no variance.

An opt-in progressive volume-photon estimator (`--photon-mode volume`) traces importance-carrying
paths through the same OpenPBR surfaces, deposits each scattering event in a sorted spatial hash,
and gathers at the selected camera-side collision before terminating that tail. Sources include an
importance-sampled environment, point/spot/rect/directional lights, and constant or textured emissive
triangles/spheres. Source-category and per-emitter selection probabilities are included in each
path's weight; textured emission is evaluated at its sampled UV with the shared OpenPBR map code.
Photon-record weights carry transmittance/collision-PDF correction before albedo; the camera applies
`σs` once. Pending medium walks resume before sorting and camera accumulation. Raw record/path counts
stay on the GPU; the host reads only the published completion/error pair. Dedicated light-path and
photon-camera RT pipelines leave the ordinary camera shaders unchanged and match position-fetch
behavior. Conservative emissive/medium AABB overlaps trigger a per-sample TLAS containment probe;
ambient and single-medium sources proceed, while multiple containing media fail. Range-limited
point/spot lights, separately represented sky lights, coated or textured analytic-sphere emitters,
non-uniformly scaled sphere emitters, unsupported analytic texture-varying source media, and
animated/sequence captures also fail explicitly. This path remains experimental while its general
convergence and equal-time acceptance are unresolved.

### Opacity and cut-outs

OpenPBR opacity α (`geometry_opacity`, multiplied by the `map_geometry_opacity` texture when present) is
resolved in two ways:

- Camera and indirect rays pass through with probability 1 − α. This is a null interaction: the
  ray continues unchanged and the path does not lose a bounce.
- Shadow rays carry a dedicated any-hit shader (`shaders/anyhit.slang`) that multiplies the
  transmittance by (1 − α) at each crossing and ends the search at a fully opaque hit, so a
  cut-out casts a cut-out shadow.

Only the two shadow hit groups carry an any-hit shader. When the device supports
`VK_KHR_opacity_micromap`, a baked micromap lets the traversal resolve fully opaque and fully
transparent micro-triangles without running the shader; the result is the same. The scene
`shaderball_checker` shows the same opacity mask with and without a micromap.

### Specular manifold sampling

Light that reaches a diffuse surface through a chain of specular interactions (a caustic under
glass, a lamp seen through a mirror) is found rarely by plain path tracing. Specular manifold
sampling (SMS, Zeltner et al. 2020) starts the search from the diffuse receiver instead: it
samples a light point and solves for the specular vertices that connect the receiver to that
point. The probability of finding such a connection is estimated by repeating the search from
the same receiver with new random numbers and counting the repeats that find the same connection.

Hyperion uses the shared implementation from Harmonia
([Harmonia README, Specular manifold sampling](https://github.com/McNopper/Harmonia/blob/main/README.md#specular-manifold-sampling))
in its partitioned form with per-frame priors (Hong et al. 2025): the search is restricted to a
3×3 neighborhood of tiles in primary space (`smsPartitionResolution` tiles per axis, default
16, valid values 1 to 32; 1 is the unpartitioned sampling), and 128 pilot walks per 16×16 pixel
block select the tiles that repeat trials may use. A uniform component of the prior keeps the
coverage complete. Both settings are fields of `PathTracer::Config`: with `smsPriorEnabled`
switched off, every tile is sampled uniformly, which serves as the control for a comparison.

Division of work:

- The ray-tracing shaders only prepare it. When a camera path reaches the first opaque,
  non-specular surface after a purely specular prefix, the closest-hit shader stores the receiver
  in a work record. The path itself continues with ordinary path tracing.
- A compute pass (`shaders/sms_sample.slang`, which includes
  `Harmonia/shaders/sms_compute.slang`) runs the trials.
- A resolve pass (`shaders/sms_resolve.slang`) adds the resulting radiance to the pixel after
  validating every work record. A failed validation fails the whole frame instead of
  accumulating a partial result.

Visibility inside the trials comes from an opaque ray query against the scene's acceleration
structure, analytic spheres included (`shaders/sms_scene.slang`). A hit whose shading data
cannot be reconstructed never counts as "not occluded".

Supported connections are the reflection at, and the transmission through, a smooth untextured
glass surface (specular roughness below 0.05, no coat, no fuzz layer, no dispersion) whose
interior is either without volumetric depth or a pure absorber. The fixtures in
`tests/module/test_sms_frame.cpp` verify the energy of a planar mirror and of flat closed glass
against independent references. Everything else stays with ordinary path tracing: scattering
media, dispersion, rough specular surfaces, longer chains, and receivers after a diffuse bounce.

`--sms-mode off` disables the sampling: the shaders collect no work and the image is the plain
path-traced result. The queue has zero capacity with one 256-byte dummy record, and camera shaders
skip per-pixel metadata writes; a native capture therefore does not allocate a 256-byte work record
for every pixel. This is the reference mode for comparisons that involve manifold sampling.

### Analytic spheres

A scene can declare procedural spheres (`type = "sphere"` in a mesh entry). They are traced by
an intersection shader (`shaders/intersection.slang`) in object space, so an instance transform
can turn them into ellipsoids, and they take the same materials as meshes. An emissive sphere is
sampled by NEE like a triangle light as long as its transform is a uniform scale; an ellipsoid
emitter is skipped with a warning.

### Animation

One animation clock in the host (`App::animationClock`) drives every animated consumer, so
they cannot disagree: the scene's animated transforms, the vertex deformation (skinning and morph
targets, through Harmonia's `DeformPass`), the TLAS update and a camera bound to a scene node.
`Application::record` in `src/demo/Application.cpp` applies them in this order whenever the
animation time changes: stamp the transforms, deform the vertices, update the TLAS (refit for
animated scenes, rebuild otherwise; the policy is Harmonia's), and restart the accumulation,
because the samples accumulated so far belong to an earlier animation state. An animated scene
therefore needs one accumulation per animation time; see
[Producing a reference render](#producing-a-reference-render).

---

## GPU-driven rendering

`PathTracer::render()` in `src/hyperion/renderer/PathTracer.cpp` records the commands of one
logical frame: it writes the small camera uniform block, binds the ray-tracing pipeline and the
descriptor buffers, pushes the frame constants, dispatches the rays and starts the
manifold-sampling queue. It does not wait for the GPU and reads nothing back; whether the frame
is finished is queried separately through `frameReady()` after the submission has completed. The
host drains the continuation batches under `HARMONIA_DRAIN_DEADLINE_S` (default 60 s): a queue that
reports neither completion nor an error by then fails the frame with `VK_TIMEOUT` instead of
submitting batches forever. A failed frame recording, vertex deformation or TLAS update is latched
by the application and fails the frame through `captureDiagnosticError()`; no later frame is
recorded against the failed state.

| Mechanism | Detail |
|-----------|--------|
| Indirect ray dispatch | `vkCmdTraceRaysIndirect2KHR` (`VK_KHR_ray_tracing_maintenance1`, a hard requirement: device selection fails without it). The indirect command holds the shader-binding-table addresses and the render dimensions; `PathTracer::updateIndirectBuffer()` writes it at creation and on resize. |
| Descriptor buffer | `VK_EXT_descriptor_buffer` (a hard requirement): descriptors are written into GPU buffers and bound with `vkCmdBindDescriptorBuffersEXT`. |
| Acceleration structures | Built and updated with device-side commands only (`vkCmdBuildAccelerationStructuresKHR`); the host-side build functions are not used. Creation goes through `vkCreateAccelerationStructure2KHR` (`VK_KHR_device_address_commands`) only. |
| `VK_KHR_ray_tracing_position_fetch` (optional) | The closest-hit shader reads triangle vertex positions from the hardware (`closesthit_pf.spv`) and transforms them by the instance matrix. |
| `VK_EXT_ray_tracing_invocation_reorder` (optional) | The ray dispatch asks for invocation reordering. |
| `VK_KHR_opacity_micromap` (optional) | The pipeline is created so that it can traverse micromapped geometry. |

Compiled pipelines are cached as driver binaries by Harmonia (`VK_KHR_pipeline_binary`): the
cache is on by default under `<exe-dir>/pipeline-cache`, `HARMONIA_PIPELINE_BINARY_CACHE`
overrides the directory, and the values `off` and `0` disable it. A pipeline for which the driver
returns no usable key is compiled from its shaders instead. The cache changes start-up time
only, never the image. Details:
[Harmonia README, Pipeline binary cache](https://github.com/McNopper/Harmonia/blob/main/README.md#pipeline-binary-cache).

---

## Topics documented in Harmonia and Aether

Hyperion uses these topics unchanged. They are described once in the repository that owns them.

| Topic | Summary | Reference |
|-------|---------|-----------|
| Material model | OpenPBR Surface 1.1.2 is implemented once in `Harmonia/shaders/bsdf.slang` and `Harmonia/shaders/bsdf_shared.slang` and used identically by both renderers: layer stack, conductor and dielectric Fresnel, thin-film iridescence, fuzz, the dielectric sidedness rule and the transmission tint semantics. | [Harmonia README, Material model](https://github.com/McNopper/Harmonia/blob/main/README.md#material-model--openpbr-surface-v112) |
| Surface estimator and shared shaders | Next-event estimation, BSDF sampling and Russian roulette in `Harmonia/shaders/path_integrator.slang`; the manifold-sampling solver in the shared modules of `Harmonia/shaders/`, included through `Harmonia/shaders/sms_compute.slang`. | [Harmonia README, Shared shaders](https://github.com/McNopper/Harmonia/blob/main/README.md#shared-shaders) |
| Common command-line flags | Harmonia's `CliParser` parses the flags shared by both renderers (scene selection, output, resolution, validation, `--aov`, random seed, sequence capture). | [Harmonia README, Command-line flags](https://github.com/McNopper/Harmonia/blob/main/README.md#command-line-flags) |
| Frame processing and capture contract | The host submits a frame, drains the renderer's continuations until the frame is ready, then runs accumulation and tone mapping; a capture under `--output` is the raw scene-referred result without the denoiser. | [Harmonia README, How a frame is rendered](https://github.com/McNopper/Harmonia/blob/main/README.md#how-a-frame-is-rendered), [Harmonia ARCHITECTURE.md, Logical frame completion](https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md#dynamic-view-of-the-logical-frame-completion) |
| Parity methodology and thresholds | A Theia capture is compared with a Hyperion reference EXR; the metrics, their limits and the comparison tools belong to Harmonia. | [Harmonia README, Parity methodology](https://github.com/McNopper/Harmonia/blob/main/README.md#parity-methodology), `Harmonia/tools/validation_manifest.toml` |
| Pipeline binary cache | Driver pipeline binaries persisted across runs, keyed by the driver's pipeline key. | [Harmonia README, Pipeline binary cache](https://github.com/McNopper/Harmonia/blob/main/README.md#pipeline-binary-cache) |
| Scene, material and camera format | TOML scene, material and preset files and OBJ geometry, parsed by Aether. | [Aether README, File format reference](https://github.com/McNopper/Aether/blob/main/README.md#file-format-reference) |

---

## Repository layout

| Path | Content |
|------|---------|
| `shaders/` | The 22 Slang files of the renderer, compiled at build time. Stages of the ray pipeline: `raygen.slang` (ray generation and path loop), `closesthit.slang` (surface shading; `closesthit_pf.slang` is its variant for `VK_KHR_ray_tracing_position_fetch`), `anyhit.slang` (shadow opacity), `intersection.slang` (analytic spheres), `miss.slang`, `shadow_miss.slang`. Read by these stages: `common.slang` (bindings and ray payload), `hit_geometry.slang` (vertex positions through position fetch), `texsampler.slang` (bindless texture fetch for the shared surface module). Specular manifold sampling adapters: `sms_scene.slang`, `sms_sample.slang`, `sms_prior_build.slang`, `sms_resolve.slang`. The opt-in photon path (`--photon-mode volume`): `photon_raygen.slang`, `photon_closesthit.slang` with its position-fetch variant `photon_closesthit_pf.slang`, `photon_miss.slang`, `photon_camera_raygen.slang`, `photon_camera_miss.slang`, `photon_sort.slang` (bitonic sort into the photon map) and `photon_control.slang` (publishes the completion/error pair) |
| `src/hyperion/ShaderPaths.hpp` | File names of the compiled shader stages |
| `src/hyperion/scene/` | `Scene`: the GPU scene layout (index buffers, instances, the uploaded emissive inventories and CDFs) and the TLAS; `PhotonSources`: which light or emitter lies inside which medium, for the photon path |
| `src/hyperion/renderer/` | `PathTracer` (per-frame recording, manifold-sampling queue), `ShaderBindingTable`, `SamplingPlan` (how `--spp` maps to frames) |
| `src/demo/` | `Application`, the host subclass that parses the command line and wires scene, camera and animation to the renderer, and `main.cpp` |
| `tests/` | Unit, module and integration tests, and an SDL/Vulkan start-up diagnostic |
| `tools/` | Checks and helper scripts, see [tools/README.md](tools/README.md) |

Hyperion's classes live in `namespace hyperion`; shared classes live in `namespace harmonia`.

---

## Building

| Requirement | Notes |
|-------------|-------|
| Vulkan SDK 1.4 | `VULKAN_SDK` must be set. The SDK provides the headers, `slangc`, SDL3, volk and VMA. |
| CMake 3.28 or newer, Ninja | |
| clang-cl (Windows) or g++ (Linux) | The code is C++23. Other compilers are rejected by `cmake/Platform.cmake`. |
| vcpkg | Its toolchain file provides tomlplusplus and OpenImageIO. OpenImageIO is built from source on the first configure, which takes several minutes; later configures reuse the binary cache. |
| A ray-tracing capable GPU and driver | Vulkan 1.4 with ray tracing, `VK_KHR_ray_tracing_maintenance1`, `VK_EXT_descriptor_buffer` and `VK_KHR_device_address_commands`. |

Windows, with the toolchain file of the vcpkg installation:

```powershell
cmake -S . -B build -G Ninja `
      -DCMAKE_BUILD_TYPE=Release `
      -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl `
      -DCMAKE_TOOLCHAIN_FILE="<vcpkg-root>/scripts/buildsystems/vcpkg.cmake"
cmake --build build
```

The preset in `CMakePresets.json` is equivalent when `VCPKG_ROOT` is set:
`cmake --preset win`, then `cmake --build --preset win`. The preset `win-shared` is `win` with
a Ninja job pool of at most 8 compile jobs (`clang-cl` and `slangc`) and 2 link jobs, for a
machine other people or agents build on: `cmake --preset win-shared`, then
`cmake --build --preset win-shared` (the same `build` tree; the pools stay in its cache until
`cmake --preset win -U CMAKE_JOB_POOLS -U CMAKE_JOB_POOL_COMPILE` removes them).

Linux:

```bash
export VULKAN_SDK=<extracted-sdk>/<version>/x86_64
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
      -DCMAKE_TOOLCHAIN_FILE="$VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build
ctest --test-dir build --output-on-failure
```

The Linux SDK tarball ships without SDL3. Install the distribution's `libsdl3-dev` package and
link it into the SDK layout (the SDL3 header folder under the SDK `include` directory, and
`libSDL3.so` under its `lib` directory), as the continuous integration workflow does.

By default CMake downloads Aether and Harmonia at the release tags pinned in `CMakeLists.txt`.
To build against local checkouts instead, pass
`-DFETCHCONTENT_SOURCE_DIR_AETHER=<path> -DFETCHCONTENT_SOURCE_DIR_HARMONIA=<path> -DFETCHCONTENT_SOURCE_DIR_SLANG_MATH=<path>`.

The entry shaders in `shaders/`, which import the shared modules from `Harmonia/shaders/`, are
compiled at build time by Harmonia's `compile_slang_shaders` CMake function into
`build/shaders/*.spv`, next to Harmonia's own shaders. The executable is `build/hyperion.exe`
on Windows and `build/hyperion` on Linux and loads its shaders from the shader directory
compiled into it (`HYPERION_SHADER_DIR`).

---

## Testing

### Test suites

All suites use Google Test and need a GPU except the unit suite. Every test is registered with
`RUN_SERIAL`, so `ctest -j` cannot parallelize them.

```powershell
ctest --test-dir build --output-on-failure   # all registered tests (runs slow Sms/Photon fixtures too!)
ctest --test-dir build -E "Sms|Photon" --output-on-failure   # non-long selection (see below)
build/tests/hyperion_unit_tests.exe --gtest_filter=SamplingPlan.*   # the 5 SamplingPlan tests directly
```

The slow `Sms`/`Photon` fixture families are **on demand only** (bug investigation or explicit owner
request; owner policy 2026-12-19) and **never a release gate**; they are not executed for releases or
default verification. The non-long selection is `ctest -E "Sms|Photon"` plus `SamplingPlan` run
directly, and how many entries it has depends on the checkout. Counted on 2027-01-01 from the
gtest discovery files `build/tests/hyperion_*_tests_*_tests.cmake` and the `add_test` lines of
`CMakeLists.txt`:

- The three gtest binaries register **70 entries = 11 unit + 53 module + 6 integration**. Of
  these, 36 module tests and the 5 unit tests with `Photon` in their name (the 2
  `SamplingPlan.Photon*` tests and the 3 `PhotonSourceMedia.*` tests) match `Sms|Photon`, so the
  filter keeps **29 gtest entries**: the 6 other unit tests, 17 module tests and the
  6 integration tests.
- `CMakeLists.txt` adds the check entries with the label `analysis`: `test_tidy`, `test_arch`,
  `test_docs_refs`, `test_seams`, `test_check_seams` and `test_check_dead` in every checkout (their
  engines are vendored in `tools/`), `test_mermaid` where
  Node and the Mermaid install exist (`npm ci` in `tools/mermaid`), and `test_dead`
  only where the sibling repositories exist next to this one. None of them matches the filter.
- `ctest -E "Sms|Photon"` is therefore **37 entries in a checkout with all eight check entries**
  (31 without `test_mermaid`, `test_check_dead` and `test_dead`); `SamplingPlan` run directly adds the
  2 `SamplingPlan.Photon*` tests, so the non-long selection has **38 or 33 unique tests**.
  `ctest -N -E "Sms|Photon"` lists a build exactly.
- The run of 2027-01-01 passed the non-long selection with 0 failures, validation layers on.
  OpenPBR conformance of the shared BSDF runs on GPU in Harmonia's real-shader suites.

| Executable | Sources | Covers |
|------------|---------|--------|
| `hyperion_unit_tests` | `tests/unit/` | The sample-count plan, the photon source-medium predicates, and the release/keep policy of the static build inputs (`HYPERION_STATIC_HOST_MESH_DATA`, `HYPERION_STATIC_MESH_LOCAL_BUFFERS`). Shared BSDF OpenPBR conformance runs on GPU in Harmonia's `harmonia_component_tests` (`OpenPbrConf_*`, `BsdfSamplerConsistency_*`, `AovLightPass_*`, `BumpTerminatorFixture.*`). |
| `hyperion_module_tests` | `tests/module/` | Scene build (BLAS and TLAS for meshes, spheres and instances; a static mesh's host arrays and mesh-local buffers released after the build, a dynamic mesh's kept for refit, and the source-medium containment resolved before the release), animated TLAS refit, shader-binding-table compliance, frame sampling (the ray-generation shader writes only the current frame; the shared accumulation is the only history owner), the manifold-sampling scene reader and its end-to-end fixtures (`test_sms_scene.cpp`, `test_sms_frame.cpp`), and the frame fixtures of the photon path (`test_photon_frame.cpp`, 17 tests: photon on/off repeatability and finite output, mixed analytic and emissive sources with and without environment, lights and emitters classified against the scene media — an ambiguous one fails before capture — record overflow failing the frame closed, and interior transmission saturating like the shader). The `Sms*` and `*Photon*` fixtures are the on-demand families. |
| `hyperion_integration_tests` | `tests/integration/` | A start-up smoke test, a Cornell-box render that must be non-black, capture distance-haze checks (`test_capture_haze.cpp`), and the capture sampling contract (sample budget, reproducibility per seed, refusal of a multi-sample capture without accumulation). |
| `hyperion_diag` | `tests/diag/test_sdl_vulkan_init.cpp` | Not a test: a stand-alone program that initializes the Vulkan loader, SDL3, a hidden window, a Vulkan instance and a surface, and enumerates the physical devices, printing a `DIAG:` line for every step (`all steps passed` at the end). It locates a start-up crash without the renderer. |

A single test can be run directly, for example
`build/tests/hyperion_module_tests.exe --gtest_filter=FrameSamplingFixture.*`.

### Static analysis

`ctest -LE analysis` runs the test suites only. The tests labeled `analysis` are checks over
the sources; `ctest -L analysis` runs them alone.

| Check | Invocation | What it reports |
|-------|-------------|-----------------|
| clang-tidy | `python tools/check_tidy.py` (ctest `test_tidy`) | Findings of the checks enabled in `.clang-tidy`, in parallel over the translation units of `build/compile_commands.json`; without `--jobs`, at most `min(cpu_count - 2, HARMONIA_CPU_THREADS)` processes (half of the machine, at most 8). Findings of the categories `clang-diagnostic`, `clang-analyzer` and `bugprone` fail the run; `modernize`, `performance` and `portability` findings are listed only. |
| Architecture contract | `python tools/check_arch.py` (ctest `test_arch`) | Whether the include graph of `src/` matches [ARCHITECTURE.md](ARCHITECTURE.md). Registered in every checkout (the engine is vendored in `tools/`) and run by the CI lint job. |
| Seam contract | `python tools/check_seams.py --repo .` (ctest `test_seams`) | Whether the include lines of the sources and the tests satisfy `tools/check_seams.toml` (no `aether/` include anywhere; the description's files are read through the engine's reader port). Registered in every checkout and run by the CI lint job. |
| Documentation references | `python tools/check_docs_refs.py . --strict` (ctest `test_docs_refs`) | A relative link or a backticked repository path in a Markdown file that resolves to no tracked file. Registered in every checkout and run by the CI lint job. |
| Dead code | `python tools/check_dead.py` (ctest `test_dead`) | Headers that nobody includes, sources that are neither compiled nor referenced in a CMake file, and `FetchContent` declarations that are never used. The test is registered where the sibling checkouts exist next to the repository; a checkout without siblings skips it. |
| Formatting | `cmake --build build --target format-check` | clang-format differences (`format` applies them). |

The CMake targets `verify` (build and test) and `verify-full` (verify, `format-check`, `tidy`
and `cppcheck`) run the checks together. Both invoke **unfiltered `ctest`**, so they execute the
on-demand `Sms`/`Photon` fixtures too; for the non-long release selection run `ctest -E "Sms|Photon"`
plus `SamplingPlan` directly and run `format-check`, `tidy` and `cppcheck` as separate targets.
`cppcheck-strict` and `cppcheck-xml` are the exhaustive and the machine-readable cppcheck profiles.

Two further configurations exist for Clang and GCC builds only:

| Configuration | Command | Purpose |
|---------------|---------|---------|
| Sanitizers | `-DHYPERION_SANITIZER=address`, `undefined` or `thread` | Run the suites under a sanitizer. |
| Coverage | `-DHYPERION_COVERAGE=ON` in a separate build directory such as `build/coverage`, then `python tools/coverage.py` | Source coverage of `src/` under the test suites. Not part of CI, because CI has no GPU. |

### Continuous integration

`.github/workflows/build.yml` runs on pushes to `main`, on pull requests that target `main`,
and on manual dispatch.

| Job | Runner | Content |
|-----|--------|---------|
| `lint` | `ubuntu-latest` | Blocking, in this order: clang-format 22.1.3 in check mode over the C++ sources of `src/` and `tests/`; cppcheck over `src/` (no `error` severity allowed); ruff and bandit over `tools/`; the dependency advisory check (`Harmonia/tools/check_vcpkg_advisories.py vcpkg.json` after a checkout of Harmonia for this step: the pinned vcpkg closure against the OSV `vcpkg` ecosystem, fail-closed); the architecture gate (`python tools/check_arch.py --repo . --doc ARCHITECTURE.md`), the seam gate (`python tools/check_seams.py --repo .`) and the documentation gate (`python tools/check_docs_refs.py . --strict`), the same commands as `test_arch`, `test_seams` and `test_docs_refs` ([Static analysis](#static-analysis)); the Mermaid gate (`npm ci`, then `node check_mermaid.mjs ../..` in `tools/mermaid`: every Mermaid block of the tracked Markdown must parse and render with the pinned Mermaid 13); actionlint and yamllint over the workflows. |
| `build` | `windows-latest` and `ubuntu-26.04` | Configures (clang-cl on Windows, g++ on Linux) and builds against the `main` branches of the sibling repositories; the two manifold-sampling development branches use the matching Harmonia branch. The test suites are not run: they need a GPU and stay a local activity. |

A change to the Python or workflow files should pass the same lint commands locally before it
is pushed.

---

## Running

```powershell
build/hyperion.exe shaderball_base                                       # interactive window
build/hyperion.exe --scene cornell_classic --output cornell.png          # headless, PNG only
build/hyperion.exe --scene cornell_classic --output cornell.exr          # headless, EXR + PNG
build/hyperion.exe --scene dragon_teapot --spp 256 --output ref.exr       # clean reference
```

### Command-line flags

Hyperion adds eleven flags to the common flags of the Harmonia host; `src/demo/main.cpp`
parses them.

| Flag | Default | Meaning |
|------|---------|---------|
| `--spp <n>` | `samples_per_pixel` of the scene's `[render]` table; 4 when the scene sets none | Samples per pixel. In a capture, N single-sample frames are accumulated (N is the total sample count, not N frames of N samples). Interactive presentation always traces one sample per dispatch and accumulates progressively, keeping each submission bounded and preserving the global RNG sample sequence. A value below 1 is treated as 1. |
| `--depth <n>` | `max_depth` of the scene's `[render]` table; 8 when the scene sets none | Maximum number of surface interactions per path. |
| `--sms-mode <off\|local>` | `local` | `off` renders with ordinary path tracing only, without specular manifold sampling (the reference mode for manifold-sampling comparisons). `local` enables manifold sampling. Reservoir reuse exists only in Theia; any other value is rejected. |
| `--sms-volume` | off | Experimental single-volume receiver → one refractive bulk-exit SMS connection to finite emitters. Requires `--sms-mode local` and `--photon-mode off`; environment hits and unsupported paths remain ordinary-PT-owned. Nonzero convergence controls pass, but equal-time adoption is not established. |
| `--photon-mode <off\|volume>` | `off` | `volume` adds progressive source-to-volume photon gathering. The initial radius is 5% of the static scene bounding-sphere radius and iteration k uses `r_k = r_0 (k+1)^(-1/4)`. The camera gathers once at its selected volume collision, avoiding double counting. Environment, analytic, constant-emissive and textured-emissive sources are sampled with explicit selection probabilities. Unsupported sources and animated/sequence captures fail rather than dropping energy. |
| `--photon-count <n>` | `4096` | Light paths emitted per photon iteration. The default record capacity is 65,536 and is controlled by `--photon-capacity`; overflow and non-finite work fail the frame. Medium walks resume in bounded chunks through the frame-completion protocol before the camera is accumulated. |
| `--photon-radius-scale <f>` | `0.05` | Initial volume gather radius as a fraction of the scene bounding-sphere radius; finite and greater than zero. |
| `--photon-camera-batch <n>` | `1` | Camera samples/pixel shared by one photon map. In a capture, N must divide and not exceed `--spp`; exactly the requested total samples are retained, and radius progress advances by N per map. `--photon-count` remains the actual light-path count per map. |
| `--photon-radius-exponent <f>` | `0.25` | Positive exponent in `r_k = r_0 (k+1)^(-f)`. The published volppm-style comparison uses `1 / 12`; `0.25` preserves the original candidate. |
| `--photon-camera-scatter-target <n>` | `0` | Camera volume-collision ordinal for the unique gather. Zero selects the first; earlier exits remain ordinary PT, and no path gathers more than once. |
| `--photon-capacity <n>` | `65536` | Nonzero power-of-two photon-record capacity per map. Counts above capacity and any storage overflow fail the frame; this is a global memory/performance setting, not a scene rule. |

The volume-photon path is experimental and off by default. Later camera-side splits meet the
hollow-shell convergence/equal-time checks on the default and firefly-heavy seed controls, but
shell-free performance and official-scene convergence/equal-time acceptance remain unresolved; `PLAN.md` records the evidence.
Separate RT pipelines make photon-off output bit-identical to the pre-slice baseline. This mode must
not be used as the ordinary-PT reference.

`--spp`, `--depth`, `--photon-count`, `--photon-radius-scale`, `--photon-radius-exponent`, `--photon-camera-batch`, `--photon-camera-scatter-target` and `--photon-capacity` accept both `--spp 256` and `--spp=256`. A value given on the command
line overrides the scene; otherwise the scene's values apply. An unknown argument aborts the
start with exit code 2.

| Exit code | Meaning |
|-----------|---------|
| `0` | The capture was written, or the window was closed |
| `1` | A frame, a wait or a load failed; the drain of a frame's continuation batches exceeded `HARMONIA_DRAIN_DEADLINE_S`; a resize could not be completed; a presentation error other than a resize was reported; a memory guard refused the load or the run. The device is brought to rest first, and a capture never exports a partial image |
| `2` | A command-line error |
| `3` | The host ran out of memory: a failed host allocation (`std::bad_alloc`) ends with one `host memory exhausted` ERROR line that names the available host commit and this exit code instead of terminating the process. `HARMONIA_FAIL_OVER_HOST_BUDGET=1` refuses such a load earlier with exit code 1 |

The bounded waits of a run are environment variables of the shared library, each a finite number
of seconds (anything else keeps the default and is warned once): `HARMONIA_DRAIN_DEADLINE_S`
(default 60) bounds the drain of a frame's continuation batches, `HARMONIA_ONE_SHOT_TIMEOUT_S`
(60) every one-shot submission, `HARMONIA_QUIESCE_TIMEOUT_S` (60) the device-quiescence retry
and `HARMONIA_PIPELINE_CREATE_TIMEOUT_S` (1200, with margin over a cold driver JIT) one pipeline
creation. The host-commit guard of a scene load (`HARMONIA_HOST_BUDGET_MIB`,
`HARMONIA_HOST_COMMIT_FLOOR_MIB`, `HARMONIA_FAIL_OVER_HOST_BUDGET`) and the device-memory budget
guard (`HARMONIA_BUDGET_GUARD_SCOPE`, `HARMONIA_FOREIGN_PRESSURE_WARN_MIB`) are documented in
[Harmonia's README](https://github.com/McNopper/Harmonia/blob/main/README.md#memory-guards).

Two variables of Hyperion decide what the scene build keeps of a static mesh:

| Variable | Default | Meaning |
|----------|---------|---------|
| `HYPERION_STATIC_HOST_MESH_DATA` | release | After the TLAS build, the host vertex and index arrays of every static mesh are released, as Theia does: nothing reads them afterwards (the path tracer reads the scene-global vertex and index buffers, and the emissive inventory and the source-medium containment analysis of `PhotonSources` ran during the build, while the arrays existed). The object bounds stay cached. Measured on Playground scissorsmug: the private commit the process holds after the build drops from 7859 to 6710 MiB and its working set from 1785 to 1050 MiB; the peak during the load is unchanged (the release happens after the build). `0` or `keep` retains the arrays for host-side inspection; anything else releases and is reported once |
| `HYPERION_STATIC_MESH_LOCAL_BUFFERS` | release | The mesh-local GPU vertex and index buffers (the BLAS build inputs) of a static mesh are released after the build too; the scene holds one copy of the geometry. Measured on Playground scissorsmug: 712 MiB fewer device bytes allocated (VMA `allocMiB` 5612 → 4899). `0` or `keep` retains them |

Dynamic (deformed) meshes keep both for their in-place refits. Neither variable changes an image:
the gallery of this README renders byte-identical with either setting.

On a machine another person, process or agent works on, `HARMONIA_GPU_THROTTLE_PROFILE=shared`
makes the process courteous (low GPU priority, the below-normal CPU class also for the window,
the budget guard everywhere, the `memory pressure:` advisories and the thread cap); every
explicit variable wins over it. The profile is documented in
[Harmonia's README, Shared machine](https://github.com/McNopper/Harmonia/blob/main/README.md#shared-machine);
the rule of [Producing a reference render](#producing-a-reference-render), one GPU job at a
time, is unchanged by it.

The common flags parsed by Harmonia that matter for Hyperion:

| Flag | Default | Meaning |
|------|---------|---------|
| `--scene <name>` / `-s` | `cornell_classic` | Scene name or path. A bare name resolves against the assets directory, and a scene can also be given as a bare argument. |
| `--output <file>` / `-o` | none | Headless mode: the window stays hidden, the scene is rendered, the files are written and the program exits. There is no `--offscreen` flag. |
| `--width <n>`, `--height <n>` | 1024, 768 | Render resolution in pixels. |
| `--rng-seed <n>` | 305419896 | Base seed of the random-number sequence. |
| `--validation` / `--no-validation` | enabled | Vulkan validation layers (`VK_LAYER_KHRONOS_validation`). On by default; `--no-validation` is an interactive-only opt-out for machines without the layer, never used in tests, captures or gates. A validation message (VUID) is a defect to fix. |
| `--aov` | off | Also writes `<stem>_aov.exr` for an EXR `--output` path (see [Light-path AOV](#light-path-aov)). Leaves the primary beauty EXR unchanged. |
| `--sequence-frames <N>` | 0 | With `--output`: renders N animation frames to disk instead of one accumulated image. Needed for a clean capture of an animated scene. |
| `--glare <f>`, `--glare-threshold <f>` | 0, 1.0 | Lens glare, a presentation stage of Harmonia. It is in the PNG of a capture and never in the EXR, so a reference render is not affected by it. |

The complete list, including the animation and presentation flags, is in the
[Harmonia README](https://github.com/McNopper/Harmonia/blob/main/README.md#command-line-flags).

A scene with a `[haze]` section is rendered with its distance haze (see
[Ray generation and the path loop](#ray-generation-and-the-path-loop)); nothing is switched on
for it.

### Interactive window

Without `--output`, Hyperion opens a 1024×768 window and accumulates progressively, so the
displayed image converges to the same result as a capture. The `S` key saves the image that the
scene stages currently produce as `hyperion_<frame>.exr` in the working directory; with the
denoiser enabled this is the denoised image, and `--no-postfx` gives the raw accumulated image.

---

## Producing a reference render

A reference is a Hyperion EXR that another image is compared with.

```powershell
build/hyperion.exe --scene <name> --spp 256 --width 320 --height 240 --output <dir>/<name>.exr
```

| Rule | Reason |
|------|--------|
| Compare EXR files, never PNG files. | The EXR is the scene-referred linear result; the PNG is tone mapped. |
| Use 256 samples per pixel at 320×240 for parity references. | This is the budget of `Harmonia/tools/validation_manifest.toml`. The comparison thresholds are calibrated for it and must be re-measured if the budget changes. |
| Do not use a low-sample reference. | The difference between a noisy reference and a candidate is mostly the reference's own Monte-Carlo noise. Under image-based lighting the scene presets range from 64 to 256 samples per pixel, and 64 is not enough: pass `--spp 256` explicitly. The gallery's 64 samples per pixel are not a reference. |
| Set `--rng-seed` for a reproducible reference. | With the same seed and settings a capture repeats sample for sample. |
| Capture of an animated scene: `--sequence-frames <N>`. | Without it the accumulation restarts at every sample because the animation advances, and the capture is a single-sample image of the last animation time (a warning says so). `--sequence-frames <N>` writes N accumulated images, one per animation frame; `--sequence-frames 1 --frame <k>` writes the single image at animation frame k. |
| One GPU job at a time. | Renders, gallery generation and comparison runs each saturate the GPU; two concurrent jobs are both slower. |

A capture runs at below-normal CPU priority so that the desktop stays usable while it renders.
That does not make two concurrent captures acceptable: the GPU is the limit.

Harmonia's `--offscreen-frames` has no effect in Hyperion: the number of accumulated frames of
a capture is always the sample count.

A capture is the raw estimator result: the accumulation stage blends the single-sample frames,
the denoiser is off, and a scene that enables the denoiser stage for a capture is refused (unless
`--denoise-capture` is given, which denoises only the presentation PNG and a separate
`<stem>_denoised.exr` while the primary EXR stays raw; `--no-postfx` overrides it). A
capture with more than one sample per pixel needs the accumulation stage; a scene that disables
it is refused as well.

For a comparison with manifold sampling involved, add `--sms-mode off` and raise the sample
count: the reference images of the manifold-sampling comparison were rendered with 4096 samples
per pixel and split seeds, with an uncertainty of at most 0.5%.

The comparison itself (rendering both renderers, computing the metrics, applying the limits)
is done with Harmonia's tools and is described in the
[Harmonia README](https://github.com/McNopper/Harmonia/blob/main/README.md#parity-methodology).
The manifest thresholds (`mean_diff` ≤ 120, `rel_mse` ≤ 250, SSIM ≥ 0.6, `lum_hist_corr` ≥ 0.8)
are never loosened; the 15-scene manifest passed 15/15 on v1.3.0-pre-alpha. That Theia↔Hyperion
manifest parity is separate from Cycles reference comparisons: Cycles references must be rendered
with **Blender 5.4 Alpha or newer** (never 5.3 or earlier), and the post-bump/terminator Cycles
re-sweep (`hyp4`) has **not** been run since the v1.2.3 transport changes, so pre-v1.2.3 Cycles
numbers are historical only (`PLAN.md`).

To check a change for Vulkan validation and log warnings, run Harmonia's
`Harmonia/tools/check_vulkan_validation.py`. Its default gate is **60 runs** (15 manifest scenes
× 2 renderers × plain and `--glare`), with validation layers on; it fails on any Vulkan validation
message and on app-level `][WARNING`/`][ERROR` tags (60/60 clean on v1.3.0-pre-alpha).

### Light-path AOV

With `--output <stem>.exr` and `--aov` (off by default), the capture also writes `<stem>_aov.exr`:
one multilayer EXR with 27 float RGB channels — `Combined` (the raw beauty) plus eight Cycles-style
buckets (`DiffDir`, `DiffInd`, `GlossDir`, `GlossInd`, `TransDir`, `TransInd`, `Env`, `Emit`). The
primary `<stem>.exr` is unchanged and the estimator is bit-identical with AOV on or off (gated by
`AovLightPass_*` in Harmonia). The buckets are albedo-inclusive and sum to `Combined` per pixel:

- Pass weights are per-channel `float3` ratios `wD` and `wG` from `evalBSDFPassWeights` (masked
  `evalBSDF` ratios in `Harmonia/shaders/bsdf.slang`), carried from the depth-0 continuation; the
  transmission share is `wT = 1 - wD - wG` (`Harmonia/shaders/aov_types.slang`).
- NEE contributions at `depth == 0` split into `direct` with that direction's weights; deeper NEE
  splits into `indirect` with the carried path weights (`aovAccumNeeContribution`).
- Light-source hits (analytic rect panels, emissive surfaces, environment tails reached by
  continuation rays) follow Cycles' light-pass rule (`aovAccumLightHitW` / `aovAccumEmissionW`):
  **direct when no surface intervenes** between the camera-visible surface and the light (`depth <= 1`
  at the hit), `indirect` otherwise. Camera-ray misses to the sky go to `environment` and camera-ray
  emitter/panel hits to `emit`.

Full semantics and scope boundaries: Harmonia's
[LIGHT_PATH_AOV_DESIGN.md](https://github.com/McNopper/Harmonia/blob/main/LIGHT_PATH_AOV_DESIGN.md).

### Sequence capture of an animated scene

`--sequence-frames <N>` together with `--output` renders N animation frames to disk.

| Setting | Effect |
|---------|--------|
| `--sequence-frames <N>` | Output frame k shows the scene at animation frame k (time k / frame rate; the rate comes from the scene's animation clock, 30 per second by default). Each output frame is an independent accumulation of all `--spp` samples at that time. The files are written as `<stem>_0000.exr`, `<stem>_0000.png`, `<stem>_0001.exr`, and so on. |
| `--frame <k>` | Starts the animation at frame k; output frame j shows animation frame k + j. |
| `--capture-every-ms <ms>`, `--start-seconds <s>` | Samples the animation time every ms milliseconds, starting at s seconds, instead of the frame grid. `--capture-every-ms` requires `--sequence-frames`. |
| `--shutter <f>`, `--time-samples <n>` | Motion blur. `--shutter` is the fraction of the frame interval during which the shutter is open and `--time-samples` the number of times inside it that are rendered. Each of the `--spp` samples of an output frame is placed in one of n equal parts of the open shutter, at a jittered position, so the accumulated image is the integral over the exposure. `--spp` must be at least n. |

`Harmonia/tools/frames_to_video.py` encodes such a sequence into an H.264 video.

A shuttered Hyperion frame is the exact mean of its samples, so it is the reference image for
motion blur. It is compared with a Theia frame rendered with the same flags and the same
`--rng-seed`, because the jittered position of each time sample depends on the seed. The Aether
scene `motion_blur` is made for this comparison: at 320×240 with 512 samples, a shuttered frame
against a shuttered Theia frame passes the parity limits (SSIM 0.82, luminance-histogram
correlation 0.81), and a sharp frame against a shuttered one does not.

---

## Scenes

Scenes are TOML files parsed by Aether: a `<name>.scene.toml` references OpenPBR material
libraries (`<name>.materials.toml`), OBJ geometry and presets for the camera, render settings and
tone mapper. The format is documented in the
[Aether README](https://github.com/McNopper/Aether/blob/main/README.md#file-format-reference).
The following points matter for every Hyperion scene:

| Point | Detail |
|-------|--------|
| Camera placement is mandatory | The `[camera]` table needs a translation and a rotation, inline or through a camera preset that carries both. The shared scene loader rejects a scene without them and names the missing part; there is no default view. A preset that only sets the field of view and `ev100` does not satisfy the requirement. |
| Sample count and depth | `[render]` `samples_per_pixel` and `max_depth`, inline or through a render preset, are the defaults for `--spp` and `--depth`. |
| Environment lighting | `[render]` `environment_map` names an equirectangular OpenEXR panorama; `environment_unit_nits` scales it (cd/m² per EXR unit). `environment_rotation` is a normalized xyzw map-local-to-world rotation: lookup/PDF directions use its inverse and CDF-sampled directions use it directly. |
| Working color space | `[render]` `working_color_space` selects the scene-referred space: `lin_rec2020_scene` (default), `lin_rec709_scene` or `lin_ap1_scene` (ACEScg). Assets are converted on load. |
| Geometry | OBJ files contribute geometry only; materials are assigned in the scene file. |
| Matte holdouts | `matte = true` on an instance/node makes opaque geometry black to primary camera rays while retaining secondary and shadow visibility. Partial opacity is rejected. |
| OBJ winding | Faces must be wound outward (counter-clockwise seen from outside). Emissive-triangle normals derive from the winding, and back-facing emitters are skipped by NEE, so an inward-wound object renders black. |
| Assets directory | Hyperion reads scenes from the `Aether/assets/` directory, whose path is compiled into the executable as `HYPERION_ASSETS_DIR`. |

The assets directory is the Aether checkout that CMake resolved: by default the `FetchContent`
clone under `build/_deps/aether-src/`, otherwise the directory given to
`FETCHCONTENT_SOURCE_DIR_AETHER`. Editing a scene in a different Aether working tree has no
effect on a render until that tree is the one the build uses. The symptom is two "different"
renders that are byte-identical.

### Color and output

Rendering is scene-referred: every value in the HDR target is linear radiance in the working
color space, which the scene's `[render] working_color_space` selects. Tone mapping and the
display output are shared Harmonia stages, and their lists live in Harmonia's README
([What the loader does](https://github.com/McNopper/Harmonia/blob/main/README.md#what-the-loader-does),
[Scope](https://github.com/McNopper/Harmonia/blob/main/README.md#scope)): the `[tonemap]` table's
`tonemapper` takes `aces` (the default, the Stephen Hill fit), `agx`, `reinhard`, `hable` or
`aces_1_0_sdr_video`, and the window's display output is negotiated with the swapchain among SDR,
Display P3, scRGB, HDR10 (PQ) and HLG. `aces_1_0_sdr_video` is evaluated by the CPU image writer
only (`ImageCapture::savePng`, the fallback of a capture without the tone-mapper stage); the GPU
tone mapper of the window and of a normal capture applies the `aces` fit to it. A capture's PNG
is always SDR.

| Output | Content |
|--------|---------|
| EXR | The scene-referred, accumulated frame, not tone-mapped, tagged with the working color space. This is the file for every comparison. |
| PNG | The same frame after the GPU tone mapper that the interactive window uses. |

---

## Test scenes

Scenes live in the `Aether/assets/` directory. A bare scene name selects `<name>.scene.toml`.

| Group | Scenes | Render preset | Use |
|-------|--------|---------------|-----|
| Cornell box | `cornell_classic` (the default scene), `cornell_spheres`, `cornell_suzanne`, `cornell_textured_cube`, `cornell_empty`, `cornell_classic_rec709` | 64 samples per pixel, 8 bounces, direct light only | Quick iteration. `cornell_classic_rec709` renders `cornell_classic` in the Rec.709 working color space. |
| Material fixtures | `openpbr_metals`, `openpbr_dielectrics`, `openpbr_coat`, `openpbr_fuzz`, `openpbr_specular`, `openpbr_organics`, `openpbr_thinfilm`, `openpbr_advanced`; `shaderball_base`, `shaderball_metal`, `shaderball_coat`, `shaderball_fuzz`, `shaderball_specular`, `shaderball_opacity`, `shaderball_subsurface`, `shaderball_thinfilm`, `shaderball_transmission`, `shaderball_emission`, `shaderball_checker` | 64 to 256 samples per pixel, image-based lighting | One material feature each. `shaderball_checker` shows the same opacity mask with and without an opacity micromap. |
| Showcases | `shader_ball`, `dragon_teapot`, `bunny_shaderball`, `camera_suzanne`, `ABeautifulGame` | 256 samples per pixel, 12 or 16 bounces | `ABeautifulGame` is by far the most expensive scene; use it for gallery renders only, not for iteration. |
| Animation | `camera_orbit`, `camera_static`, `skinned`, `skinned_pose`, `skinned_dqs`, `skinned_orbit` | | A camera bound to an animated node, a camera bound to a static node, linear-blend and dual-quaternion skinning, morph targets. |

---

## Conventions

- The estimator stays unbiased. No clamp, special case or scene-specific behavior in the render
  path; the display path may filter, the captured image may not.
- The shared accumulation pass is the only owner of the frame history. A shader writes the
  current dispatch only.
- Defects are fixed in the code that owns them. A tolerance is never loosened to make a test
  pass, and a defect of a shared stage is fixed in Harmonia, not worked around here.
- Code shared by both renderers belongs in Harmonia. Hyperion never depends on Theia; an include
  of a `theia/` path is an architecture violation.
- Builds are warning-clean: a compiler warning fails the build (`/W4 /WX` with clang-cl,
  `-Wall -Wextra -Werror -Wpedantic` with Clang and GCC). Validation layers
  (`VK_LAYER_KHRONOS_validation`) stay on for every test, capture and gate; a Vulkan validation
  message (VUID) is a defect.
- Vulkan usage is GPU-driven and cross-vendor: the latest stable Vulkan with core and `KHR`/`EXT`
  extensions only, no `VK_NV_*`, `VK_AMD_*` or `VK_INTEL_*` extension, and no fallback path
  around a missing capability.
- The working color space is scene-referred and linear; the scene selects it
  ([Color and output](#color-and-output)).
- One GPU job at a time: renders, gallery generation and comparison runs do not overlap, and
  test suites of different repositories are not run concurrently.
- Changes are committed in the repository they belong to and are pushed only on request. The
  release order follows the dependency direction: slang-math, Aether, Harmonia, then Hyperion
  and Theia; the Harmonia and Aether `FetchContent` `GIT_TAG` pins and project version move in
  the release commit. Tags are annotated and pushed with their commits. GitHub Releases are
  published as prereleases only after hosted `Build` CI passes on both `windows-latest` and
  `ubuntu-26.04` on the exact release commit (`.github/workflows/build.yml` triggers on pushes
  to `main`, not on tags). Pushed tags and local tags match (`git ls-remote --tags origin`
  equals `git tag -l`).

---

## Dependencies

| Library | Purpose |
|---------|---------|
| [Aether](https://github.com/McNopper/Aether) | Scene and material file formats (`.scene.toml`, `.materials.toml`, OBJ) and the assets; CPU data without GPU dependencies |
| [Harmonia](https://github.com/McNopper/Harmonia) | Shared Vulkan foundation: application host, device and presentation, color management, tone mapping, accumulation, shared shaders and estimators |
| [Vulkan SDK](https://vulkan.lunarg.com/) | Ray-tracing API, Slang compiler, SDL3, volk, VMA |
| [slang-math](https://github.com/McNopper/slang-math) | Header-only math library, pulled transitively through Harmonia |
| [OpenImageIO](https://openimageio.readthedocs.io/) | Image I/O: PNG and JPEG load, EXR load and save with chromaticities (via Harmonia; stb and OpenEXR come with it) |
| [Slang](https://shader-slang.com/) | Shader language |
| [Google Test](https://github.com/google/googletest) | Testing |

The `version` in `vcpkg.json` is the manifest's own version, not the project version; it is
not kept in step with `project(... VERSION)`.

---

## References

The references of the shared BSDF, the volumetric walk, the color management and the denoiser
are in [Harmonia's README](https://github.com/McNopper/Harmonia/blob/main/README.md#references).
Below are the references specific to the path tracer.

| Resource | Relevance |
|----------|-----------|
| [Physically Based Rendering: From Theory To Implementation, 4th ed.](https://www.pbrt.org/) (Pharr, Jakob, Humphreys) | MIS balance heuristic (§13.4.3), area light NEE (§12.4), environment importance sampling with a separable CDF (§12.5) |
| [Shirley, Wang & Zimmerman — Monte Carlo Techniques for Direct Lighting Calculations (J. Graphics Tools 1(1), 1996)](https://doi.org/10.1080/10867651.1996.10487479) | Uniform area sampling of triangles with square-root folded barycentric coordinates; conversion between area and solid-angle density |
| [Zeltner, Georgiev & Jakob — Specular Manifold Sampling (SIGGRAPH 2020)](https://doi.org/10.1145/3386569.3392408) | Specular manifold sampling and its reciprocal-probability estimate |
| [Hong et al. — Partitioned SMS and ReSTIR (SIGGRAPH Asia 2025)](https://doi.org/10.1145/3757377.3763927) | Trust regions in primary space and priors for manifold sampling |
| [Vulkan Specification 1.4](https://registry.khronos.org/vulkan/specs/latest/html/) | `VK_KHR_ray_tracing_pipeline`, `VK_KHR_acceleration_structure`, descriptor indexing, `VK_KHR_ray_tracing_maintenance1` |
| [Slang Shading Language](https://shader-slang.com/) | `[raypayload]` attribute, `TraceRay`, Vulkan binding attributes |
| [Wavefront OBJ](http://paulbourke.net/dataformats/obj/) | Geometry-only OBJ import; material directives are ignored |
| [OpenPBR Surface Specification 1.1.2](https://academysoftwarefoundation.github.io/OpenPBR/) | Material model and parameter naming |
