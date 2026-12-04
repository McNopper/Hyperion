import common;
import math;
import bsdf;
import medium_walk;
import surface;
import texsampler;
import sms;
import sms_transport;
import sms_work;
import sms_scene;
import sms_prior;

[[vk::push_constant]] SmsQueuePush pc;
#define SMS_HELPERS_ONLY 1
#define SMS_VOLUME 1
#define SMS_SCENE HyperionSmsScene
#define SMS_HIT HyperionSmsHit
#define SMS_TEXTURE_SAMPLER HyperionTextureSampler
#define SMS_MATERIALS materials
#define SMS_EMITTERS emissiveTriangles
#define SMS_EMITTER_CDF emissiveCdf
#include "sms_compute.slang"

struct VolumePathInput {
    float4 receiver; // xyz, eta
    float4 light;    // xyz, resolution
    float4 root;     // expected independent root; w=1 selects straight seed point
    float4 seedPoint;
    float4 medium;   // sigmaT, g
};
struct VolumePathOutput { float4 root, meta, extra; };

[shader("compute")]
[numthreads(64,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x>=pc.capacity) return;
    VolumePathInput* inputs=(VolumePathInput*)pc.inputIndices;
    VolumePathOutput* outputs=(VolumePathOutput*)pc.outputIndices;
    VolumePathInput input=inputs[id.x];
    SmsWorkRecord work = {};
    work.words[0]=uint4(asuint(input.receiver.xyz),kSmsVolumeReceiverTag);
    work.words[1]=uint4(asuint(float3(0,0,-1)),kSmsInitial);
    work.words[4]=uint4(asuint(input.medium.xyz),asuint(input.medium.w));
    work.words[5]=uint4(asuint(input.light.xyz),asuint(1.0));
    work.words[6]=uint4(asuint(float3(0,0,-1)),asuint(1.0));
    work.words[7]=uint4(asuint(1.0),asuint(1.0),0,0);
    work.words[9].xyz=asuint(1.0.xxx);
    work.words[12].w=uint(input.light.w);
    work.words[13].w=3u;
    float3 target=input.root.w!=0.0 ? input.seedPoint.xyz : input.root.xyz;
    float3 direction=normalize(target-input.receiver.xyz);
    float4 u=float4(.5*(1.0-direction.z),0,.5,.5);
    u.y=atan2(direction.y,direction.x)/(2.0*kPi);
    u.y-=floor(u.y);
    HyperionSmsScene scene = {};
    MediumState mediumState;
    bool hasMedium, mediumValid;
    mediumParametersForMaterial(materials[0],hasMedium,mediumValid,mediumState);
    work.words[3]=uint4(asuint(0.5.xxx),asuint(mediumState.eta));
    uint domainBits=0u;
    if (smsUntexturedOpaqueCaster(materials[0])) domainBits|=1u;
    if (smsNonEmissive(materials[0])) domainBits|=2u;
    if (materials[0].subsurfaceColorWeight.w>0.0) domainBits|=4u;
    if (materials[0].transmissionColorWeight.w<=0.0) domainBits|=8u;
    if (materials[0].coatColorWeight.w==0.0) domainBits|=16u;
    if (materials[0].fuzzColorWeight.w==0.0) domainBits|=32u;
    if (materials[0].opacityFlagsPad.w<=0.5) domainBits|=64u;
    if (hasMedium && mediumValid && all(mediumState.sigmaT==input.medium.xyz)) domainBits|=128u;
    if (mediumState.eta==asfloat(work.words[3].w)) domainBits|=256u;
    if (hasMedium && mediumValid) domainBits|=512u;
    if (input.root.w==2.0) {
        int2 hint=int2(-1,-1);
        float3 edge=input.light.xyz-input.receiver.xyz;
        HyperionSmsHit straight;
        if (scene.trace(input.receiver.xyz,normalize(edge),kInf,straight))
            hint=int2(smsDirectionTile(straight.vertex.geoNormal,uint(input.light.w)));
        SmsPriorEntry prior=smsVolumeLightPrior(input.receiver.xyz,input.light.xyz,uint(input.light.w),hint);
        SmsConditionalRegion full;
        full.origin=uint2(0,0);full.extent=uint(input.light.w).xx;full.probability=1.0;
        SmsManifoldVertex firstRoot[2];
        firstRoot[0]=firstRoot[1]=(SmsManifoldVertex)0;
        uint successes=0u,nonzero=0u;
        float4 diagnostic=0.0.xxxx;
        for (uint trial=0u;trial<512u;++trial) {
            float4 u=smsTrialSample(uint2(id.x+37u,19u),uint2(trial,0),uint2(0,0));
            float2 seed;float sampledMass;
            if (!smsSamplePrior(u,prior,full,uint(input.light.w),seed,sampledMass)) continue;
            u.xy=seed;
            SmsManifoldVertex candidate[2];uint candidateCount;
            if (sampleVolumePath(scene,work,u,uint(input.light.w),candidate,candidateCount)) {
                ++successes;
                float3 contribution;
                bool valid=volumeContribution(work,candidate,candidateCount,contribution);
                if (valid && any(contribution>0.0.xxx)) ++nonzero;
                if (successes==1u) {
                    firstRoot[0]=candidate[0];firstRoot[1]=candidate[1];
                    float3 woB=normalize(input.receiver.xyz-candidate[0].position);
                    float cosB=abs(dot(candidate[0].geoNormal,woB));
                    float response=smsVolumeExitResponse(cosB,candidate[0].etaTOverI);
                    float3 lightNormal=asfloat(work.words[6].xyz);
                    float3x3 lightFrame=buildFrameFromZ(lightNormal);
                    float geometric=0.0;
                    smsGeometricTerm(input.receiver.xyz,candidate,candidateCount,input.light.xyz,
                        lightFrame[0],lightFrame[1],geometric);
                    float back=dot(lightNormal,candidate[0].position-input.light.xyz);
                    diagnostic=float4(max(max(contribution.x,contribution.y),contribution.z),response,geometric,back);
                }
            }
        }
        outputs[id.x].root=float4(firstRoot[0].position,mediumState.eta);
        outputs[id.x].meta=float4(float(nonzero),float(successes),float(domainBits),mediumState.sigmaT.x);
        outputs[id.x].extra=diagnostic;
        return;
    }
    SmsManifoldVertex root[2];
    uint count;
    bool solved=sampleVolumePath(scene,work,u,uint(input.light.w),root,count);
    outputs[id.x].root=float4(root[0].position,mediumState.eta);
    outputs[id.x].meta=float4(solved?1.0:0.0,float(count),float(domainBits),mediumState.sigmaT.x);
    outputs[id.x].extra=0.0.xxxx;
}
