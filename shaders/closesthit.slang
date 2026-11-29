import common;
import math;
import bsdf;
import env;
import path_integrator;
import medium_walk;
import surface;
import texsampler;
import sms_work;
import sms_transport;
import sms_path;

#ifdef POSITION_FETCH_ENABLED
/// Fetch the object-space position of a hit-triangle vertex via
/// VK_KHR_ray_tracing_position_fetch.  Normals/UVs/tangents still come from
/// the vertex SSBO; only positions use this built-in.
float3 getHitTriangleVertexPosition(int index)
{
    return spirv_asm {
        OpCapability RayTracingPositionFetchKHR;
        OpExtension "SPV_KHR_ray_tracing_position_fetch";
        %ptr : $$Ptr<float3, Access.Read, AddressSpace.VaryingInput> = OpAccessChain builtin(HitTriangleVertexPositionsKHR:float3[3]) $index;
        result:$$float3 = OpLoad %ptr;
    };
}
#endif

HitInfo makeTriangleHit(BuiltInTriangleIntersectionAttributes attr)
{
    HitInfo hit;
    uint instanceIndex = (uint)InstanceID();
    GpuInstance instance = instances[instanceIndex];
    uint primitiveIndex = PrimitiveIndex();
    uint i0 = indices[instance.indexOffset + primitiveIndex * 3 + 0];
    uint i1 = indices[instance.indexOffset + primitiveIndex * 3 + 1];
    uint i2 = indices[instance.indexOffset + primitiveIndex * 3 + 2];

    GpuVertex v0 = vertices[i0];
    GpuVertex v1 = vertices[i1];
    GpuVertex v2 = vertices[i2];

    // Vertices live in object space; the TLAS instance transform places them. Fetch
    // the instance matrix and its inverse-transpose (for normals) from the builtins.
    float3x4 o2w = ObjectToWorld3x4();
    float3x3 normalMat = transpose((float3x3)WorldToObject3x4());

#ifdef POSITION_FETCH_ENABLED
    // Hardware-supplied triangle positions are OBJECT-space (Vulkan spec,
    // VK_KHR_ray_tracing_position_fetch: HitTriangleVertexPositionsKHR) — transform
    // by the instance matrix exactly like the SSBO path below. Treating them as
    // world-space made geoNormal/tangent object-space on every TLAS-rotated
    // instance, silently desynchronizing them from the correctly-transformed
    // shading normal (the long-standing self-shadow artifact).
    float3 p0 = mul(o2w, float4(getHitTriangleVertexPosition(0), 1.0));
    float3 p1 = mul(o2w, float4(getHitTriangleVertexPosition(1), 1.0));
    float3 p2 = mul(o2w, float4(getHitTriangleVertexPosition(2), 1.0));
#else
    float3 p0 = mul(o2w, float4(v0.position, 1.0));
    float3 p1 = mul(o2w, float4(v1.position, 1.0));
    float3 p2 = mul(o2w, float4(v2.position, 1.0));
#endif

    // Normals come from the SSBO in object space — transform by the inverse-transpose.
    float3 n0 = normalize(mul(normalMat, v0.normal));
    float3 n1 = normalize(mul(normalMat, v1.normal));
    float3 n2 = normalize(mul(normalMat, v2.normal));

    float b1 = attr.barycentrics.x;
    float b2 = attr.barycentrics.y;
    float b0 = 1.0 - b1 - b2;

    hit.position = WorldRayOrigin() + WorldRayDirection() * RayTCurrent();

    // Shared geometry reconstruction (geoNormal / shading normal / Lengyel tangent / UV).
    TriangleGeometry g = reconstructTriangleGeometry(p0, p1, p2, n0, n1, n2, v0.uv, v1.uv, v2.uv,
                                                      float3(b0, b1, b2));
    hit.geoNormal = g.geoNormal;
    hit.normal    = g.shadingNormal;

    // Shadow-terminator handling is the Chiang 2019 shadowing factor, applied by the
    // shared estimator (see Harmonia bsdf_shared.slang for the scheme + why the
    // Hanika origin lift was rejected: its magnitude scales with triangle size).
    // smoothPosition stays == position (hook kept for renderer-specific schemes).
    hit.smoothPosition = hit.position;
    hit.uv = g.uv;
    hit.tangent = g.tangent;

    hit.instanceIndex = instanceIndex;
    hit.primitiveIndex = primitiveIndex;
    hit.frontFace = HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE;
    return hit;
}

HitInfo makeSphereHit(SphereIntersectionAttributes attr)
{
    HitInfo hit;
    uint instanceIndex = (uint)InstanceID();
    GpuInstance instance = instances[instanceIndex];

    // The object-space sphere can become an ellipsoid. Use inverse-transpose
    // normals, matching SMS scene queries and the object-space intersection law.
    float3x4 o2w = ObjectToWorld3x4();
    float3x4 w2o = WorldToObject3x4();

    hit.position = WorldRayOrigin() + WorldRayDirection() * attr.t;
    float3 objectPoint = mul(w2o, float4(hit.position, 1.0));
    float3 objectNormal = normalize(objectPoint);
    hit.geoNormal = normalize(mul(transpose((float3x3)w2o), objectPoint));
    hit.normal = hit.geoNormal;
    hit.smoothPosition = hit.position; // analytic sphere: exact normals, no terminator lift needed

    float phi = atan2(objectNormal.z, objectNormal.x);
    float theta = acos(clamp(objectNormal.y, -1.0, 1.0));
    hit.uv = float2((phi + kPi) / (2.0 * kPi), theta / kPi);
    // Tangent along increasing longitude (∂P/∂φ) for normal mapping.
    float3 longitude = mul((float3x3)o2w, float3(-objectNormal.z, 0.0, objectNormal.x));
    hit.tangent = dot(longitude, longitude) > 0.0 ? normalize(longitude) : buildFrameFromZ(hit.geoNormal)[0];
    hit.instanceIndex = instanceIndex;
    hit.primitiveIndex = 0u;
    hit.frontFace = dot(WorldRayDirection(), hit.geoNormal) < 0.0;
    return hit;
}

/// Shadow-ray tracer for the shared path integrator (ITracer).
/// Returns the transmittance along origin→direction*tMax: 1 = clear, 0 = blocked,
/// and in between the OpenPBR "transparent shadows" product ∏(1-α) accumulated by
/// the shadow any-hit over cut-out crossings (anyhit.slang).
///
/// `RayContributionToHitGroupIndex = 1` selects the shadow hit groups (the ones
/// carrying that any-hit and no closest-hit); ACCEPT_FIRST_HIT still ends the
/// traversal at the first *accepted* hit, which for fully-present geometry is the
/// first hit — so opaque scenes trace exactly as they did before.
/// All instances are visible (kInstanceMaskAll); tMax stops just before the sampled
/// light surface so the ray does not self-intersect it.
struct HyperionTracer : ITracer {
    float traceTransmittance(float3 origin, float3 direction, float tMax) {
        ShadowPayload p;
        p.missed = false;
        p.transmittance = 1.0;
        RayDesc ray;
        ray.Origin    = origin;
        ray.Direction = direction;
        ray.TMin      = 0.0;
        ray.TMax      = tMax;
        TraceRay(tlas,
                 RAY_FLAG_SKIP_CLOSEST_HIT_SHADER | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                 kInstanceMaskAll, 1, 2, 1, ray, p);
        return p.missed ? saturate(p.transmittance) : 0.0;
    }
}

/// Step 3 (bulk subsurface random walk): handle a ray that struck geometry while inside the
/// medium — a boundary crossing. All walk math (transmittance, Fresnel exit/TIR) lives in the
/// shared `medium_walk` module; this thin shim just maps RayPayload <-> the helpers. Uses the
/// GEOMETRIC normal (interpolated shading normals can fake a wrong-sided interface); hit.geoNormal
/// is the RAW outward-winding normal (dielectric-sidedness contract).
SmsPathState smsPayloadPath(RayPayload payload) {
    return makeSmsPathState(payload.smsClass,uint2(payload.smsCaster,payload.smsCasterMat),payload.smsPrefixSpecular);
}
void smsStorePayloadPath(inout RayPayload payload,SmsPathState path) {
    payload.smsClass=path.kind; payload.smsCaster=path.casterKey.x; payload.smsCasterMat=path.casterKey.y;
    payload.smsPrefixSpecular=path.prefixSpecular;
}

void shadeMediumBoundary(inout RayPayload payload, HitInfo hit, bool importance = false)
{
    float3 outwardN = hit.geoNormal;

    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT,
                                mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());

    float3 outOrigin, outDir;
    bool exited = mediumResolveExit(payload.throughput, payload.seed, payload.mediumEta,
                                    WorldRayDirection(), outwardN, hit.position,
                                    outOrigin, outDir, importance);
    payload.direction = outDir;
    payload.origin    = outOrigin;
    if (exited) {
        payload.insideMedium = false;
    }
    if (!payload.photonPass && pushConst.smsPartitionResolution != 0u) {
        SmsPathState path=smsPayloadPath(payload);
        smsAdvancePathMediumBoundary(path,exited,uint2(hit.instanceIndex,instances[hit.instanceIndex].materialIndex),
            mediumIsPureAbsorber(payload.mediumAlbedo),WorldRayDirection(),outwardN);
        smsStorePayloadPath(payload,path);
    }
}

bool smsCollectableHit(HitInfo hit, GpuMaterial mat, float3 wo) {
    return smsCollectablePathEmitter(pushConst.emissiveTriangleCount,emissiveTriangles,emissiveCdf,mat,
        uint2(hit.instanceIndex,instances[hit.instanceIndex].materialIndex),hit.primitiveIndex,wo,hit.geoNormal);
}

/// Light-path surface continuation. This shares texture resolution, sidedness, the OpenPBR
/// sampler, continuation offsets and RR conventions with the camera estimator, but performs no
/// emission or NEE: the environment source owns the emitted flux and only volume events deposit.
void shadePhotonSurface(inout RayPayload payload, HitInfo hit)
{
    GpuInstance instance = instances[hit.instanceIndex];
    GpuMaterial mat = materials[instance.materialIndex];
    float3 wo = -normalize(WorldRayDirection());
    HyperionTextureSampler tex;
    SurfaceFrame f = applyOpenPbrTextureMaps(mat, tex, wo, hit.normal, hit.geoNormal, hit.tangent, hit.uv);
    payload.passedThrough = false;

    float opacity = saturate(mat.opacityFlagsPad.x);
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

void shadeSurface(inout RayPayload payload, HitInfo hit)
{
    // Write G-buffer for primary rays before any early returns.
    if (payload.depth == 0u) {
        const uint2 pix = DispatchRaysIndex().xy;
        gNormal[pix] = float4(hit.normal, 0.0);
        gDepth[pix]  = RayTCurrent();
        payload.primaryT = RayTCurrent();
    }

    GpuInstance instance = instances[hit.instanceIndex];
    GpuMaterial mat = materials[instance.materialIndex];
    float3 wo = -normalize(WorldRayDirection());

    // ── Texture maps + shading frame (shared OpenPBR populator) ─────────────────
    // Base/ORM/emission unpack, normal mapping, geometry_tangent anisotropy reorientation
    // and the coat frame all live in Harmonia's `surface` module (shared 1:1 with Theia).
    HyperionTextureSampler tex;
    SurfaceFrame f = applyOpenPbrTextureMaps(mat, tex, wo, hit.normal, hit.geoNormal, hit.tangent, hit.uv);

    SmsPathState smsPath=smsPayloadPath(payload);
    bool currentSmsReceiver=false;
    uint remainingDepth=pushConst.maxDepth>payload.depth ? pushConst.maxDepth-payload.depth : 0u;
    if (pushConst.smsPartitionResolution != 0u) {
        // Ownership depends on ACTUAL path events, never on a seed's solve result.
        // Preserve the emitter's original termination, without adding its energy twice.
        if (smsPathEmissionTail(smsPath) && smsCollectableHit(hit, mat, wo)) {
            payload.terminated = true;
            return;
        }
        if (smsCapturePathReceiver(smsPath,mat,remainingDepth)) {
            SmsWorkRecord work = pushConst.smsWork[payload.smsSlot];
            work.words[0] = uint4(asuint(hit.position), instance.materialIndex);
            work.words[1] = uint4(asuint(hit.normal), kSmsPrepare);
            work.words[2] = uint4(asuint(hit.geoNormal), asuint(hit.uv.x));
            work.words[3] = uint4(asuint(hit.tangent), asuint(hit.uv.y));
            work.words[4] = uint4(asuint(wo), DispatchRaysIndex().y*DispatchRaysDimensions().x+DispatchRaysIndex().x);
            work.words[9].xyz = asuint(payload.throughput); // temporary prefix RGB, consumed before root storage
            work.words[13].w = remainingDepth;
            pushConst.smsWork[payload.smsSlot] = work; // endpoints only; NO root solve in RT
            currentSmsReceiver=true;
        }
    }

    // ── Shared surface estimator ─────────────────────────────────────────────────
    // Emission guard, stochastic opacity gate, emissive-triangle + environment NEE,
    // BSDF continuation and Russian roulette all live in Harmonia's path_integrator
    // module, parameterized over ITracer so Hyperion (TraceRay) and Theia (RayQuery)
    // share the identical unidirectional Monte-Carlo estimator.
    SurfaceHit surf;
    surf.position  = hit.position;
    surf.shadowPos = hit.smoothPosition;
    surf.normal    = f.normal;
    surf.geoNormal = f.geoNormal;
    surf.backface  = f.backface;
    surf.T = f.T; surf.B = f.B;
    surf.coatN = f.coatN; surf.coatT = f.coatT; surf.coatB = f.coatB;
    surf.mat = mat;
    surf.wo  = wo;

    PathState state;
    state.radiance       = payload.radiance;
    state.throughput     = payload.throughput;
    state.depth          = payload.depth;
    state.seed           = payload.seed;
    state.terminated     = false;
    state.specularBounce = payload.specularBounce;
    state.passedThrough  = false;
    state.lastBsdfPdf    = payload.lastBsdfPdf;
    state.nextOrigin     = payload.origin;
    state.nextDirection  = payload.direction;
    state.insideMedium   = payload.insideMedium;
    state.mediumSigmaT   = payload.mediumSigmaT;
    state.mediumAlbedo   = payload.mediumAlbedo;
    state.mediumG        = payload.mediumG;
    state.mediumEta      = payload.mediumEta;
    state.captureRe      = 0u; // GI-ENH (a) capture is Theia-only; zero here keeps
    state.reCaptured     = 0u; // integrateSurface's capture branch inert for Hyperion.
    state.surfaceCount   = 0u;
    state.captureTarget  = 0u;
    state.disableRR      = 0u; // Hyperion always applies RR (ground truth)
    state.rec.flags      = 0u;

    HyperionTracer tracer;
    integrateSurface(tracer, surf,
        pushConst.emissiveTriangleCount, emissiveTriangles, emissiveCdf,
        envMarginalCdf, envConditionalCdf,
        pushConst.envImportanceWidth, pushConst.envImportanceHeight,
        (pushConst.hasEnvMap != 0u), pushConst.envLuminanceScale,
        envMap, envSampler,
        lights, pushConst.analyticLightCount, true,
        state);

    if (pushConst.smsPartitionResolution != 0u) {
        smsAdvancePathSurface(smsPath,surf,state,hit.geoNormal,uint2(hit.instanceIndex,instance.materialIndex),
            remainingDepth,currentSmsReceiver);
        smsStorePayloadPath(payload,smsPath);
    }

    payload.radiance       = state.radiance;
    payload.throughput     = state.throughput;
    payload.seed           = state.seed;
    payload.terminated     = state.terminated;
    payload.specularBounce = state.specularBounce;
    payload.passedThrough  = state.passedThrough;
    payload.lastBsdfPdf    = state.lastBsdfPdf;
    payload.origin         = state.nextOrigin;
    payload.direction      = state.nextDirection;
    payload.insideMedium   = state.insideMedium;
    payload.mediumSigmaT   = state.mediumSigmaT;
    payload.mediumAlbedo   = state.mediumAlbedo;
    payload.mediumG        = state.mediumG;
    payload.mediumEta      = state.mediumEta;
}

[shader("closesthit")]
void triangleClosestHit(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attr)
{
    HitInfo hit = makeTriangleHit(attr);
    if (payload.insideMedium) {
        shadeMediumBoundary(payload, hit, payload.photonPass);
        return;
    }
    if (payload.photonPass) {
        shadePhotonSurface(payload, hit);
        return;
    }
    shadeSurface(payload, hit);
}

[shader("closesthit")]
void sphereClosestHit(inout RayPayload payload, in SphereIntersectionAttributes attr)
{
    HitInfo hit = makeSphereHit(attr);
    if (payload.insideMedium) {
        shadeMediumBoundary(payload, hit, payload.photonPass);
        return;
    }
    if (payload.photonPass) {
        shadePhotonSurface(payload, hit);
        return;
    }
    shadeSurface(payload, hit);
}
