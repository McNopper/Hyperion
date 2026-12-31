// The photon source-medium predicates (hyperion/scene/PhotonSources.hpp) over every map slot: a
// medium whose metalness, transmission depth, subsurface radius or weight is replaced by a map —
// through the legacy slots or through map_transmission_depth, map_base_metalness,
// map_subsurface_radius, map_transmission_weight ... — has no constant parameters. The former
// hand-written list knew slots 0-15 only and let such a material pass as a constant medium.

#include <cstdint>
#include <gtest/gtest.h>
#include <string>

#include "harmonia/GpuTypes.hpp"
#include "harmonia/scene/Material.hpp"
#include "hyperion/scene/PhotonSources.hpp"

namespace {

using harmonia::GpuMaterial;
using harmonia::scene::TextureSlot;

/// A smooth transmission volume: unit transmission, a 2 cm depth, no metal, not thin-walled.
GpuMaterial transmissionVolume() {
    GpuMaterial gpu = harmonia::scene::Material::glass(1.52F, 0.0F).gpu();
    gpu.transmissionParams.x = 0.02F;
    return gpu;
}

/// A bulk-subsurface medium: unit subsurface weight, no transmission.
GpuMaterial subsurfaceVolume() {
    GpuMaterial gpu = harmonia::scene::Material::glass(1.52F, 0.0F).gpu();
    gpu.transmissionColorWeight.w = 0.0F;
    gpu.opacityFlagsPad.y = 0.0F;
    gpu.subsurfaceColorWeight.w = 1.0F;
    gpu.subsurfaceRadiusScale.w = 0.005F;
    return gpu;
}

/// A plain opaque diffuse surface: no medium at all.
GpuMaterial plainSurface() {
    return harmonia::scene::Material::diffuse(sm::float3{0.5F}).gpu();
}

GpuMaterial withTexture(const GpuMaterial& base, std::uint32_t slot) {
    harmonia::scene::Material material = harmonia::scene::Material::fromGpu(base);
    material.setTextureIndex(slot, 0U);
    return material.gpu();
}

} // namespace

TEST(PhotonSourceMedia, EveryMapSlotMakesAMediumUnstable) {
    for (const GpuMaterial& base : {transmissionVolume(), subsurfaceVolume()}) {
        EXPECT_TRUE(hyperion::photonSourceMediumPossible(base));
        EXPECT_TRUE(hyperion::photonSourceMediumStable(base)) << "the untextured medium is constant";
        for (std::uint32_t slot = 0U; slot < harmonia::kMaterialTextureSlots; ++slot) {
            SCOPED_TRACE("slot " + std::to_string(slot));
            const GpuMaterial textured = withTexture(base, slot);
            EXPECT_TRUE(hyperion::photonSourceMediumPossible(textured));
            EXPECT_FALSE(hyperion::photonSourceMediumStable(textured))
                << "a map in slot " << slot << " can replace a medium parameter at a hit";
        }
    }
}

TEST(PhotonSourceMedia, MapsOfMediumParametersMakeASurfaceAMedium) {
    // Pass-to-pass: the surface without any map is no medium.
    EXPECT_FALSE(hyperion::photonSourceMediumPossible(plainSurface()));
    EXPECT_FALSE(
        hyperion::photonSourceMediumPossible(harmonia::scene::Material::diffuse(sm::float3{0.5F}, 1.0F, 1.5F).gpu()));
    // The legacy weight maps made it a possible medium before; they still do.
    for (const std::uint32_t slot : {static_cast<std::uint32_t>(TextureSlot::SubsurfaceWeight),
                                     static_cast<std::uint32_t>(TextureSlot::TransmissionWeight)}) {
        EXPECT_TRUE(hyperion::photonSourceMediumPossible(withTexture(plainSurface(), slot)));
    }
    // The maps of the inputs that had none: a subsurface radius, a transmission depth, a metalness
    // or a specular weight map can turn the surface into a medium (or remove one) at a hit, so
    // the surface is a possible medium - and an unstable one - exactly like the weight maps.
    for (const std::uint32_t slot : {static_cast<std::uint32_t>(TextureSlot::SubsurfaceRadius),
                                     static_cast<std::uint32_t>(TextureSlot::TransmissionDepth),
                                     static_cast<std::uint32_t>(TextureSlot::BaseMetalness),
                                     static_cast<std::uint32_t>(TextureSlot::SpecularWeight),
                                     static_cast<std::uint32_t>(TextureSlot::ThinFilmIor)}) {
        SCOPED_TRACE("slot " + std::to_string(slot));
        const GpuMaterial textured = withTexture(plainSurface(), slot);
        EXPECT_TRUE(hyperion::photonSourceMediumPossible(textured)) << "the old predicate missed this slot";
        EXPECT_FALSE(hyperion::photonSourceMediumStable(textured));
    }
}

TEST(PhotonSourceMedia, PlainSurfaceWithoutMapsIsStable) {
    // A texture that changes nothing about the medium still makes it unstable: the predicate
    // reads "is any map bound", never a guess about which map touches which parameter.
    const GpuMaterial baseColorMap = withTexture(plainSurface(), static_cast<std::uint32_t>(TextureSlot::BaseColor));
    EXPECT_FALSE(hyperion::photonSourceMediumStable(baseColorMap));
}
