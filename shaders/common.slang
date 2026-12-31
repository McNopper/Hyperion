import rng;
import sms_types;
import photon_types;
__exported import gpu_types;
__exported import medium_state;
// Light-path AOV split (AovBuckets + aovAccum*): a low-level shared type so RayPayload and
// the shared estimator's PathState carry the SAME struct. Re-exported for raygen/closesthit/miss.
__exported import aov_types;

/// Hyperion-specific per-instance GPU layout (std430, 32 bytes).
struct GpuInstance { uint meshIndex, materialIndex, vertexOffset, indexOffset, geometryKind; float sphereRadius; uint flags; uint _pad; };

struct CameraData {
    float4x4 invView;
    float4x4 invProj;
    float4   position;
    float    lensRadius;
    float    focusDistance;
    uint     frameIndex;
    uint     maxDepth;
    float    exposure;   ///< pre-computed: 1 / (1.2 * 2^EV100)
    float    _padCam[3];
};
/// Persistent light-path state for a bounded medium chunk. Only active=true paths are resumed.
/// The 16-byte field grouping is mirrored by PhotonPathStateUpload in PathTracer.cpp.
struct PhotonPathState {
    float3 throughput; uint depth;
    float3 origin; uint active;
    float3 direction; uint passedThrough;
    RngState seed; uint eventIndex;
    float3 mediumSigmaT; uint insideMedium;
    float3 mediumAlbedo; float mediumG;
    float mediumEta; uint bulkSss; uint2 _pad;
};

struct PhotonLightMedium {
    float3 sigmaT; float g;
    float3 albedo; float eta;
    int materialIndex; uint3 _pad;
};

struct PushConstants {
    uint  frameIndex;
    uint  maxDepth;
    uint  rngSeed;
    float envLuminanceScale;
    uint  lightCount;          ///< number of active GpuLights in lights buffer
    uint  analyticLightCount;  ///< analytic prefix, before synthesized emissive lights
    uint  outputColorSpace;    ///< OutputColorSpace enum (used by tonemap pass)
    uint  samplesPerPixel;     ///< samples accumulated per pixel this dispatch
    uint  hasEnvMap;           ///< 1 = IBL env map bound in set1/binding6, 0 = black background
    uint  emissiveTriangleCount; ///< number of emissive triangles for NEE area sampling (0 = disabled)
    uint  envImportanceWidth;    ///< CDF grid width for env importance sampling (0 = disabled)
    uint  envImportanceHeight;   ///< CDF grid height
    uint  tonemapper;            ///< Tonemapper enum (used by tonemap pass)
    uint  workingColorSpace;     ///< 0 = linear Rec.2020, 1 = linear Rec.709 (used by tonemap pass)
    uint  smsPartitionResolution;
    SmsWorkRecord* smsWork;
    float hazeDensity;           ///< [haze] extinction per metre at height zero; 0 = no haze
    float hazeHeight;            ///< [haze] metres at which the extinction has fallen to 1/e
    float glareStrength;         ///< shared C++ prefix; consumed by the host tone mapper
    uint  aovEnabled;            ///< shared C++ prefix: 1 = accumulate the light-path AOV buckets
    PhotonRecord* photonRecords;
    PhotonStatus* photonStatus;
    uint  photonEmissionCount;   ///< fixed emitted paths per iteration; zero disables photons
    uint  photonCapacity;        ///< power-of-two record capacity
    float photonRadius;          ///< r_k = r_0 (k+1)^(-1/4), evaluated on the host
    uint  photonMode;            ///< 0 camera, 1 new paths, 2 sort, 3 resume, 4 publish status
    uint  photonProgressOrSortBlock;
    uint  photonFlagsOrSortDistance; ///< camera/trace bit0=enabled; sort=distance
    PhotonPathState* photonPaths;
    uint photonCameraScatterTarget;
    GpuEmissiveTriangle* photonEmitters;
    float* photonEmitterCdf;
    float photonEnvironmentProbability;
    float photonAnalyticProbability;
    float photonEmissiveProbability;
    uint photonEmissiveCount;
    PhotonLightMedium* photonLightMedia;
    uint* photonEmitterMediumModes;
    float4 environmentRotation; ///< normalized xyzw, environment-map/local direction to world
    uint smsVolumeEnabled;      ///< experimental finite-emitter three-transmission volume suffix
};

[raypayload]
struct RayPayload {
    float3 radiance      : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3 throughput    : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3 origin        : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3 direction     : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    uint   depth         : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    RngState seed         : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    bool   terminated    : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    bool   specularBounce: read(caller, closesthit)       : write(caller, closesthit);
    // OpenPBR opacity pass-through: the vertex resolved to the ambient-medium side of
    // mix(ambient, surface, geometry_opacity), so no surface interaction happened and
    // the ray continued unchanged. raygen must not charge it against maxDepth — it is a
    // null interaction, exactly like a medium free-flight segment.
    bool   passedThrough : read(caller, closesthit)       : write(caller, closesthit);
    float  lastBsdfPdf   : read(caller, closesthit, miss) : write(caller, closesthit);
    // Step 3 (bulk subsurface random walk): when true, the NEXT TraceRay call is a segment
    // of a volumetric random walk rather than an ordinary bounce — raygen caps its TMax to
    // a freshly-sampled free-flight distance, a miss is a scattering event (miss.slang), and
    // a hit is a medium-boundary crossing (closesthit.slang's shadeMediumBoundary).
    bool   insideMedium   : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    // Instance that OWNS the current medium (the surface whose transmission entered it).
    // A hit while insideMedium is a real medium boundary only when it is this owner; any
    // other instance (e.g. a bubble inside water) is a surface interaction, not an exit.
    uint   mediumOwner    : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3 mediumSigmaT   : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3 mediumAlbedo   : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float  mediumG        : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float  mediumEta      : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    // True while `insideMedium` is a bulk-subsurface walk (not a transmission volume): its
    // exit boundary is then Cycles' white-diffuse vertex (shadeBulkSssExit). Set from the
    // TEXTURED entry event and carried with the walk - never re-derived from the untextured
    // material at the exit, whose subsurface_weight is 0 whenever that weight exists only as
    // a texture map.
    bool   mediumBulkSss : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float  mediumFreeDist : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    uint   smsSlot       : read(caller, closesthit, miss) : write(caller);
    uint   smsClass      : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    uint   smsCaster     : read(caller, closesthit) : write(caller, closesthit);
    uint   smsCasterMat  : read(caller, closesthit) : write(caller, closesthit);
    bool   smsPrefixSpecular : read(caller, closesthit) : write(caller, closesthit);
    // Distance from the camera to the surface its ray ends on (kInf for the sky).
    // Set by the closest-hit and the miss shader of the first segment; the ray
    // generation reads it for the distance haze.
    float  primaryT      : read(caller)            : write(caller, closesthit, miss);
    // Literal primary holdout: raygen must not add haze after the black matte result.
    bool   matteHoldout  : read(caller)            : write(caller, closesthit);
    bool   photonPass    : read(closesthit, miss)  : write(caller);
    uint   photonIndex   : read(miss)              : write(caller);
    uint   photonEventIndex : read(caller, miss)   : write(caller, miss);
    bool   photonMediumProbe : read(closesthit) : write(caller);
    bool   photonProbeInvalid : read(caller, closesthit) : write(caller, closesthit);
    bool   photonProbeBoundaryCheck : read(closesthit) : write(caller);
    MediumStack photonProbeStack : read(caller, closesthit) : write(caller, closesthit);
    // Light-path AOV decomposition (see LIGHT_PATH_AOV_DESIGN.md). Accumulates across bounces
    // exactly like `radiance` (sum of buckets == radiance); parallel, never affects the estimate.
    AovBuckets aov           : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3     aovPassDiffuse : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    float3     aovPassGlossy  : read(caller, closesthit, miss) : write(caller, closesthit, miss);
    uint       aovEnabled    : read(caller, closesthit, miss) : write(caller, closesthit, miss);
};

/// Shadow-ray payload. `transmittance` is the running ∏(1-α) accumulated by the
/// shadow any-hit over cut-out crossings; `missed` is set only by the shadow
/// miss shader, so it distinguishes "the ray got through (possibly attenuated)"
/// from "a fully present surface accepted the hit and ended the search" — the
/// latter also covers hits traversal accepted on its own (an opacity micromap's
/// OPAQUE microtriangles never invoke the any-hit).
[raypayload]
struct ShadowPayload {
    bool  missed        : read(caller, miss)         : write(caller, miss);
    float transmittance : read(caller, anyhit, miss) : write(caller, anyhit);
};

struct HitInfo {
    float3 position;
    float3 smoothPosition; ///< shadow/NEE ray origin: hit point lifted onto the smooth (shading-normal) surface
    float3 normal;
    float3 geoNormal;
    float3 tangent;   ///< UV-aligned surface tangent (world space); used for normal mapping
    float2 uv;
    /// The hit in the object space of the instance: its position and outward geometric normal,
    /// which the box, sphere and tube texture projections read (TextureCoordinates).
    float3 objectPosition;
    float3 objectNormal;
    uint   instanceIndex;
    uint   primitiveIndex;
    bool   frontFace;
};

struct SphereIntersectionAttributes {
    float t;
};

[[vk::binding(0, 0)]] uniform RaytracingAccelerationStructure tlas;
[[vk::binding(1, 0)]] RWTexture2D<float4> hdrTarget;
[[vk::binding(2, 0)]] ConstantBuffer<CameraData> camera;
[[vk::binding(3, 0)]] RWTexture2D<float4> swapchainOutput;
[[vk::binding(4, 0)]] RWTexture2D<float4> gNormal;  ///< G-buffer: world-space normal (xyz), w=0
[[vk::binding(5, 0)]] RWTexture2D<float>  gDepth;   ///< G-buffer: ray hit distance (kInf = sky)
/// Light-path AOV buckets (LIGHT_PATH_AOV_DESIGN.md): 8 float4 per pixel (RGB in .xyz), indexed
/// (pixel*8 + bucket), 0..7 = diffuseDirect, diffuseIndirect, glossyDirect, glossyIndirect,
/// transmissionDirect, transmissionIndirect, environment, emit. float4 matches the std430
/// structured-buffer stride (float3 would be 16-byte-aligned and misalign the host readback).
/// Written by raygen when aovEnabled; the sum of the eight equals `hdrTarget` (conservation).
[[vk::binding(6, 0)]] RWStructuredBuffer<float4> aovBuckets;

[[vk::binding(0, 1)]] StructuredBuffer<GpuInstance>  instances;
[[vk::binding(1, 1)]] StructuredBuffer<GpuMaterial>  materials;
[[vk::binding(2, 1)]] StructuredBuffer<GpuVertex>    vertices;
[[vk::binding(3, 1)]] StructuredBuffer<uint>         indices;
[[vk::combinedImageSampler]] [[vk::binding(4, 1)]] Texture2D<float4> bindlessTextures[1024];
[[vk::combinedImageSampler]] [[vk::binding(4, 1)]] SamplerState      bindlessSamplers[1024];
[[vk::binding(5, 1)]] StructuredBuffer<GpuLight>     lights;

/// IBL equirectangular env map (binding 6, set 1).  Only sampled when pushConst.hasEnvMap != 0.
[[vk::combinedImageSampler]] [[vk::binding(6, 1)]] Texture2D<float4> envMap;
[[vk::combinedImageSampler]] [[vk::binding(6, 1)]] SamplerState      envSampler;

/// Emissive triangle buffer for NEE direct area sampling (binding 7, set 1).
[[vk::binding(7, 1)]] StructuredBuffer<GpuEmissiveTriangle> emissiveTriangles;

/// 2D separable CDF buffers for env map importance sampling (bindings 8–9, set 1).
/// Ref: PBR Book 4th ed §12.5 — separable CDF for infinite area lights
/// Both bindings are PARTIALLY_BOUND; only valid when pushConst.envImportanceWidth > 0.
[[vk::binding(8, 1)]] StructuredBuffer<float> envMarginalCdf;     ///< (H+1) normalized row CDFs
[[vk::binding(9, 1)]] StructuredBuffer<float> envConditionalCdf;  ///< H×(W+1) per-row column CDFs

/// Power-proportional selection CDF for emissive-triangle NEE (binding 10, set 1).
/// cdf[i] = (Σ_{j≤i} area_j·luminance(Le_j)) / totalPower, so cdf[N-1] == 1.
[[vk::binding(10, 1)]] StructuredBuffer<float> emissiveCdf;

/// The scene's texture-metadata table (binding 11, set 1): rows of kMaterialTextureSlots
/// GpuTextureMeta, one per material with a map whose UV transform or projection is not the
/// identity; `GpuMaterial::fuzzRoughPad.y` is the material's row plus one. A null descriptor when
/// no material has texture metadata, which the shaders then never read.
[[vk::binding(11, 1)]] StructuredBuffer<GpuTextureMeta> textureMeta;

[[vk::push_constant]] PushConstants pushConst;
