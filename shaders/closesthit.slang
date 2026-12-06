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
import hit_geometry;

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

void shadeMediumBoundary(inout RayPayload payload, HitInfo hit)
{
    float3 outwardN = hit.geoNormal;

    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
                                mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());

    float3 outOrigin, outDir;
    bool exited = mediumResolveExit(payload.throughput, payload.seed, payload.mediumEta,
                                    WorldRayDirection(), outwardN, hit.position,
                                    outOrigin, outDir);
    payload.direction = outDir;
    payload.origin    = outOrigin;
    if (exited) {
        payload.insideMedium = false;
        // Tail-only MIS repair for the source-proven stale-state defect: after a rough
        // medium walk the continuation no longer carries the entry BTDF's PDF/type. Mark
        // it unpaired so the BSDF continuation is not mis-weighted against env NEE and a
        // directly-hit emitter is not wrongly suppressed (both consumed stale state before).
        payload.specularBounce = true;
        payload.lastBsdfPdf = 1.0e30;
        payload.walkExitTail = true;
        // Cycles parity (kernel/integrator/subsurface.h subsurface_shader_data_setup): the
        // walk's exit point is a WHITE-DIFFUSE vertex (weight 1 - the medium's color rides
        // the walk's throughput). Analytic lights are NEE-only and unreachable by rays, so
        // they must be collected HERE; env/emissive-triangle light stays on the unpaired
        // continuation above to remain single-counted.
        if (pushConst.analyticLightCount > 0u && isOpenPbrBulkSss(materials[instances[hit.instanceIndex].materialIndex])) {
            SurfaceHit exitSurf;
            exitSurf.position  = hit.position;
            exitSurf.shadowPos = hit.position;
            exitSurf.normal    = outwardN;
            exitSurf.geoNormal = outwardN;
            exitSurf.backface  = false;
            exitSurf.T = float3(1.0, 0.0, 0.0);
            exitSurf.B = float3(0.0, 1.0, 0.0);
            exitSurf.coatN = outwardN;
            exitSurf.coatT = exitSurf.T;
            exitSurf.coatB = exitSurf.B;
            exitSurf.mat = materials[instances[hit.instanceIndex].materialIndex];
            exitSurf.wo = -normalize(WorldRayDirection());
            exitSurf.matte = false;
            HyperionTracer exitTracer;
            payload.radiance += payload.throughput * evalAnalyticLightNEE(
                exitTracer, exitSurf, lights, pushConst.analyticLightCount, payload.seed, true);
        }
    }
    if (pushConst.smsPartitionResolution != 0u) {
        SmsPathState path=smsPayloadPath(payload);
        bool volumeSupported = false;
        if (pushConst.smsVolumeEnabled != 0u && path.kind == 6u) {
            GpuMaterial mediumMaterial = materials[instances[hit.instanceIndex].materialIndex];
            volumeSupported = dot(WorldRayDirection(), outwardN) > 0.0 &&
                smsVolumeBoundarySupported(mediumMaterial, payload.mediumSigmaT, payload.mediumEta);
        }
        smsAdvancePathMediumBoundary(path,exited,uint2(hit.instanceIndex,instances[hit.instanceIndex].materialIndex),
            mediumIsPureAbsorber(payload.mediumAlbedo),WorldRayDirection(),outwardN,volumeSupported);
        smsStorePayloadPath(payload,path);
    }
}

bool smsCollectableHit(HitInfo hit, GpuMaterial mat, float3 wo) {
    return smsCollectablePathEmitter(pushConst.emissiveTriangleCount,emissiveTriangles,emissiveCdf,mat,
        uint2(hit.instanceIndex,instances[hit.instanceIndex].materialIndex),hit.primitiveIndex,wo,hit.geoNormal);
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
    if (payload.depth == 0u && !payload.photonPass && (instance.flags & kInstanceFlagMatte) != 0u) {
        // Before texture mapping and SMS capture: no emission, receiver work, or continuation may
        // survive the literal primary holdout. Haze checks matteHoldout in raygen.
        payload.radiance = 0.0.xxx;
        payload.terminated = true;
        payload.passedThrough = false;
        payload.matteHoldout = true;
        return;
    }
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
    surf.matte = (instance.flags & kInstanceFlagMatte) != 0u;

    PathState state;
    state.radiance       = payload.radiance;
    state.throughput     = payload.throughput;
    state.depth          = payload.depth;
    state.seed           = payload.seed;
    state.terminated     = false;
    state.specularBounce = payload.specularBounce;
    state.passedThrough  = false;
    state.matteHoldout   = false;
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
    // Light-path AOV: carry the accumulated buckets + the depth-0 lobe identity across bounces
    // exactly like `radiance`. integrateSurface sets aovComponent at depth 0; deeper bounces read
    // the carried value so every continuation contribution lands in aovComponent_*_indirect.
    state.aov            = payload.aov;
    state.aovComponent   = payload.aovComponent;
    state.aovEnabled     = payload.aovEnabled;

    HyperionTracer tracer;
    integrateSurface(tracer, surf,
        pushConst.emissiveTriangleCount, emissiveTriangles, emissiveCdf,
        envMarginalCdf, envConditionalCdf,
        pushConst.envImportanceWidth, pushConst.envImportanceHeight,
        (pushConst.hasEnvMap != 0u), pushConst.envLuminanceScale, pushConst.environmentRotation,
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
    payload.walkExitTail   = false;
    payload.origin         = state.nextOrigin;
    payload.direction      = state.nextDirection;
    payload.insideMedium   = state.insideMedium;
    payload.mediumSigmaT   = state.mediumSigmaT;
    payload.mediumAlbedo   = state.mediumAlbedo;
    payload.mediumG        = state.mediumG;
    payload.mediumEta      = state.mediumEta;
    payload.aov            = state.aov;
    payload.aovComponent   = state.aovComponent;
    payload.aovEnabled     = state.aovEnabled;
}

// A hit while insideMedium that is NOT the medium's owner (e.g. a bubble inside water) is a
// real surface interaction, not the medium boundary. Apply the outer medium's transmittance
// up to the hit, shade the surface, and resume the outer walk when the surface reflected.
// Refraction into a nested non-owner medium is recorded but its outer-medium stack is not yet
// restored (the production nested volume stack is a separate, unimplemented step).
void shadeNonOwnerInsideMedium(inout RayPayload payload, HitInfo hit)
{
    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
                                mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());
    const uint   savedOwner  = payload.mediumOwner;
    const float3 savedSigmaT = payload.mediumSigmaT;
    const float3 savedAlbedo = payload.mediumAlbedo;
    const float  savedG      = payload.mediumG;
    const float  savedEta    = payload.mediumEta;
    shadeSurface(payload, hit);
    if (payload.insideMedium) {
        // The surface entered a NEW medium: this surface owns it.
        payload.mediumOwner = hit.instanceIndex;
    } else if (!payload.terminated) {
        // The surface reflected: still inside the outer medium, resume its walk.
        payload.insideMedium = true;
        payload.mediumOwner  = savedOwner;
        payload.mediumSigmaT = savedSigmaT;
        payload.mediumAlbedo = savedAlbedo;
        payload.mediumG      = savedG;
        payload.mediumEta    = savedEta;
    }
}

[shader("closesthit")]
void triangleClosestHit(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attr)
{
    HitInfo hit = makeTriangleHit(attr);
    if (payload.insideMedium) {
        if (hit.instanceIndex == payload.mediumOwner) {
            shadeMediumBoundary(payload, hit);
        } else {
            shadeNonOwnerInsideMedium(payload, hit);
        }
        return;
    }
    shadeSurface(payload, hit);
    if (payload.insideMedium) {
        payload.mediumOwner = hit.instanceIndex;
    }
}

[shader("closesthit")]
void sphereClosestHit(inout RayPayload payload, in SphereIntersectionAttributes attr)
{
    HitInfo hit = makeSphereHit(attr);
    if (payload.insideMedium) {
        if (hit.instanceIndex == payload.mediumOwner) {
            shadeMediumBoundary(payload, hit);
        } else {
            shadeNonOwnerInsideMedium(payload, hit);
        }
        return;
    }
    shadeSurface(payload, hit);
    if (payload.insideMedium) {
        payload.mediumOwner = hit.instanceIndex;
    }
}
