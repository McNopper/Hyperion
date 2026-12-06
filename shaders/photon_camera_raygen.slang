import common;
import math;
import medium_walk;
import sms_work;
import env;
import haze;

[shader("raygeneration")]
void pathTracingRaygen()
{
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
        payload.matteHoldout   = false;
        payload.lastBsdfPdf    = 0.0;
        payload.insideMedium   = false;
        payload.mediumSigmaT   = 0.0.xxx;
        payload.mediumAlbedo   = 0.0.xxx;
        payload.mediumG        = 0.0;
        payload.mediumEta      = 1.0;
        payload.mediumBulkSss  = false;
        payload.mediumFreeDist = 0.0;
        payload.mediumOwner    = 0u;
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
        // Initialize only live SMS slots. SMS-off uses a zero-capacity queue
        // with one dummy record, so no per-pixel write is valid or necessary.
        if (pushConst.smsPartitionResolution != 0u) {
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
            // Continuation origins are already offset exactly once. Only the primary camera ray
            // retains its near guard; a second TMin advance would skip nearby interfaces.
            ray.TMin = totalIters == 0u ? kRayEpsilon : 0.0;
            if (wasInMedium) {
                payload.mediumFreeDist = mediumSampleFreeFlight(payload.mediumSigmaT, payload.mediumAlbedo, payload.throughput, payload.seed);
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
        if (hazeActive(haze) && payload.primaryT < kInf && !payload.matteHoldout) {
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
