// Visible surfaces only. Reconstruct a view-space mesh from reversed depth.
// The same projection assumptions are used by ReGPU's FSR integration.
cbuffer Params : register(b0) {
    uint2 renderSize;
    uint2 outputSize;
    uint2 grid;
    uint effects;
    uint unused;
};
Texture2D<float> depthTex : register(t0);
RaytracingAccelerationStructure scene : register(t1);
RWByteAddressBuffer vertices : register(u0);
RWTexture2D<float4> color : register(u1);

float3 positionAt(uint2 p) {
    float d = saturate(depthTex.Load(int3(p, 0)));
    float z = 0.1 / (0.00001 + d * 0.99999);
    float2 ndc = ((float2(p) + 0.5) / float2(renderSize) * 2.0 - 1.0);
    return float3(ndc * float2(float(renderSize.x) / renderSize.y, -1) * 0.5463025 * z, z);
}
float3 sampleGrid(uint2 v) {
    return positionAt((v * (renderSize - 1)) / grid);
}
void writeTriangle(uint offset, float3 a, float3 b, float3 c) {
    float nearZ = min(a.z, min(b.z, c.z));
    float farZ = max(a.z, max(b.z, c.z));
    // Degenerate triangles avoid false occluders over depth discontinuities.
    if (farZ > 1500 || farZ - nearZ > nearZ * 0.08) {
        a = b = c = float3(0,0,0);
    }
    vertices.Store3(offset, asuint(a));
    vertices.Store3(offset + 12, asuint(b));
    vertices.Store3(offset + 24, asuint(c));
}
[numthreads(8,8,1)]
void BuildGrid(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= grid)) return;
    float3 a = sampleGrid(id.xy);
    float3 b = sampleGrid(id.xy + uint2(1,0));
    float3 c = sampleGrid(id.xy + uint2(0,1));
    float3 d = sampleGrid(id.xy + uint2(1,1));
    uint offset = (id.y * grid.x + id.x) * 72;
    writeTriangle(offset, a,b,c);
    writeTriangle(offset + 36, c,b,d);
}

float occluded(float3 origin, float3 direction, float range, float bias) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = bias;
    ray.TMax = range;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return 0;
    return 1.0 - saturate(query.CommittedRayT() / range);
}

[numthreads(8,8,1)]
void TraceScene(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= outputSize)) return;
    uint2 p = min((id.xy * renderSize) / outputSize, renderSize - 1);
    if (any(p == 0) || any(p + 1 >= renderSize)) return;
    float3 pos = positionAt(p);
    if (pos.z > 120.0 || pos.z < 0.15) return;
    float3 ax = positionAt(p + uint2(1,0)) - pos;
    float3 bx = pos - positionAt(p - uint2(1,0));
    float3 ay = positionAt(p + uint2(0,1)) - pos;
    float3 by = pos - positionAt(p - uint2(0,1));
    float3 n = normalize(cross(abs(ax.z) < abs(bx.z) ? ax : bx,
                               abs(ay.z) < abs(by.z) ? ay : by));
    if (dot(n, pos) > 0) n = -n;
    float bias = max(0.006, pos.z * 0.003);
    float3 start = pos + n * bias;
    float attenuation = 1;
    if (effects & 1) {
        // Stable camera-relative fill light. BC2 doesn't provide a world sun vector here.
        float3 light = normalize(float3(-0.56, 0.78, -0.33));
        if (dot(n,light) > 0.05)
            attenuation *= 1.0 - 0.40 * occluded(start, light, 4.0, bias);
    }
    if (effects & 2) {
        float3 t = normalize(cross(n, abs(n.y) < 0.98 ? float3(0,1,0) : float3(1,0,0)));
        float3 b = cross(n,t);
        float ao = 0;
        [unroll] for (uint i=0; i<4; ++i) {
            float3 axis = i < 2 ? t : b;
            float3 dir = normalize(0.5 * n + ((i & 1) ? axis : -axis));
            ao += occluded(start, dir, 1.6, bias);
        }
        attenuation *= 1.0 - 0.11 * ao;
    }
    float4 pixel = color[id.xy];
    color[id.xy] = float4(pixel.rgb * lerp(attenuation, 1.0, smoothstep(70,120,pos.z)), pixel.a);
}
