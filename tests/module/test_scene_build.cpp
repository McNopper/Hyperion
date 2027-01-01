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
#include <memory>
#include <slang-math/slang-math.hpp>

#include "fixtures/VulkanTestFixture.hpp"
#include "harmonia/GpuTypes.hpp"
#include "harmonia/renderer/Descriptors.hpp"
#include "harmonia/scene/Light.hpp"
#include "harmonia/scene/Material.hpp"
#include "harmonia/scene/ProceduralGeometry.hpp"
#include "harmonia/scene_rt/TriangleMesh.hpp"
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

// R5: a static mesh's build inputs have no consumer after the TLAS. The path tracer reads the
// scene-global buffers, and every consumer of a mesh's own arrays ran inside buildSceneBuffers.
// By default both the mesh-local GPU buffers and the host arrays are released after the build
// (as Theia does); the object bounds stay cached. Mirrors Theia's
// Scene_StaticBuildReleasesMeshLocalInputs.
TEST_F(RtFixture, Scene_StaticBuildReleasesMeshLocalInputsAndHostArrays) {
    hyperion::Scene scene;
    const std::uint32_t material = scene.addMaterial(harmonia::scene::Material::diffuse(sm::float3(0.8F), 1.0F));
    const std::uint32_t meshIndex = scene.addMesh(deviceCtx(),
                                                  commandPool(),
                                                  harmonia::scene::ProceduralGeometry::makeBox(sm::float3(1.0F)),
                                                  harmonia::scene::MeshOpacity{},
                                                  "test.static.release");
    ASSERT_NE(meshIndex, std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(meshIndex, harmonia::scene::Transform{}, material),
              std::numeric_limits<std::uint32_t>::max());
    const harmonia::scene::Aabb expectedBounds = scene.meshes()[meshIndex]->objectAabb();
    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);

    const auto* mesh = dynamic_cast<const harmonia::scene_rt::TriangleMesh*>(scene.meshes()[meshIndex].get());
    ASSERT_NE(mesh, nullptr);
    EXPECT_FALSE(mesh->vertexBuffer().isValid()) << "the static BLAS input is released after the scene build";
    EXPECT_FALSE(mesh->indexBuffer().isValid()) << "the static BLAS input is released after the scene build";
    EXPECT_TRUE(mesh->data().vertices.empty()) << "the static host vertex array is released by default";
    EXPECT_TRUE(mesh->data().indices.empty()) << "the static host index array is released by default";
    ASSERT_TRUE(mesh->data().bounds.has_value());
    EXPECT_FLOAT_EQ(mesh->objectAabb().min.x, expectedBounds.min.x);
    EXPECT_FLOAT_EQ(mesh->objectAabb().max.x, expectedBounds.max.x);
    EXPECT_FLOAT_EQ(mesh->objectAabb().min.y, expectedBounds.min.y);
    EXPECT_FLOAT_EQ(mesh->objectAabb().max.y, expectedBounds.max.y);
    // The renderer's own buffers carry the geometry, and the TLAS is built over the BLAS.
    EXPECT_TRUE(scene.vertexBuffer().isValid());
    EXPECT_TRUE(scene.indexBuffer().isValid());
    EXPECT_NE(scene.tlas(), VK_NULL_HANDLE);
    EXPECT_EQ(scene.instanceCount(), 1U);
}

// A dynamic (deformed) mesh keeps its mesh-local buffers and host arrays for the in-place refit.
TEST_F(RtFixture, Scene_DynamicBuildRetainsMeshLocalInputsForRefit) {
    hyperion::Scene scene;
    const std::uint32_t material = scene.addMaterial(harmonia::scene::Material::diffuse(sm::float3(0.8F), 1.0F));
    const std::uint32_t meshIndex = scene.addMesh(deviceCtx(),
                                                  commandPool(),
                                                  harmonia::scene::ProceduralGeometry::makeBox(sm::float3(1.0F)),
                                                  harmonia::scene::MeshOpacity{},
                                                  "test.dynamic.retain");
    ASSERT_NE(meshIndex, std::numeric_limits<std::uint32_t>::max());
    scene.meshes()[meshIndex]->setDynamic(true);
    ASSERT_NE(scene.addInstance(meshIndex, harmonia::scene::Transform{}, material),
              std::numeric_limits<std::uint32_t>::max());
    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);

    auto* mesh = dynamic_cast<harmonia::scene_rt::TriangleMesh*>(scene.meshes()[meshIndex].get());
    ASSERT_NE(mesh, nullptr);
    EXPECT_TRUE(mesh->vertexBuffer().isValid()) << "a dynamic mesh keeps its BLAS update inputs";
    EXPECT_TRUE(mesh->indexBuffer().isValid());
    EXPECT_EQ(mesh->refitBlas(deviceCtx(), commandPool()), VK_SUCCESS);
    EXPECT_FALSE(mesh->data().vertices.empty()) << "a dynamic mesh keeps its host CPU vertices";
    EXPECT_FALSE(mesh->data().indices.empty()) << "a dynamic mesh keeps its host CPU indices";
}

// R5: the source-medium containment analysis (PhotonSources) parity-casts against a mesh's
// host triangle arrays during the scene build. It must be resolved before finishBuild
// releases them: after the build the arrays are gone (above) and the containment is on
// record. (The name avoids "Photon" so the non-long selection of the owner policy runs it.)
TEST_F(RtFixture, Scene_SourceMediumContainmentIsResolvedBeforeTheHostArraysAreReleased) {
    hyperion::Scene scene;
    // A transmission volume (depth 1), not thin glass: an analytic light inside it starts in
    // a medium; one outside it starts in the ambient medium.
    harmonia::GpuMaterial volume = harmonia::scene::Material::glass().gpu();
    volume.transmissionParams = sm::float4{1.0F, 0.0F, 0.0F, 0.0F};
    const std::uint32_t medium = scene.addMaterial(harmonia::scene::Material::fromGpu(volume));
    const std::uint32_t meshIndex = scene.addMesh(deviceCtx(),
                                                  commandPool(),
                                                  harmonia::scene::ProceduralGeometry::makeBox(sm::float3(1.0F)),
                                                  harmonia::scene::MeshOpacity{},
                                                  "test.medium.box");
    ASSERT_NE(meshIndex, std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addInstance(meshIndex, harmonia::scene::Transform{}, medium),
              std::numeric_limits<std::uint32_t>::max());
    auto inside = std::make_unique<harmonia::scene::PointLight>();
    inside->position = sm::float3{0.0F, 0.0F, 0.0F};
    auto outside = std::make_unique<harmonia::scene::PointLight>();
    outside->position = sm::float3{5.0F, 0.0F, 0.0F};
    ASSERT_NE(scene.addLight(std::move(inside)), std::numeric_limits<std::uint32_t>::max());
    ASSERT_NE(scene.addLight(std::move(outside)), std::numeric_limits<std::uint32_t>::max());
    ASSERT_EQ(scene.build(deviceCtx(), commandPool()), VK_SUCCESS);

    const auto* mesh = dynamic_cast<const harmonia::scene_rt::TriangleMesh*>(scene.meshes()[meshIndex].get());
    ASSERT_NE(mesh, nullptr);
    ASSERT_TRUE(mesh->data().vertices.empty()) << "the host arrays this analysis reads are released";
    ASSERT_TRUE(mesh->data().indices.empty());
    ASSERT_EQ(scene.lightCount(), 2U);
    EXPECT_EQ(scene.unsupportedPhotonSourceCount(), 0U) << "both lights have one unambiguous medium";
    EXPECT_EQ(scene.photonLightMediumMaterial(0), static_cast<std::int32_t>(medium))
        << "the light inside the box starts in the box's medium";
    EXPECT_EQ(scene.photonLightMediumMaterial(1), -1) << "the light outside the box starts in the ambient medium";
}