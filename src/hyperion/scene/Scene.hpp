#ifndef HYPERION_SCENE_SCENE_HPP
#define HYPERION_SCENE_SCENE_HPP

#include <volk/volk.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "harmonia/GpuTypes.hpp"
#include "harmonia/core/Buffer.hpp"
#include "harmonia/core/CommandPool.hpp"
#include "harmonia/core/EnvBounds.hpp"
#include "harmonia/rt/AccelerationStructure.hpp"
#include "harmonia/scene/Geometry.hpp"
#include "harmonia/scene/ISceneBuilder.hpp"
#include "harmonia/scene/Light.hpp"
#include "harmonia/scene/Material.hpp"
#include "harmonia/scene/SceneBase.hpp"
#include "harmonia/scene/Texture.hpp"
#include "hyperion/scene/PhotonSources.hpp"

/// Hyperion (path tracer) per-instance GPU layout (std430, 32 bytes). The path tracer
/// fetches triangles via an index buffer, so this carries the mesh's index/vertex
/// range. Distinct from Theia's rasterizer layout, which carries meshlet ranges.
/// Object→world placement comes from the TLAS instance transform (read in-shader via
/// ObjectToWorld3x4), so no matrix is stored here.
struct GpuInstance {
    std::uint32_t meshIndex = 0; ///< references the unique mesh (for debugging)
    std::uint32_t materialIndex = 0;
    std::uint32_t vertexOffset = 0; ///< mesh's first vertex in the global vertex buffer
    std::uint32_t indexOffset = 0;  ///< mesh's first index in the global index buffer
    std::uint32_t geometryKind = 0; ///< 0 = triangle mesh, 1 = analytic sphere
    float sphereRadius = 0.0f;
    std::uint32_t flags = 0;
    std::uint32_t _pad = 0;
};
static_assert(std::is_trivially_copyable_v<GpuInstance>);
static_assert(sizeof(GpuInstance) == 32);

namespace hyperion {

/// A release/keep toggle of the scene build (`HYPERION_STATIC_HOST_MESH_DATA`,
/// `HYPERION_STATIC_MESH_LOCAL_BUFFERS`): `0` or `keep` keeps what the default releases.
/// Unset or empty input releases, silently; anything else releases too and is reported
/// through valid == false, as `core/EnvBounds.hpp` reports its values.
[[nodiscard]] harmonia::core::env_bounds::Parsed<bool> parseKeepToggle(const std::optional<std::string>& raw) noexcept;

/// What `Scene::finishBuild` keeps of a static mesh after the TLAS build. By default nothing:
/// the path tracer reads the scene-global vertex and index buffers, and every consumer of a
/// mesh's own arrays ran inside `buildSceneBuffers`, before the BLAS builds.
struct StaticBuildInputsPolicy {
    /// `HYPERION_STATIC_HOST_MESH_DATA=0|keep`: keep the host vertex and index arrays.
    bool keepHostData = false;
    /// `HYPERION_STATIC_MESH_LOCAL_BUFFERS=0|keep`: keep the mesh-local GPU vertex and index
    /// buffers (the BLAS build inputs).
    bool keepMeshLocalBuffers = false;
};

/// Pure parser of the two variables.
[[nodiscard]] StaticBuildInputsPolicy
parseStaticBuildInputsPolicy(const std::optional<std::string>& hostMeshData,
                             const std::optional<std::string>& meshLocalBuffers) noexcept;

/// The policy as the two variables configure it, read once per process; a value that is
/// neither `0` nor `keep` is reported once and releases.
[[nodiscard]] const StaticBuildInputsPolicy& staticBuildInputsPolicy() noexcept;

class Scene : public harmonia::scene::SceneBase {
  public:
    // addMaterial / addTexture / addInstance / addMesh / build are inherited concrete from SceneBase.

    [[nodiscard]] std::uint32_t addSphereMesh(const harmonia::DeviceContext& ctx,
                                              const harmonia::core::CommandPool& pool,
                                              float radius,
                                              std::string_view name = "") override;

    [[nodiscard]] VkAccelerationStructureKHR tlas() const noexcept { return m_tlas.handle(); }
    [[nodiscard]] VkDeviceAddress tlasAddress() const noexcept { return m_tlasAddress; }

    /// PERF3 (ANI2 seam): applies a stamped-frame TLAS update — refit when the
    /// TLAS was built update-capable (animated scenes), full rebuild otherwise
    /// and periodically. No-op unless instance transforms changed since the
    /// last update (SceneBase dirty flag). The shared refit-vs-rebuild policy
    /// lives in harmonia::scene_rt; call once per logical frame before render()
    /// and reset the accumulation when it advanced an animated scene.
    [[nodiscard]] VkResult updateTlas(const harmonia::DeviceContext& ctx, const harmonia::core::CommandPool& pool);
    [[nodiscard]] const harmonia::core::Buffer& instanceBuffer() const noexcept { return m_instanceBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& materialBuffer() const noexcept { return m_materialBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& vertexBuffer() const noexcept { return m_vertexBuffer; }
    /// ANI4: immutable rest-pose copy of the scene-global vertices (valid for
    /// skin-carrying scenes only) - the skinning kernel's read source.
    [[nodiscard]] const harmonia::core::Buffer& vertexRestBuffer() const noexcept { return m_vertexRestBuffer; }
    /// ANI4: per-mesh range start in the scene-global vertex buffer (indexed
    /// by mesh index) - the `SkinDeformPass::execute` argument.
    [[nodiscard]] std::span<const std::uint32_t> meshSceneVertexOffsets() const noexcept {
        return m_meshSceneVertexOffsets;
    }
    [[nodiscard]] const harmonia::core::Buffer& indexBuffer() const noexcept { return m_indexBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& lightBuffer() const noexcept { return m_lightBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& emissiveTriangleBuffer() const noexcept {
        return m_emissiveTriangleBuffer;
    }
    [[nodiscard]] const harmonia::core::Buffer& emissiveCdfBuffer() const noexcept { return m_emissiveCdfBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& photonEmissiveBuffer() const noexcept { return m_photonEmissiveBuffer; }
    [[nodiscard]] const harmonia::core::Buffer& photonEmissiveCdfBuffer() const noexcept {
        return m_photonEmissiveCdfBuffer;
    }
    [[nodiscard]] const harmonia::core::Buffer& photonLightMediumBuffer() const noexcept {
        return m_photonLightMediumBuffer;
    }
    [[nodiscard]] const harmonia::core::Buffer& photonEmitterMediumModesBuffer() const noexcept {
        return m_photonEmitterMediumModesBuffer;
    }
    [[nodiscard]] std::uint32_t photonEmitterNeedsProbe(std::size_t index) const {
        return m_photonEmitterNeedsProbe[index];
    }
    [[nodiscard]] std::int32_t photonLightMediumMaterial(std::size_t index) const {
        return m_photonLightMedia[index].materialIndex;
    }
    [[nodiscard]] const PhotonLightMedium& photonLightMediumRecord(std::size_t index) const {
        return m_photonLightMedia[index];
    }
    [[nodiscard]] std::uint32_t instanceCount() const noexcept {
        return static_cast<std::uint32_t>(m_instances.size());
    }
    [[nodiscard]] std::uint32_t lightCount() const noexcept { return static_cast<std::uint32_t>(m_lights.size()); }
    [[nodiscard]] std::uint32_t emissiveTriangleCount() const noexcept { return m_emissiveTriangleCount; }
    [[nodiscard]] std::uint32_t photonEmissiveCount() const noexcept { return m_photonEmissiveCount; }
    [[nodiscard]] std::uint32_t unsupportedPhotonSourceCount() const noexcept { return m_unsupportedPhotonSourceCount; }
    [[nodiscard]] const std::vector<std::string>& photonSourceDiagnostics() const noexcept {
        return m_photonSourceDiagnostics;
    }
    /// Includes textured hit-only emitters, which intentionally have no constant NEE triangle.
    [[nodiscard]] bool hasEmission() const noexcept { return m_hasEmission; }

  private:
    /// Per-mesh GPU layout computed in buildSceneBuffers (parallel to m_meshes).
    struct MeshGpu {
        std::uint32_t vertexOffset = 0;
        std::uint32_t indexOffset = 0;
        std::uint32_t geometryKind = 0; ///< 0 = triangle mesh, 1 = analytic sphere
        float sphereRadius = 0.0f;
    };

    VkResult buildSceneBuffers(const harmonia::DeviceContext& ctx, const harmonia::core::CommandPool& pool) override;

    [[nodiscard]] std::unique_ptr<harmonia::scene::Geometry>
    createTriangleMesh(const harmonia::DeviceContext& ctx,
                       const harmonia::core::CommandPool& pool,
                       harmonia::scene::MeshData&& data,
                       const harmonia::scene::MeshOpacity& opacity,
                       std::string_view name) override;

    VkResult finishBuild(const harmonia::DeviceContext& ctx, const harmonia::core::CommandPool& pool) override;

    harmonia::rt::AccelerationStructure m_tlas{};
    VkDeviceAddress m_tlasAddress{};
    /// PERF3: whether the TLAS was built with allowUpdate (animated scenes) —
    /// the shared scene_rt update policy needs this to pick refit vs rebuild.
    bool m_tlasUpdateCapable = false;
    std::uint32_t m_tlasUpdates = 0;

    void buildGpuInstances();
    VkResult uploadAllBuffers(const harmonia::DeviceContext& ctx,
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
                              const std::vector<std::uint32_t>& photonEmitterNeedsProbe);

    std::vector<MeshGpu> m_meshGpu;          ///< per-mesh GPU ranges
    std::vector<GpuInstance> m_gpuInstances; ///< per-instance GPU rows (built at build)
    harmonia::core::Buffer m_instanceBuffer{};
    harmonia::core::Buffer m_materialBuffer{};
    harmonia::core::Buffer m_vertexBuffer{};
    /// ANI4: rest-pose copy for the skinning kernel (only when hasSkins()).
    harmonia::core::Buffer m_vertexRestBuffer{};
    /// ANI4: per-mesh ranges into m_vertexBuffer (parallel to m_meshes).
    std::vector<std::uint32_t> m_meshSceneVertexOffsets{};
    harmonia::core::Buffer m_indexBuffer{};
    harmonia::core::Buffer m_lightBuffer{};
    harmonia::core::Buffer m_emissiveTriangleBuffer{};
    harmonia::core::Buffer m_emissiveCdfBuffer{};
    harmonia::core::Buffer m_photonEmissiveBuffer{};
    harmonia::core::Buffer m_photonEmissiveCdfBuffer{};
    harmonia::core::Buffer m_photonLightMediumBuffer{};
    harmonia::core::Buffer m_photonEmitterMediumModesBuffer{};
    std::vector<PhotonLightMedium> m_photonLightMedia;
    std::vector<std::uint32_t> m_photonEmitterNeedsProbe;
    std::vector<std::string> m_photonSourceDiagnostics;
    std::uint32_t m_emissiveTriangleCount = 0;
    std::uint32_t m_photonEmissiveCount = 0;
    std::uint32_t m_unsupportedPhotonSourceCount = 0;
    bool m_hasEmission = false;
};
} // namespace hyperion
#endif // HYPERION_SCENE_SCENE_HPP
