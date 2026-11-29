import common;
import math;
import medium_walk;
import env;
import photon_types;
import photon_map;

[shader("miss")]
void main(inout RayPayload payload)
{
    if (payload.insideMedium) {
        if (mediumIsPureAbsorber(payload.mediumAlbedo)) {
            payload.terminated = true;
            return;
        }
        float3 scatterPos = WorldRayOrigin() + WorldRayDirection() * payload.mediumFreeDist;
        // A later split still gathers exactly once. If the walk exits earlier, the ordinary miss
        // below carries that shorter path; no PT fallback is added to a gathered path.
        if (payload.photonEventIndex++ < pushConst.photonCameraScatterTarget) {
            mediumScatterEvent(payload.throughput, payload.seed, payload.terminated,
                payload.mediumSigmaT, payload.mediumAlbedo, payload.mediumG,
                WorldRayOrigin(), WorldRayDirection(), payload.mediumFreeDist,
                payload.origin, payload.direction);
            return;
        }
        // Unique bidirectional split: gather the full light subpath at the selected camera-side
        // collision, then terminate instead of also random-walking the same path class.
        float4 gathered = photonGatherVolume(pushConst.photonRecords,
            &pushConst.photonStatus.counters[0],
            min(pushConst.photonStatus.counters[kPhotonStatusStored], pushConst.photonCapacity),
            scatterPos, pushConst.photonRadius, pushConst.photonEmissionCount,
            -normalize(WorldRayDirection()), payload.mediumG);
        mediumCollisionWeight(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
            payload.mediumFreeDist);
        payload.radiance += payload.throughput * gathered.xyz;
        payload.terminated = true;
        return;
    }

    if (payload.depth == 0u) {
        const uint2 pix = DispatchRaysIndex().xy;
        gNormal[pix] = float4(0.0, 0.0, 0.0, 0.0);
        gDepth[pix] = kInf;
        payload.primaryT = kInf;
    }

    float3 Le = evalEnvironment(WorldRayDirection(), pushConst.envLuminanceScale);
    float misW = 1.0;
    if (pushConst.envImportanceWidth > 0u && !payload.specularBounce && payload.depth > 0u) {
        const float envPdf = evalEnvImportancePdf(WorldRayDirection());
        const float bsdfPdf = payload.lastBsdfPdf;
        if (envPdf > 0.0)
            misW = bsdfPdf / (bsdfPdf + envPdf);
    }
    payload.radiance += payload.throughput * Le * misW;
    payload.terminated = true;
}
