import common;
import math;
import medium_walk;
import env;
import sms_work;
import path_integrator;

[shader("miss")]
void backgroundMiss(inout RayPayload payload)
{
    // Step 3: no boundary was hit within the sampled free-flight distance inside a bulk
    // subsurface medium — a real scattering event occurs at the sampled point. This is NOT
    // an environment miss (the ray never left the object), so skip env lookup entirely.
    if (payload.insideMedium) {
        // Pure absorber: raygen set TMax = kInf (no free-flight sampled), so a miss means the ray
        // escaped the geometry without a boundary — unbounded absorber, transmittance exp(-σ_t·∞)=0.
        if (mediumIsPureAbsorber(payload.mediumAlbedo)) {
            payload.terminated = true;
            return;
        }
        // A second scattering event invalidates only the PT emitter tail. The first
        // event's already-captured SMS work remains a valid independent path term.
        if (pushConst.smsVolumeEnabled != 0u && payload.smsClass == 6u) payload.smsClass = 0u;
        if (pushConst.smsVolumeEnabled != 0u && pushConst.smsPartitionResolution != 0u &&
            (payload.smsClass == 0u || payload.smsClass == 1u)) {
            SmsWorkRecord work = pushConst.smsWork[payload.smsSlot];
            uint remainingDepth = pushConst.maxDepth > payload.depth ? pushConst.maxDepth - payload.depth : 0u;
            if (smsPhase(work) == kSmsAbsent && remainingDepth >= 3u && payload.mediumEta > 1.0 &&
                all(isfinite(payload.mediumSigmaT)) && all(isfinite(payload.mediumAlbedo)) &&
                isfinite(payload.mediumG)) {
                float3 prefix = payload.throughput;
                mediumCollisionWeight(prefix, payload.mediumSigmaT, payload.mediumAlbedo, payload.mediumFreeDist);
                float3 scatterPos = WorldRayOrigin() + WorldRayDirection() * payload.mediumFreeDist;
                if (all(isfinite(prefix)) && all(prefix >= 0.0.xxx) && all(isfinite(scatterPos))) {
                    work.words[0] = uint4(asuint(scatterPos), kSmsVolumeReceiverTag);
                    work.words[1] = uint4(asuint(-WorldRayDirection()), kSmsPrepare);
                    work.words[2] = uint4(asuint(payload.mediumSigmaT), asuint(payload.mediumG));
                    work.words[3] = uint4(asuint(payload.mediumAlbedo), asuint(payload.mediumEta));
                    work.words[4] = uint4(asuint(payload.mediumSigmaT), asuint(payload.mediumG));
                    work.words[9].xyz = asuint(prefix); // sigma_s and camera collision density, exactly once
                    work.words[12].w = pushConst.smsPartitionResolution; // volume-aware conditional seed/prior
                    work.words[13].w = remainingDepth;
                    pushConst.smsWork[payload.smsSlot] = work;
                    payload.smsClass = 6u;
                }
            }
        }
        mediumScatterEvent(payload.throughput, payload.seed, payload.terminated,
                           payload.mediumSigmaT, payload.mediumAlbedo, payload.mediumG,
                           WorldRayOrigin(), WorldRayDirection(), payload.mediumFreeDist,
                           payload.origin, payload.direction);
        return;
    }

    // Write G-buffer sky sentinel for primary rays.
    if (payload.depth == 0u) {
        const uint2 pix = DispatchRaysIndex().xy;
        gNormal[pix] = float4(0.0, 0.0, 0.0, 0.0);
        gDepth[pix]  = kInf;
        payload.primaryT = kInf;
    }

    // MIS-paired analytic rect lights: a continuation ray that missed all geometry may still
    // hit an extended analytic light (balanced against the previous vertex's NEE area sample
    // inside evalAnalyticRectLightHits). The panel occludes the environment behind it.
    // The refracted tail of a transmission-volume walk arrives with a delta-chain pdf and
    // takes the hit at full weight: no NEE sampled its direction, and the white-diffuse exit
    // of a bulk-subsurface walk is a regular paired vertex whose continuation is MIS-weighted
    // like any other.
    bool hitRectLight = false;
    float rectHitDistance = kInf;
    float3 rectContrib = 0.0.xxx;
    rectContrib = evalAnalyticRectLightHits(
        WorldRayOrigin(), WorldRayDirection(), payload.lastBsdfPdf, payload.specularBounce,
        kInf, lights, pushConst.analyticLightCount, hitRectLight, rectHitDistance);
    if (hitRectLight) {
        const float3 lcontrib = payload.throughput * rectContrib;
        payload.radiance += lcontrib;
        if (payload.aovEnabled != 0u) {
            // Camera ray directly hitting the panel is `emit` (Cycles Emission pass via
            // film_write_emission_or_background_pass `!(PATH_RAY_ANY_PASS)` -> pass_emission,
            // matching directly visible emissive triangles); a continuation's hit is a
            // light-source hit split by carried pass weights (aovAccumLightHitW).
            if (payload.depth == 0u) { payload.aov.emit += lcontrib; }
            else { aovAccumLightHitW(payload.aov, payload.aovPassDiffuse, payload.aovPassGlossy, payload.depth, lcontrib); }
        }
        payload.terminated = true;
        return;
    }

    float3 Le = evalEnvironment(WorldRayDirection(), pushConst.envLuminanceScale);

    // MIS balance heuristic: weight BSDF path against competing env NEE from the previous surface.
    // When env importance sampling is active and this isn't a delta/specular bounce,
    // downweight the BSDF path contribution since env NEE already sampled the same light.
    // Ref: PBR Book 4th ed §13.4.3; Veach "Robust Monte Carlo Methods" §9.2
    float misW = 1.0;
    if (pushConst.envImportanceWidth > 0u && !payload.specularBounce && payload.depth > 0u) {
        const float envPdf  = evalEnvImportancePdf(WorldRayDirection());
        const float bsdfPdf = payload.lastBsdfPdf;
        if (envPdf > 0.0) {
            misW = bsdfPdf / (bsdfPdf + envPdf);
        }
    }

    const float3 contrib = payload.throughput * Le * misW;
    payload.radiance += contrib;
    if (payload.aovEnabled != 0u) {
        // A camera ray reaching the HDRI directly is `environment`. A continuation's env tail is
        // a LIGHT-SOURCE hit and follows Cycles' light-pass rule (aovAccumLightHitW): the first
        // surface's own BSDF continuation reaching the HDRI is that surface's DIRECT light (the
        // BSDF-sampled half of the same MIS integral its NEE estimates); only a continuation that
        // left an intermediate surface is indirect. `payload.depth` counts real surfaces so far.
        if (payload.depth == 0u) { payload.aov.environment += contrib; }
        else { aovAccumLightHitW(payload.aov, payload.aovPassDiffuse, payload.aovPassGlossy, payload.depth, contrib); }
    }
    payload.terminated = true;
}
