#include "hyperion/scene/Scene.hpp"

#include <volk/volk.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <slang-math/slang-math.hpp>
#include <span>
#include <string_view>
#include <utility>
#include <vma/vk_mem_alloc.h>

#include "harmonia/GpuTypes.hpp"
#include "harmonia/core/Buffer.hpp"
#include "harmonia/core/Env.hpp"
#include "harmonia/core/Logger.hpp"
#include "harmonia/rt/TlasBuilder.hpp"
#include "harmonia/scene/Geometry.hpp"
#include "harmonia/scene_rt/EmissiveBuilder.hpp"
#include "harmonia/scene_rt/SceneRt.hpp"
#include "harmonia/scene_rt/Sphere.hpp"
#include "harmonia/scene_rt/TriangleMesh.hpp"

namespace hyperion {

harmonia::core::env_bounds::Parsed<bool> parseKeepToggle(const std::optional<std::string>& raw) noexcept {
    if (!raw.has_value() || raw->empty()) {
        return {.value = false, .valid = false};
    }
    if (*raw == "0" || *raw == "keep") {
        return {.value = true, .valid = true};
    }
    return {.value = false, .valid = false};
}

StaticBuildInputsPolicy parseStaticBuildInputsPolicy(const std::optional<std::string>& hostMeshData,
                                                     const std::optional<std::string>& meshLocalBuffers) noexcept {
    return StaticBuildInputsPolicy{.keepHostData = parseKeepToggle(hostMeshData).value,
                                   .keepMeshLocalBuffers = parseKeepToggle(meshLocalBuffers).value};
}

const StaticBuildInputsPolicy& staticBuildInputsPolicy() noexcept {
    static const StaticBuildInputsPolicy cached = []() noexcept {
        try {
            const auto host = harmonia::core::getEnvString("HYPERION_STATIC_HOST_MESH_DATA");
            const auto local = harmonia::core::getEnvString("HYPERION_STATIC_MESH_LOCAL_BUFFERS");
            const auto report = [](const char* name, const std::optional<std::string>& raw) {
                if (raw.has_value() && !raw->empty() && !parseKeepToggle(raw).valid) {
                    harmonia::core::Logger::warn(
                        "{}: '{}' is neither 0 nor keep - releasing (the default)", name, *raw);
                }
            };
            report("HYPERION_STATIC_HOST_MESH_DATA", host);
            report("HYPERION_STATIC_MESH_LOCAL_BUFFERS", local);
            return parseStaticBuildInputsPolicy(host, local);
        } catch (...) {
            return StaticBuildInputsPolicy{}; // the environment could not be read: the default
        }
    }();
    return cached;
}

std::unique_ptr<harmonia::scene::Geometry>
hyperion::Scene::createTriangleMesh(const harmonia::DeviceContext& ctx,
                                    const harmonia::core::CommandPool& pool,
                                    harmonia::scene::MeshData&& data,
                                    const harmonia::scene::MeshOpacity& opacity,
                                    std::string_view name) {
    auto mesh = harmonia::scene_rt::TriangleMesh::create(ctx, pool, std::move(data), opacity, name);
    if (!mesh) {
        return nullptr;
    }
    return std::move(*mesh);
}

VkResult hyperion::Scene::finishBuild(const harmonia::DeviceContext& ctx, const harmonia::core::CommandPool& pool) {
    // PERF3: animated scenes build their TLAS update-capable so the per-frame
    // path can refit in place; static scenes keep the plain fast-trace build.
    m_tlasUpdateCapable = hasAnimation();
    if (const VkResult result =
            harmonia::scene_rt::buildTlas(*this,
                                          ctx,
                                          pool,
                                          m_tlas,
                                          m_tlasAddress,
                                          harmonia::rt::TlasBuildOptions{.allowUpdate = m_tlasUpdateCapable});
        result != VK_SUCCESS) {
        return result;
    }

    // The build inputs of a static mesh have no consumer after the TLAS: the path tracer
    // reads the scene-global vertex and index buffers, and every consumer of a mesh's own
    // arrays - the global buffers, the emissive inventory and the photon containment
    // analysis of PhotonSources - ran inside buildSceneBuffers, before the BLAS builds.
    // Release them as Theia does, to cut host commit and device memory; dynamic meshes
    // keep theirs for refits. The two HYPERION_STATIC_* variables retain them
    // (staticBuildInputsPolicy); object bounds stay cached either way.
    const StaticBuildInputsPolicy& policy = staticBuildInputsPolicy();
    for (auto& geometry : m_meshes) {
        if (auto* mesh = dynamic_cast<harmonia::scene_rt::TriangleMesh*>(geometry.get())) {
            if (!policy.keepMeshLocalBuffers) {
                mesh->releaseStaticBuildInputs();
            }
            if (!policy.keepHostData) {
                mesh->releaseStaticHostData();
            }
        }
    }
    return VK_SUCCESS;
}

VkResult hyperion::Scene::updateTlas(const harmonia::DeviceContext& ctx, const harmonia::core::CommandPool& pool) {
    return harmonia::scene_rt::updateTlas(*this, ctx, pool, m_tlas, m_tlasAddress, m_tlasUpdateCapable, m_tlasUpdates);
}

std::uint32_t hyperion::Scene::addSphereMesh(const harmonia::DeviceContext& ctx,
                                             const harmonia::core::CommandPool& pool,
                                             float radius,
                                             std::string_view name) {
    const std::uint32_t meshIndex = static_cast<std::uint32_t>(m_meshes.size());
    const std::string debugName = name.empty() ? std::string{"sphere."} + std::to_string(meshIndex) : std::string{name};

    auto sphere = harmonia::scene_rt::Sphere::create(ctx, pool, radius, debugName);
    if (!sphere) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    m_meshes.push_back(std::move(*sphere));
    return meshIndex;
}

VkResult hyperion::Scene::buildSceneBuffers(const harmonia::DeviceContext& ctx,
                                            const harmonia::core::CommandPool& pool) {
    std::vector<harmonia::GpuMaterial> gpuMaterials;
    gpuMaterials.reserve(std::max<std::size_t>(m_materials.size(), 1));
    m_hasEmission = false;
    for (const harmonia::scene::Material& material : m_materials) {
        const harmonia::GpuMaterial& gpu = material.gpu();
        m_hasEmission = m_hasEmission || gpu.emissionColorLum.w > 0.0F || gpu.baseMetalnessDiffRough.z > 0.5F;
        gpuMaterials.push_back(gpu);
    }
    if (gpuMaterials.empty()) {
        gpuMaterials.push_back(harmonia::GpuMaterial{});
    }

    // Lay out the global vertex/index buffers from the unique meshes (object space),
    // recording each mesh's range for the per-instance GpuInstance rows.
    std::vector<harmonia::GpuVertex> vertices;
    std::vector<std::uint32_t> indices;
    m_meshGpu.assign(m_meshes.size(), MeshGpu{});
    // ANI4: parallel per-mesh ranges into the scene-global vertex buffer
    // (SkinDeformPass's meshSceneVertexOffsets argument).
    m_meshSceneVertexOffsets.assign(m_meshes.size(), 0U);

    for (std::size_t mi = 0; mi < m_meshes.size(); ++mi) {
        if (const auto* mesh = dynamic_cast<const harmonia::scene_rt::TriangleMesh*>(m_meshes[mi].get())) {
            MeshGpu& gpu = m_meshGpu[mi];
            gpu.vertexOffset = static_cast<std::uint32_t>(vertices.size());
            gpu.indexOffset = static_cast<std::uint32_t>(indices.size());
            gpu.geometryKind = 0;
            vertices.insert(vertices.end(), mesh->data().vertices.begin(), mesh->data().vertices.end());
            for (std::uint32_t index : mesh->data().indices) {
                indices.push_back(index + gpu.vertexOffset);
            }
        } else if (const auto* sphere = dynamic_cast<const harmonia::scene_rt::Sphere*>(m_meshes[mi].get())) {
            MeshGpu& gpu = m_meshGpu[mi];
            gpu.vertexOffset = static_cast<std::uint32_t>(vertices.size());
            gpu.indexOffset = 0;
            gpu.geometryKind = 1;
            gpu.sphereRadius = sphere->radius();
            // Object-space sphere lives at the origin; the instance transform places it.
            vertices.push_back(harmonia::GpuVertex{
                .position = sm::float3{0.0f, 0.0f, 0.0f},
                .tangentX = 0.0f,
                .normal = sm::float3{0.0f, 0.0f, 0.0f},
                .tangentY = 0.0f,
                .uv = sm::float2{0.0f, 0.0f},
                .tangentZ = 0.0f,
                .bitangentSign = 1.0f,
            });
        }
    }

    // ANI4: record every mesh's range (filled by the loop above; spheres
    // get their own 1-vertex range - skins over analytic geometry are
    // rejected at load, so the entry is never read by a skin job).
    for (std::size_t mi = 0; mi < m_meshSceneVertexOffsets.size(); ++mi) {
        m_meshSceneVertexOffsets[mi] = m_meshGpu[mi].vertexOffset;
    }

    if (vertices.empty()) {
        vertices.push_back(harmonia::GpuVertex{});
    }
    if (indices.empty()) {
        indices.push_back(0);
    }

    buildGpuInstances();

    // harmonia::scene::Light buffer — always upload at least one sentinel entry so the binding is valid.
    std::vector<harmonia::GpuLight> gpuLights;
    gpuLights.reserve(std::max<std::size_t>(m_lights.size(), 1));
    for (const auto& light : m_lights) {
        gpuLights.push_back(light->toGpu());
    }
    if (gpuLights.empty()) {
        gpuLights.push_back(harmonia::GpuLight{});
    }

    // Constant-radiance NEE and photon emission deliberately have separate inventories: textured
    // emitters remain BSDF-hit-owned in the camera estimator, but photon sources evaluate their EDF.
    harmonia::scene_rt::EmissiveData emissiveData =
        harmonia::scene_rt::buildEmissiveData(m_meshes, m_instances, m_materials, gpuMaterials);
    harmonia::scene_rt::EmissiveData photonEmissiveData =
        harmonia::scene_rt::buildEmissiveData(m_meshes, m_instances, m_materials, gpuMaterials, true, false);

    m_emissiveTriangleCount = static_cast<std::uint32_t>(emissiveData.triangles.size());
    m_photonEmissiveCount = static_cast<std::uint32_t>(photonEmissiveData.triangles.size());
    m_unsupportedPhotonSourceCount = photonEmissiveData.unsupportedCount;
    harmonia::core::Logger::info("hyperion::Scene: built {} emissive triangle(s) for NEE and {} for photons",
                                 m_emissiveTriangleCount,
                                 m_photonEmissiveCount);
    if (emissiveData.triangles.empty()) {
        emissiveData.triangles.push_back(harmonia::GpuEmissiveTriangle{}); // sentinel — keeps the binding valid
    }
    if (photonEmissiveData.triangles.empty()) {
        photonEmissiveData.triangles.push_back(harmonia::GpuEmissiveTriangle{});
    }

    // Range-limited point/spot sources and separately represented sky lights are outside the photon
    // sampler's domain. Reject them when photons are enabled instead of silently losing their energy.
    for (const harmonia::GpuEmissiveTriangle& emitter : photonEmissiveData.triangles) {
        if (emitter.kind_pad.y >= gpuMaterials.size()) {
            ++m_unsupportedPhotonSourceCount;
            continue;
        }
        const harmonia::GpuMaterial& material = gpuMaterials[emitter.kind_pad.y];
        if (material.coatColorWeight.w > 0.0F || material.textureIndices3.x != harmonia::kNoTexture) {
            // Camera EDF uses direction-dependent coat transmission. Reject until photon source
            // evaluation reconstructs the same shading/coat frames; never emit the unattenuated EDF.
            ++m_unsupportedPhotonSourceCount;
        }
        if (emitter.kind_pad.x == static_cast<std::uint32_t>(harmonia::EmissiveKind::Sphere) &&
            material.baseMetalnessDiffRough.z > 0.5F) {
            // A rotated sphere's object-space UV normal is not available in the ray-generation
            // shader. Never substitute an arbitrary constant UV for its textured EDF.
            ++m_unsupportedPhotonSourceCount;
        }
    }
    for (std::size_t i = 0; i < m_lights.size(); ++i) {
        const harmonia::GpuLight& light = gpuLights[i];
        const auto type = static_cast<harmonia::LightType>(std::bit_cast<std::uint32_t>(light.type));
        const bool unsupportedRange = (type == harmonia::LightType::Point || type == harmonia::LightType::Spot) &&
                                      (!std::isfinite(light.range) || light.range != 0.0F);
        const bool unsupportedRect =
            type == harmonia::LightType::Rect && (!(light.halfWidth > 0.0F) || !(light.halfHeight > 0.0F) ||
                                                  !std::isfinite(light.halfWidth) || !std::isfinite(light.halfHeight));
        if (unsupportedRange || unsupportedRect || type == harmonia::LightType::Sky) {
            ++m_unsupportedPhotonSourceCount;
        }
    }

    PhotonSourceMediaAnalysis sourceMedia = analyzePhotonSourceMedia(
        m_meshes, m_instances, gpuMaterials, gpuLights, m_lights.size(), photonEmissiveData.triangles);
    m_unsupportedPhotonSourceCount += sourceMedia.unsupportedCount;
    m_photonSourceDiagnostics = std::move(sourceMedia.diagnostics);
    m_photonLightMedia = std::move(sourceMedia.analyticMedia);
    m_photonEmitterNeedsProbe = std::move(sourceMedia.emitterNeedsProbe);
    if (m_photonLightMedia.empty()) {
        m_photonLightMedia.emplace_back();
    }

    // Power-proportional selection CDFs are shared with NEE; each inventory owns its matching CDF.
    const std::vector<float> emissiveCdf = harmonia::scene_rt::buildEmissiveCdf(emissiveData.power);
    const std::vector<float> photonEmissiveCdf = harmonia::scene_rt::buildEmissiveCdf(photonEmissiveData.power);

    return uploadAllBuffers(ctx,
                            pool,
                            gpuMaterials,
                            vertices,
                            indices,
                            gpuLights,
                            emissiveData.triangles,
                            emissiveCdf,
                            photonEmissiveData.triangles,
                            photonEmissiveCdf,
                            m_photonLightMedia,
                            m_photonEmitterNeedsProbe);
}

void hyperion::Scene::buildGpuInstances() {
    // Build per-instance GPU rows from the instance list (mesh index + material).
    m_gpuInstances.clear();
    m_gpuInstances.reserve(m_instances.size());
    for (const harmonia::scene::InstanceRecord& inst : m_instances) {
        const MeshGpu& gpu = m_meshGpu[inst.meshIndex];
        m_gpuInstances.push_back(GpuInstance{
            .meshIndex = inst.meshIndex,
            .materialIndex = inst.materialIndex,
            .vertexOffset = gpu.vertexOffset,
            .indexOffset = gpu.indexOffset,
            .geometryKind = gpu.geometryKind,
            .sphereRadius = gpu.sphereRadius,
            .flags = inst.flags,
            ._pad = 0,
        });
    }
}

VkResult hyperion::Scene::uploadAllBuffers(const harmonia::DeviceContext& ctx,
                                           const harmonia::core::CommandPool& pool,
                                           const std::vector<harmonia::GpuMaterial>& gpuMaterials,
                                           const std::vector<harmonia::GpuVertex>& vertices,
                                           const std::vector<std::uint32_t>& indices,
                                           const std::vector<harmonia::GpuLight>& gpuLights,
                                           const std::vector<harmonia::GpuEmissiveTriangle>& emissiveTriangles,
                                           const std::vector<float>& emissiveCdf,
                                           const std::vector<harmonia::GpuEmissiveTriangle>& photonEmissives,
                                           const std::vector<float>& photonEmissiveCdf,
                                           const std::vector<PhotonLightMedium>& photonLightMedia,
                                           const std::vector<std::uint32_t>& photonEmitterNeedsProbe) {
    constexpr VkBufferUsageFlags kStorageAddr =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

    auto instanceBuf =
        uploadStorageBuffer(ctx,
                            pool,
                            std::as_bytes(std::span<const GpuInstance>(m_gpuInstances.data(), m_gpuInstances.size())),
                            "scene.instances",
                            kStorageAddr);
    if (!instanceBuf) {
        return instanceBuf.error();
    }

    auto materialBuf = uploadStorageBuffer(
        ctx,
        pool,
        std::as_bytes(std::span<const harmonia::GpuMaterial>(gpuMaterials.data(), gpuMaterials.size())),
        "scene.materials",
        kStorageAddr);
    if (!materialBuf) {
        return materialBuf.error();
    }

    auto vertexBuf =
        uploadStorageBuffer(ctx,
                            pool,
                            std::as_bytes(std::span<const harmonia::GpuVertex>(vertices.data(), vertices.size())),
                            "scene.vertices",
                            kStorageAddr | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    if (!vertexBuf) {
        return vertexBuf.error();
    }
    // ANI4+ANI5: deforming (skinned/morphed) scenes keep an immutable rest-pose
    // copy - the deformation kernel reads REST and writes the active buffer, so
    // re-running at a new tick replaces the pose instead of composing onto the
    // previous frame.
    if (hasSkins() || hasMorphs()) {
        auto restBuf =
            uploadStorageBuffer(ctx,
                                pool,
                                std::as_bytes(std::span<const harmonia::GpuVertex>(vertices.data(), vertices.size())),
                                "scene.vertexRest",
                                kStorageAddr);
        if (!restBuf) {
            return restBuf.error();
        }
        m_vertexRestBuffer = std::move(*restBuf);
    }

    auto indexBuf = uploadStorageBuffer(ctx,
                                        pool,
                                        std::as_bytes(std::span<const std::uint32_t>(indices.data(), indices.size())),
                                        "scene.indices",
                                        kStorageAddr);
    if (!indexBuf) {
        return indexBuf.error();
    }

    m_instanceBuffer = std::move(*instanceBuf);
    m_materialBuffer = std::move(*materialBuf);
    m_vertexBuffer = std::move(*vertexBuf);
    m_indexBuffer = std::move(*indexBuf);

    auto lightBuf =
        uploadStorageBuffer(ctx,
                            pool,
                            std::as_bytes(std::span<const harmonia::GpuLight>(gpuLights.data(), gpuLights.size())),
                            "scene.lights",
                            kStorageAddr);
    if (!lightBuf) {
        return lightBuf.error();
    }
    m_lightBuffer = std::move(*lightBuf);

    auto emissiveBuf = uploadStorageBuffer(ctx,
                                           pool,
                                           std::as_bytes(std::span<const harmonia::GpuEmissiveTriangle>(
                                               emissiveTriangles.data(), emissiveTriangles.size())),
                                           "scene.emissiveTriangles",
                                           kStorageAddr);
    if (!emissiveBuf) {
        return emissiveBuf.error();
    }
    m_emissiveTriangleBuffer = std::move(*emissiveBuf);

    auto emissiveCdfBuf =
        uploadStorageBuffer(ctx,
                            pool,
                            std::as_bytes(std::span<const float>(emissiveCdf.data(), emissiveCdf.size())),
                            "scene.emissiveCdf",
                            kStorageAddr);
    if (!emissiveCdfBuf) {
        return emissiveCdfBuf.error();
    }
    m_emissiveCdfBuffer = std::move(*emissiveCdfBuf);

    auto photonEmissiveBuf = uploadStorageBuffer(
        ctx,
        pool,
        std::as_bytes(std::span<const harmonia::GpuEmissiveTriangle>(photonEmissives.data(), photonEmissives.size())),
        "scene.photonEmissives",
        kStorageAddr);
    if (!photonEmissiveBuf) {
        return photonEmissiveBuf.error();
    }
    m_photonEmissiveBuffer = std::move(*photonEmissiveBuf);

    auto photonCdfBuf =
        uploadStorageBuffer(ctx,
                            pool,
                            std::as_bytes(std::span<const float>(photonEmissiveCdf.data(), photonEmissiveCdf.size())),
                            "scene.photonEmissiveCdf",
                            kStorageAddr);
    if (!photonCdfBuf) {
        return photonCdfBuf.error();
    }
    m_photonEmissiveCdfBuffer = std::move(*photonCdfBuf);

    auto lightMediumBuf = uploadStorageBuffer(
        ctx,
        pool,
        std::as_bytes(std::span<const PhotonLightMedium>(photonLightMedia.data(), photonLightMedia.size())),
        "scene.photonLightMedia",
        kStorageAddr);
    if (!lightMediumBuf) {
        return lightMediumBuf.error();
    }
    m_photonLightMediumBuffer = std::move(*lightMediumBuf);

    auto emitterModesBuf = uploadStorageBuffer(
        ctx,
        pool,
        std::as_bytes(std::span<const std::uint32_t>(photonEmitterNeedsProbe.data(), photonEmitterNeedsProbe.size())),
        "scene.photonEmitterMediumModes",
        kStorageAddr);
    if (!emitterModesBuf) {
        return emitterModesBuf.error();
    }
    m_photonEmitterMediumModesBuffer = std::move(*emitterModesBuf);

    return VK_SUCCESS;
}

} // namespace hyperion
