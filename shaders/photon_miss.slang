import common;
import math;
import medium_walk;
import photon_types;
import photon_map;

[shader("miss")]
void main(inout RayPayload payload)
{
    if (!payload.insideMedium) {
        payload.terminated = true;
        return;
    }
    if (mediumIsPureAbsorber(payload.mediumAlbedo)) {
        payload.terminated = true;
        return;
    }

    float3 scatterPos = WorldRayOrigin() + WorldRayDirection() * payload.mediumFreeDist;
    // Store the directional incident estimate before the final collision's albedo. Earlier
    // collisions already carry their own mediumScatterEvent factors in payload.throughput.
    PhotonRecord record;
    record.position = scatterPos;
    record.photonIndex = payload.photonIndex;
    record.flux = payload.throughput * mediumFreeFlightWeight(payload.mediumSigmaT, payload.mediumAlbedo, payload.throughput, payload.mediumFreeDist);
    record.eventIndex = payload.photonEventIndex++;
    record.incidentDirection = normalize(WorldRayDirection());
    record.emittedCount = pushConst.photonEmissionCount;
    record.cell = all(isfinite(scatterPos)) ? photonCell(scatterPos, pushConst.photonRadius) : int3(0);
    record.cellHash = 0u;
    photonStoreAppend(pushConst.photonRecords, &pushConst.photonStatus.counters[0],
        pushConst.photonCapacity, record);

    mediumScatterEvent(payload.throughput, payload.seed, payload.terminated,
        payload.mediumSigmaT, payload.mediumAlbedo, payload.mediumG,
        WorldRayOrigin(), WorldRayDirection(), payload.mediumFreeDist,
        payload.origin, payload.direction);
}
