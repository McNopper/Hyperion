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

/// True when an instance of @p material may bound a photon source medium: a bulk-subsurface or a
/// transmission volume, through its values or through any map that can replace one of their
/// parameters at a hit (any of the 41 map slots, harmonia::hasAnyTextureSlot). Conservative: a
/// false negative would let a source start in vacuum inside a medium.
[[nodiscard]] bool photonSourceMediumPossible(const harmonia::GpuMaterial& material);

/// True when an instance of @p material is a medium whose parameters are constant: no map bound
/// (a texture-varying medium is ambiguous as a source medium), fully present, one of the two
/// volumes only, no dispersion. A source inside any other medium is refused, never guessed.
[[nodiscard]] bool photonSourceMediumStable(const harmonia::GpuMaterial& material);

/// Static source/medium ownership. Unsupported overlap, nested, or texture-varying source media
/// increment unsupportedCount; the renderer fails instead of dropping or vacuum-starting paths.
/// A sphere emitter whose material projects its maps (box, sphere, tube) is refused too: the
/// photon ray generation has no object-space frame for a sphere record.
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
