import common;
import math;
import medium_walk;
import sms_work;
import env;
import haze;
import photon_types;
import photon_map;
import photon_source;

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

/// One light-path chunk. This deliberately uses the SAME radiance hit groups and medium events
/// as the camera walk. Surface continuation selects adjoint transport; only volumetric scattering
/// events are stored. Other emitters are rejected by the host for this first domain.
void traceEnvironmentPhotons(bool resume)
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
        float envPdf;
        float3 envDirection = sampleEnvImportance(seed, envPdf);
        float3 radiance = evalEnvironment(envDirection, pushConst.envLuminanceScale);
        EnvironmentPhotonSample source;
        if (!sampleEnvironmentPhoton(pushConst.photonStatus.boundsCenterRadius.xyz,
                pushConst.photonStatus.boundsCenterRadius.w, envDirection, envPdf, radiance,
                randFloat2(seed), source)) {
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
void pathTracingRaygen()
{
    if (pushConst.photonMode == 1u || pushConst.photonMode == 3u) {
        traceEnvironmentPhotons(pushConst.photonMode == 3u);
        return;
    }

    uint2 launchID = DispatchRaysIndex().xy;
    uint2 launchDim = DispatchRaysDimensions().xy;

    uint pixelKey = launchID.x + launchID.y * launchDim.x;
    float3 totalRadiance = 0.0.xxx;
    const uint spp = max(pushConst.samplesPerPixel, 1u);

    for (uint s = 0; s < spp; ++s) {
        // A0(a): fresh Owen-Sobol' sample per (pixel, frame, spp-index); dim resets to 0 so
        // camera AA jitter takes the first low-discrepancy 2D, lens the next, path the rest.
        RngState seed = makeRngState(hashCombine(pixelKey, pushConst.rngSeed), pushConst.frameIndex * spp + s);
        float2 jitter = float2(randFloat(seed), randFloat(seed));
        float2 uv = (float2(launchID) + jitter) / float2(launchDim);
        uv.y = 1.0 - uv.y;

        float4 clipPos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
        float4 viewPos = mul(camera.invProj, clipPos);
        viewPos /= max(viewPos.w, 1.0e-6);

        float3 rayDir = normalize(mul((float3x3)camera.invView, viewPos.xyz));
        float3 rayOrigin = camera.position.xyz;

        if (camera.lensRadius > 0.0) {
            float2 lens = camera.lensRadius * sampleDisk(randFloat2(seed));
            float3 lensWorld = mul((float3x3)camera.invView, float3(lens, 0.0));
            float3 focalPoint = rayOrigin + rayDir * camera.focusDistance;
            rayOrigin += lensWorld;
            rayDir = normalize(focalPoint - rayOrigin);
        }

        RayPayload payload;
        payload.radiance       = 0.0.xxx;
        payload.throughput     = 1.0.xxx;
        payload.origin         = rayOrigin;
        payload.direction      = rayDir;
        payload.depth          = 0u;
        payload.seed           = seed;
        payload.terminated     = false;
        payload.specularBounce = false;
        payload.passedThrough  = false;
        payload.lastBsdfPdf    = 0.0;
        payload.insideMedium   = false;
        payload.mediumSigmaT   = 0.0.xxx;
        payload.mediumAlbedo   = 0.0.xxx;
        payload.mediumG        = 0.0;
        payload.mediumEta      = 1.0;
        payload.mediumFreeDist = 0.0;
        payload.smsSlot = pixelKey*spp+s;
        payload.smsClass = 1u; // clean primary; null/unsupported interactions clear it
        payload.smsCaster = payload.smsCasterMat = 0u;
        payload.smsPrefixSpecular = true;
        // Distance to the surface the camera ray ends on (kInf for the sky):
        // written by the closest-hit and the miss shader of the first segment.
        payload.primaryT = kInf;
        payload.photonPass = false;
        payload.photonIndex = 0u;
        payload.photonEventIndex = 0u;
        // Initialize EVERY slot's metadata, including misses and SMS-off runs: the
        // resolve/validate pass checks samples/dimensions per slot even when the
        // phase stays Absent. Collection below stays gated on partition resolution.
        {
            SmsWorkRecord work = {};
            work.words[7].zw = uint2(hashCombine(pixelKey, pushConst.rngSeed),
                hashCombine(pushConst.frameIndex, s));
            work.words[13].zw = uint2(pushConst.emissiveTriangleCount, pushConst.maxDepth);
            work.words[14] = uint4(asuint(camera.exposure), spp, pushConst.frameIndex, pushConst.rngSeed);
            work.words[15] = uint4(s, 0u, launchDim);
            work.words[12].w = pushConst.smsPartitionResolution;
            pushConst.smsWork[payload.smsSlot] = work;
        }

        // Surface-bounce budget vs volumetric-walk budget are SEPARATE. A dense subsurface/
        // transmission medium has a tiny mean free path, so one surface bounce can expand into
        // hundreds of internal segments; charging each against maxDepth would starve the
        // surrounding light transport. Medium segments consume their own budget and do NOT advance
        // payload.depth; a global iteration cap guarantees termination.
        const uint kMaxMediumWalk = 256u;
        uint surfaceBounces = 0u;
        uint totalIters = 0u;
        const uint maxIters = pushConst.maxDepth + kMaxMediumWalk;
        while (surfaceBounces < pushConst.maxDepth && !payload.terminated && totalIters < maxIters) {
            bool wasInMedium = payload.insideMedium;
            RayDesc ray;
            ray.Origin = payload.origin;
            ray.Direction = payload.direction;
            // A null interaction (opacity pass-through) and a medium segment both RESUME the
            // ray rather than scatter it, so both use the small continuation epsilon; only a
            // real bounce needs the scattering self-intersection guard.
            ray.TMin = (wasInMedium || payload.passedThrough) ? kMediumEpsilon : kRayEpsilon;
            if (wasInMedium) {
                payload.mediumFreeDist = mediumSampleFreeFlight(payload.mediumSigmaT, payload.mediumAlbedo, payload.seed);
                ray.TMax = payload.mediumFreeDist;
            } else {
                ray.TMax = kInf;
            }
            TraceRay(tlas, RAY_FLAG_NONE, kInstanceMaskAll, 0, 2, 0, ray, payload);
            totalIters++;
            // Only an ordinary (non-medium) segment that actually SCATTERED counts as a
            // surface bounce toward maxDepth. An OpenPBR opacity pass-through selected the
            // ambient-medium side of mix(ambient, surface, geometry_opacity): no surface was
            // there, so it is a null interaction like a medium free-flight segment. Charging
            // it would black out cut-out geometry wherever a ray grazes several crossings
            // (the budget runs out before any light is gathered); the global maxIters cap
            // still guarantees termination.
            if (!wasInMedium && !payload.passedThrough) {
                surfaceBounces++;
                payload.depth++;
            }
        }

        // NaN/Inf guard only: a single degenerate path must never contaminate the
        // accumulation. Hyperion is the unbiased reference — no firefly clamp.
        float3 sampleRadiance = max(payload.radiance * camera.exposure, 0.0.xxx);
        if (!all(isfinite(sampleRadiance)) || any(isnan(sampleRadiance))) {
            sampleRadiance = 0.0.xxx;
        }
        // Distance haze: the medium between the camera and the surface the ray
        // ends on. The sky (infinite distance) is the radiance the haze fades
        // into and is left as it is. The sample is exposed radiance, so the
        // in-scattered sky carries the same exposure.
        const Haze haze = {pushConst.hazeDensity, pushConst.hazeHeight};
        if (hazeActive(haze) && payload.primaryT < kInf) {
            const float tau = hazeOpticalDepth(haze, rayOrigin, rayOrigin + rayDir * payload.primaryT);
            // The blur of the in-scattered sky is an angle: the mip level follows the
            // width of the environment map, as it does in Theia (hazeSkyLod).
            uint envWidth = 0u;
            uint envHeight = 0u;
            envMap.GetDimensions(envWidth, envHeight);
            const float3 sky = camera.exposure * pushConst.envLuminanceScale *
                               sampleEnvMapAtLevel(rayDir, hazeSkyLod(float(envWidth)));
            sampleRadiance = hazeComposite(sampleRadiance, tau, sky);
        }

        totalRadiance += sampleRadiance;
    }

    // Per-dispatch radiance only. Harmonia's AccumulationPass is the ONE history
    // owner; blending here too leaves a permanent first-frame variance floor.
    // Exposure was applied above; captures do not use firefly clamps.
    const float3 currentSample = totalRadiance / float(spp);
    hdrTarget[launchID] = float4(currentSample, 1.0);
}
