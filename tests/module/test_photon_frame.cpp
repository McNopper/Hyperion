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
#include <span>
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

std::expected<harmonia::scene::Texture, VkResult> makeEmissionTexture(const harmonia::DeviceContext& ctx,
                                                                      const harmonia::core::CommandPool& pool) {
    const std::array<std::byte, 4> pixels{std::byte{255U}, std::byte{128U}, std::byte{64U}, std::byte{255U}};
    return harmonia::scene::Texture::create(ctx, pool, pixels, 1U, 1U, "test.photon.emission");
}

harmonia::scene::Material makeTexturedEmissiveMaterial(std::uint32_t textureIndex) {
    harmonia::GpuMaterial gpu = harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 2.0F).gpu();
    gpu.baseMetalnessDiffRough.z = 1.0F;
    gpu.textureIndices.w = textureIndex;
    return harmonia::scene::Material::fromGpu(gpu, false);
}

harmonia::GpuMaterial makeVolumeMaterial(sm::float3 color = {0.372F, 0.274F, 0.404F}) {
    auto gpu = harmonia::scene::Material::diffuse(sm::float3{0.0F}, 0.0F, 1.52F).gpu();
    gpu.specularColorWeight = sm::float4{0.0F};
    gpu.specularRoughAnisoIor = sm::float4{0.1F, 0.0F, 1.52F, 0.0F};
    gpu.transmissionColorWeight = sm::float4{1.0F, 1.0F, 1.0F, 0.0F};
    gpu.subsurfaceColorWeight = sm::float4{color, 1.0F};
    gpu.subsurfaceRadiusScale = sm::float4{0.045F, 0.02021F, 0.02366F, 0.005F};
    return gpu;
}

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

        std::array<sm::float4, static_cast<std::size_t>(kEnvW) * kEnvH> white;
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

        auto gpu = makeVolumeMaterial();
        customizeVolumeMaterial(gpu);
        volumeMaterial = scene.addMaterial(harmonia::scene::Material::fromGpu(gpu));
        volumeMesh = scene.addMesh(ctx,
                                   commandPool(),
                                   harmonia::scene::ProceduralGeometry::makeSphere(sm::float3{0.0F}, 0.25F, 24U, 48U),
                                   {},
                                   "test.photon.volume");
        ASSERT_NE(volumeMesh, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(volumeMesh, {}, volumeMaterial), std::numeric_limits<std::uint32_t>::max());
        populateSources();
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

    virtual void customizeVolumeMaterial(harmonia::GpuMaterial&) {}
    virtual void populateSources() {}

    std::vector<sm::float4> render(bool photons,
                                   std::uint32_t scatterTarget = 0U,
                                   VkResult expectedResult = VK_SUCCESS,
                                   bool environmentSource = true,
                                   std::uint32_t photonCapacity = 65536U,
                                   std::uint32_t photonEmissionCount = 16384U,
                                   float photonRadiusScale = 0.005F,
                                   bool frameFailureExpected = false) {
        const auto& ctx = deviceCtx();
        hyperion::PathTracer::Config config{.samplesPerPixel = 64U,
                                            .maxDepth = 12U,
                                            .smsEnabled = false,
                                            .envLuminance = 1.0F,
                                            .hasEnvMap = environmentSource ? 1U : 0U,
                                            .envImportanceWidth = environmentSource ? kEnvW : 0U,
                                            .envImportanceHeight = environmentSource ? kEnvH : 0U,
                                            .workingColorSpace =
                                                harmonia::utils::ColorSpace::WorkingColorSpace::LinRec709,
                                            .photonEmissionCount = photons ? photonEmissionCount : 0U,
                                            .photonRadiusScale = photonRadiusScale,
                                            .photonCameraScatterTarget = scatterTarget,
                                            .photonCapacity = photonCapacity};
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
            const VkResult rendered = tracer.render(*cmd, scene, camera, hdr, normal, depth, frame);
            EXPECT_EQ(rendered, expectedResult);
            if (rendered != VK_SUCCESS)
                return {};
            EXPECT_EQ(commandPool().endOneShot(*cmd), VK_SUCCESS);
            for (std::uint32_t guard = 0;; ++guard) {
                const auto ready = tracer.frameReady();
                EXPECT_EQ(ready.has_value(), !frameFailureExpected);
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
    std::uint32_t volumeMesh = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t volumeMaterial = std::numeric_limits<std::uint32_t>::max();
    harmonia::core::HostImageUpload environment;
    harmonia::core::Buffer marginalCdf;
    harmonia::core::Buffer conditionalCdf;
    harmonia::core::Image hdr;
    harmonia::core::Image normal;
    harmonia::core::Image depth;
    harmonia::renderer::Camera camera;
    bool firstUse = true;
};

class MixedPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        auto texture = makeEmissionTexture(deviceCtx(), commandPool());
        ASSERT_TRUE(texture.has_value());
        const std::uint32_t textureIndex = scene.addTexture(std::move(*texture));
        const std::uint32_t texturedMaterial = scene.addMaterial(makeTexturedEmissiveMaterial(textureIndex));
        const std::uint32_t texturedMesh =
            scene.addMesh(deviceCtx(),
                          commandPool(),
                          harmonia::scene::ProceduralGeometry::makeSphere({}, 0.1F, 8U, 16U),
                          {},
                          "test.photon.texturedEmitter");
        ASSERT_NE(texturedMesh, std::numeric_limits<std::uint32_t>::max());
        harmonia::scene::Transform texturedTransform;
        texturedTransform.translation = {0.5F, 0.0F, 0.0F};
        ASSERT_NE(scene.addInstance(texturedMesh, texturedTransform, texturedMaterial),
                  std::numeric_limits<std::uint32_t>::max());

        const std::uint32_t constantMaterial =
            scene.addMaterial(harmonia::scene::Material::emissive({1.0F, 0.8F, 0.6F}, 3.0F));
        const std::uint32_t sphere = scene.addSphereMesh(deviceCtx(), commandPool(), 0.1F, "test.photon.sphereEmitter");
        ASSERT_NE(sphere, std::numeric_limits<std::uint32_t>::max());
        harmonia::scene::Transform sphereTransform;
        sphereTransform.translation = {-0.5F, 0.0F, 0.0F};
        ASSERT_NE(scene.addInstance(sphere, sphereTransform, constantMaterial),
                  std::numeric_limits<std::uint32_t>::max());

        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 1.0F, 1.0F};
        point->intensity = 5.0F;
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
        auto spot = std::make_unique<harmonia::scene::SpotLight>();
        spot->position = {1.0F, 1.0F, 0.0F};
        spot->direction = {-1.0F, -1.0F, 0.0F};
        spot->intensity = 5.0F;
        ASSERT_NE(scene.addLight(std::move(spot)), std::numeric_limits<std::uint32_t>::max());
        auto rect = std::make_unique<harmonia::scene::RectLight>();
        rect->position = {0.0F, 2.0F, 0.0F};
        rect->direction = {0.0F, -1.0F, 0.0F};
        rect->halfWidth = 0.25F;
        rect->halfHeight = 0.25F;
        rect->luminance = 2.0F;
        ASSERT_NE(scene.addLight(std::move(rect)), std::numeric_limits<std::uint32_t>::max());
        auto directional = std::make_unique<harmonia::scene::DirectionalLight>();
        directional->direction = {0.0F, -1.0F, 0.0F};
        directional->illuminance = 1.0F;
        ASSERT_NE(scene.addLight(std::move(directional)), std::numeric_limits<std::uint32_t>::max());
    }
};

class InteriorPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        point->intensity = 20.0F;
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class ExteriorPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, -2.0F};
        point->intensity = 20.0F;
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class NestedMediumPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        const auto different =
            scene.addMaterial(harmonia::scene::Material::fromGpu(makeVolumeMaterial({0.4F, 0.274F, 0.404F})));
        ASSERT_NE(scene.addInstance(volumeMesh, {}, different), std::numeric_limits<std::uint32_t>::max());
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class EquivalentMediumPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        ASSERT_NE(scene.addInstance(volumeMesh, {}, volumeMaterial), std::numeric_limits<std::uint32_t>::max());
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class TexturedMediumPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void customizeVolumeMaterial(harmonia::GpuMaterial& material) override { material.textureIndices3.w = 0U; }
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class ThinWalledPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void customizeVolumeMaterial(harmonia::GpuMaterial& material) override {
        material.subsurfaceColorWeight.w = 0.0F;
        material.transmissionColorWeight = sm::float4{1.0F, 1.0F, 1.0F, 1.0F};
        material.transmissionParams.x = 0.5F;
        material.transmissionScatter = sm::float4{0.2F, 0.2F, 0.2F, 0.0F};
        material.opacityFlagsPad.w = 1.0F;
    }
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class TransmissionPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void customizeVolumeMaterial(harmonia::GpuMaterial& material) override {
        material.subsurfaceColorWeight.w = 0.0F;
        material.specularColorWeight = sm::float4{1.0F};
        material.transmissionColorWeight = sm::float4{1.0F, 1.0F, 1.0F, 1.0F};
        material.transmissionParams.x = 0.5F;
        material.transmissionScatter = sm::float4{2.0F, 2.0F, 2.0F, 0.2F};
    }
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class BoundaryPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->position = {0.0F, 0.25F, 0.0F}; // exact top vertex of the closed UV sphere
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
    }
};

class OverlapPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        harmonia::scene::MeshData data;
        data.vertices = {
            harmonia::GpuVertex{.position = {0.22F, 0.16F, -0.04F}, .normal = {1.0F, 0.0F, 0.0F}, .uv = {0.0F, 0.0F}},
            harmonia::GpuVertex{.position = {0.22F, 0.20F, 0.04F}, .normal = {1.0F, 0.0F, 0.0F}, .uv = {1.0F, 0.0F}},
            harmonia::GpuVertex{.position = {0.22F, 0.16F, 0.04F}, .normal = {1.0F, 0.0F, 0.0F}, .uv = {0.0F, 1.0F}}};
        data.indices = {0U, 1U, 2U};
        const auto material = scene.addMaterial(harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 1.0F));
        const auto mesh = scene.addMesh(deviceCtx(), commandPool(), std::move(data), {}, "test.photon.aabbOverlap");
        ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(mesh, {}, material), std::numeric_limits<std::uint32_t>::max());
    }
};

class InteriorEmissivePhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        const auto material = scene.addMaterial(harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 1.0F));
        const auto sphere = scene.addSphereMesh(deviceCtx(), commandPool(), 0.05F, "test.photon.interiorEmitter");
        ASSERT_NE(sphere, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(sphere, {}, material), std::numeric_limits<std::uint32_t>::max());
    }
};

class NestedEmissivePhotonFrameFixture : public InteriorEmissivePhotonFrameFixture {
  protected:
    void populateSources() override {
        InteriorEmissivePhotonFrameFixture::populateSources();
        harmonia::scene::Transform outer;
        outer.scale = {2.0F, 2.0F, 2.0F};
        ASSERT_NE(scene.addInstance(volumeMesh, outer, volumeMaterial), std::numeric_limits<std::uint32_t>::max());
    }
};

class BoundaryEmissivePhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        const auto material = scene.addMaterial(harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 1.0F));
        const auto emitter = scene.addSphereMesh(deviceCtx(), commandPool(), 0.25F, "test.photon.boundaryEmitter");
        ASSERT_NE(emitter, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(emitter, {}, material), std::numeric_limits<std::uint32_t>::max());
        const auto outer = scene.addSphereMesh(deviceCtx(), commandPool(), 0.251F, "test.photon.boundaryMedium");
        ASSERT_NE(outer, std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addInstance(outer, {}, volumeMaterial), std::numeric_limits<std::uint32_t>::max());
    }
};

class UnsupportedPhotonFrameFixture : public PhotonFrameFixture {
  protected:
    void populateSources() override {
        auto point = std::make_unique<harmonia::scene::PointLight>();
        point->range = 1.0F;
        ASSERT_NE(scene.addLight(std::move(point)), std::numeric_limits<std::uint32_t>::max());
        ASSERT_NE(scene.addLight(std::make_unique<harmonia::scene::SkyLight>()),
                  std::numeric_limits<std::uint32_t>::max());

        auto texture = makeEmissionTexture(deviceCtx(), commandPool());
        ASSERT_TRUE(texture.has_value());
        const std::uint32_t textureIndex = scene.addTexture(std::move(*texture));
        const std::uint32_t material = scene.addMaterial(makeTexturedEmissiveMaterial(textureIndex));
        const std::uint32_t sphere =
            scene.addSphereMesh(deviceCtx(), commandPool(), 0.1F, "test.photon.texturedSphere");
        ASSERT_NE(sphere, std::numeric_limits<std::uint32_t>::max());
        harmonia::scene::Transform transform;
        transform.translation = {1.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addInstance(sphere, transform, material), std::numeric_limits<std::uint32_t>::max());

        harmonia::scene::Material coated = harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 1.0F);
        coated.coat(1.0F);
        // NOLINTNEXTLINE(performance-move-const-arg) - addMaterial takes Material&& (false positive on a
        // trivially-copyable type)
        const std::uint32_t coatedMaterial = scene.addMaterial(std::move(coated));
        transform.translation = {-1.0F, 0.0F, 0.0F};
        ASSERT_NE(scene.addInstance(sphere, transform, coatedMaterial), std::numeric_limits<std::uint32_t>::max());

        harmonia::scene::Material mappedCoat = harmonia::scene::Material::emissive({1.0F, 1.0F, 1.0F}, 1.0F);
        mappedCoat.setTextureIndex(8U, textureIndex); // scalar coat_weight stays zero; the map is authoritative
        // NOLINTNEXTLINE(performance-move-const-arg) - addMaterial takes Material&& (false positive on a
        // trivially-copyable type)
        const std::uint32_t mappedCoatMaterial = scene.addMaterial(std::move(mappedCoat));
        transform.translation = {-1.0F, 0.0F, 0.5F};
        ASSERT_NE(scene.addInstance(sphere, transform, mappedCoatMaterial), std::numeric_limits<std::uint32_t>::max());
    }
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

TEST_F(MixedPhotonFrameFixture, AnalyticConstantAndTexturedSourcesRenderWithAndWithoutEnvironment) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    EXPECT_EQ(scene.analyticLightCount(), 4U);
    EXPECT_EQ(scene.emissiveTriangleCount(), 1U);
    EXPECT_GT(scene.photonEmissiveCount(), scene.emissiveTriangleCount());
    for (const bool environmentSource : {true, false}) {
        const auto photon = render(true, 0U, VK_SUCCESS, environmentSource);
        ASSERT_EQ(photon.size(), std::size_t{kExtent.width} * kExtent.height);
        for (const sm::float4 value : photon) {
            EXPECT_TRUE(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
            EXPECT_GE(value.x, 0.0F);
            EXPECT_GE(value.y, 0.0F);
            EXPECT_GE(value.z, 0.0F);
        }
    }
}

TEST_F(ExteriorPhotonFrameFixture, ExteriorPointUsesTheAmbientMedium) {
    ASSERT_EQ(scene.analyticLightCount(), 1U);
    EXPECT_EQ(scene.photonLightMediumMaterial(0U), -1);
}

TEST_F(InteriorPhotonFrameFixture, InteriorPointInitializesTheVolumeBeforeTheFirstFreeFlight) {
    ASSERT_EQ(scene.analyticLightCount(), 1U);
    EXPECT_EQ(scene.photonLightMediumMaterial(0U), 0);
    const hyperion::PhotonLightMedium& medium = scene.photonLightMediumRecord(0U);
    const sm::float3 color{0.372F, 0.274F, 0.404F};
    const sm::float3 expectedAlbedo =
        1.0F - sm::exp(-11.43F * color + 15.38F * color * color - 13.91F * color * color * color);
    const sm::float3 mfp{0.005F * 0.045F, 0.005F * 0.02021F, 0.005F * 0.02366F};
    for (std::uint32_t channel = 0U; channel < 3U; ++channel) {
        EXPECT_NEAR(medium.sigmaT[channel], 1.0F / mfp[channel], 1.0e-3F);
        EXPECT_NEAR(medium.albedo[channel], expectedAlbedo[channel], 1.0e-6F);
    }
    EXPECT_FLOAT_EQ(medium.g, 0.0F);
    EXPECT_FLOAT_EQ(medium.eta, 1.0F);
    const auto photon = render(true, 0U, VK_SUCCESS, false, 262144U, 1024U, 0.05F);
    ASSERT_EQ(photon.size(), std::size_t{kExtent.width} * kExtent.height);
    // Ownership is the behavioral oracle; this unilluminated-PT scene is not an energy reference.
    for (const sm::float4 value : photon) {
        EXPECT_TRUE(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
    }
}

TEST_F(EquivalentMediumPhotonFrameFixture, IdenticalNestedSourceMediaStillFailBeforeCapture) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 1U);
    EXPECT_EQ(scene.photonLightMediumMaterial(0U), -1);
    EXPECT_TRUE(render(true, 0U, VK_ERROR_FEATURE_NOT_PRESENT).empty());
}

TEST_F(NestedMediumPhotonFrameFixture, NestedSourceMediaFailBeforeCapture) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 1U);
    EXPECT_TRUE(render(true, 0U, VK_ERROR_FEATURE_NOT_PRESENT).empty());
}

TEST_F(TexturedMediumPhotonFrameFixture, TextureVaryingSourceMediumFailsBeforeCapture) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 1U);
    EXPECT_TRUE(render(true, 0U, VK_ERROR_FEATURE_NOT_PRESENT).empty());
}

TEST_F(ThinWalledPhotonFrameFixture, ThinWalledTransmissionHasNoInteriorSourceMedium) {
    ASSERT_EQ(scene.analyticLightCount(), 1U);
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    EXPECT_EQ(scene.photonLightMediumMaterial(0U), -1);
}

TEST_F(TransmissionPhotonFrameFixture, InteriorTransmissionRecordSaturatesScatterLikeTheShader) {
    ASSERT_EQ(scene.analyticLightCount(), 1U);
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const hyperion::PhotonLightMedium& medium = scene.photonLightMediumRecord(0U);
    EXPECT_EQ(medium.materialIndex, 0);
    for (std::uint32_t channel = 0U; channel < 3U; ++channel) {
        EXPECT_NEAR(medium.sigmaT[channel], 2.0F, 1.0e-5F);
        EXPECT_NEAR(medium.albedo[channel], 1.0F, 1.0e-6F);
    }
    EXPECT_NEAR(medium.g, 0.2F, 1.0e-6F);
    EXPECT_NEAR(medium.eta, 1.52F, 1.0e-5F);
}

TEST_F(BoundaryPhotonFrameFixture, BoundaryPointSourceFailsBeforeCapture) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 1U);
    EXPECT_TRUE(render(true, 0U, VK_ERROR_FEATURE_NOT_PRESENT).empty());
}

TEST_F(OverlapPhotonFrameFixture, AabbOverlapWithoutContainmentUsesTheAmbientSource) {
    ASSERT_EQ(scene.photonEmissiveCount(), 1U);
    EXPECT_EQ(scene.photonEmitterNeedsProbe(0U), 1U);
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const auto photon = render(true, 0U, VK_SUCCESS, false, 262144U, 1024U, 0.05F);
    ASSERT_EQ(photon.size(), std::size_t{kExtent.width} * kExtent.height);
    for (const sm::float4 value : photon) {
        EXPECT_TRUE(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
    }
}

TEST_F(InteriorEmissivePhotonFrameFixture, EmitterInsideOneMediumIsClassifiedWithoutNesting) {
    ASSERT_EQ(scene.photonEmissiveCount(), 1U);
    EXPECT_EQ(scene.photonEmitterNeedsProbe(0U), 1U);
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const auto photon = render(true, 0U, VK_SUCCESS, false, 262144U, 1024U, 0.05F);
    ASSERT_EQ(photon.size(), std::size_t{kExtent.width} * kExtent.height);
    for (const sm::float4 value : photon) {
        EXPECT_TRUE(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
    }
}

TEST_F(NestedEmissivePhotonFrameFixture, MultipleContainingMediaFailThroughFrameCompletion) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const auto rejected = render(true, 0U, VK_SUCCESS, false, 262144U, 1024U, 0.05F, true);
    EXPECT_TRUE(rejected.empty());
}

TEST_F(BoundaryEmissivePhotonFrameFixture, SourceOnAnotherMediumBoundaryFailsThroughFrameCompletion) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const auto rejected = render(true, 0U, VK_SUCCESS, false, 262144U, 1024U, 0.05F, true);
    EXPECT_TRUE(rejected.empty());
}

TEST_F(UnsupportedPhotonFrameFixture, RangeSkyTexturedSphereAndCoatedSourcesFailBeforeCapture) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 5U);
    const auto rejected = render(true, 0U, VK_ERROR_FEATURE_NOT_PRESENT);
    EXPECT_TRUE(rejected.empty());
}

// Volume-photon acceptance (Hyperion/PLAN.md "What follows next" item 2; the acceptance
// list of Harmonia/PLAN.md §4): a photon-record overflow is a HARD frame failure - no
// silent truncation, no clamp, no exception ("Overflow remains a hard frame failure",
// PathTracer::Config::photonCapacity). The record domain counts scatter EVENTS, not
// paths: on the scattering-volume fixture the emitted paths deposit many events each, so
// a record domain equal to the path count is guaranteed to overflow - and the frame must
// fail closed through completion, the same shape as the multiple-containing-media
// rejection. (create() enforces count <= capacity and a power-of-two capacity, so the
// overflow can only come from event records - exactly the contract under test.)
TEST_F(InteriorPhotonFrameFixture, PhotonRecordOverflowFailsTheFrameClosed) {
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U);
    const auto rejected = render(true, 0U, VK_SUCCESS, true, 1024U, 1024U, 0.05F, true);
    EXPECT_TRUE(rejected.empty()) << "an overflowing photon record domain must fail the frame, never truncate it";
}
} // namespace
