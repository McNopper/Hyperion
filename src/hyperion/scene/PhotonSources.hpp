#ifndef HYPERION_SCENE_PHOTONSOURCES_HPP
#define HYPERION_SCENE_PHOTONSOURCES_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <slang-math/slang-math.hpp>
#include <string>
#include <vector>

#include "harmonia/GpuTypes.hpp"
#include "harmonia/scene/Geometry.hpp"

namespace hyperion {

/// Per-analytic-light source medium, mirrored by PhotonLightMedium in common.slang (48 bytes).
/// materialIndex is -1 for the ambient medium. Other fields are then unused by the shader.
struct alignas(16) PhotonLightMedium {
    sm::float3 sigmaT{0.0F};
    float g = 0.0F;
    sm::float3 albedo{0.0F};
    float eta = 1.0F;
    std::int32_t materialIndex = -1;
    sm::uint3 _pad{};
};
static_assert(sizeof(PhotonLightMedium) == 48);

/// Static source/medium ownership. Unsupported overlap, nested, or texture-varying source media
/// increment unsupportedCount; the renderer fails instead of dropping or vacuum-starting paths.
struct PhotonSourceMediaAnalysis {
    std::vector<PhotonLightMedium> analyticMedia;
    /// One per photonEmissive record: 0 = known ambient, 1 = run the TLAS containment probe.
    std::vector<std::uint32_t> emitterNeedsProbe;
    std::uint32_t unsupportedCount = 0;
    std::vector<std::string> diagnostics;
};

[[nodiscard]] PhotonSourceMediaAnalysis
analyzePhotonSourceMedia(const std::vector<std::unique_ptr<harmonia::scene::Geometry>>& meshes,
                         const std::vector<harmonia::scene::InstanceRecord>& instances,
                         const std::vector<harmonia::GpuMaterial>& materials,
                         const std::vector<harmonia::GpuLight>& analyticLights,
                         std::size_t analyticLightCount,
                         const std::vector<harmonia::GpuEmissiveTriangle>& photonEmitters);

} // namespace hyperion

#endif // HYPERION_SCENE_PHOTONSOURCES_HPP
