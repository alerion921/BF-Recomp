#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x=8, local_size_y=8) in;
layout(push_constant) uniform Pass {
  ivec2 src, dst;
  vec4 rotation[3];
  float sharpen;
  uint fallback;
} p;
layout(binding=0) uniform sampler2D finalImage;
layout(binding=1, rgba16f) uniform writeonly image2D composite;
layout(binding=3) uniform sampler2D preHUD;
layout(binding=4) uniform sampler2D temporal;
void main() {
  ivec2 q = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(q,p.dst))) return;
  vec2 uv = (vec2(q)+.5)/vec2(p.dst);
  vec2 coord = clamp(uv*vec2(p.src),vec2(.5),vec2(p.src)-.5);
  vec4 finalColor = textureLod(finalImage,coord/vec2(textureSize(finalImage,0)),0.);
  if (p.fallback != 0u) { imageStore(composite,q,finalColor); return; }
  vec3 before = textureLod(preHUD,uv,0.).rgb;
  vec3 delta = abs(before-finalColor.rgb);
  // The final resolve is authoritative for late weapon, optic and UI
  // draws. Preserve faint changes too, down to 8-bit quantization noise.
  float change = max(delta.r,max(delta.g,delta.b));
  float hud = smoothstep(1.5/255.,5./255.,change);
  if (hud >= 1.) { imageStore(composite,q,finalColor); return; }
  vec3 c = texelFetch(temporal,q,0).rgb;
  if (any(isnan(c)) || any(isinf(c))) c = finalColor.rgb;
  if (p.sharpen > 0.) {
    vec2 d = 1./vec2(p.dst);
    vec3 n = textureLod(temporal,uv+vec2(d.x,0.),0.).rgb +
             textureLod(temporal,uv-vec2(d.x,0.),0.).rgb +
             textureLod(temporal,uv+vec2(0.,d.y),0.).rgb +
             textureLod(temporal,uv-vec2(0.,d.y),0.).rgb;
    c += clamp(c-.25*n,vec3(-.06),vec3(.06))*p.sharpen;
  }
  // Carry the signed residual through translucent edges, including dark
  // elements where a brightness threshold alone would drop the overlay.
  c += finalColor.rgb-before;
  imageStore(composite,q,vec4(mix(clamp(c,0.,1.),finalColor.rgb,hud),finalColor.a));
}
