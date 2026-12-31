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

/// An analytic rectangle is the first surface on this segment when its intersection precedes the
/// geometry hit. Testing only the miss shader loses the BSDF-sampled half of the NEE MIS integral
/// whenever real geometry stands behind the panel (the deficit was localized through continuous
/// glass). Keep the contribution/AOV rule identical to backgroundMiss; only the segment bound differs.
bool shadeAnalyticRectLightBeforeGeometry(inout RayPayload payload) {
    // This repair covers continuation rays only. Primary-ray panel visibility remains the existing
    // miss-path policy; changing it needs an explicit per-light camera-visibility descriptor,
    // not behavior inferred from the geometry hit behind a panel.
    if (payload.depth == 0u) {
        return false;
    }
    bool hit = false;
    float hitDistance = RayTCurrent();
    const float3 value = evalAnalyticRectLightHits(
        WorldRayOrigin(), WorldRayDirection(), payload.lastBsdfPdf, payload.specularBounce,
        RayTCurrent(), lights, pushConst.analyticLightCount, hit, hitDistance);
    if (!hit) {
        return false;
    }
    if (payload.insideMedium) {
        mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
                                    mediumIsPureAbsorber(payload.mediumAlbedo), hitDistance);
    }
    const float3 contribution = payload.throughput * value;
    payload.radiance += contribution;
    if (payload.aovEnabled != 0u) {
        // Only called for continuation rays (payload.depth > 0); Cycles light-hit direct/indirect
        // by intervening surface count with carried pass weights.
        aovAccumLightHitW(payload.aov, payload.aovPassDiffuse, payload.aovPassGlossy, payload.depth, contribution);
    }
    payload.passedThrough = false;
    payload.terminated = true;
    return true;
}

/// RayPayload <-> SMS path-state mappers (SMS bookkeeping only; never estimator state).
SmsPathState smsPayloadPath(RayPayload payload) {
    return makeSmsPathState(payload.smsClass,uint2(payload.smsCaster,payload.smsCasterMat),payload.smsPrefixSpecular);
}
void smsStorePayloadPath(inout RayPayload payload,SmsPathState path) {
    payload.smsClass=path.kind; payload.smsCaster=path.casterKey.x; payload.smsCasterMat=path.casterKey.y;
    payload.smsPrefixSpecular=path.prefixSpecular;
}

/// Path-walk state for a surface vertex: everything the shared surface estimator reads back
/// from the ray, with the per-vertex bookkeeping reset. Used by real surface hits and by the
/// bulk-subsurface exit vertex so both run the identical estimator path.
PathState surfacePathState(RayPayload payload)
{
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
    state.mediumBulkSss  = payload.mediumBulkSss;
    state.captureRe      = 0u; // GI-ENH (a) capture is Theia-only; zero here keeps
    state.reCaptured     = 0u; // integrateSurface's capture branch inert for Hyperion.
    state.surfaceCount   = 0u;
    state.lastLobeType   = 0u;
    state.captureTarget  = 0u;
    state.disableRR      = 0u; // Hyperion always applies RR (ground truth)
    state.rec.flags      = 0u;
    // Light-path AOV: carry the accumulated buckets + the depth-0 BSDF pass weights across
    // bounces exactly like `radiance`. integrateSurface sets them at depth 0; deeper bounces
    // and light hits read the carried pass_diffuse_weight / pass_glossy_weight.
    state.aov            = payload.aov;
    state.aovPassDiffuse = payload.aovPassDiffuse;
    state.aovPassGlossy  = payload.aovPassGlossy;
    state.aovEnabled     = payload.aovEnabled;
    return state;
}

/// Store the surface estimator's result back into the ray payload.
void storeSurfacePathState(inout RayPayload payload, PathState state)
{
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
    payload.mediumBulkSss  = state.mediumBulkSss;
    payload.aov            = state.aov;
    payload.aovPassDiffuse = state.aovPassDiffuse;
    payload.aovPassGlossy  = state.aovPassGlossy;
    payload.aovEnabled     = state.aovEnabled;
}

/// Bulk-subsurface walk exit (Cycles subsurface_scatter -> subsurface_shader_data_setup).
/// OpenPBR defines the subsurface slab as a dielectric interface over a volume and leaves the
/// medium transport to the implementation; the reference renderer uses the BSSRDF
/// approximation in which the walk ends at its first contact with the object's EXTERIOR - no
/// exit Fresnel, no total internal reflection; an interior cavity wall reflects the walk
/// (mediumAtExterior) - and the exit point becomes a WHITE-DIFFUSE
/// vertex for ALL light: analytic, emissive-triangle and environment NEE with the usual MIS
/// pairing, then a cosine-weighted continuation, exactly a Lambertian surface of unit albedo
/// (the medium's color rides the walk's throughput). This replaces a hybrid exit (white-diffuse
/// NEE for analytic lights, an unpaired refracted ray for everything else) that delivered
/// 0.61/0.60/0.78 of Cycles per channel under the environment map alone (analytic light only:
/// 0.92/0.89/1.01) on the crumpledPaper probe.
void shadeBulkSssExit(inout RayPayload payload, HitInfo hit)
{
    const float3 wo = normalize(WorldRayDirection()); // the walk's outgoing direction
    // Cycles reverses the walk ray at the exit point ("Pretend ray is coming from the outside")
    // and lets the regular backfacing test orient the exit point's normals TOWARD that ray: the
    // exit normal points ALONG the walk direction, into whatever the walk is entering - the
    // exterior for a contact with the far side of the boundary, or an interior cavity for a
    // contact with a surface that faces the walk (an inner shell of the same object, which the
    // walk reaches as a boundary too). Orienting by the winding normal instead leaves `wo`
    // back-facing at such a contact and sends the exit vertex's continuation into the cavity
    // with an inverted frame.
    const float3 N    = dot(hit.normal,    wo) >= 0.0 ? hit.normal    : -hit.normal;
    const float3 geoN = dot(hit.geoNormal, wo) >= 0.0 ? hit.geoNormal : -hit.geoNormal;
    // Leaving the medium restores the radiance scale the entry transport divided out.
    payload.throughput *= transmissionTransportScale(1.0 / max(payload.mediumEta, 1.0e-4), false);
    payload.insideMedium  = false;
    payload.mediumBulkSss = false;

    float3 T, B;
    buildAnisotropyFrame(N, hit.tangent, T, B);
    SurfaceHit surf;
    surf.position  = hit.position;
    surf.shadowPos = hit.position;
    surf.normal    = N;
    surf.meshNormal = N;
    surf.geoNormal = geoN;
    surf.backface  = false;
    surf.T = T; surf.B = B;
    surf.coatN = N; surf.coatT = T; surf.coatB = B;
    surf.mat = whiteDiffuseExitMaterial();
    surf.wo  = wo;
    surf.matte = false;

    PathState state = surfacePathState(payload);
    HyperionTracer tracer;
    integrateSurface(tracer, surf,
        pushConst.emissiveTriangleCount, emissiveTriangles, emissiveCdf,
        envMarginalCdf, envConditionalCdf,
        pushConst.envImportanceWidth, pushConst.envImportanceHeight,
        (pushConst.hasEnvMap != 0u), pushConst.envLuminanceScale, pushConst.environmentRotation,
        envMap, envSampler,
        lights, pushConst.analyticLightCount, true,
        state);
    storeSurfacePathState(payload, state);
}

/// Step 3 (walk boundary): a ray struck its medium's owner while inside it. All walk math
/// (transmittance, Fresnel exit/TIR) lives in the shared `medium_walk` module; this shim maps
/// RayPayload <-> the helpers. A bulk-subsurface walk ends at a white-diffuse vertex
/// (shadeBulkSssExit); a transmission-volume walk - a real dielectric_volume interior, as in
/// Cycles' volumetric path tracing - exits by refraction through the interface. Boundaries use
/// the GEOMETRIC normal (interpolated shading normals can fake a wrong-sided interface);
/// hit.geoNormal is the RAW outward-winding normal (dielectric-sidedness contract).
void shadeMediumBoundary(inout RayPayload payload, HitInfo hit)
{
    float3 outwardN = hit.geoNormal;

    mediumBoundaryTransmittance(payload.throughput, payload.mediumSigmaT, payload.mediumAlbedo,
                                mediumIsPureAbsorber(payload.mediumAlbedo), RayTCurrent());

    // A bulk-subsurface walk ends at its first contact with the object's EXTERIOR. At an interior
    // cavity wall (a surface of the same object that faces the walk) it reflects like a
    // transmission-volume walk: mediumResolveExit mirrors there (mediumAtExterior).
    const bool bulkSssExit = payload.mediumBulkSss &&
                             mediumAtExterior(WorldRayDirection(), outwardN);
    float3 outOrigin, outDir;
    bool exited = bulkSssExit;
    if (!bulkSssExit) {
        exited = mediumResolveExit(payload.throughput, payload.seed, payload.mediumEta,
                                   WorldRayDirection(), outwardN, hit.position,
                                   outOrigin, outDir);
        payload.direction = outDir;
        payload.origin    = outOrigin;
    }

    if (pushConst.smsPartitionResolution != 0u) {
        SmsPathState path=smsPayloadPath(payload);
        // The experimental volume SMS estimates a REFRACTIVE walk exit toward a finite emitter.
        // A bulk-subsurface exit is a white-diffuse vertex, which that estimator does not model,
        // so the slice is never offered here; such paths stay PT-owned. (Transmission-volume
        // walks never qualified: smsVolumeBoundarySupported requires a subsurface substrate.)
        smsAdvancePathMediumBoundary(path,exited,uint2(hit.instanceIndex,instances[hit.instanceIndex].materialIndex),
            mediumIsPureAbsorber(payload.mediumAlbedo),WorldRayDirection(),outwardN,false);
        smsStorePayloadPath(payload,path);
    }

    if (bulkSssExit) {
        shadeBulkSssExit(payload, hit);
        return;
    }
    if (exited) {
        payload.insideMedium = false;
        payload.mediumBulkSss = false;
        // Tail-only MIS repair for the source-proven stale-state defect: after a rough
        // medium walk the continuation no longer carries the entry BTDF's PDF/type. Mark
        // it unpaired so the BSDF continuation is not mis-weighted against env NEE and a
        // directly-hit emitter is not wrongly suppressed (both consumed stale state before).
        payload.specularBounce = true;
        payload.lastBsdfPdf = 1.0e30;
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
    SurfaceFrame f = applyOpenPbrTextureMaps(mat, tex, wo, hit.normal, hit.geoNormal, hit.tangent,
                                             hitTextureCoordinates(hit));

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
    surf.meshNormal = f.meshNormal;
    surf.geoNormal = f.geoNormal;
    surf.backface  = f.backface;
    surf.T = f.T; surf.B = f.B;
    surf.coatN = f.coatN; surf.coatT = f.coatT; surf.coatB = f.coatB;
    surf.mat = mat;
    surf.wo  = wo;
    surf.matte = (instance.flags & kInstanceFlagMatte) != 0u;

    PathState state = surfacePathState(payload);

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

    storeSurfacePathState(payload, state);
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
    const bool   savedBulkSss = payload.mediumBulkSss;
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
        payload.mediumBulkSss = savedBulkSss;
    }
}

[shader("closesthit")]
void triangleClosestHit(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attr)
{
    if (shadeAnalyticRectLightBeforeGeometry(payload)) {
        return;
    }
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
    if (shadeAnalyticRectLightBeforeGeometry(payload)) {
        return;
    }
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
