// Module tests: hyperion::Scene acceleration structure build (BLAS + TLAS).
//
// These tests verify that hyperion::Scene::build() correctly builds BLASes and a TLAS
// under the mesh/instance model (unique meshes registered once; instances placed
// with a transform) and returns a non-null TLAS handle.
//
// hyperion::Scene::build() must be valid Vulkan usage even when the validation layer is absent —
// the layer can mask invalid usage that otherwise surfaces as VK_ERROR_DEVICE_LOST in Debug.

#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <slang-math/slang-math.hpp>

#include "fixtures/VulkanTestFixture.hpp"
#include "harmonia/GpuTypes.hpp"
#include "harmonia/renderer/Descriptors.hpp"
#include "harmonia/scene/Material.hpp"
#include "harmonia/scene/ProceduralGeometry.hpp"
#include "hyperion/scene/Scene.hpp"

// harmonia::scene::Mesh + sphere: the same geometry combination used in the integration render test.
TEST_F(RtFixture, Scene_BuildWithMeshAndSphere) {
    hyperion::Scene scene;
    const std::uint32_t matDiffuse = scene.addMaterial(harmonia::scene::Material::diffuse(sm::float3(0.8F), 1.0F));
    const std::uint32_t matMetal =
        scene.addMaterial(harmonia::scene::Material::metal(sm::float3(0.9F, 0.3F, 0.2F), 0.15F));

    harmonia::scene::MeshData box =
        harmonia::scene::ProceduralGeometry::makeBox(sm::float3(2.0F, 0.1F, 2.0F)); // object space
    const std::uint32_t boxMesh =
        scene.addMesh(deviceCtx(), commandPool(), std::move(box), harmonia::scene::MeshOpacity{}, "test.box");
    ASSERT_NE(boxMesh, std::numeric_limits<std::uint32_t>::max()) << "Failed to upload floor mesh";

    const std::uint32_t sphereMesh = scene.addSphereMesh(deviceCtx(), commandPool(), 0.5F, "test.sphere");
    ASSERT_NE(sphereMesh, std::numeric_limits<std::uint32_t>::max()) << "Failed to add sphere mesh";

    ASSERT_NE(scene.addInstance(boxMesh, harmonia::scene::Transform{.translation = {0.0F, 0.0F, 0.0F}}, matDiffuse),
              std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(sphereMesh, harmonia::scene::Transform{.translation = {0.0F, 0.5F, 0.0F}}, matMetal),
              std::numeric_limits<std::uint32_t>::max());

    const VkResult result = scene.build(deviceCtx(), commandPool());
    ASSERT_EQ(result, VK_SUCCESS) << "scene.build() failed: VkResult=" << static_cast<int>(result);

    EXPECT_NE(scene.tlas(), VK_NULL_HANDLE) << "TLAS handle must be valid after build";
    EXPECT_NE(scene.tlasAddress(), VkDeviceAddress{0}) << "TLAS device address must be non-zero";
    EXPECT_EQ(scene.instanceCount(), 2U);
}

// harmonia::scene::Mesh-only scene: no analytic sphere, single BLAS type.
TEST_F(RtFixture, Scene_BuildWithMeshOnly) {
    hyperion::Scene scene;
    const std::uint32_t mat = scene.addMaterial(harmonia::scene::Material::diffuse(sm::float3(0.5F), 1.0F));

    harmonia::scene::MeshData tri = harmonia::scene::ProceduralGeometry::makeBox(sm::float3(1.0F));
    const std::uint32_t mesh =
        scene.addMesh(deviceCtx(), commandPool(), std::move(tri), harmonia::scene::MeshOpacity{}, "test.solo");
    ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(mesh, harmonia::scene::Transform{}, mat), std::numeric_limits<std::uint32_t>::max());

    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);
    EXPECT_NE(scene.tlas(), VK_NULL_HANDLE);
    EXPECT_EQ(scene.instanceCount(), 1U);
}

// harmonia::scene::Sphere-only scene: only AABB-based BLASes, no triangle geometry.
TEST_F(RtFixture, Scene_BuildWithSphereOnly) {
    hyperion::Scene scene;
    const std::uint32_t mat = scene.addMaterial(harmonia::scene::Material::metal(sm::float3(0.9F, 0.1F, 0.1F), 0.2F));

    const std::uint32_t mesh = scene.addSphereMesh(deviceCtx(), commandPool(), 1.0F, "test.soloSphere");
    ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(mesh, harmonia::scene::Transform{}, mat), std::numeric_limits<std::uint32_t>::max());

    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);
    EXPECT_NE(scene.tlas(), VK_NULL_HANDLE);
    EXPECT_EQ(scene.instanceCount(), 1U);
}

// One mesh instanced N times: the core instancing case — a single BLAS shared by
// multiple TLAS instances placed at different transforms.
TEST_F(RtFixture, Scene_BuildWithMultipleInstancesOfOneMesh) {
    hyperion::Scene scene;
    const std::uint32_t mat = scene.addMaterial(harmonia::scene::Material::diffuse(sm::float3(0.7F), 1.0F));

    harmonia::scene::MeshData box = harmonia::scene::ProceduralGeometry::makeBox(sm::float3(0.8F)); // one unique mesh
    const std::uint32_t mesh =
        scene.addMesh(deviceCtx(), commandPool(), std::move(box), harmonia::scene::MeshOpacity{}, "test.shared");
    ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());

    for (std::size_t i = 0; i < 4; ++i) {
        const harmonia::scene::Transform transform{.translation = sm::float3(static_cast<float>(i) * 2.0F, 0.0F, 0.0F)};
        ASSERT_NE(scene.addInstance(mesh, transform, mat), std::numeric_limits<std::uint32_t>::max())
            << "instance " << i;
    }

    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);
    EXPECT_NE(scene.tlas(), VK_NULL_HANDLE);
    // 4 instances of one mesh → 4 TLAS entries referencing one shared BLAS.
    EXPECT_EQ(scene.instanceCount(), 4U);
}

// A material with per-map texture metadata (a UV transform or a projection) addresses the
// scene's texture-metadata table; SceneBase::build uploads it, and the scene descriptor set binds
// it (binding 11) through the descriptor-buffer writer, which addresses every buffer by device
// address - so the table must carry the device-address usage. Under the validation layer the
// writer's vkGetBufferDeviceAddress flags a table without it
// (VUID-VkBufferDeviceAddressInfo-buffer-02601); this test runs exactly that call path.
TEST_F(RtFixture, Scene_BuildUploadsTheTextureMetadataTableForTheDescriptorWriter) {
    hyperion::Scene scene;
    harmonia::scene::Material turned = harmonia::scene::Material::diffuse(sm::float3(0.5F), 1.0F);
    const std::uint32_t texture =
        scene.addTexture(harmonia::scene::Texture::create(
                             deviceCtx(),
                             commandPool(),
                             std::array<std::byte, 4>{std::byte{255U}, std::byte{0U}, std::byte{0U}, std::byte{255U}},
                             1U,
                             1U,
                             "test.metadata")
                             .value());
    turned.setTextureIndex(static_cast<std::uint32_t>(harmonia::scene::TextureSlot::BaseColor), texture);
    std::array<harmonia::GpuTextureMeta, harmonia::kMaterialTextureSlots> row;
    row[static_cast<std::uint32_t>(harmonia::scene::TextureSlot::BaseColor)].uvScaleRotation =
        sm::float4{4.0F, 4.0F, 1.0F, 0.0F};
    harmonia::GpuMaterial gpu = turned.gpu();
    gpu.fuzzRoughPad.y = 1.0F; // row 0, plus one
    const std::uint32_t material = scene.addMaterial(harmonia::scene::Material::fromGpu(gpu));
    harmonia::scene::ISceneBuilder& builder = scene; // the loader seam the table comes through
    ASSERT_TRUE(builder.attachTextureMetadata({row.begin(), row.end()}));

    const std::uint32_t mesh = scene.addMesh(deviceCtx(),
                                             commandPool(),
                                             harmonia::scene::ProceduralGeometry::makeBox(sm::float3(1.0F)),
                                             harmonia::scene::MeshOpacity{},
                                             "test.metadata.box");
    ASSERT_NE(mesh, std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(mesh, harmonia::scene::Transform{}, material),
              std::numeric_limits<std::uint32_t>::max());
    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);

    // One row of 41 entries on the GPU, addressable for the descriptor writer.
    ASSERT_EQ(scene.textureMetadata().size(), harmonia::kMaterialTextureSlots);
    EXPECT_FLOAT_EQ(scene.textureMetadata()[0].uvScaleRotation.x, 4.0F);
    ASSERT_TRUE(scene.textureMetadataBuffer().isValid());
    EXPECT_NE(scene.textureMetadataBuffer().deviceAddress(), VkDeviceAddress{0});

    // The path-tracer scene set binds it next to the materials and textures.
    auto descriptors = harmonia::renderer::Descriptors::create(deviceCtx());
    ASSERT_TRUE(descriptors.has_value());
    EXPECT_EQ(descriptors->updateSceneSet(deviceCtx(),
                                          scene.instanceBuffer(),
                                          scene.materialBuffer(),
                                          scene.vertexBuffer(),
                                          scene.indexBuffer(),
                                          scene.lightBuffer(),
                                          scene.emissiveTriangleBuffer(),
                                          scene.emissiveCdfBuffer(),
                                          scene.textures(),
                                          scene.textureMetadataBuffer()),
              VK_SUCCESS);
}