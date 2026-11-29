import common;
import math;
import medium_walk;
import env;
import photon_types;
import photon_map;
import photon_source;
import surface;
import texsampler;

/// Persist exactly the state needed by a later bounded chunk; no SMS work record is reused.
void savePhotonPath(uint pathIndex, RayPayload payload, bool pending)
{
    PhotonPathState saved;
    saved.throughput = payload.throughput;
    saved.depth = payload.depth;
    saved.origin = payload.origin;
    saved.active = pending ? 1u : 0u;
    saved.direction = payload.direction;
    saved.passedThrough = payload.passedThrough ? 1u : 0u;
    saved.seed = payload.seed;
    saved.eventIndex = payload.photonEventIndex;
    saved.mediumSigmaT = payload.mediumSigmaT;
    saved.insideMedium = payload.insideMedium ? 1u : 0u;
    saved.mediumAlbedo = payload.mediumAlbedo;
    saved.mediumG = payload.mediumG;
    saved.mediumEta = payload.mediumEta;
    saved._pad = uint3(0);
    pushConst.photonPaths[pathIndex] = saved;
    if (pending) InterlockedAdd(pushConst.photonStatus.pendingPaths, 1u);
}

bool sampleEnvironmentSource(inout RngState seed, out EnvironmentPhotonSample source)
{
    float envPdf;
    float3 envDirection = sampleEnvImportance(seed, envPdf);
    float3 radiance = evalEnvironment(envDirection, pushConst.envLuminanceScale);
    return sampleEnvironmentPhoton(pushConst.photonStatus.boundsCenterRadius.xyz,
        pushConst.photonStatus.boundsCenterRadius.w, envDirection, envPdf, radiance,
        randFloat2(seed), source);
}

float3 photonEmitterRadiance(GpuEmissiveTriangle emitter, float2 positionSample)
{
    GpuMaterial mat = materials[emitter.kind_pad.y];
    float2 uv = 0.0.xx;
    if (emitter.kind_pad.x == kEmissiveTriangle) {
        GpuInstance instance = instances[emitter.kind_pad.z];
        uint offset = instance.indexOffset + emitter.kind_pad.w * 3u;
        // Hyperion's global index buffer already contains scene-global vertex indices.
        GpuVertex v0 = vertices[indices[offset]];
        GpuVertex v1 = vertices[indices[offset + 1u]];
        GpuVertex v2 = vertices[indices[offset + 2u]];
        float3 bary = photonTriangleBarycentric(positionSample);
        uv = v0.uv * bary.x + v1.uv * bary.y + v2.uv * bary.z;
    }
    HyperionTextureSampler tex;
    return evalOpenPbrEmission(mat, tex, uv) * evalGeometryOpacity(mat, tex, uv);
}

bool sampleScenePhoton(inout RngState seed, out EnvironmentPhotonSample source, out int mediumSource)
{
    mediumSource = -1;
    source.origin = 0.0.xxx;
    source.direction = 0.0.xxx;
    source.weight = 0.0.xxx;
    // Preserve the original environment-only sample stream and arithmetic exactly.
    if (pushConst.photonEnvironmentProbability == 1.0)
        return sampleEnvironmentSource(seed, source);

    float category = randFloat(seed);
    if (pushConst.photonEnvironmentProbability > 0.0 && category < pushConst.photonEnvironmentProbability) {
        if (!sampleEnvironmentSource(seed, source)) return false;
        source.weight /= pushConst.photonEnvironmentProbability;
        return photonValidSource(source);
    }
    float analyticThreshold = pushConst.photonEnvironmentProbability + pushConst.photonAnalyticProbability;
    if (pushConst.photonAnalyticProbability > 0.0 && category < analyticThreshold) {
        uint count = pushConst.analyticLightCount;
        uint index = min(uint(randFloat(seed) * float(count)), count - 1u);
        float selectionPdf = pushConst.photonAnalyticProbability / float(count);
        mediumSource = (asuint(lights[index].typeF) == kLightDirectional ||
                        pushConst.photonLightMedia[index].materialIndex < 0) ? -1 : int(index);
        return sampleAnalyticPhoton(lights[index], randFloat2(seed), randFloat2(seed),
            pushConst.photonStatus.boundsCenterRadius.xyz, pushConst.photonStatus.boundsCenterRadius.w,
            selectionPdf, source);
    }
    if (pushConst.photonEmissiveProbability > 0.0) {
        float emitterPdf;
        uint index = photonSelectCdf(pushConst.photonEmitterCdf, pushConst.photonEmissiveCount,
            randFloat(seed), emitterPdf);
        if (index == kPhotonInvalidIndex) return false;
        GpuEmissiveTriangle emitter = pushConst.photonEmitters[index];
        float2 positionSample = randFloat2(seed);
        float3 radiance = photonEmitterRadiance(emitter, positionSample);
        return sampleEmissivePhoton(emitter, positionSample, randFloat2(seed), radiance,
            pushConst.photonEmissiveProbability * emitterPdf, source);
    }
    return false;
}

/// One light-path chunk. This deliberately uses the SAME radiance hit groups and medium events
/// as the camera walk. Surface continuation selects adjoint transport; only volumetric scattering
/// events are stored. All authored source categories share the explicit host selection PDF.
void traceScenePhotons(bool resume)
{
    uint pathIndex = DispatchRaysIndex().x;
    if (pathIndex >= pushConst.photonEmissionCount) return;

    RayPayload payload;
    if (resume) {
        PhotonPathState saved = pushConst.photonPaths[pathIndex];
        if (saved.active == 0u) return;
        payload.radiance = 0.0.xxx;
        payload.throughput = saved.throughput;
        payload.origin = saved.origin;
        payload.direction = saved.direction;
        payload.depth = saved.depth;
        payload.seed = saved.seed;
        payload.terminated = false;
        payload.specularBounce = true;
        payload.passedThrough = saved.passedThrough != 0u;
        payload.lastBsdfPdf = 0.0;
        payload.insideMedium = saved.insideMedium != 0u;
        payload.mediumSigmaT = saved.mediumSigmaT;
        payload.mediumAlbedo = saved.mediumAlbedo;
        payload.mediumG = saved.mediumG;
        payload.mediumEta = saved.mediumEta;
        payload.mediumFreeDist = 0.0;
        payload.smsSlot = 0u;
        payload.smsClass = 1u;
        payload.smsCaster = payload.smsCasterMat = 0u;
        payload.smsPrefixSpecular = true;
        payload.primaryT = kInf;
        payload.photonPass = true;
        payload.photonIndex = pathIndex;
        payload.photonEventIndex = saved.eventIndex;
    } else {
        RngState seed = makeRngState(hashCombine(pathIndex, pushConst.rngSeed ^ 0x9E3779B9u),
            pushConst.photonProgressOrSortBlock);
        EnvironmentPhotonSample source;
        int mediumSource;
        if (!sampleScenePhoton(seed, source, mediumSource)) {
            InterlockedAdd(pushConst.photonStatus.counters[kPhotonStatusInvalid], 1u);
            return;
        }
        payload.radiance       = 0.0.xxx;
        payload.throughput     = source.weight;
        payload.origin         = source.origin;
        payload.direction      = source.direction;
        payload.depth          = 0u;
        payload.seed           = seed;
        payload.terminated     = false;
        payload.specularBounce = true;
        payload.passedThrough  = false;
        payload.lastBsdfPdf    = 0.0;
        payload.insideMedium   = false;
        payload.mediumSigmaT   = 0.0.xxx;
        payload.mediumAlbedo   = 0.0.xxx;
        payload.mediumG        = 0.0;
        payload.mediumEta      = 1.0;
        payload.mediumFreeDist = 0.0;
        payload.smsSlot = 0u;
        payload.smsClass = 1u;
        payload.smsCaster = payload.smsCasterMat = 0u;
        payload.smsPrefixSpecular = true;
        payload.primaryT = kInf;
        payload.photonPass = true;
        payload.photonIndex = pathIndex;
        payload.photonEventIndex = 0u;
        if (mediumSource >= 0) {
            PhotonLightMedium medium = pushConst.photonLightMedia[mediumSource];
            payload.mediumSigmaT = medium.sigmaT;
            payload.mediumAlbedo = medium.albedo;
            payload.mediumG = medium.g;
            payload.mediumEta = medium.eta;
            payload.insideMedium = true;
        }
    }

    const uint kMaxMediumWalk = 256u;
    uint surfaceBounces = payload.depth;
    uint totalIters = 0u;
    const uint maxIters = pushConst.maxDepth + kMaxMediumWalk;
    while (surfaceBounces < pushConst.maxDepth && !payload.terminated && totalIters < maxIters) {
        bool wasInMedium = payload.insideMedium;
        RayDesc ray;
        ray.Origin = payload.origin;
        ray.Direction = payload.direction;
        ray.TMin = (wasInMedium || payload.passedThrough) ? kMediumEpsilon : kRayEpsilon;
        if (wasInMedium) {
            payload.mediumFreeDist = mediumSampleFreeFlight(payload.mediumSigmaT, payload.mediumAlbedo, payload.seed);
            ray.TMax = payload.mediumFreeDist;
        } else {
            ray.TMax = kInf;
        }
        TraceRay(tlas, RAY_FLAG_NONE, kInstanceMaskAll, 0, 2, 0, ray, payload);
        ++totalIters;
        if (!wasInMedium && !payload.passedThrough) {
            ++surfaceBounces;
            ++payload.depth;
        }
    }
    // A chunk boundary is a pause, never a dropped path. The host resumes pending paths before
    // sorting or accumulating the camera image; every continuation remains independently bounded.
    bool pending = !payload.terminated && surfaceBounces < pushConst.maxDepth && totalIters >= maxIters;
    savePhotonPath(pathIndex, payload, pending);
}

[shader("raygeneration")]
void main()
{
    traceScenePhotons(pushConst.photonMode == 3u);
}
