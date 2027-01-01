#include "hyperion/scene/PhotonSources.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <slang-math/slang-math.hpp>
#include <string>
#include <utility>

#include "harmonia/scene_rt/Sphere.hpp"
#include "harmonia/scene_rt/TriangleMesh.hpp"

namespace hyperion {
namespace {

using harmonia::GpuMaterial;
using harmonia::LightType;
using harmonia::scene::Geometry;
using harmonia::scene::InstanceRecord;
using harmonia::scene::Transform;
using harmonia::scene_rt::Sphere;
using harmonia::scene_rt::TriangleMesh;

struct MediumSurface {
    std::uint32_t instanceIndex = 0;
    std::uint32_t materialIndex = 0;
    harmonia::scene::Aabb worldBounds{};
    /// The mesh's object-space triangle arrays as they exist during the scene build: the
    /// containment parity cast below runs inside `Scene::buildSceneBuffers`, before
    /// `Scene::finishBuild` releases them (HYPERION_STATIC_HOST_MESH_DATA).
    std::span<const harmonia::GpuVertex> vertices;
    std::span<const std::uint32_t> indices;
    const Sphere* sphere = nullptr;
    Transform transform{};
    bool stableForSource = false;
};

float saturated(float value) {
    return std::clamp(value, 0.0F, 1.0F);
}

sm::float3 clamp01(sm::float3 value) {
    return sm::min(sm::max(value, sm::float3{0.0F}), sm::float3{1.0F});
}

PhotonLightMedium makeSourceMedium(std::uint32_t materialIndex, const GpuMaterial& material) {
    PhotonLightMedium result;
    result.materialIndex = static_cast<std::int32_t>(materialIndex);
    const float metalness = saturated(material.baseMetalnessDiffRough.x);
    const float transmission = saturated(material.transmissionColorWeight.w);
    const bool bulkSss = material.opacityFlagsPad.w <= 0.5F && saturated(material.subsurfaceColorWeight.w) > 0.0F &&
                         (1.0F - metalness) * (1.0F - transmission) > 0.0F;
    if (bulkSss) {
        const float radius = std::max(material.subsurfaceRadiusScale.w, 1.0e-4F);
        const sm::float3 mfp = sm::max(
            radius * sm::max(clamp01(static_cast<sm::float3>(material.subsurfaceRadiusScale)), sm::float3{1.0e-4F}),
            sm::float3{1.0e-4F});
        result.sigmaT = 1.0F / mfp;
        result.g = std::clamp(material.opacityFlagsPad.z, -0.95F, 0.95F);
        const sm::float3 color = clamp01(static_cast<sm::float3>(material.subsurfaceColorWeight));
        const sm::float3 alphaStar =
            1.0F - sm::exp(-11.43F * color + 15.38F * color * color - 13.91F * color * color * color);
        result.albedo = clamp01(alphaStar / sm::max(1.0F - result.g * (1.0F - alphaStar), sm::float3{1.0e-4F}));
    } else {
        const float depth = std::max(material.transmissionParams.x, 1.0e-4F);
        const sm::float3 extinction =
            -sm::log(sm::max(clamp01(static_cast<sm::float3>(material.transmissionColorWeight)), sm::float3{1.0e-4F})) /
            depth;
        const sm::float3 scattering = clamp01(static_cast<sm::float3>(material.transmissionScatter)) / depth;
        const sm::float3 muA = extinction - scattering;
        const float grayShift = std::max(0.0F, -std::min({muA.x, muA.y, muA.z}));
        result.sigmaT = extinction + grayShift;
        result.albedo = clamp01(scattering / sm::max(result.sigmaT, sm::float3{1.0e-4F}));
        result.g = std::clamp(material.transmissionScatter.w, -0.95F, 0.95F);
    }
    const float coatWeight = saturated(material.coatColorWeight.w);
    const float coatIor = std::max(material.coatRoughAnisoIorDark.z, 1.01F);
    const float weightedCoatIor = 1.0F + (coatIor - 1.0F) * coatWeight;
    const float relative = std::max(material.specularRoughAnisoIor.z, 1.0F) / std::max(weightedCoatIor, 1.0e-4F);
    const float f0sqrt = (relative - 1.0F) / (relative + 1.0F);
    const float scaledF0 = std::clamp(std::max(material.specularColorWeight.w, 0.0F) * f0sqrt * f0sqrt, 0.0F, 0.9999F);
    const float externalIor = (1.0F + std::sqrt(scaledF0)) / std::max(1.0F - std::sqrt(scaledF0), 1.0e-4F);
    result.eta = weightedCoatIor * (relative < 1.0F ? 1.0F / externalIor : externalIor);
    return result;
}

bool insideAabb(const harmonia::scene::Aabb& bounds, const sm::float3& point) {
    return point.x >= bounds.min.x && point.y >= bounds.min.y && point.z >= bounds.min.z && point.x <= bounds.max.x &&
           point.y <= bounds.max.y && point.z <= bounds.max.z;
}

bool overlaps(const harmonia::scene::Aabb& a, const harmonia::scene::Aabb& b) {
    return a.min.x <= b.max.x && a.min.y <= b.max.y && a.min.z <= b.max.z && a.max.x >= b.min.x && a.max.y >= b.min.y &&
           a.max.z >= b.min.z;
}

float aabbDistance(const harmonia::scene::Aabb& bounds, const sm::float3& point) {
    const sm::float3 delta = sm::max(sm::max(bounds.min - point, point - bounds.max), sm::float3{0.0F});
    return sm::length(delta);
}

enum class Containment {
    Outside,
    Inside,
    Boundary,
};

Containment containsSphere(const MediumSurface& surface, const sm::float3& point) {
    if (!insideAabb(surface.worldBounds, point)) {
        return Containment::Outside;
    }
    const sm::float3 objectPoint = static_cast<sm::float3>(surface.transform.inverseMatrix() * sm::float4(point, 1.0F));
    const float distance = sm::length(objectPoint);
    const float radius = surface.sphere->radius();
    if (std::abs(distance - radius) <= 1.0e-5F * std::max(1.0F, radius)) {
        return Containment::Boundary;
    }
    return distance < radius ? Containment::Inside : Containment::Outside;
}

Containment containsTriangleMesh(const MediumSurface& surface, const sm::float3& point) {
    if (!insideAabb(surface.worldBounds, point)) {
        return Containment::Outside;
    }
    const auto& vertices = surface.vertices;
    const auto& indices = surface.indices;
    const sm::float3 direction = sm::normalize(sm::float3{1.0F, 0.381967F, 0.731049F});
    const sm::float4x4 matrix = surface.transform.matrix();
    std::vector<float> distances;
    for (std::size_t t = 0; t + 2U < indices.size(); t += 3U) {
        const sm::float3 v0 = static_cast<sm::float3>(matrix * sm::float4(vertices[indices[t]].position, 1.0F));
        const sm::float3 v1 = static_cast<sm::float3>(matrix * sm::float4(vertices[indices[t + 1U]].position, 1.0F));
        const sm::float3 v2 = static_cast<sm::float3>(matrix * sm::float4(vertices[indices[t + 2U]].position, 1.0F));
        const sm::float3 edge1 = v1 - v0;
        const sm::float3 edge2 = v2 - v0;
        const sm::float3 normal = sm::cross(edge1, edge2);
        const float normalLength = sm::length(normal);
        if (normalLength > 0.0F) {
            const sm::float3 offset = point - v0;
            const float planeDistance = std::abs(sm::dot(offset, normal)) / normalLength;
            if (planeDistance <= 1.0e-6F) {
                const float d00 = sm::dot(edge1, edge1);
                const float d01 = sm::dot(edge1, edge2);
                const float d11 = sm::dot(edge2, edge2);
                const float d20 = sm::dot(offset, edge1);
                const float d21 = sm::dot(offset, edge2);
                const float denominator = d00 * d11 - d01 * d01;
                if (std::abs(denominator) > 1.0e-20F) {
                    const float v = (d11 * d20 - d01 * d21) / denominator;
                    const float w = (d00 * d21 - d01 * d20) / denominator;
                    const float u = 1.0F - v - w;
                    if (u >= -1.0e-5F && v >= -1.0e-5F && w >= -1.0e-5F) {
                        return Containment::Boundary;
                    }
                }
            }
        }
        const sm::float3 p = sm::cross(direction, edge2);
        const float determinant = sm::dot(edge1, p);
        if (std::abs(determinant) <= 1.0e-10F) {
            continue;
        }
        const float inverse = 1.0F / determinant;
        const sm::float3 offset = point - v0;
        const float u = inverse * sm::dot(offset, p);
        if (u < 0.0F || u > 1.0F) {
            continue;
        }
        const sm::float3 q = sm::cross(offset, edge1);
        const float v = inverse * sm::dot(direction, q);
        if (v < 0.0F || u + v > 1.0F) {
            continue;
        }
        const float distance = inverse * sm::dot(edge2, q);
        if (distance > 1.0e-6F && std::isfinite(distance)) {
            distances.push_back(distance);
        }
    }
    std::sort(distances.begin(), distances.end());
    std::size_t uniqueCount = 0;
    float previous = 0.0F;
    for (const float distance : distances) {
        if (uniqueCount == 0U || std::abs(distance - previous) > 1.0e-5F * std::max(1.0F, distance)) {
            ++uniqueCount;
            previous = distance;
        }
    }
    return (uniqueCount & 1U) != 0U ? Containment::Inside : Containment::Outside;
}

Containment classify(const MediumSurface& surface, const sm::float3& point) {
    return surface.sphere != nullptr ? containsSphere(surface, point) : containsTriangleMesh(surface, point);
}

} // namespace

PhotonSourceMediaAnalysis analyzePhotonSourceMedia(const std::vector<std::unique_ptr<Geometry>>& meshes,
                                                   const std::vector<InstanceRecord>& instances,
                                                   const std::vector<GpuMaterial>& materials,
                                                   const std::vector<harmonia::GpuLight>& analyticLights,
                                                   std::size_t analyticLightCount,
                                                   const std::vector<harmonia::GpuEmissiveTriangle>& photonEmitters) {
    PhotonSourceMediaAnalysis result;
    result.analyticMedia.assign(analyticLightCount, PhotonLightMedium{});
    result.emitterNeedsProbe.assign(photonEmitters.size(), 0U);
    const auto reject = [&result](std::string reason) {
        ++result.unsupportedCount;
        result.diagnostics.push_back(std::move(reason));
    };

    std::vector<MediumSurface> media;
    for (std::size_t i = 0; i < instances.size(); ++i) {
        const InstanceRecord& instance = instances[i];
        if (instance.meshIndex >= meshes.size() || instance.materialIndex >= materials.size() ||
            !photonSourceMediumPossible(materials[instance.materialIndex])) {
            continue;
        }
        const Geometry* geometry = meshes[instance.meshIndex].get();
        const auto* triangleMesh = dynamic_cast<const TriangleMesh*>(geometry);
        const auto* sphere = dynamic_cast<const Sphere*>(geometry);
        // The arrays are taken here, during the build; the mesh may release them afterwards.
        std::span<const harmonia::GpuVertex> vertices;
        std::span<const std::uint32_t> indices;
        if (triangleMesh != nullptr) {
            vertices = triangleMesh->data().vertices;
            indices = triangleMesh->data().indices;
        }
        MediumSurface surface{.instanceIndex = static_cast<std::uint32_t>(i),
                              .materialIndex = instance.materialIndex,
                              .worldBounds =
                                  harmonia::scene::worldAabbFromInstance(geometry->objectAabb(), instance.transform),
                              .vertices = vertices,
                              .indices = indices,
                              .sphere = sphere,
                              .transform = instance.transform,
                              .stableForSource = photonSourceMediumStable(materials[instance.materialIndex])};
        if (!surface.vertices.empty() || surface.sphere != nullptr) {
            media.push_back(surface);
        }
    }

    for (std::size_t i = 0; i < analyticLightCount; ++i) {
        const harmonia::GpuLight& light = analyticLights[i];
        const auto type = static_cast<LightType>(std::bit_cast<std::uint32_t>(light.type));
        if (type == LightType::Point || type == LightType::Spot) {
            const MediumSurface* owner = nullptr;
            bool rejected = false;
            for (const MediumSurface& surface : media) {
                const Containment containment = classify(surface, light.position);
                if (containment == Containment::Boundary) {
                    reject("analytic light " + std::to_string(i) + " lies on a medium boundary");
                    rejected = true;
                    break;
                }
                if (containment == Containment::Inside) {
                    if (owner != nullptr) {
                        owner = nullptr;
                        reject("analytic light " + std::to_string(i) + " is contained by multiple media");
                        rejected = true;
                        break;
                    }
                    owner = &surface;
                }
            }
            if (rejected) {
                continue;
            }
            if (owner != nullptr) {
                if (owner->stableForSource) {
                    result.analyticMedia[i] = makeSourceMedium(owner->materialIndex, materials[owner->materialIndex]);
                } else {
                    reject("analytic light " + std::to_string(i) +
                           " has an ambiguous or texture-varying source medium");
                }
            }
        } else if (type == LightType::Rect) {
            const float radius =
                std::sqrt(light.halfWidth * light.halfWidth + light.halfHeight * light.halfHeight) + 1.0e-3F;
            const bool overlapsMedium = std::any_of(media.begin(), media.end(), [&](const MediumSurface& surface) {
                return aabbDistance(surface.worldBounds, light.position) <= radius;
            });
            if (overlapsMedium) {
                reject("rect light " + std::to_string(i) + " overlaps a source medium");
            }
        }
    }

    // AABB overlap is only a conservative query flag, never proof of nesting. The GPU probe classifies
    // each sampled outward source point and rejects if more than one medium is active there.
    for (std::size_t emitterIndex = 0; emitterIndex < photonEmitters.size(); ++emitterIndex) {
        const harmonia::GpuEmissiveTriangle& emitter = photonEmitters[emitterIndex];
        const std::uint32_t instanceIndex = emitter.kind_pad.z;
        if (!(emitter.v0_area.w > 0.0F) || instanceIndex >= instances.size()) {
            continue;
        }
        // The photon ray generation resolves an emitter's maps from the emitter record alone. A
        // triangle carries its object-space vertices; a sphere record has no object-space frame, so
        // a sphere whose material projects its maps (box, sphere, tube) cannot be looked up there.
        if (emitter.kind_pad.x == static_cast<std::uint32_t>(harmonia::EmissiveKind::Sphere) &&
            emitter.kind_pad.y < materials.size() && materials[emitter.kind_pad.y].fuzzRoughPad.z != 0.0F) {
            reject("photon emitter " + std::to_string(emitterIndex) +
                   " is a sphere whose material projects its maps: the photon source path has no object-space frame "
                   "for it");
            continue;
        }
        harmonia::scene::Aabb emitterBounds;
        if (emitter.kind_pad.x == static_cast<std::uint32_t>(harmonia::EmissiveKind::Sphere)) {
            const sm::float3 center = static_cast<sm::float3>(emitter.v0_area);
            const sm::float3 radius = sm::float3{emitter.v0_area.w};
            emitterBounds = {.min = center - radius, .max = center + radius};
        } else {
            const sm::float3 v0 = static_cast<sm::float3>(emitter.v0_area);
            const sm::float3 v1 = v0 + static_cast<sm::float3>(emitter.edge1_emitR);
            const sm::float3 v2 = v0 + static_cast<sm::float3>(emitter.edge2_emitG);
            emitterBounds = {.min = sm::min(v0, sm::min(v1, v2)), .max = sm::max(v0, sm::max(v1, v2))};
        }
        for (const MediumSurface& surface : media) {
            if (surface.instanceIndex != instanceIndex && overlaps(emitterBounds, surface.worldBounds)) {
                result.emitterNeedsProbe[emitterIndex] = 1U;
                break;
            }
        }
    }
    return result;
}

bool photonSourceMediumPossible(const GpuMaterial& material) {
    const bool thinWalled = material.opacityFlagsPad.w > 0.5F;
    const float metalness = std::clamp(material.baseMetalnessDiffRough.x, 0.0F, 1.0F);
    const float transmission = saturated(material.transmissionColorWeight.w);
    const float subsurface = saturated(material.subsurfaceColorWeight.w);
    // Every map can replace a medium parameter at a hit (the weights, the metalness, the depth,
    // the radius), so any bound map counts as a mapped weight: conservative, never a missed medium.
    const bool mappedWeight = harmonia::hasAnyTextureSlot(material);
    const bool bulkSss =
        !thinWalled && (subsurface > 0.0F || mappedWeight) && (1.0F - metalness) * (1.0F - transmission) > 0.0F;
    const bool transmissionVolume = !thinWalled && material.transmissionParams.x > 1.0e-4F &&
                                    (transmission > 0.0F || mappedWeight) && 1.0F - metalness > 0.0F;
    return bulkSss || transmissionVolume ||
           (mappedWeight && material.opacityFlagsPad.w <= 0.5F && material.transmissionParams.x > 1.0e-4F);
}

/// Any map of the material, over all 41 bindless slots (the shared predicate): a medium whose
/// metalness, transmission depth, subsurface radius or weight varies per texel — through the
/// legacy slots or through `map_base_metalness`, `map_transmission_depth`, `map_subsurface_radius`,
/// `map_transmission_weight` ... — has no constant medium parameters. The former hand-written list
/// knew slots 0–15 only and let such a material pass as constant.
bool photonSourceMediumStable(const GpuMaterial& material) {
    if (harmonia::hasAnyTextureSlot(material) || saturated(material.opacityFlagsPad.x) < 1.0F) {
        return false;
    }
    const float metalness = saturated(material.baseMetalnessDiffRough.x);
    const float transmission = saturated(material.transmissionColorWeight.w);
    const bool bulkSss = material.opacityFlagsPad.w <= 0.5F && saturated(material.subsurfaceColorWeight.w) > 0.0F &&
                         (1.0F - metalness) * (1.0F - transmission) > 0.0F;
    const bool transmissionVolume = material.opacityFlagsPad.w <= 0.5F && material.transmissionParams.x > 1.0e-4F &&
                                    transmission > 0.0F && 1.0F - metalness > 0.0F;
    return !(bulkSss && transmissionVolume) && material.transmissionParams.z <= 0.0F;
}

} // namespace hyperion
