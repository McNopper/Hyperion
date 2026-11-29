import common;
import math;
import surface;

#ifdef POSITION_FETCH_ENABLED
/// Fetch the object-space position of a hit-triangle vertex via
/// VK_KHR_ray_tracing_position_fetch. Normals/UVs/tangents still come from the vertex SSBO.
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

    float3x4 o2w = ObjectToWorld3x4();
    float3x3 normalMat = transpose((float3x3)WorldToObject3x4());

#ifdef POSITION_FETCH_ENABLED
    float3 p0 = mul(o2w, float4(getHitTriangleVertexPosition(0), 1.0));
    float3 p1 = mul(o2w, float4(getHitTriangleVertexPosition(1), 1.0));
    float3 p2 = mul(o2w, float4(getHitTriangleVertexPosition(2), 1.0));
#else
    float3 p0 = mul(o2w, float4(v0.position, 1.0));
    float3 p1 = mul(o2w, float4(v1.position, 1.0));
    float3 p2 = mul(o2w, float4(v2.position, 1.0));
#endif

    float3 n0 = normalize(mul(normalMat, v0.normal));
    float3 n1 = normalize(mul(normalMat, v1.normal));
    float3 n2 = normalize(mul(normalMat, v2.normal));

    float b1 = attr.barycentrics.x;
    float b2 = attr.barycentrics.y;
    float b0 = 1.0 - b1 - b2;

    hit.position = WorldRayOrigin() + WorldRayDirection() * RayTCurrent();
    TriangleGeometry g = reconstructTriangleGeometry(p0, p1, p2, n0, n1, n2, v0.uv, v1.uv, v2.uv,
                                                      float3(b0, b1, b2));
    hit.geoNormal = g.geoNormal;
    hit.normal = g.shadingNormal;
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

    float3x4 o2w = ObjectToWorld3x4();
    float3x4 w2o = WorldToObject3x4();

    hit.position = WorldRayOrigin() + WorldRayDirection() * attr.t;
    float3 objectPoint = mul(w2o, float4(hit.position, 1.0));
    float3 objectNormal = normalize(objectPoint);
    hit.geoNormal = normalize(mul(transpose((float3x3)w2o), objectPoint));
    hit.normal = hit.geoNormal;
    hit.smoothPosition = hit.position;

    float phi = atan2(objectNormal.z, objectNormal.x);
    float theta = acos(clamp(objectNormal.y, -1.0, 1.0));
    hit.uv = float2((phi + kPi) / (2.0 * kPi), theta / kPi);
    float3 longitude = mul((float3x3)o2w, float3(-objectNormal.z, 0.0, objectNormal.x));
    hit.tangent = dot(longitude, longitude) > 0.0 ? normalize(longitude) : buildFrameFromZ(hit.geoNormal)[0];
    hit.instanceIndex = instanceIndex;
    hit.primitiveIndex = 0u;
    hit.frontFace = dot(WorldRayDirection(), hit.geoNormal) < 0.0;
    return hit;
}
