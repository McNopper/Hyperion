import common;
import math;
import bsdf;
import path_integrator;
import medium_walk;
import surface;
import texsampler;
import hit_geometry;

void shadePhotonMediumBoundary(inout RayPayload payload, HitInfo hit)
{
    float3 outwardN = hit.geoNormal;
    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT,
        mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());
    float3 outOrigin, outDir;
    bool exited = mediumResolveExit(payload.throughput, payload.seed, payload.mediumEta,
        WorldRayDirection(), outwardN, hit.position, outOrigin, outDir, true);
    payload.direction = outDir;
    payload.origin = outOrigin;
    if (exited)
        payload.insideMedium = false;
}

/// Shared OpenPBR texture/sidedness/BSDF continuation, with no emission or NEE in this light path.
void shadePhotonSurface(inout RayPayload payload, HitInfo hit)
{
    GpuInstance instance = instances[hit.instanceIndex];
    GpuMaterial mat = materials[instance.materialIndex];
    float3 wo = -normalize(WorldRayDirection());
    HyperionTextureSampler tex;
    SurfaceFrame f = applyOpenPbrTextureMaps(mat, tex, wo, hit.normal, hit.geoNormal, hit.tangent, hit.uv);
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
        payload.origin = hit.position + hit.geoNormal *
            (dot(forward, hit.geoNormal) >= 0.0 ? kNullInteractionEpsilon : -kNullInteractionEpsilon);
        payload.direction = forward;
        payload.passedThrough = true;
        return;
    }

    if (randFloat(payload.seed) < (1.0 - opacity)) {
        float3 forward = -wo;
        payload.origin = hit.position + hit.geoNormal *
            (dot(forward, hit.geoNormal) >= 0.0 ? kNullInteractionEpsilon : -kNullInteractionEpsilon);
        payload.direction = forward;
        payload.passedThrough = true;
        return;
    }

    BSDFSample sampled = sampleBSDFImportance(mat, wo, f.normal, f.T, f.B,
        f.coatN, f.coatT, f.coatB, f.backface, payload.seed);
    if (sampled.pdf <= 0.0 || maxComp(sampled.weight) <= 0.0 || !all(isfinite(sampled.weight))) {
        payload.terminated = true;
        return;
    }
    float continuationG;
    float continuationFactor = shadowTerminatorFactor(f.normal, f.geoNormal,
        normalize(sampled.direction), continuationG);
    if (continuationFactor <= 0.0) {
        payload.terminated = true;
        return;
    }
    payload.throughput *= sampled.weight * continuationFactor;
    payload.specularBounce = sampled.isDelta;
    payload.lastBsdfPdf = sampled.isDelta ? 1.0e30 : sampled.pdf;
    payload.insideMedium = sampled.entersMedium;
    payload.mediumSigmaT = sampled.mediumSigmaT;
    payload.mediumAlbedo = sampled.mediumAlbedo;
    payload.mediumG = sampled.mediumG;
    payload.mediumEta = sampled.mediumEta;
    payload.origin = surfaceContinuationOrigin(hit.position, hit.geoNormal,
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
