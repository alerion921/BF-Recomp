// Compiled during Install & Build. Input is the completed DX12 frame, including UI.
cbuffer Frame : register(b0) {
  uint2 sourceSize;
  uint2 renderSize;
  uint2 outputSize;
  uint2 depthSize;
  float4 rotation[3];
  float2 focal;
  float sharpness;
  uint resetHistory;
};
Texture2D<float4> currentFrame : register(t0);
SamplerState linearClamp : register(s0);
#ifdef Composite
Texture2D<float4> reconstructed : register(t1);
RWTexture2D<float4> result : register(u0);
[numthreads(8,8,1)]
void main(uint3 p : SV_DispatchThreadID) {
  if (any(p.xy >= outputSize)) return;
  float2 uv = (p.xy + .5) / outputSize;
  float4 raw = currentFrame.SampleLevel(linearClamp, uv, 0);
  float3 c = reconstructed.Load(int3(p.xy,0)).rgb;
  // Keep strong current-frame detail (reticles, kit text and weapon edges)
  // when the rotation-only motion estimate disagrees with the guest frame.
  float3 delta = abs(c - raw.rgb);
  float reject = smoothstep(.09, .28, max(delta.r, max(delta.g,delta.b)));
  float2 d = 1.0 / outputSize;
  float3 sum = reconstructed.SampleLevel(linearClamp,uv+float2(d.x,0),0).rgb +
               reconstructed.SampleLevel(linearClamp,uv-float2(d.x,0),0).rgb +
               reconstructed.SampleLevel(linearClamp,uv+float2(0,d.y),0).rgb +
               reconstructed.SampleLevel(linearClamp,uv-float2(0,d.y),0).rgb;
  c += clamp(c - .25*sum,-.06,.06)*sharpness;
  if (!all(isfinite(c))) c = raw.rgb;
  result[p.xy] = float4(lerp(saturate(c),raw.rgb,reject),raw.a);
}
#else
#ifdef DepthMS
Texture2DMS<float> sceneDepth : register(t1);
#else
Texture2D<float> sceneDepth : register(t1);
#endif
RWTexture2D<float4> scene : register(u0);
RWTexture2D<float> depthOut : register(u1);
RWTexture2D<float2> motion : register(u2);
[numthreads(8,8,1)]
void main(uint3 p : SV_DispatchThreadID) {
  if (any(p.xy >= renderSize)) return;
  float2 uv = (p.xy+.5)/renderSize;
  int2 q = min(uint2(uv*depthSize),depthSize-1);
#ifdef DepthMS
  uint w,h,count;
  sceneDepth.GetDimensions(w,h,count);
  float z = 0;
  for (uint i=0;i<count;i++) z = max(z,sceneDepth.Load(q,i));
#else
  float z = sceneDepth.Load(int3(q,0));
#endif
  depthOut[p.xy] = z;
  scene[p.xy] = currentFrame.SampleLevel(linearClamp,uv,0);
  float3 ray = float3((uv*float2(2,-2)+float2(-1,1))/focal,-1);
  float3 prev = float3(dot(rotation[0].xyz, ray), dot(rotation[1].xyz, ray),
                       dot(rotation[2].xyz, ray));
  float2 last = .5 + float2(.5,-.5)*focal*prev.xy/max(.001,-prev.z);
  motion[p.xy] = (resetHistory || prev.z > -.001) ? float2(0,0) : (last-uv)*renderSize;
}
#endif
