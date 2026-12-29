#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x=8, local_size_y=8) in;
layout(push_constant) uniform Pass {
  ivec2 src, dst;
  vec4 rotation[3];
  float sharpen;
  uint fallback;
} p;
layout(binding=0) uniform sampler2DMS sceneDepth;
layout(binding=1, r32f) uniform writeonly image2D depthOut;
layout(binding=2, rg16f) uniform writeonly image2D motionOut;
void main() {
  ivec2 q = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(q,p.dst))) return;
  vec2 uv = (vec2(q)+0.5)/vec2(p.dst);
  ivec2 pt = min(ivec2(uv*vec2(p.src)),p.src-1);
  float z = texelFetch(sceneDepth,pt,0).x;
  for (int i=1;i<textureSamples(sceneDepth);++i) z=max(z,texelFetch(sceneDepth,pt,i).x);
  imageStore(depthOut,q,vec4(z));
  // Rotation only. A missing camera gives the identity transform.
  vec2 focal = vec2(float(p.dst.y)/float(p.dst.x),1.)/tan(0.5);
  vec3 ray = vec3((uv*2.-1.)*vec2(1.,-1.)/focal,-1.);
  vec3 prev = vec3(dot(p.rotation[0].xyz,ray),dot(p.rotation[1].xyz,ray),dot(p.rotation[2].xyz,ray));
  vec2 oldUV = prev.xy*focal/max(-prev.z,0.001)*vec2(.5,-.5)+.5;
  imageStore(motionOut,q,vec4((oldUV-uv)*vec2(p.dst),0.,0.));
}
