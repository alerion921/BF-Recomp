#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x=8, local_size_y=8) in;
layout(push_constant) uniform Pass {
  ivec2 src, dst;
  vec4 rotation[3];
  float sharpen;
  uint fallback;
} p;
layout(binding=0) uniform sampler2D toneMapped;
layout(binding=1, rgba16f) uniform writeonly image2D scene;
void main() {
  ivec2 q = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(q,p.dst))) return;
  vec2 uv = (vec2(q)+0.5)/vec2(p.dst);
  vec2 coord = clamp(uv*vec2(p.src),vec2(.5),vec2(p.src)-.5);
  imageStore(scene,q,vec4(textureLod(toneMapped,coord/vec2(textureSize(toneMapped,0)),0.).rgb,1.));
}
