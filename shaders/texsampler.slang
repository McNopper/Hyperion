// texsampler.slang — Hyperion's bindless texture fetch for the shared surface module.
//
// Lives in its own module because more than one hit stage needs it: the
// closest-hit populates the full OpenPBR surface frame, the shadow any-hit
// samples `map_geometry_opacity` alone, the photon stages resolve emission and
// opacity, and the SMS compute resolves a receiver. All must read a map the same
// way (mip 0, combined image sampler, at the map's own texture coordinates from
// its per-map metadata) or the cutout would differ between camera and shadow
// rays.

import common;
import surface;

/// Bindless-texture fetcher for the shared surface-frame populator (mip 0). Map slot `slot` of
/// `mat`: its bindless index, its metadata (the UV transform and the projection, from the scene's
/// texture-metadata table), the lookup coordinates, the fetch.
struct HyperionTextureSampler : ISurfaceTextureSampler {
    float4 sampleTex(GpuMaterial mat, uint slot, TextureCoordinates c) {
        const uint idx = materialTextureSlot(mat, slot);
        return bindlessTextures[NonUniformResourceIndex(idx)]
            .SampleLevel(bindlessSamplers[NonUniformResourceIndex(idx)],
                         textureCoordinates(materialTextureMeta(mat, slot, textureMeta), c), 0.0);
    }
};
