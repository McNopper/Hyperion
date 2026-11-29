import common;
import photon_map;

/// Publish only a completion/error pair for the host's IFrameCompletion contract.
[shader("compute")]
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x == 0u && pushConst.photonMode == 4u)
        photonPublishFrame(pushConst.photonStatus, pushConst.photonCapacity);
}
