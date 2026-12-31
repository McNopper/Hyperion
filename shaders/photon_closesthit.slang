import common;
import math;
import bsdf;
import path_integrator;
import medium_walk;
import surface;
import texsampler;
import hit_geometry;

/// Walk boundary on a light path: a ray struck its medium's owner while inside it. This is the
/// adjoint of the camera path's shadeMediumBoundary (closesthit.slang). A bulk-subsurface walk
/// ends at a white-diffuse vertex (shadePhotonBulkSssExit); a transmission-volume walk - a real
/// dielectric_volume interior - exits by refraction. Importance transport carries no eta^2
/// radiance scale (mediumResolveExit's `importance` flag).
void shadePhotonMediumBoundary(inout RayPayload payload, HitInfo hit)
{
    float3 outwardN = hit.geoNormal;
    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
        mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());
    if (payload.mediumBulkSss && mediumAtExterior(WorldRayDirection(), outwardN)) {
        shadePhotonBulkSssExit(payload, hit);
        return;
    }
    float3 outOrigin, outDir;
    bool exited = mediumResolveExit(payload.throughput, payload.seed, payload.mediumEta,
        WorldRayDirection(), outwardN, hit.position, outOrigin, outDir, true);
    payload.direction = outDir;
    payload.origin = outOrigin;
    if (exited) {
        payload.insideMedium  = false;
        payload.mediumBulkSss = false;
    }
}

/// Bulk-subsurface walk exit on a light path - the adjoint of the camera path's
/// shadeBulkSssExit: the walk ends at its FIRST contact with the object's exterior (an interior
/// cavity wall reflects it, mediumAtExterior) and the exit
/// point scatters like a Lambertian surface of unit albedo, so light leaves the medium exactly
/// as the camera path gathers it there (Cycles subsurface_shader_data_setup; the walk's
/// throughput carries the medium's color). `wo` is the walk's outgoing direction, front-facing
/// at the exit like the camera path's (Cycles re-enters the exit point from the outside).
void shadePhotonBulkSssExit(inout RayPayload payload, HitInfo hit)
{
    // Exit normals point ALONG the walk direction (the camera path's shadeBulkSssExit explains
    // why): into the exterior, or into an interior cavity at a contact with a surface that
    // faces the walk.
    const float3 wo = normalize(WorldRayDirection());
    const float3 N    = dot(hit.normal,    wo) >= 0.0 ? hit.normal    : -hit.normal;
    const float3 geoN = dot(hit.geoNormal, wo) >= 0.0 ? hit.geoNormal : -hit.geoNormal;
    float3 T, B;
    buildAnisotropyFrame(N, hit.tangent, T, B);
    SurfaceFrame f;
    f.normal    = N;
    f.meshNormal = N;
    f.geoNormal = geoN;
    f.T = T; f.B = B;
    f.coatN = N; f.coatT = T; f.coatB = B;
    f.backface  = false;
    payload.insideMedium  = false;
    payload.mediumBulkSss = false;
    photonBsdfContinuation(payload, hit.position, geoN, wo, whiteDiffuseExitMaterial(), f, N);
}

/// Importance-side BSDF continuation of a light path at a surface vertex: the adjoint BSDF
/// sample (which already carries per-lobe Cycles bump/terminator M_c inside its weight via
/// evalBSDF/pdfBSDF when meshNormal is supplied), Russian roulette and the continuation ray -
/// a light path has no emission and no NEE here. `position` / `originNormal` spawn the continuation
/// ray (the RAW outward-winding geometric normal, the dielectric-sidedness contract); `f` is the
/// resolved shading frame, `meshNormal` the pre-map smooth normal and `wo` the direction toward
/// the path's previous vertex, front-facing in it.
/// Shared by real surfaces and the bulk-subsurface exit vertex so both continue identically.
void photonBsdfContinuation(inout RayPayload payload, float3 position, float3 originNormal,
                            float3 wo, GpuMaterial mat, SurfaceFrame f, float3 meshNormal)
{
    BSDFSample sampled = sampleBSDFImportance(mat, wo, f.normal, f.T, f.B,
        f.coatN, f.coatT, f.coatB, f.backface, payload.seed, meshNormal, f.geoNormal);
    if (sampled.pdf <= 0.0 || maxComp(sampled.weight) <= 0.0 || !all(isfinite(sampled.weight))) {
        payload.terminated = true;
        return;
    }
    payload.throughput *= sampled.weight;
    payload.specularBounce = sampled.isDelta;
    payload.lastBsdfPdf = sampled.isDelta ? 1.0e30 : sampled.pdf;
    payload.insideMedium = sampled.entersMedium;
    payload.mediumSigmaT = sampled.mediumSigmaT;
    payload.mediumAlbedo = sampled.mediumAlbedo;
    payload.mediumG = sampled.mediumG;
    payload.mediumEta = sampled.mediumEta;
    payload.mediumBulkSss = sampled.mediumBulkSss;
    payload.origin = surfaceContinuationOrigin(position, originNormal,
        sampled.direction, sampled.entersMedium);
    payload.direction = normalize(sampled.direction);

    if (payload.depth >= kRRMinDepth) {
        float q = saturate(maxComp(payload.throughput));
        if (randFloat(payload.seed) > q) {
            payload.terminated = true;
            return;
        }
        payload.throughput /= max(q, 1.0e-3);
    }
}

/// Shared OpenPBR texture/sidedness/BSDF continuation, with no emission or NEE in this light path.
void shadePhotonSurface(inout RayPayload payload, HitInfo hit)
{
    GpuInstance instance = instances[hit.instanceIndex];
    GpuMaterial mat = materials[instance.materialIndex];
    float3 wo = -normalize(WorldRayDirection());
    HyperionTextureSampler tex;
    SurfaceFrame f = applyOpenPbrTextureMaps(mat, tex, wo, hit.normal, hit.geoNormal, hit.tangent,
                                             hitTextureCoordinates(hit));
    payload.passedThrough = false;

    float opacity = saturate(mat.opacityFlagsPad.x);
    if (payload.photonProbeBoundaryCheck) {
        if (hit.instanceIndex != payload.smsCaster) {
            bool hasMedium, supported;
            MediumState unused;
            mediumParametersForMaterial(mat, hasMedium, supported, unused);
            if (hasMedium) payload.photonProbeInvalid = true;
        }
        payload.passedThrough = false;
        return;
    }
    if (payload.photonMediumProbe) {
        bool hasMedium, supported;
        MediumState entered;
        mediumParametersForMaterial(mat, hasMedium, supported, entered);
        if (hasMedium) {
            if (!supported || opacity < 1.0) {
                payload.photonProbeInvalid = true;
                payload.passedThrough = false;
                return;
            }
            bool changed = hit.frontFace ?
                mediumStackPushInstance(payload.photonProbeStack, entered, hit.instanceIndex) :
                mediumStackRemoveInstance(payload.photonProbeStack, hit.instanceIndex);
            if (!changed) {
                payload.photonProbeInvalid = true;
                payload.passedThrough = false;
                return;
            }
        }
        float3 forward = normalize(WorldRayDirection());
        payload.origin = numericalRayOrigin(hit.position, hit.geoNormal, forward, kNullInteractionEpsilon);
        payload.direction = forward;
        payload.passedThrough = true;
        return;
    }

    if (randFloat(payload.seed) < (1.0 - opacity)) {
        float3 forward = -wo;
        payload.origin = numericalRayOrigin(hit.position, hit.geoNormal, forward, kNullInteractionEpsilon);
        payload.direction = forward;
        payload.passedThrough = true;
        return;
    }

    photonBsdfContinuation(payload, hit.position, hit.geoNormal, wo, mat, f, f.meshNormal);
}

[shader("closesthit")]
void triangleClosestHit(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attr)
{
    HitInfo hit = makeTriangleHit(attr);
    if (payload.insideMedium)
        shadePhotonMediumBoundary(payload, hit);
    else
        shadePhotonSurface(payload, hit);
}

[shader("closesthit")]
void sphereClosestHit(inout RayPayload payload, in SphereIntersectionAttributes attr)
{
    HitInfo hit = makeSphereHit(attr);
    if (payload.insideMedium)
        shadePhotonMediumBoundary(payload, hit);
    else
        shadePhotonSurface(payload, hit);
}
