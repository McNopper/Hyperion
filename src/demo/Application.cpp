#include "demo/Application.hpp"

#include <aether/format/SceneAnimator.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <slang-math/slang-math.hpp>
#include <utility>

#include "harmonia/core/Barrier.hpp"
#include "harmonia/core/Logger.hpp"
#include "harmonia/renderer/CameraAssembly.hpp"
#include "harmonia/vulkan_init/DeviceFault.hpp"
#include "hyperion/ShaderPaths.hpp"

namespace {

// Cross-renderer camera contract (owner ruling 2026-11-20, Theia/PLAN "CAMERA
// PRESENCE CONTRACT"): every scene must carry a camera placement, enforced once in
// Harmonia's SceneLoader. The private Cornell fallbacks that used to live here
// (kCornellCamPos / kCornellCamTarget / kCornellFocusDist) are DELETED - a
// camera-less scene fails the load instead of rendering a silent default view.

[[nodiscard]] std::filesystem::path resolveShaderDir(std::filesystem::path shaderDir) {
    // Explicit user path takes priority only if it actually exists.
    if (!shaderDir.empty() && std::filesystem::exists(shaderDir)) {
        harmonia::core::Logger::info("Using shader dir (user-specified): {}", shaderDir.string());
        return shaderDir;
    }
    // Prefer the compile-time output dir (build/shaders) over any source-tree
    // "shaders/" that lacks .spv files.
#ifdef HYPERION_SHADER_DIR
    std::filesystem::path builtDir = HYPERION_SHADER_DIR;
    if (std::filesystem::exists(builtDir)) {
        harmonia::core::Logger::info("Using shader dir (built): {}", builtDir.string());
        return builtDir;
    }
#endif
    harmonia::core::Logger::error("No shader directory found (tried '{}' and HYPERION_SHADER_DIR)", shaderDir.string());
    return shaderDir;
}

} // namespace

int hyperion::Application::run(Config&& config, DemoConfig&& demoConfig) {
    m_demoConfig = std::move(demoConfig);
    return harmonia::app::App::run(std::move(config));
}

bool hyperion::Application::onInitialize() {
    m_positionFetchSupported = deviceContext().positionFetchSupported;
    harmonia::core::Logger::info("VK_KHR_ray_tracing_position_fetch: {}",
                                 m_positionFetchSupported ? "enabled" : "disabled");
    harmonia::core::Logger::info("VK_EXT_ray_tracing_invocation_reorder: {}",
                                 deviceContext().serSupported ? "enabled" : "disabled");
    harmonia::core::Logger::info("VK_KHR_ray_tracing_maintenance1 (indirect RT2): required");

    m_shaderDir = resolveShaderDir(m_demoConfig.shaderDir);
    harmonia::renderer::Pipeline::ShaderPaths shaderPaths = hyperion::makeHyperionShaderPaths(m_shaderDir);
    if (m_positionFetchSupported) {
        const std::filesystem::path closestHitPath = m_shaderDir / "closesthit_pf.spv";
        shaderPaths.closesthitTriangle = closestHitPath;
        shaderPaths.closesthitSphere = closestHitPath;
    }
    // RT pipeline recursion depth is a limit on the shader's TraceRay NESTING, not the
    // path bounce budget — the two are unrelated. Hyperion nests exactly two deep:
    // raygen -> TraceRay -> closesthit, and closesthit -> TraceRay (shadow) ->
    // anyhit/shadowMiss, where RAY_FLAG_SKIP_CLOSEST_HIT_SHADER stops that shadow ray
    // from recursing further. The depth is therefore a constant 2 for any maxDepth.
    //
    // Passing m_demoConfig.maxDepth here conflated the two concepts and only worked by
    // accident: onInitialize() runs before applySceneOverrides(), so the pipeline was
    // always built with the pre-override default (8). Had the scene override landed
    // first, a max_depth=1 scene would have declared a recursion limit of 1 and broken
    // every NEE shadow ray.
    constexpr std::uint32_t kRayRecursionDepth = 2;
    auto pipeline =
        harmonia::renderer::Pipeline::create(deviceContext(), descriptors(), shaderPaths, kRayRecursionDepth);
    if (!pipeline) {
        harmonia::core::Logger::error("harmonia::renderer::Pipeline creation failed: VkResult {}",
                                      static_cast<int>(pipeline.error()));
        return false;
    }
    m_pipeline = std::move(*pipeline);

    auto sbt =
        hyperion::ShaderBindingTable::create(deviceContext(), m_pipeline, context().physicalDeviceInfo().rtProps);
    if (!sbt) {
        harmonia::core::Logger::error("SBT creation failed: VkResult {}", static_cast<int>(sbt.error()));
        return false;
    }
    m_sbt = std::move(*sbt);

    // Progressive accumulation in the interactive window so the live preview
    // converges to the SAME image the offscreen capture path produces. Without
    // this the window shows raw single-frame path-tracer samples (and skips the
    // denoiser temporal history), which would not match the accumulated, history-
    // denoised offscreen render. The camera is static in the demo, so no
    // resetAccumulation() wiring is required; the offscreen path accumulates
    // regardless of this flag.
    setInteractiveAccumulation(true);

    return createGBuffers(swapchain().extent());
}

bool hyperion::Application::createGBuffers(VkExtent2D extent) {
    auto gNormal = harmonia::core::Image::create(deviceContext(),
                                                 extent,
                                                 VK_FORMAT_R16G16B16A16_SFLOAT,
                                                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                 VK_IMAGE_ASPECT_COLOR_BIT,
                                                 "demo.gNormal");
    if (!gNormal) {
        harmonia::core::Logger::error("G-buffer normal creation failed: VkResult {}",
                                      static_cast<int>(gNormal.error()));
        return false;
    }
    m_gNormal = std::move(*gNormal);

    auto gDepth = harmonia::core::Image::create(deviceContext(),
                                                extent,
                                                VK_FORMAT_R32_SFLOAT,
                                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                VK_IMAGE_ASPECT_COLOR_BIT,
                                                "demo.gDepth");
    if (!gDepth) {
        harmonia::core::Logger::error("G-buffer depth creation failed: VkResult {}", static_cast<int>(gDepth.error()));
        return false;
    }
    m_gDepth = std::move(*gDepth);

    m_targetsFirstUse = true;
    return true;
}

void hyperion::Application::onSceneUnload() {
    // ANI4+ANI5: the pass's descriptors bind the previous scene's buffers.
    m_deformPass.reset();
    m_scene = {};
    m_pathTracer = {};
}

bool hyperion::Application::onSceneLoaded(const harmonia::scene::SceneLoader::SceneConfig& sceneConfig) {
    applySceneOverrides(sceneConfig);
    const auto capturePlan = samplingPlan(m_demoConfig.spp, true, photonBatch());
    if (capturePlan.frameCount == 0U) {
        harmonia::core::Logger::error("Photon camera batch must divide and not exceed the exact --spp budget");
        return false;
    }
    if (!config().outputFile.empty() && capturePlan.frameCount > 1U && !config().stages.accumulation) {
        harmonia::core::Logger::error("Hyperion multi-sample captures require the accumulation stage");
        return false;
    }
    const float envLuminance = sceneConfig.envUnitNits.value_or(1.0f);
    // ANI8 camera-from-node: remember the scripted node; placement itself runs
    // in record()'s per-tick block (never-placed sentinel fires on frame 0).
    m_cameraNodeId = sceneConfig.cameraNodeId;
    m_cameraTick = ~std::uint64_t{0};
    if (!buildCamera(sceneConfig)) {
        return false;
    }

    if (const VkResult result = m_scene.build(deviceContext(), commandPool()); result != VK_SUCCESS) {
        harmonia::core::Logger::error("hyperion::Scene build failed: VkResult {}", static_cast<int>(result));
        return false;
    }
    if (m_demoConfig.photonEnabled &&
        (m_scene.hasAnimation() || m_scene.hasSkins() || m_scene.hasMorphs() || config().sequenceFrames != 0U)) {
        harmonia::core::Logger::error("Progressive volume photons currently require a static, single-epoch capture");
        return false;
    }
    harmonia::core::Logger::info("hyperion::Scene built (BLAS+TLAS)");

    // ANI4+ANI5 renderer half: the shared GPU deformation pass (skinned or
    // morphed scenes only; the rest/active vertex + deformation buffers must
    // exist by now).
    if (m_scene.hasSkins() || m_scene.hasMorphs()) {
        auto deformPass =
            harmonia::scene::DeformPass::create(deviceContext(),
                                                m_scene,
                                                m_scene.vertexRestBuffer(),
                                                m_scene.vertexBuffer(),
                                                std::filesystem::path(HARMONIA_SHADER_DIR) / "deform.comp.spv");
        if (!deformPass) {
            harmonia::core::Logger::error("DeformPass creation failed: VkResult {}",
                                          static_cast<std::int32_t>(deformPass.error()));
            return false;
        }
        m_deformPass = std::move(*deformPass);
    } else {
        m_deformPass.reset();
    }
    if (const VkResult result = setupSceneDescriptors(); result != VK_SUCCESS) {
        harmonia::core::Logger::error("Descriptor update failed: VkResult {}", static_cast<int>(result));
        return false;
    }
    harmonia::core::Logger::info("harmonia::renderer::Descriptors updated");

    const auto& probe = iblProbe();
    const bool hasIbl = probe.has_value() && probe->isValid();
    const auto samples = samplingPlan(m_demoConfig.spp, !config().outputFile.empty(), photonBatch());
    harmonia::core::Logger::info("Sampling plan: {} frame(s), {} sample(s)/dispatch (requested spp {})",
                                 samples.frameCount,
                                 samples.samplesPerDispatch,
                                 m_demoConfig.spp);
    if (!m_demoConfig.smsEnabled) {
        harmonia::core::Logger::info("SMS mode off — ordinary path-traced reference (no SMS work or priors)");
    }
    auto tracer = hyperion::PathTracer::create(
        deviceContext(),
        swapchain().extent(),
        m_pipeline,
        m_sbt,
        descriptors(),
        hyperion::PathTracer::Config{.samplesPerPixel = samples.samplesPerDispatch,
                                     .maxDepth = m_demoConfig.maxDepth,
                                     .rngSeed = config().rngSeed,
                                     .smsEnabled = m_demoConfig.smsEnabled,
                                     .smsVolumeEnabled = m_demoConfig.smsVolumeEnabled,
                                     .aovEnabled = config().aov,
                                     .envLuminance = envLuminance,
                                     .environmentRotation = sceneConfig.environmentRotation,
                                     .hasEnvMap = hasIbl ? 1u : 0u,
                                     .envImportanceWidth = (probe && hasIbl) ? probe->cdfWidth() : 0u,
                                     .envImportanceHeight = (probe && hasIbl) ? probe->cdfHeight() : 0u,
                                     .tonemapper = static_cast<harmonia::Tonemapper>(tonemapper()),
                                     .workingColorSpace = workingColorSpace(),
                                     .serEnabled = deviceContext().serSupported,
                                     .hazeDensity = sceneConfig.hazeDensity.value_or(0.0f),
                                     .hazeHeight = sceneConfig.hazeHeight.value_or(0.0f),
                                     .photonEmissionCount = m_demoConfig.photonEnabled ? m_demoConfig.photonCount : 0U,
                                     .photonRadiusScale = m_demoConfig.photonRadiusScale,
                                     .photonRadiusExponent = m_demoConfig.photonRadiusExponent,
                                     .photonProgressStride = m_demoConfig.photonEnabled && !config().outputFile.empty()
                                                                 ? samples.samplesPerDispatch
                                                                 : 1U,
                                     .photonCameraScatterTarget = m_demoConfig.photonCameraScatterTarget,
                                     .photonCapacity = m_demoConfig.photonCapacity},
        m_shaderDir,
        &context().physicalDeviceInfo().rtProps);
    if (!tracer) {
        harmonia::core::Logger::error("hyperion::PathTracer creation failed: VkResult {}",
                                      static_cast<int>(tracer.error()));
        return false;
    }
    m_pathTracer = std::move(*tracer);
    harmonia::core::Logger::info("hyperion::PathTracer created");

    m_targetsFirstUse = true;
    return true;
}

void hyperion::Application::applySceneOverrides(const harmonia::scene::SceneLoader::SceneConfig& config) {
    if (config.spp && !m_demoConfig.sppExplicit) {
        m_demoConfig.spp = *config.spp;
    }
    if (config.maxDepth && !m_demoConfig.maxDepthExplicit) {
        m_demoConfig.maxDepth = *config.maxDepth;
    }
}

bool hyperion::Application::buildCamera(const harmonia::scene::SceneLoader::SceneConfig& config) {
    const auto params = harmonia::renderer::CameraAssembly::fromSceneConfig(
        config, static_cast<float>(swapchain().extent().width) / static_cast<float>(swapchain().extent().height));
    if (!params) {
        harmonia::core::Logger::error("Scene camera assembly failed: missing camera placement");
        return false;
    }
    m_camera = harmonia::renderer::Camera(*params);
    return true;
}

void hyperion::Application::placeBoundCamera() {
    if (!m_cameraNodeId || m_scene.attachedScene() == nullptr) {
        return;
    }
    const auto pose = aether::SceneAnimator::cameraPoseFromEvaluated(*m_scene.evaluatedScene());
    if (!pose) {
        return; // hand-built scene without a placement - keep the current view
    }
    m_camera = harmonia::renderer::Camera(harmonia::renderer::CameraAssembly::fromPose(m_camera.params(), *pose));
}

VkResult hyperion::Application::setupSceneDescriptors() {
    return descriptors().updateSceneSet(deviceContext(),
                                        m_scene.instanceBuffer(),
                                        m_scene.materialBuffer(),
                                        m_scene.vertexBuffer(),
                                        m_scene.indexBuffer(),
                                        m_scene.lightBuffer(),
                                        m_scene.emissiveTriangleBuffer(),
                                        m_scene.emissiveCdfBuffer(),
                                        m_scene.textures(),
                                        m_scene.textureMetadataBuffer());
}

void hyperion::Application::record(VkCommandBuffer cmd, const harmonia::app::RenderTarget& target) noexcept {
    static_cast<void>(target);
    if (m_targetsFirstUse) {
        transitionTargetsOnFirstUse(cmd);
    }

    // PERF3 (ANI2 seam): drive the shared TLAS update for animated scenes.
    // Deterministic tick clock (Aether ANI2): seconds = tick / fps - the same
    // logical frame always renders the same scene state. The tick is
    // animationFrameIndex(): the raw frame index normally, PINNED to the output
    // frame during ANI7 sequence renders, so every accumulation sample of output
    // frame k renders the same scene state. The update refits in place (periodic
    // full rebuild) via the shared harmonia::scene_rt policy; a changed tick
    // invalidates the accumulation history (resetAccumulation) - in a sequence
    // render exactly once per output frame; in the classic paths once per frame
    // as before (the index changes every frame there).
    // ANI4 renderer half: skin-carrying scenes enter the same tick block (a
    // skin-only scene has no tracks but its POSE changes with the tick): the
    // deformation runs after the stamp and before the TLAS update.
    // ONE animation system (ANI7/ANI8): a single clock (seconds + change key)
    // drives EVERY animation consumer - scene stamping, deformation, TLAS
    // refit and the scripted camera - so they can never disagree (interval
    // captures sample time between integer ticks). Both guards below read the
    // SAME clock key; the camera keeps its own guard purely for reset
    // semantics: a camera bound to a STATIC node on a static scene must not
    // trip the animation block's accumulation reset (offline would never
    // converge) - that case re-places the camera idempotently instead.
    const harmonia::app::App::AnimationClock clock = animationClock(m_scene.animationFps());
    const bool cameraTick = m_cameraNodeId && clock.key != m_cameraTick;
    if (cameraTick && !m_scene.hasAnimation()) {
        m_cameraTick = clock.key;
        placeBoundCamera(); // a static placement never evaluates the scene
    }
    if (m_scene.hasAnimation() || m_scene.hasSkins() || m_scene.hasMorphs()) {
        if (clock.key != m_lastAnimationTick) {
            m_lastAnimationTick = clock.key;
            const float seconds = static_cast<float>(clock.seconds);
            if (m_scene.hasAnimation()) {
                m_scene.setAnimationTime(seconds);
                if (cameraTick) {
                    m_cameraTick = clock.key;
                    placeBoundCamera(); // reads the same evaluated scene; no second evaluation
                }
            }
            if (m_deformPass.has_value()) {
                if (const VkResult deformResult = m_deformPass->execute(deviceContext(),
                                                                        commandPool(),
                                                                        m_scene,
                                                                        seconds,
                                                                        m_scene.vertexRestBuffer(),
                                                                        m_scene.vertexBuffer(),
                                                                        m_scene.meshSceneVertexOffsets());
                    deformResult != VK_SUCCESS) {
                    latchRecordError("vertex_deform", deformResult);
                }
            }
            if (const VkResult r = m_scene.updateTlas(deviceContext(), commandPool()); r != VK_SUCCESS) {
                latchRecordError("tlas_update", r);
            }
            // A sequence capture restarts accumulation once per output frame
            // (in AppOffscreen) and owns that restart: with a shutter the time
            // changes once per time-sample stratum (consecutive samples share
            // one instant via timeSampleOfFrame), and all accumulate.
            if (!sequenceCaptureActive()) {
                resetAccumulation();
            }
            if (!config().outputFile.empty() && config().sequenceFrames == 0U && !m_animatedCaptureWarned) {
                m_animatedCaptureWarned = true;
                harmonia::core::Logger::warn(
                    "animated scene captured with --output but no --sequence-frames: accumulation restarts every "
                    "sample, so the capture is a single-sample last-tick image - use --sequence-frames <N> for "
                    "per-frame EXR/PNG output (ANI7)");
            }
        }
    }

    if (const VkResult r = m_pathTracer.render(cmd, m_scene, m_camera, hdrImage(), m_gNormal, m_gDepth, frameIndex());
        r != VK_SUCCESS) {
        latchRecordError("path_tracer_render", r);
    }
}

void hyperion::Application::latchRecordError(std::string_view operation, VkResult result) noexcept {
    harmonia::core::Logger::error(
        "hyperion::Application: {} failed: VkResult {} - failing the frame; no later frame is "
        "recorded against this state",
        operation,
        static_cast<std::int32_t>(result));
    if (m_recordError.latch(operation, result) && result == VK_ERROR_DEVICE_LOST) {
        harmonia::vulkan_init::reportDeviceFault(deviceContext());
    }
}

void hyperion::Application::transitionTargetsOnFirstUse(VkCommandBuffer cmd) noexcept {
    // The host hands the HDR target over with undefined contents; the
    // renderer owns its layout — bring everything to GENERAL once.
    const std::array barriers{
        harmonia::core::imageBarrier(hdrImage().handle(),
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL,
                                     VK_PIPELINE_STAGE_2_NONE,
                                     0,
                                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                     VK_ACCESS_2_SHADER_WRITE_BIT),
        harmonia::core::imageBarrier(m_gNormal.handle(),
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL,
                                     VK_PIPELINE_STAGE_2_NONE,
                                     0,
                                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                     VK_ACCESS_2_SHADER_WRITE_BIT),
        harmonia::core::imageBarrier(m_gDepth.handle(),
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL,
                                     VK_PIPELINE_STAGE_2_NONE,
                                     0,
                                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                     VK_ACCESS_2_SHADER_WRITE_BIT),
    };
    harmonia::core::pipelineBarrier(cmd, barriers);
    m_targetsFirstUse = false;
}

bool hyperion::Application::onResize(VkExtent2D extent) noexcept {
    // False stops the run (exit code 1): the path tracer would otherwise trace against
    // G-buffers of the previous extent.
    if (!createGBuffers(extent)) {
        return false;
    }
    m_camera.setAspect(static_cast<float>(extent.width) / static_cast<float>(extent.height));
    m_pathTracer.onResize(extent);
    return true;
}

bool hyperion::Application::onEvent(const SDL_Event& event) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_S) {
        static_cast<void>(saveExr(std::format("hyperion_{:06}.exr", frameIndex())));
        return true;
    }
    return false;
}
