#include <volk/volk.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <slang-math/slang-math.hpp>
#include <vector>

#include "fixtures/VulkanTestFixture.hpp"
#include "harmonia/core/Buffer.hpp"
#include "harmonia/core/HostImageUpload.hpp"
#include "harmonia/core/Image.hpp"
#include "harmonia/pipeline/AccumulationPass.hpp"
#include "harmonia/renderer/Camera.hpp"
#include "harmonia/renderer/Descriptors.hpp"
#include "harmonia/renderer/Pipeline.hpp"
#include "harmonia/scene/Material.hpp"
#include "harmonia/scene/ProceduralGeometry.hpp"
#include "hyperion/ShaderPaths.hpp"
#include "hyperion/renderer/PathTracer.hpp"
#include "hyperion/renderer/ShaderBindingTable.hpp"
#include "hyperion/scene/Scene.hpp"

namespace {
constexpr VkExtent2D kExtent{32U, 32U};
constexpr std::uint32_t kFrames = 1U;
constexpr std::uint32_t kEnvW = 4U;
constexpr std::uint32_t kEnvH = 2U;

class PhotonFrameFixture : public RtFixture {
  protected:
    void SetUp() override {
        RtFixture::SetUp();
        if (IsSkipped())
            return;
        const auto& ctx = deviceCtx();
        auto d = harmonia::renderer::Descriptors::create(ctx);
        ASSERT_TRUE(d.has_value());
        descriptors = std::make_unique<harmonia::renderer::Descriptors>(std::move(*d));
        auto p = harmonia::renderer::Pipeline::create(
            ctx, *descriptors, hyperion::makeHyperionShaderPaths(std::filesystem::path(HYPERION_SHADER_DIR)), 2U);
        ASSERT_TRUE(p.has_value());
        pipeline = std::make_unique<harmonia::renderer::Pipeline>(std::move(*p));
        auto table = hyperion::ShaderBindingTable::create(ctx, *pipeline, physInfo().rtProps);
        ASSERT_TRUE(table.has_value());
        sbt = std::move(*table);

        std::array<sm::float4, kEnvW * kEnvH> white;
        white.fill(sm::float4{1.0F});
        auto uploaded = harmonia::core::uploadHostImage(
            ctx,
            commandPool(),
            harmonia::core::HostImageUploadDesc{
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .pixels = white.data(),
                .extent = {kEnvW, kEnvH},
                .finalStages = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .finalAccess = VK_ACCESS_2_SHADER_READ_BIT,
                .name = "test.photon.env",
                .sampler = harmonia::core::SamplerSpec{.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT},
            });
        ASSERT_TRUE(uploaded.has_value());
        environment = std::move(*uploaded);

        // A constant panorama with equal solid-angle row masses. The conditional columns are
        // uniform, matching the shared separable-CDF sampling contract.
        const std::array<float, 3> marginal{0.0F, 0.5F, 1.0F};
        std::array<float, 10> conditional{};
        for (std::uint32_t row = 0; row < 2U; ++row) {
            for (std::uint32_t col = 0; col <= 4U; ++col)
                conditional[row * 5U + col] = static_cast<float>(col) / 4.0F;
        }
        auto marginalBuffer = harmonia::core::Buffer::create(ctx,
                                                             sizeof(marginal),
                                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                             VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                                             "test.photon.marginal");
        auto conditionalBuffer = harmonia::core::Buffer::create(ctx,
                                                                sizeof(conditional),
                                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                                VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                                                "test.photon.conditional");
        ASSERT_TRUE(marginalBuffer.has_value() && conditionalBuffer.has_value());
        marginalCdf = std::move(*marginalBuffer);
        conditionalCdf = std::move(*conditionalBuffer);
        marginalCdf.uploadData(marginal.data(), sizeof(marginal), 0);
        conditionalCdf.uploadData(conditional.data(), sizeof(conditional), 0);
        ASSERT_EQ(descriptors->updateEnvMap(ctx, environment.image.view(), environment.sampler.get()), VK_SUCCESS);
        ASSERT_EQ(descriptors->updateEnvImportance(ctx, marginalCdf, conditionalCdf), VK_SUCCESS);

        auto gpu = harmonia::scene::Material::diffuse(sm::float3{0.0F}, 0.0F, 1.52F).gpu();
        gpu.specularColorWeight = sm::float4{0.0F};
        gpu.specularRoughAnisoIor = sm::float4{0.1F, 0.0F, 1.52F, 0.0F};
        gpu.transmissionColorWeight = sm::float4{1.0F, 1.0F, 1.0F, 0.0F};
        gpu.subsurfaceColorWeight = sm::float4{0.372F, 0.274F, 0.404F, 1.0F};
        gpu.subsurfaceRadiusScale = sm::float4{0.045F, 0.02021F, 0.02366F, 0.005F};
        const auto material = scene.addMaterial(harmonia::scene::Material::fromGpu(gpu));
        const auto mesh =
            scene.addMesh(ctx,
                          commandPool(),
                          harmonia::scene::ProceduralGeometry::makeSphere(sm::float3{0.0F}, 0.25F, 24U, 48U),
                          {},
                          "test.photon.volume");
        ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(mesh, {}, material), std::numeric_limits<std::uint32_t>::max());
        ASSERT_EQ(scene.build(ctx, commandPool()), VK_SUCCESS);
        ASSERT_EQ(descriptors->updateSceneSet(ctx,
                                              scene.instanceBuffer(),
                                              scene.materialBuffer(),
                                              scene.vertexBuffer(),
                                              scene.indexBuffer(),
                                              scene.lightBuffer(),
                                              scene.emissiveTriangleBuffer(),
                                              scene.emissiveCdfBuffer(),
                                              scene.textures()),
                  VK_SUCCESS);

        auto image = harmonia::core::Image::create(ctx,
                                                   kExtent,
                                                   VK_FORMAT_R32G32B32A32_SFLOAT,
                                                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                                   VK_IMAGE_ASPECT_COLOR_BIT,
                                                   "test.photon.hdr");
        auto n = harmonia::core::Image::create(ctx,
                                               kExtent,
                                               VK_FORMAT_R16G16B16A16_SFLOAT,
                                               VK_IMAGE_USAGE_STORAGE_BIT,
                                               VK_IMAGE_ASPECT_COLOR_BIT,
                                               "test.photon.normal");
        auto z = harmonia::core::Image::create(ctx,
                                               kExtent,
                                               VK_FORMAT_R32_SFLOAT,
                                               VK_IMAGE_USAGE_STORAGE_BIT,
                                               VK_IMAGE_ASPECT_COLOR_BIT,
                                               "test.photon.depth");
        ASSERT_TRUE(image.has_value() && n.has_value() && z.has_value());
        hdr = std::move(*image);
        normal = std::move(*n);
        depth = std::move(*z);

        camera = harmonia::renderer::Camera(harmonia::renderer::Camera::Params{
            .position = {0.0F, 0.0F, -4.0F},
            .target = {0.0F, 0.0F, 0.0F},
            .up = {0.0F, 1.0F, 0.0F},
            .vfovDeg = 40.0F,
            .aspectRatio = 1.0F,
            .nearPlane = 0.01F,
            .farPlane = 100.0F,
            .lensRadius = 0.0F,
            .focusDist = 4.0F,
            .physical = harmonia::renderer::Camera::PhysicalCamera::fromEv100(0.0F),
        });
    }

    std::vector<sm::float4> render(bool photons, std::uint32_t scatterTarget = 0U) {
        const auto& ctx = deviceCtx();
        hyperion::PathTracer::Config config{.samplesPerPixel = 64U,
                                            .maxDepth = 12U,
                                            .smsEnabled = false,
                                            .envLuminance = 1.0F,
                                            .hasEnvMap = 1U,
                                            .envImportanceWidth = kEnvW,
                                            .envImportanceHeight = kEnvH,
                                            .workingColorSpace =
                                                harmonia::utils::ColorSpace::WorkingColorSpace::LinRec709,
                                            .photonEmissionCount = photons ? 16384U : 0U,
                                            .photonRadiusScale = 0.005F,
                                            .photonCameraScatterTarget = scatterTarget};
        auto created =
            hyperion::PathTracer::create(ctx, kExtent, *pipeline, sbt, *descriptors, config, {}, &physInfo().rtProps);
        EXPECT_TRUE(created.has_value());
        if (!created)
            return {};
        hyperion::PathTracer tracer = std::move(*created);
        auto history = harmonia::pipeline::AccumulationPass::create(
            ctx, kExtent, std::filesystem::path(HARMONIA_SHADER_DIR) / "accumulation.spv");
        EXPECT_TRUE(history.has_value());
        if (!history)
            return {};

        for (std::uint32_t frame = 0; frame < kFrames; ++frame) {
            auto cmd = commandPool().beginOneShot();
            EXPECT_TRUE(cmd.has_value());
            if (!cmd)
                return {};
            if (firstUse) {
                for (auto* image : {&hdr, &normal, &depth})
                    image->transition(*cmd,
                                      VK_IMAGE_LAYOUT_UNDEFINED,
                                      VK_IMAGE_LAYOUT_GENERAL,
                                      VK_PIPELINE_STAGE_2_NONE,
                                      0,
                                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                      VK_ACCESS_2_SHADER_WRITE_BIT);
                firstUse = false;
            }
            EXPECT_EQ(tracer.render(*cmd, scene, camera, hdr, normal, depth, frame), VK_SUCCESS);
            EXPECT_EQ(commandPool().endOneShot(*cmd), VK_SUCCESS);
            for (std::uint32_t guard = 0;; ++guard) {
                const auto ready = tracer.frameReady();
                EXPECT_TRUE(ready.has_value());
                if (!ready)
                    return {};
                if (*ready)
                    break;
                EXPECT_LT(guard, 4096U);
                auto next = commandPool().beginOneShot();
                EXPECT_TRUE(next.has_value());
                if (!next)
                    return {};
                EXPECT_EQ(tracer.recordContinuation(*next), VK_SUCCESS);
                EXPECT_EQ(commandPool().endOneShot(*next), VK_SUCCESS);
            }
            auto post = commandPool().beginOneShot();
            EXPECT_TRUE(post.has_value());
            if (!post)
                return {};
            history->record(harmonia::pipeline::PassContext{.cmd = *post,
                                                            .frameIndex = frame,
                                                            .extent = kExtent,
                                                            .fixedView = true,
                                                            .accumulationResetToken = 1U,
                                                            .hdrBuffer = &hdr});
            EXPECT_EQ(commandPool().endOneShot(*post), VK_SUCCESS);
        }
        return readPixels();
    }

    std::vector<sm::float4> readPixels() {
        std::vector<sm::float4> result(std::size_t{kExtent.width} * kExtent.height);
        auto buffer = harmonia::core::Buffer::create(deviceCtx(),
                                                     result.size() * sizeof(sm::float4),
                                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                     VMA_MEMORY_USAGE_GPU_TO_CPU,
                                                     "test.photon.readback");
        EXPECT_TRUE(buffer.has_value());
        if (!buffer)
            return {};
        const auto cmd = commandPool().beginOneShot();
        EXPECT_TRUE(cmd.has_value());
        if (!cmd)
            return {};
        hdr.transition(*cmd,
                       VK_IMAGE_LAYOUT_GENERAL,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                       VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COPY_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {kExtent.width, kExtent.height, 1U};
        vkCmdCopyImageToBuffer(*cmd, hdr.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer->handle(), 1U, &copy);
        hdr.transition(*cmd,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                       VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        EXPECT_EQ(commandPool().endOneShot(*cmd), VK_SUCCESS);
        EXPECT_EQ(buffer->readData(result.data(), result.size() * sizeof(sm::float4), 0), VK_SUCCESS);
        return result;
    }

    std::unique_ptr<harmonia::renderer::Descriptors> descriptors;
    std::unique_ptr<harmonia::renderer::Pipeline> pipeline;
    hyperion::ShaderBindingTable sbt;
    hyperion::Scene scene;
    harmonia::core::HostImageUpload environment;
    harmonia::core::Buffer marginalCdf;
    harmonia::core::Buffer conditionalCdf;
    harmonia::core::Image hdr;
    harmonia::core::Image normal;
    harmonia::core::Image depth;
    harmonia::renderer::Camera camera;
    bool firstUse = true;
};

TEST_F(PhotonFrameFixture, PhotonOffIsRepeatableAndVolumeGatherProducesFiniteDistinctOutput) {
    const auto ordinary = render(false);
    const auto ordinaryRepeat = render(false);
    ASSERT_EQ(ordinary.size(), ordinaryRepeat.size());
    EXPECT_EQ(ordinary, ordinaryRepeat);

    const auto photon = render(true);
    ASSERT_EQ(photon.size(), ordinary.size());
    ASSERT_FALSE(photon.empty());
    const auto finite = [](sm::float4 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    EXPECT_TRUE(std::all_of(ordinary.begin(), ordinary.end(), finite));
    EXPECT_TRUE(std::all_of(photon.begin(), photon.end(), finite));
    EXPECT_NE(photon, ordinary);
    const auto center = std::size_t{16U * kExtent.width + 16U};
    EXPECT_GT(std::max({photon[center].x, photon[center].y, photon[center].z}), 0.0F);
}

TEST_F(PhotonFrameFixture, LaterUniqueSplitProducesFiniteOutput) {
    const auto photon = render(true, 2U);
    ASSERT_EQ(photon.size(), std::size_t{kExtent.width} * kExtent.height);
    for (const sm::float4 value : photon) {
        EXPECT_TRUE(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
        EXPECT_GE(value.x, 0.0F);
        EXPECT_GE(value.y, 0.0F);
        EXPECT_GE(value.z, 0.0F);
    }
}
} // namespace
