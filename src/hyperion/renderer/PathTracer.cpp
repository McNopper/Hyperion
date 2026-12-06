#include "hyperion/renderer/PathTracer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <slang-math/slang-math.hpp>
#include <string>

#include "harmonia/core/Logger.hpp"
#include "harmonia/core/PipelineBinaryCache.hpp"
#include "harmonia/core/ShaderModule.hpp"
#include "harmonia/renderer/Descriptors.hpp"
#include "harmonia/renderer/Pipeline.hpp"
#include "harmonia/vulkan_init/PhysicalDevice.hpp"
#include "hyperion/renderer/ShaderBindingTable.hpp"
#include "hyperion/scene/Scene.hpp"
namespace hyperion {

static_assert(sizeof(harmonia::PushConstants) <= harmonia::vulkan_init::kRequiredPushConstantsSize);
static_assert(sizeof(hyperion::FramePushConstants) == 216);

namespace {
struct PhotonStatusUpload {
    std::array<std::uint32_t, 4> counters{};
    sm::float4 boundsCenterRadius{};
    std::uint32_t pendingPaths = 0;
    std::uint32_t sourceMediumFailures = 0;
    sm::uint2 _pad{};
    std::uint32_t frameStatus = 0;
    std::uint32_t error = 0;
    sm::uint2 _pad2{};
};
static_assert(sizeof(PhotonStatusUpload) == 64);

struct PhotonFrameCompletion {
    std::uint32_t status = 0;
    std::uint32_t error = 0;
};
static_assert(sizeof(PhotonFrameCompletion) == 8);

enum class PhotonFrameStatus : std::uint32_t {
    Pending = 0,
    Complete = 1,
    Failed = 2,
};

bool validPhotonCapacity(std::uint32_t count, std::uint32_t capacity) noexcept {
    return capacity != 0U && (capacity & (capacity - 1U)) == 0U && count <= capacity;
}

struct PhotonPathStateUpload {
    sm::float3 throughput{};
    std::uint32_t depth = 0U;
    sm::float3 origin{};
    std::uint32_t active = 0U;
    sm::float3 direction{};
    std::uint32_t passedThrough = 0U;
    std::array<std::uint32_t, 3> seed{};
    std::uint32_t eventIndex = 0U;
    sm::float3 mediumSigmaT{};
    std::uint32_t insideMedium = 0U;
    sm::float3 mediumAlbedo{};
    float mediumG = 0.0F;
    float mediumEta = 0.0F;
    std::array<std::uint32_t, 3> pad{};
};
static_assert(sizeof(PhotonPathStateUpload) == 112);

void bufferBarrier(VkCommandBuffer cmd,
                   VkBuffer buffer,
                   VkPipelineStageFlags2 srcStage,
                   VkAccessFlags2 srcAccess,
                   VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess) noexcept {
    const VkBufferMemoryBarrier2 barrier{.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                                         .pNext = nullptr,
                                         .srcStageMask = srcStage,
                                         .srcAccessMask = srcAccess,
                                         .dstStageMask = dstStage,
                                         .dstAccessMask = dstAccess,
                                         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                         .buffer = buffer,
                                         .offset = 0,
                                         .size = VK_WHOLE_SIZE};
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .pNext = nullptr,
                                      .dependencyFlags = 0,
                                      .memoryBarrierCount = 0,
                                      .pMemoryBarriers = nullptr,
                                      .bufferMemoryBarrierCount = 1,
                                      .pBufferMemoryBarriers = &barrier,
                                      .imageMemoryBarrierCount = 0,
                                      .pImageMemoryBarriers = nullptr};
    vkCmdPipelineBarrier2(cmd, &dependency);
}

std::expected<harmonia::core::UniquePipeline, VkResult> createComputePipeline(const harmonia::DeviceContext& ctx,
                                                                              VkPipelineLayout layout,
                                                                              const std::filesystem::path& path,
                                                                              const char* debugName) {
    auto rawModule = harmonia::core::createShaderModule(ctx.device, path);
    if (!rawModule)
        return std::unexpected(rawModule.error());
    const harmonia::core::UniqueShaderModule module{ctx.device, *rawModule};
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = 0,
                                           .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = *rawModule,
                                                     .pName = "main",
                                                     .pSpecializationInfo = nullptr},
                                           .layout = layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = -1};
    auto pipeline = harmonia::core::PipelineBinaryCache::computePipeline(ctx, info, debugName);
    if (!pipeline)
        return std::unexpected(pipeline.error());
    return harmonia::core::UniquePipeline{ctx.device, *pipeline};
}

struct RtPipelinePackage {
    harmonia::renderer::Pipeline pipeline;
    hyperion::ShaderBindingTable sbt;
};

std::expected<RtPipelinePackage, VkResult>
createRtPackage(const harmonia::DeviceContext& ctx,
                harmonia::renderer::Descriptors& descriptors,
                const harmonia::renderer::Pipeline::ShaderPaths& paths,
                const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& props) {
    auto pipeline = harmonia::renderer::Pipeline::create(ctx, descriptors, paths, 2U);
    if (!pipeline)
        return std::unexpected(pipeline.error());
    auto sbt = hyperion::ShaderBindingTable::create(ctx, *pipeline, props);
    if (!sbt)
        return std::unexpected(sbt.error());
    return RtPipelinePackage{std::move(*pipeline), std::move(*sbt)};
}
} // namespace

// VK_EXT_ray_tracing_invocation_reorder runtime command. Not yet in the SDK volk/headers
// on all toolchains, so load it dynamically and fall back to a no-op if unavailable.
using PFN_vkCmdSetRayTracingInvocationReorderModeEXT =
    void(VKAPI_PTR*)(VkCommandBuffer commandBuffer, VkRayTracingInvocationReorderModeEXT reorderMode);

std::expected<hyperion::PathTracer, VkResult>
hyperion::PathTracer::create(const harmonia::DeviceContext& ctx,
                             VkExtent2D renderExtent,
                             const harmonia::renderer::Pipeline& pipeline,
                             const hyperion::ShaderBindingTable& sbt,
                             harmonia::renderer::Descriptors& descriptors,
                             const Config& config,
                             const std::filesystem::path& shaderDirectory,
                             const VkPhysicalDeviceRayTracingPipelinePropertiesKHR* rtProps) {
    if ((config.smsVolumeEnabled && (!config.smsEnabled || config.photonEmissionCount != 0U)) ||
        !validPhotonCapacity(config.photonEmissionCount, config.photonCapacity) || config.photonProgressStride == 0U ||
        !std::isfinite(config.photonRadiusExponent) || config.photonRadiusExponent <= 0.0F ||
        (config.photonEmissionCount != 0U &&
         (!std::isfinite(config.photonRadiusScale) || config.photonRadiusScale <= 0.0F))) {
        return std::unexpected(VK_ERROR_INITIALIZATION_FAILED);
    }
    auto cameraBuffer =
        harmonia::core::Buffer::create(ctx,
                                       sizeof(harmonia::CameraData),
                                       VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                       "hyperion.camera");
    if (!cameraBuffer) {
        return std::unexpected(cameraBuffer.error());
    }

    harmonia::core::Buffer indirectDispatchBuffer{};
    auto indirectBuf =
        harmonia::core::Buffer::create(ctx,
                                       sizeof(VkTraceRaysIndirectCommand2KHR),
                                       VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                       "hyperion.indirectDispatch");
    if (!indirectBuf) {
        return std::unexpected(indirectBuf.error());
    }
    indirectDispatchBuffer = std::move(*indirectBuf);

    harmonia::core::Buffer photonDispatchBuffer{};
    if (config.photonEmissionCount != 0U) {
        auto photonBuf = harmonia::core::Buffer::create(ctx,
                                                        sizeof(VkTraceRaysIndirectCommand2KHR),
                                                        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                        VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                                        "hyperion.photonIndirectDispatch");
        if (!photonBuf)
            return std::unexpected(photonBuf.error());
        photonDispatchBuffer = std::move(*photonBuf);
    }

    // Light-path AOV buckets (LIGHT_PATH_AOV_DESIGN.md): 8 float3 per pixel, written by raygen
    // when aovEnabled. Host-readable (GPU_TO_CPU) so the capture can read them into the AOV EXR.
    auto aovBuffer = harmonia::core::Buffer::create(ctx,
                                                    VkDeviceSize{renderExtent.width} * renderExtent.height * 8U * 4U *
                                                        sizeof(float),
                                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                    VMA_MEMORY_USAGE_GPU_TO_CPU,
                                                    "hyperion.aovBuckets");
    if (!aovBuffer)
        return std::unexpected(aovBuffer.error());
    if (aovBuffer->mappedData() == nullptr)
        return std::unexpected(VK_ERROR_INITIALIZATION_FAILED);
    // Zero before the first accumulation frame: raygen accumulates (+) across the capture's
    // frames, so the buffer must start clean (single-capture; a sequence re-zeroes per output
    // frame when the AOV gains a reset hook).
    std::memset(aovBuffer->mappedData(), 0,
                static_cast<std::size_t>(VkDeviceSize{renderExtent.width} * renderExtent.height * 8U * 4U *
                                         sizeof(float)));

    hyperion::PathTracer tracer;
    tracer.m_ctx = &ctx;
    tracer.m_rtPipeline = pipeline.rtPipeline();
    tracer.m_pipelineLayout = descriptors.pipelineLayout();
    tracer.m_descriptors = &descriptors; // MOD1: bindSceneSet() replaces set1()
    tracer.m_extent = renderExtent;
    tracer.m_config = config;
    if (rtProps != nullptr) {
        tracer.m_rtProps = *rtProps;
        tracer.m_hasRtProps = true;
    }
    tracer.m_shaderDirectory = shaderDirectory.empty() ? std::filesystem::path(HYPERION_SHADER_DIR) : shaderDirectory;
    tracer.m_cameraBuffer = std::move(*cameraBuffer);
    tracer.m_indirectDispatchBuffer = std::move(indirectDispatchBuffer);
    tracer.m_photonDispatchBuffer = std::move(photonDispatchBuffer);
    tracer.m_aovBuffer = std::move(*aovBuffer);
    tracer.m_raygen = sbt.raygenRegion();
    tracer.m_miss = sbt.missRegion();
    tracer.m_hit = sbt.hitRegion();
    tracer.updateIndirectBuffer();
    if (const auto result = tracer.resetSmsWork(); result != VK_SUCCESS)
        return std::unexpected(result);
    return tracer;
}

VkResult hyperion::PathTracer::render(VkCommandBuffer cmd,
                                      const hyperion::Scene& scene,
                                      const harmonia::renderer::Camera& camera,
                                      const harmonia::core::Image& hdrImage,
                                      const harmonia::core::Image& gNormal,
                                      const harmonia::core::Image& gDepth,
                                      std::uint32_t frameIndex) noexcept {
    if (m_frameError != VK_SUCCESS)
        return m_frameError;
    if (cmd == VK_NULL_HANDLE || scene.tlas() == VK_NULL_HANDLE) {
        m_frameError = VK_ERROR_INITIALIZATION_FAILED;
        return m_frameError;
    }
    m_scene = &scene;
    m_frameIndex = frameIndex;

    if (m_config.photonEmissionCount != 0U && !m_photonReady) {
        m_frameError = resetPhotonWork(scene);
        if (m_frameError != VK_SUCCESS)
            return m_frameError;
    }

    writeFrameDescriptors(cmd, scene, camera, frameIndex, hdrImage, gNormal, gDepth);
    if (m_config.photonEmissionCount != 0U) {
        m_photonFinalized = false;
        m_frameError = recordPhotonTrace(cmd, scene, frameIndex, false);
    } else {
        m_frameError = recordCameraAndSms(cmd, scene, frameIndex);
    }
    m_frameRecorded = m_frameError == VK_SUCCESS;
    return m_frameError;
}

void hyperion::PathTracer::writeFrameDescriptors(VkCommandBuffer cmd,
                                                 const hyperion::Scene& scene,
                                                 const harmonia::renderer::Camera& camera,
                                                 std::uint32_t frameIndex,
                                                 const harmonia::core::Image& hdrImage,
                                                 const harmonia::core::Image& gNormal,
                                                 const harmonia::core::Image& gDepth) noexcept {
    const harmonia::CameraData cameraData = camera.getCameraData(frameIndex, m_config.maxDepth);
    m_cameraBuffer.uploadData(&cameraData, sizeof(cameraData), 0);

    const VkAccelerationStructureKHR tlasHandle = scene.tlas();

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, m_rtPipeline);
    // MOD1: write set 0 via descriptor buffer + bind both sets.
    m_descriptors->updateFrameSet(*m_ctx, tlasHandle, hdrImage.view(), m_cameraBuffer, gNormal.view(), gDepth.view(),
                                  m_aovBuffer);
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR);
}

void hyperion::PathTracer::pushFrameConstants(VkCommandBuffer cmd,
                                              const hyperion::Scene& scene,
                                              std::uint32_t frameIndex,
                                              std::uint32_t photonMode,
                                              std::uint32_t sortBlock,
                                              std::uint32_t sortDistance) noexcept {
    const bool photons = m_config.photonEmissionCount != 0U;
    const float radius = photons ? m_photonInitialRadius * std::pow(static_cast<float>(m_photonProgress) + 1.0F,
                                                                    -m_config.photonRadiusExponent)
                                 : 0.0F;
    const FramePushConstants pushConstants{
        .shared =
            harmonia::PushConstants{
                .frameIndex = frameIndex,
                .maxDepth = m_config.maxDepth,
                .rngSeed = m_config.rngSeed,
                .envLuminanceScale = m_config.envLuminance,
                .lightCount = scene.lightCount(),
                .analyticLightCount = scene.analyticLightCount(),
                .outputColorSpace = static_cast<std::uint32_t>(m_config.outputColorSpace),
                .samplesPerPixel = m_config.samplesPerPixel,
                .hasEnvMap = m_config.hasEnvMap,
                .emissiveTriangleCount = scene.emissiveTriangleCount(),
                .envImportanceWidth = m_config.envImportanceWidth,
                .envImportanceHeight = m_config.envImportanceHeight,
                .tonemapper = static_cast<std::uint32_t>(m_config.tonemapper),
                .workingColorSpace = static_cast<std::uint32_t>(m_config.workingColorSpace),
                // Off mode: the shaders treat resolution 0 as "no SMS" (no slot init, no collection).
                .smsPartitionResolution = m_config.smsEnabled ? m_config.smsPartitionResolution : 0u,
                .smsWork = m_sms.workBuffer().deviceAddress(),
                .hazeDensity = m_config.hazeDensity,
                .hazeHeight = m_config.hazeHeight,
                .aovEnabled = m_config.aovEnabled ? 1U : 0U,
            },
        .photonRecords = m_photonRecords.deviceAddress(),
        .photonStatus = m_photonStatus.deviceAddress(),
        .photonEmissionCount = m_config.photonEmissionCount,
        .photonCapacity = photons ? m_config.photonCapacity : 0U,
        .photonRadius = radius,
        .photonMode = photonMode,
        .photonProgressOrSortBlock = photonMode == 2U ? sortBlock : m_photonProgress,
        .photonFlagsOrSortDistance = photonMode == 2U ? sortDistance : (photons ? 1U : 0U),
        .photonPaths = m_photonPaths.deviceAddress(),
        .photonCameraScatterTarget = m_config.photonCameraScatterTarget,
        .photonEmitters = scene.photonEmissiveBuffer().deviceAddress(),
        .photonEmitterCdf = scene.photonEmissiveCdfBuffer().deviceAddress(),
        .photonEnvironmentProbability = m_photonEnvironmentProbability,
        .photonAnalyticProbability = m_photonAnalyticProbability,
        .photonEmissiveProbability = m_photonEmissiveProbability,
        .photonEmissiveCount = scene.photonEmissiveCount(),
        .photonLightMedia = scene.photonLightMediumBuffer().deviceAddress(),
        .photonEmitterMediumModes = scene.photonEmitterMediumModesBuffer().deviceAddress(),
        .environmentRotation = m_config.environmentRotation,
        .smsVolumeEnabled = m_config.smsVolumeEnabled ? 1U : 0U,
    };
    vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_ALL, 0, sizeof(pushConstants), &pushConstants);
}

void hyperion::PathTracer::readAovBuckets(std::vector<float>& out) const {
    const std::size_t elems = static_cast<std::size_t>(m_extent.width) * m_extent.height * 8U;
    out.assign(elems * 3U, 0.0F); // tightly-packed RGB output for the EXR writer
    if (!m_aovBuffer.isValid() || m_aovBuffer.mappedData() == nullptr) {
        return;
    }
    // The GPU buffer is std430 float4 (16-byte stride); read it raw then repack .xyz to RGB.
    std::vector<float> raw(elems * 4U);
    if (m_aovBuffer.readData(raw.data(), raw.size() * sizeof(float)) != VK_SUCCESS) {
        return;
    }
    for (std::size_t i = 0; i < elems; ++i) {
        out[i * 3U + 0U] = raw[i * 4U + 0U];
        out[i * 3U + 1U] = raw[i * 4U + 1U];
        out[i * 3U + 2U] = raw[i * 4U + 2U];
    }
}

VkResult
hyperion::PathTracer::recordCameraAndSms(VkCommandBuffer cmd, const hyperion::Scene& scene, std::uint32_t frameIndex) {
    if (m_config.serEnabled) {
        auto* setMode = reinterpret_cast<PFN_vkCmdSetRayTracingInvocationReorderModeEXT>(
            vkGetDeviceProcAddr(m_ctx->device, "vkCmdSetRayTracingInvocationReorderModeEXT"));
        if (setMode != nullptr)
            setMode(cmd, VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT);
    }

    // The optional sort binds a compute pipeline; select the photon-camera or ordinary camera.
    const VkPipeline cameraPipeline =
        m_config.photonEmissionCount != 0U ? m_photonCameraPipeline.rtPipeline() : m_rtPipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, cameraPipeline);
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR);
    pushFrameConstants(cmd, scene, frameIndex);
    dispatchRays(cmd);
    if (m_priorActive)
        vkCmdFillBuffer(cmd, m_priorBuffer.handle(), 0, VK_WHOLE_SIZE, 0);
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    VkResult result = m_sms.recordBegin(cmd);
    if (result == VK_SUCCESS)
        result = m_sms.recordBatch(cmd);
    return result;
}

void hyperion::PathTracer::dispatchRays(VkCommandBuffer cmd) noexcept {
    static auto pfnTraceRaysIndirect2 = reinterpret_cast<PFN_vkCmdTraceRaysIndirect2KHR>(
        vkGetDeviceProcAddr(m_ctx->device, "vkCmdTraceRaysIndirect2KHR"));

    pfnTraceRaysIndirect2(cmd, m_indirectDispatchBuffer.deviceAddress());
}

VkResult hyperion::PathTracer::resetPhotonWork(const hyperion::Scene& scene) {
    m_photonReady = false;
    m_photonFinalized = false;
    m_photonProgress = 0;
    if (m_config.photonEmissionCount == 0U)
        return VK_SUCCESS;
    const bool environment = m_config.hasEnvMap != 0U;
    const bool analytic = scene.analyticLightCount() != 0U;
    const bool emissive = scene.photonEmissiveCount() != 0U;
    if (m_config.photonEmissionCount > m_config.photonCapacity || scene.unsupportedPhotonSourceCount() != 0U ||
        (environment && (m_config.envImportanceWidth == 0U || m_config.envImportanceHeight == 0U)) ||
        (!environment && !analytic && !emissive)) {
        harmonia::core::Logger::error("Photon source domain is invalid or incomplete (unsupported sources: {})",
                                      scene.unsupportedPhotonSourceCount());
        for (const std::string& diagnostic : scene.photonSourceDiagnostics()) {
            harmonia::core::Logger::error("Photon source: {}", diagnostic);
        }
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const float categoryCount =
        static_cast<float>(static_cast<std::uint32_t>(environment) + static_cast<std::uint32_t>(analytic) +
                           static_cast<std::uint32_t>(emissive));
    m_photonEnvironmentProbability = environment ? 1.0F / categoryCount : 0.0F;
    m_photonAnalyticProbability = analytic ? 1.0F / categoryCount : 0.0F;
    m_photonEmissiveProbability = emissive ? 1.0F / categoryCount : 0.0F;
    if (!m_hasRtProps)
        return VK_ERROR_INITIALIZATION_FAILED;

    const auto photonHit = m_ctx->positionFetchSupported ? "photon_closesthit_pf.spv" : "photon_closesthit.spv";
    const harmonia::renderer::Pipeline::ShaderPaths lightPaths{
        .raygen = m_shaderDirectory / "photon_raygen.spv",
        .closesthitTriangle = m_shaderDirectory / photonHit,
        .closesthitSphere = m_shaderDirectory / photonHit,
        .intersection = m_shaderDirectory / "intersection.spv",
        .miss = m_shaderDirectory / "photon_miss.spv",
        .shadowMiss = m_shaderDirectory / "shadow_miss.spv",
        .shadowAnyHit = m_shaderDirectory / "anyhit.spv",
    };
    const auto cameraHit = m_ctx->positionFetchSupported ? "closesthit_pf.spv" : "closesthit.spv";
    const harmonia::renderer::Pipeline::ShaderPaths cameraPaths{
        .raygen = m_shaderDirectory / "photon_camera_raygen.spv",
        .closesthitTriangle = m_shaderDirectory / cameraHit,
        .closesthitSphere = m_shaderDirectory / cameraHit,
        .intersection = m_shaderDirectory / "intersection.spv",
        .miss = m_shaderDirectory / "photon_camera_miss.spv",
        .shadowMiss = m_shaderDirectory / "shadow_miss.spv",
        .shadowAnyHit = m_shaderDirectory / "anyhit.spv",
    };
    auto lightPackage = createRtPackage(*m_ctx, *m_descriptors, lightPaths, m_rtProps);
    if (!lightPackage)
        return lightPackage.error();
    auto cameraPackage = createRtPackage(*m_ctx, *m_descriptors, cameraPaths, m_rtProps);
    if (!cameraPackage)
        return cameraPackage.error();

    if (scene.instances().empty())
        return VK_ERROR_INITIALIZATION_FAILED;

    sm::float3 lower{0.0F};
    sm::float3 upper{0.0F};
    bool first = true;
    for (const auto& instance : scene.instances()) {
        if (instance.meshIndex >= scene.meshes().size())
            return VK_ERROR_INITIALIZATION_FAILED;
        const harmonia::scene::Aabb world = harmonia::scene::worldAabbFromInstance(
            scene.meshes()[instance.meshIndex]->objectAabb(), instance.transform);
        if (first) {
            lower = world.min;
            upper = world.max;
            first = false;
        } else {
            lower = sm::min(lower, world.min);
            upper = sm::max(upper, world.max);
        }
    }
    const sm::float3 center = (lower + upper) * 0.5F;
    const float boundsRadius = sm::length(upper - lower) * 0.5F;
    m_photonInitialRadius = boundsRadius * m_config.photonRadiusScale;
    if (!(boundsRadius > 0.0F) || !std::isfinite(boundsRadius) || !(m_photonInitialRadius > 0.0F) ||
        !std::isfinite(m_photonInitialRadius))
        return VK_ERROR_INITIALIZATION_FAILED;

    auto records =
        harmonia::core::Buffer::create(*m_ctx,
                                       VkDeviceSize{m_config.photonCapacity} * 64U,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                       "hyperion.photonRecords");
    if (!records)
        return records.error();
    auto status =
        harmonia::core::Buffer::create(*m_ctx,
                                       sizeof(PhotonStatusUpload),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       VMA_MEMORY_USAGE_GPU_TO_CPU,
                                       "hyperion.photonStatus");
    if (!status)
        return status.error();
    if (status->mappedData() == nullptr)
        return VK_ERROR_INITIALIZATION_FAILED;
    auto paths =
        harmonia::core::Buffer::create(*m_ctx,
                                       VkDeviceSize{m_config.photonEmissionCount} * sizeof(PhotonPathStateUpload),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                       "hyperion.photonPaths");
    if (!paths)
        return paths.error();
    if (!m_photonDispatchBuffer.isValid()) {
        auto dispatch = harmonia::core::Buffer::create(*m_ctx,
                                                       sizeof(VkTraceRaysIndirectCommand2KHR),
                                                       VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                       VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                                       "hyperion.photonIndirectDispatch");
        if (!dispatch)
            return dispatch.error();
        m_photonDispatchBuffer = std::move(*dispatch);
    }
    const PhotonStatusUpload initial{.boundsCenterRadius = sm::float4{center, boundsRadius}};
    status->uploadData(&initial, sizeof(initial), 0);

    auto sort =
        createComputePipeline(*m_ctx, m_pipelineLayout, m_shaderDirectory / "photon_sort.spv", "hyperion.photonSort");
    if (!sort)
        return sort.error();
    auto control = createComputePipeline(
        *m_ctx, m_pipelineLayout, m_shaderDirectory / "photon_control.spv", "hyperion.photonControl");
    if (!control)
        return control.error();

    m_photonRecords = std::move(*records);
    m_photonStatus = std::move(*status);
    m_photonPaths = std::move(*paths);
    m_photonSortPipeline = std::move(*sort);
    m_photonControlPipeline = std::move(*control);
    m_photonLightPipeline = std::move(lightPackage->pipeline);
    m_photonLightSbt = std::move(lightPackage->sbt);
    m_photonCameraPipeline = std::move(cameraPackage->pipeline);
    m_photonCameraSbt = std::move(cameraPackage->sbt);
    updateIndirectBuffer();
    m_photonFinalized = false;
    m_photonReady = true;
    return VK_SUCCESS;
}

VkResult hyperion::PathTracer::recordPhotonTrace(VkCommandBuffer cmd,
                                                 const hyperion::Scene& scene,
                                                 std::uint32_t frameIndex,
                                                 bool resume) {
    if (cmd == VK_NULL_HANDLE || !m_photonReady || m_photonPaths.handle() == VK_NULL_HANDLE ||
        m_photonControlPipeline == VK_NULL_HANDLE)
        return VK_ERROR_INITIALIZATION_FAILED;

    if (!resume) {
        bufferBarrier(cmd,
                      m_photonRecords.handle(),
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
        bufferBarrier(cmd,
                      m_photonStatus.handle(),
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(cmd, m_photonRecords.handle(), 0, VK_WHOLE_SIZE, 0xFFFFFFFFU);
        vkCmdFillBuffer(cmd, m_photonStatus.handle(), 0, 4U * sizeof(std::uint32_t), 0U);
        vkCmdFillBuffer(
            cmd, m_photonStatus.handle(), offsetof(PhotonStatusUpload, pendingPaths), 2U * sizeof(std::uint32_t), 0U);
    } else {
        bufferBarrier(cmd,
                      m_photonStatus.handle(),
                      VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(
            cmd, m_photonStatus.handle(), offsetof(PhotonStatusUpload, pendingPaths), 2U * sizeof(std::uint32_t), 0U);
    }
    bufferBarrier(cmd,
                  m_photonPaths.handle(),
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    bufferBarrier(cmd,
                  m_photonStatus.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    if (!resume) {
        bufferBarrier(cmd,
                      m_photonRecords.handle(),
                      VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                      VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, m_photonLightPipeline.rtPipeline());
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR);
    pushFrameConstants(cmd, scene, frameIndex, resume ? 3U : 1U);
    static auto traceIndirect = reinterpret_cast<PFN_vkCmdTraceRaysIndirect2KHR>(
        vkGetDeviceProcAddr(m_ctx->device, "vkCmdTraceRaysIndirect2KHR"));
    if (traceIndirect == nullptr)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    traceIndirect(cmd, m_photonDispatchBuffer.deviceAddress());
    bufferBarrier(cmd,
                  m_photonStatus.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_photonControlPipeline);
    pushFrameConstants(cmd, scene, frameIndex, 4U);
    vkCmdDispatch(cmd, 1U, 1U, 1U);
    bufferBarrier(cmd,
                  m_photonStatus.handle(),
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    return VK_SUCCESS;
}

VkResult
hyperion::PathTracer::recordPhotonSort(VkCommandBuffer cmd, const hyperion::Scene& scene, std::uint32_t frameIndex) {
    if (cmd == VK_NULL_HANDLE || !m_photonReady || m_photonSortPipeline == VK_NULL_HANDLE)
        return VK_ERROR_INITIALIZATION_FAILED;
    bufferBarrier(cmd,
                  m_photonRecords.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    bufferBarrier(cmd,
                  m_photonStatus.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_photonSortPipeline);
    for (std::uint32_t block = 2U; block <= m_config.photonCapacity; block <<= 1U) {
        for (std::uint32_t distance = block >> 1U; distance != 0U; distance >>= 1U) {
            pushFrameConstants(cmd, scene, frameIndex, 2U, block, distance);
            vkCmdDispatch(cmd, m_config.photonCapacity / 64U, 1U, 1U);
            bufferBarrier(cmd,
                          m_photonRecords.handle(),
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        }
    }
    bufferBarrier(cmd,
                  m_photonRecords.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_2_SHADER_READ_BIT);
    bufferBarrier(cmd,
                  m_photonStatus.handle(),
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
    return VK_SUCCESS;
}

void hyperion::PathTracer::setConfig(const Config& config) noexcept {
    m_config = config;
    m_photonReady = false;
    m_photonFinalized = false;
    m_photonProgress = 0;
    if (config.smsPartitionResolution == 0 || config.smsPartitionResolution > 32 ||
        (config.smsVolumeEnabled && (!config.smsEnabled || config.photonEmissionCount != 0U)) ||
        !validPhotonCapacity(config.photonEmissionCount, config.photonCapacity) || config.photonProgressStride == 0U ||
        !std::isfinite(config.photonRadiusExponent) || config.photonRadiusExponent <= 0.0F ||
        (config.photonEmissionCount != 0U &&
         (!std::isfinite(config.photonRadiusScale) || config.photonRadiusScale <= 0.0F)))
        m_frameError = VK_ERROR_INITIALIZATION_FAILED;
    updateIndirectBuffer();
    if (m_ctx != nullptr && m_frameError == VK_SUCCESS)
        m_frameError = resetSmsWork();
}

void hyperion::PathTracer::onResize(VkExtent2D newExtent) noexcept {
    m_extent = newExtent;
    m_photonProgress = 0;
    if (m_ctx == nullptr)
        return;
    updateIndirectBuffer();
    if (m_frameError == VK_SUCCESS)
        m_frameError = resetSmsWork();
}

VkResult hyperion::PathTracer::resetSmsWork() {
    if (m_config.smsPartitionResolution == 0 || m_config.smsPartitionResolution > 32)
        return VK_ERROR_INITIALIZATION_FAILED;
    const auto pixels = std::uint64_t{m_extent.width} * m_extent.height;
    const auto samples = std::max(m_config.samplesPerPixel, 1U);
    if (pixels == 0 || pixels > harmonia::pipeline::SmsPass::kMaxCapacity / samples)
        return VK_ERROR_INITIALIZATION_FAILED;
    const auto capacity = m_config.smsEnabled ? static_cast<std::uint32_t>(pixels * samples) : 0U;
    const bool priorActive = m_config.smsEnabled && m_config.smsPriorEnabled && m_config.smsPartitionResolution > 1 &&
                             m_config.maxDepth >= 3;
    const auto blocksX = std::uint64_t{m_extent.width} / 16 + (m_extent.width % 16 != 0 ? 1 : 0);
    const auto blocksY = std::uint64_t{m_extent.height} / 16 + (m_extent.height % 16 != 0 ? 1 : 0);
    const auto entries = blocksX * blocksY * 128;
    constexpr VkDeviceSize entryBytes = (2 + 32) * sizeof(std::uint32_t); // SmsPriorEntry's 136B ABI
    if (priorActive && entries > harmonia::pipeline::SmsPass::kMaxCapacity)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (m_sms.workBuffer().isValid() && m_sms.capacity() == capacity && m_priorActive == priorActive &&
        (!priorActive || m_priorBuffer.size() == entries * entryBytes))
        return VK_SUCCESS;
    harmonia::core::Buffer priorBuffer;
    if (priorActive) {
        auto buffer = harmonia::core::Buffer::create(*m_ctx,
                                                     entries * entryBytes,
                                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                     VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                                     "hyperion.sms.prior");
        if (!buffer)
            return buffer.error();
        priorBuffer = std::move(*buffer);
    }
    const std::filesystem::path shared{HARMONIA_SHADER_DIR};
    auto sms = harmonia::pipeline::SmsPass::create(*m_ctx,
                                                   capacity,
                                                   m_pipelineLayout,
                                                   shared / "sms_queue_control.spv",
                                                   m_shaderDirectory / "sms_sample.spv",
                                                   m_shaderDirectory / "sms_resolve.spv",
                                                   1,
                                                   VK_SHADER_STAGE_ALL,
                                                   priorActive ? m_shaderDirectory / "sms_prior_build.spv"
                                                               : std::filesystem::path{},
                                                   priorActive ? priorBuffer.deviceAddress() : 0);
    if (!sms)
        return sms.error();
    m_sms = std::move(*sms);
    m_priorBuffer = std::move(priorBuffer);
    m_priorActive = priorActive;
    m_frameRecorded = false;
    return VK_SUCCESS;
}

std::expected<bool, VkResult> hyperion::PathTracer::frameReady() const noexcept {
    if (m_frameError != VK_SUCCESS)
        return std::unexpected(m_frameError);
    if (!m_frameRecorded)
        return std::unexpected(VK_ERROR_INITIALIZATION_FAILED);
    if (m_config.photonEmissionCount != 0U) {
        // Raw record/path counts stay GPU-resident; only this completion pair crosses the host ABI.
        PhotonFrameCompletion photon;
        if (const VkResult result =
                m_photonStatus.readData(&photon, sizeof(photon), offsetof(PhotonStatusUpload, frameStatus));
            result != VK_SUCCESS)
            return std::unexpected(result);
        if (photon.status > static_cast<std::uint32_t>(PhotonFrameStatus::Failed) ||
            (photon.status == static_cast<std::uint32_t>(PhotonFrameStatus::Failed)) != (photon.error != 0U))
            return std::unexpected(VK_ERROR_UNKNOWN);
        if (photon.status == static_cast<std::uint32_t>(PhotonFrameStatus::Failed)) {
            harmonia::core::Logger::error("Photon logical frame failed: GPU error bits {}", photon.error);
            return std::unexpected(VK_ERROR_UNKNOWN);
        }
        if (!m_photonFinalized)
            return false;
        if (photon.status != static_cast<std::uint32_t>(PhotonFrameStatus::Complete))
            return std::unexpected(VK_ERROR_UNKNOWN);
    }
    const auto status = m_sms.completion();
    if (!status)
        return std::unexpected(status.error());
    if (status->status == harmonia::pipeline::SmsQueueCompletion::Failed) {
        harmonia::core::Logger::error("SMS logical frame failed: GPU error bits {}", status->error);
        return std::unexpected(VK_ERROR_UNKNOWN);
    }
    return status->status == harmonia::pipeline::SmsQueueCompletion::Ready;
}

VkResult hyperion::PathTracer::recordContinuation(VkCommandBuffer cmd) noexcept {
    if (m_frameError != VK_SUCCESS)
        return m_frameError;
    if (!m_frameRecorded || cmd == VK_NULL_HANDLE)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (m_config.photonEmissionCount != 0U && !m_photonFinalized) {
        if (m_scene == nullptr)
            return VK_ERROR_INITIALIZATION_FAILED;
        PhotonFrameCompletion photon;
        m_frameError = m_photonStatus.readData(&photon, sizeof(photon), offsetof(PhotonStatusUpload, frameStatus));
        if (m_frameError != VK_SUCCESS)
            return m_frameError;
        if (photon.status > static_cast<std::uint32_t>(PhotonFrameStatus::Failed) ||
            (photon.status == static_cast<std::uint32_t>(PhotonFrameStatus::Failed)) != (photon.error != 0U)) {
            m_frameError = VK_ERROR_UNKNOWN;
            return m_frameError;
        }
        if (photon.status == static_cast<std::uint32_t>(PhotonFrameStatus::Failed)) {
            harmonia::core::Logger::error("Photon continuation failed: GPU error bits {}", photon.error);
            m_frameError = VK_ERROR_UNKNOWN;
            return m_frameError;
        }
        if (photon.status == static_cast<std::uint32_t>(PhotonFrameStatus::Pending)) {
            m_frameError = recordPhotonTrace(cmd, *m_scene, m_frameIndex, true);
            return m_frameError;
        }
        m_frameError = recordPhotonSort(cmd, *m_scene, m_frameIndex);
        if (m_frameError == VK_SUCCESS)
            m_frameError = recordCameraAndSms(cmd, *m_scene, m_frameIndex);
        if (m_frameError == VK_SUCCESS) {
            m_photonFinalized = true;
            m_photonProgress += m_config.photonProgressStride;
        }
        return m_frameError;
    }
    m_descriptors->bindSceneSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    m_frameError = m_sms.recordBatch(cmd);
    return m_frameError;
}

void hyperion::PathTracer::updateIndirectBuffer() noexcept {
    VkTraceRaysIndirectCommand2KHR indirectCmd{};
    const auto applyTable = [&indirectCmd](const hyperion::ShaderBindingTable& table, bool callable) {
        indirectCmd.raygenShaderRecordAddress = table.raygenRegion().deviceAddress;
        indirectCmd.raygenShaderRecordSize = table.raygenRegion().size;
        indirectCmd.missShaderBindingTableAddress = table.missRegion().deviceAddress;
        indirectCmd.missShaderBindingTableSize = table.missRegion().size;
        indirectCmd.missShaderBindingTableStride = table.missRegion().stride;
        indirectCmd.hitShaderBindingTableAddress = table.hitRegion().deviceAddress;
        indirectCmd.hitShaderBindingTableSize = table.hitRegion().size;
        indirectCmd.hitShaderBindingTableStride = table.hitRegion().stride;
        if (!callable) {
            indirectCmd.callableShaderBindingTableAddress = 0;
            indirectCmd.callableShaderBindingTableSize = 0;
            indirectCmd.callableShaderBindingTableStride = 0;
        }
    };
    indirectCmd.callableShaderBindingTableAddress = m_callable.deviceAddress;
    indirectCmd.callableShaderBindingTableSize = m_callable.size;
    indirectCmd.callableShaderBindingTableStride = m_callable.stride;
    if (m_config.photonEmissionCount != 0U && m_photonCameraPipeline.rtPipeline() != VK_NULL_HANDLE) {
        applyTable(m_photonCameraSbt, true);
    } else {
        indirectCmd.raygenShaderRecordAddress = m_raygen.deviceAddress;
        indirectCmd.raygenShaderRecordSize = m_raygen.size;
        indirectCmd.missShaderBindingTableAddress = m_miss.deviceAddress;
        indirectCmd.missShaderBindingTableSize = m_miss.size;
        indirectCmd.missShaderBindingTableStride = m_miss.stride;
        indirectCmd.hitShaderBindingTableAddress = m_hit.deviceAddress;
        indirectCmd.hitShaderBindingTableSize = m_hit.size;
        indirectCmd.hitShaderBindingTableStride = m_hit.stride;
    }
    indirectCmd.width = m_extent.width;
    indirectCmd.height = m_extent.height;
    indirectCmd.depth = 1;
    m_indirectDispatchBuffer.uploadData(&indirectCmd, sizeof(indirectCmd), 0);
    if (m_photonDispatchBuffer.isValid()) {
        if (m_photonLightPipeline.rtPipeline() != VK_NULL_HANDLE)
            applyTable(m_photonLightSbt, false);
        indirectCmd.width = m_config.photonEmissionCount;
        indirectCmd.height = 1U;
        m_photonDispatchBuffer.uploadData(&indirectCmd, sizeof(indirectCmd), 0);
    }
}

} // namespace hyperion
