#ifndef HYPERION_RENDERER_PATHTRACER_HPP
#define HYPERION_RENDERER_PATHTRACER_HPP

#include <volk/volk.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <vector>

#include "harmonia/DeviceContext.hpp"
#include "harmonia/GpuTypes.hpp"
#include "harmonia/core/Buffer.hpp"
#include "harmonia/core/Image.hpp"
#include "harmonia/pipeline/PassContext.hpp"
#include "harmonia/pipeline/SmsPass.hpp"
#include "harmonia/renderer/Camera.hpp"
#include "harmonia/renderer/Descriptors.hpp"
#include "harmonia/renderer/Pipeline.hpp"
#include "harmonia/utils/ColorSpace.hpp"
#include "harmonia/utils/OutputColorSpace.hpp"
#include "hyperion/renderer/ShaderBindingTable.hpp"

namespace hyperion {
class Scene;
} // namespace hyperion

namespace hyperion {
/// Hyperion extends the shared prefix privately; Theia and Harmonia's shared structs are unchanged.
/// The renderer layout uses the family's required 256-byte push-constant capability.
struct FramePushConstants {
    harmonia::PushConstants shared{};
    VkDeviceAddress photonRecords = 0;
    VkDeviceAddress photonStatus = 0;
    std::uint32_t photonEmissionCount = 0;
    std::uint32_t photonCapacity = 0;
    float photonRadius = 0.0F;
    std::uint32_t photonMode = 0; // 0 camera, 1 new paths, 2 sort, 3 resume, 4 publish status
    std::uint32_t photonProgressOrSortBlock = 0;
    std::uint32_t photonFlagsOrSortDistance = 0;
    VkDeviceAddress photonPaths = 0;
    std::uint32_t photonCameraScatterTarget = 0;
    VkDeviceAddress photonEmitters = 0;
    VkDeviceAddress photonEmitterCdf = 0;
    float photonEnvironmentProbability = 0.0F;
    float photonAnalyticProbability = 0.0F;
    float photonEmissiveProbability = 0.0F;
    std::uint32_t photonEmissiveCount = 0;
    VkDeviceAddress photonLightMedia = 0;
    VkDeviceAddress photonEmitterMediumModes = 0;
    sm::quaternion environmentRotation{0.0F, 0.0F, 0.0F, 1.0F}; ///< map-local direction to world
    std::uint32_t smsVolumeEnabled = 0;
};
static_assert(sizeof(FramePushConstants) == 216);
static_assert(offsetof(FramePushConstants, photonRecords) == 88);
static_assert(offsetof(FramePushConstants, photonStatus) == 96);
static_assert(offsetof(FramePushConstants, photonEmissionCount) == 104);
static_assert(offsetof(FramePushConstants, photonMode) == 116);
static_assert(offsetof(FramePushConstants, photonPaths) == 128);
static_assert(offsetof(FramePushConstants, photonCameraScatterTarget) == 136);
static_assert(offsetof(FramePushConstants, photonEmitters) == 144);
static_assert(offsetof(FramePushConstants, photonEmitterCdf) == 152);
static_assert(offsetof(FramePushConstants, photonEnvironmentProbability) == 160);
static_assert(offsetof(FramePushConstants, photonEmissiveCount) == 172);
static_assert(offsetof(FramePushConstants, photonLightMedia) == 176);
static_assert(offsetof(FramePushConstants, photonEmitterMediumModes) == 184);
static_assert(offsetof(FramePushConstants, environmentRotation) == 192);
static_assert(offsetof(FramePushConstants, smsVolumeEnabled) == 208);

class PathTracer {
  public:
    inline static constexpr std::uint32_t kPhotonCapacity = 1U << 16U;

    struct Config {
        std::uint32_t samplesPerPixel = 4;
        std::uint32_t maxDepth = 8;
        std::uint32_t rngSeed = harmonia::pipeline::kDefaultRngSeed;
        std::uint32_t smsPartitionResolution = 16; ///< Hong 3x3 trust regions; 1 is the base-SMS limit.
        bool smsPriorEnabled = true; ///< Per-frame pilot union; N=1 is already uniform and needs no prior.
        /// GI-SMS #2: off selects the ordinary-PT reference — no SMS work is collected
        /// (shaders see partition resolution 0) and no priors are built. The queue uses
        /// zero capacity with one dummy record; camera shaders skip per-pixel metadata.
        bool smsEnabled = true;
        /// Default-off experimental volume suffix; local SMS and photons-off are mandatory.
        bool smsVolumeEnabled = false;
        /// Light-path AOV (LIGHT_PATH_AOV_DESIGN.md): decompose each path's radiance into the
        /// Cycles-compatible buckets alongside the beauty; read back into the AOV EXR on capture.
        bool aovEnabled = false;
        float envLuminance = 1.0f;
        sm::quaternion environmentRotation{0.0F, 0.0F, 0.0F, 1.0F}; ///< map-local direction to world
        harmonia::utils::OutputColorSpace outputColorSpace = harmonia::utils::OutputColorSpace::eHDR10;
        std::uint32_t hasEnvMap = 0;           ///< 1 = IBL env map bound at set1/binding6
        std::uint32_t envImportanceWidth = 0;  ///< CDF grid width; 0 = importance sampling disabled
        std::uint32_t envImportanceHeight = 0; ///< CDF grid height
        harmonia::Tonemapper tonemapper = harmonia::Tonemapper::eACES;
        harmonia::utils::ColorSpace::WorkingColorSpace workingColorSpace =
            harmonia::utils::ColorSpace::WorkingColorSpace::LinRec2020;
        bool serEnabled = false; ///< Enable VK_EXT_ray_tracing_invocation_reorder when supported.
        /// Distance haze of the scene ([haze]): the extinction per metre at height zero
        /// and the height in metres at which it has fallen to 1/e. 0 = no haze.
        float hazeDensity = 0.0f;
        float hazeHeight = 0.0f;
        /// Zero is ordinary PT. Otherwise this many source paths are emitted per accumulation
        /// iteration; unsupported source types/media fail instead of being dropped.
        std::uint32_t photonEmissionCount = 0;
        /// Initial gather radius relative to the static scene bounding-sphere radius.
        float photonRadiusScale = 0.05F;
        /// r_k = r_0 (k+1)^(-photonRadiusExponent); 1/4 is the original candidate, 1/12 volppm.
        float photonRadiusExponent = 0.25F;
        /// Base-radius iterations represented by one map. One preserves the original schedule.
        std::uint32_t photonProgressStride = 1U;
        /// Zero gathers at the first camera collision; N>0 continues N times before gathering once.
        std::uint32_t photonCameraScatterTarget = 0;
        /// Fixed power-of-two record domain per map. Overflow remains a hard frame failure.
        std::uint32_t photonCapacity = kPhotonCapacity;
    };

    [[nodiscard]] static std::expected<hyperion::PathTracer, VkResult>
    create(const harmonia::DeviceContext& ctx,
           VkExtent2D renderExtent,
           const harmonia::renderer::Pipeline& pipeline,
           const hyperion::ShaderBindingTable& sbt,
           harmonia::renderer::Descriptors& descriptors,
           const Config& config,
           const std::filesystem::path& shaderDirectory = {},
           const VkPhysicalDeviceRayTracingPipelinePropertiesKHR* rtProps = nullptr);

    /// Records bounded initial work. Output is usable only after a waited
    /// frameReady() succeeds; resume with recordContinuation while pending.
    VkResult render(VkCommandBuffer cmd,
                    const hyperion::Scene& scene,
                    const harmonia::renderer::Camera& camera,
                    const harmonia::core::Image& hdrImage,
                    const harmonia::core::Image& gNormal,
                    const harmonia::core::Image& gDepth,
                    std::uint32_t frameIndex) noexcept;

    /// Retire the previous frame before changing sampling capacity/resizing.
    void setConfig(const Config& config) noexcept;
    void onResize(VkExtent2D newExtent) noexcept;
    /// Restart the r_k schedule with the owning accumulation epoch, never from a raw frame index.
    void resetPhotonProgress() noexcept { m_photonProgress = 0; }
    /// Queried only after the previous submission has retired. Ready includes
    /// full-slot validation AND HDR resolve; no pending work enters accumulation.
    [[nodiscard]] std::expected<bool, VkResult> frameReady() const noexcept;
    [[nodiscard]] VkResult recordContinuation(VkCommandBuffer cmd) noexcept;

    /// Read the light-path AOV buckets into @p out (w*h*8*3 floats, row-major pixel*8 + bucket,
    /// RGB per bucket; bucket order diffuseDirect..emit). Valid only after a waited frame; feeds
    /// the multilayer-EXR AOV capture (LIGHT_PATH_AOV_DESIGN.md).
    void readAovBuckets(std::vector<float>& out) const;

  private:
    void writeFrameDescriptors(VkCommandBuffer cmd,
                               const hyperion::Scene& scene,
                               const harmonia::renderer::Camera& camera,
                               std::uint32_t frameIndex,
                               const harmonia::core::Image& hdrImage,
                               const harmonia::core::Image& gNormal,
                               const harmonia::core::Image& gDepth) noexcept;
    void pushFrameConstants(VkCommandBuffer cmd,
                            const hyperion::Scene& scene,
                            std::uint32_t frameIndex,
                            std::uint32_t photonMode = 0,
                            std::uint32_t sortBlock = 0,
                            std::uint32_t sortDistance = 0) noexcept;
    void dispatchRays(VkCommandBuffer cmd) noexcept;
    [[nodiscard]] VkResult resetPhotonWork(const hyperion::Scene& scene);
    [[nodiscard]] VkResult
    recordPhotonTrace(VkCommandBuffer cmd, const hyperion::Scene& scene, std::uint32_t frameIndex, bool resume);
    [[nodiscard]] VkResult
    recordPhotonSort(VkCommandBuffer cmd, const hyperion::Scene& scene, std::uint32_t frameIndex);
    [[nodiscard]] VkResult
    recordCameraAndSms(VkCommandBuffer cmd, const hyperion::Scene& scene, std::uint32_t frameIndex);

    void updateIndirectBuffer() noexcept;
    [[nodiscard]] VkResult resetSmsWork();
    const harmonia::DeviceContext* m_ctx{};
    VkPipeline m_rtPipeline{VK_NULL_HANDLE};
    VkPipelineLayout m_pipelineLayout{VK_NULL_HANDLE};
    /// MOD1: descriptor buffer — scene set bound via Descriptors::bindSceneSet().
    harmonia::renderer::Descriptors* m_descriptors{nullptr};
    VkExtent2D m_extent{};
    Config m_config;
    harmonia::core::Buffer m_cameraBuffer{};
    harmonia::core::Buffer m_indirectDispatchBuffer{}; ///< GPU buffer for VkTraceRaysIndirectCommand2KHR (B2).
    harmonia::core::Buffer m_photonDispatchBuffer{};
    harmonia::core::Buffer m_photonRecords{};
    harmonia::core::Buffer m_photonStatus{};
    harmonia::core::Buffer m_photonPaths{};
    harmonia::core::Buffer m_aovBuffer{}; ///< light-path AOV buckets (w*h*8*3 floats, GPU_TO_CPU)
    harmonia::core::UniquePipeline m_photonSortPipeline{};
    harmonia::core::UniquePipeline m_photonControlPipeline{};
    harmonia::renderer::Pipeline m_photonLightPipeline{};
    harmonia::renderer::Pipeline m_photonCameraPipeline{};
    hyperion::ShaderBindingTable m_photonLightSbt{};
    hyperion::ShaderBindingTable m_photonCameraSbt{};
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR m_rtProps{};
    bool m_hasRtProps = false;
    std::uint32_t m_photonProgress = 0;
    float m_photonInitialRadius = 0.0F;
    float m_photonEnvironmentProbability = 0.0F;
    float m_photonAnalyticProbability = 0.0F;
    float m_photonEmissiveProbability = 0.0F;
    bool m_photonReady = false;
    bool m_photonFinalized = false;
    VkStridedDeviceAddressRegionKHR m_raygen{};
    VkStridedDeviceAddressRegionKHR m_miss{};
    VkStridedDeviceAddressRegionKHR m_hit{};
    VkStridedDeviceAddressRegionKHR m_callable{};
    std::filesystem::path m_shaderDirectory;
    harmonia::pipeline::SmsPass m_sms;
    harmonia::core::Buffer m_priorBuffer;
    bool m_priorActive = false;
    VkResult m_frameError = VK_SUCCESS;
    bool m_frameRecorded = false;
    const hyperion::Scene* m_scene = nullptr;
    std::uint32_t m_frameIndex = 0;
};
} // namespace hyperion
#endif // HYPERION_RENDERER_PATHTRACER_HPP
