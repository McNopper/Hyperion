import common;
import photon_map;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (pushConst.photonMode != 2u) return;
    photonSortStep(pushConst.photonRecords, &pushConst.photonStatus.counters[0],
        pushConst.photonCapacity, pushConst.photonProgressOrSortBlock,
        pushConst.photonFlagsOrSortDistance, id.x);
}
