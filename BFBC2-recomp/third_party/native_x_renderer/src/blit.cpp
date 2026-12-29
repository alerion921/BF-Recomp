// NativeXRenderer - see blit.h.

#include "blit.h"

#include "glsl.h"

#include "GraphicsAccessories.hpp"

#include <rex/logging/log_category.h>

#include <cmath>
#include <cstring>
#include <string>

namespace native_x_renderer {

using namespace Diligent;

namespace {

// One triangle covering the viewport; uv is 0..1 across it (top left 0, 0). DiligentCore's Vulkan backend
// flips Y (D19): NDC y = -1 is the bottom of the viewport.
constexpr const char* kVertexShader = R"(#version 450
layout(location = 0) out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  v_uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// The constants every pixel shader reads.
constexpr const char* kConstants = R"(
layout(set = 0, binding = 1) uniform BlitConstants {
  ivec4 source_origin;   // xy: first source texel
  ivec4 target_origin;   // xy: first target texel (the viewport's origin), zw: the target rectangle's size
  ivec4 options;         // x: swap red and blue, y: samples, z: sample (-1 = average), w: swizzle (scaled)
  vec4 scale;            // x: color factor; y: not 0 for a 2_10_10_10_FLOAT source; z: kPackedToDepth's tile scale;
                         // w: not 0 for a 16-bit fixed-point source (D139)
  ivec4 gamma;           // x: the gamma ramp to apply, 0: the 256-entry table, 1: piecewise linear
  ivec4 depth;           // x: kDepthStencilPacked, 1 for float24 (20e4) depth, 0 for unorm24; y: kColor, a cube's face:
                         // 1 + how many of its last columns and rows are taken from the one before them
  vec4 fill;             // kFillColor: the color; kFillDepthStencil: x the depth
  vec4 grade;            // kColorGamma: x look mode, y gamma, z brightness, w seconds
};
// A 2_10_10_10_FLOAT render target's value as the guest's format holds it: RGB in the 7e3 range, alpha in 0
// to 1, at 2 bits (scale.y 1) or at the host's precision (scale.y 2, D137).
vec4 GuestRange(vec4 c) {
  // A 16-bit fixed-point target: -32 to 32 as the Xenos stores it, NaN as 0 (D139).
  if (scale.w != 0.0) {
    bvec4 nan4 = greaterThan(floatBitsToUint(c) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u));
    return clamp(mix(c, vec4(0.0), nan4), vec4(-32.0), vec4(32.0));
  }
  if (scale.y == 0.0) return c;
  // D901: a NaN in a 7e3 resolve can spread through bloom. Check the
  // exponent and mantissa directly even under relaxed shader float rules.
  bvec4 invalid = greaterThan(floatBitsToUint(c) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u));
  c = mix(c, vec4(0.0), invalid);
  float a = clamp(c.a, 0.0, 1.0);
  if (scale.y == 1.0) a = round(a * 3.0) / 3.0;
  return vec4(clamp(c.rgb, 0.0, 31.875), a);
}
)";

constexpr const char* kColorBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 color;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy;
  if (depth.y != 0) p = min(p, source_origin.xy + source_origin.zw - ivec2(depth.y));
  vec4 c = GuestRange(texelFetch(source, p, 0));
  if (depth.y != 0) c.rgb = max(c.rgb, vec3(0.0));
  if (options.x != 0) c = c.bgra;
  color = c * scale.x;
}
)";

constexpr const char* kColorMsaaBody = R"(
layout(set = 0, binding = 0) uniform sampler2DMS source;
layout(location = 0) out vec4 color;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy;
  vec4 c;
  if (options.z >= 0) {
    c = GuestRange(texelFetch(source, p, options.z));
  } else {
    c = vec4(0.0);
    for (int i = 0; i < options.y; ++i) c += GuestRange(texelFetch(source, p, i));
    c /= float(options.y);
  }
  if (options.x != 0) c = c.bgra;
  color = c * scale.x;
}
)";

constexpr const char* kDepthBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 color;
void main() {
  color = vec4(texelFetch(source, ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy, 0).r);
}
)";

constexpr const char* kDepthMsaaBody = R"(
layout(set = 0, binding = 0) uniform sampler2DMS source;
layout(location = 0) out vec4 color;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy;
  color = vec4(texelFetch(source, p, max(options.z, 0)).r);
}
)";

constexpr const char* kScaledBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;
void main() {
  vec2 size = vec2(textureSize(source, 0));
  vec2 uv = (vec2(source_origin.xy) + v_uv * vec2(source_origin.zw)) / size;
  vec4 c = textureLod(source, uv, 0.0);
  if (options.x != 0) c = c.bgra;
  c = GuestRange(c);
  vec4 swizzled;
  for (int i = 0; i < 4; ++i) {
    int component = (options.w >> (3 * i)) & 7;
    swizzled[i] = component < 4 ? c[component] : float(component & 1);
  }
  color = swizzled * scale.x;
}
)";

// A box filter (D127): each target texel the average of the source texels under it, for a copy into a smaller
// rectangle than the source's by more than half (a resolve into a texture at a lower scale). Bilinear taps at most 2
// texels apart across the texel's footprint read every source texel in it; at a footprint of 2 or less, one tap in
// the middle, as kColorScaled.
constexpr const char* kBoxBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;
void main() {
  vec2 size = vec2(textureSize(source, 0));
  vec2 footprint = vec2(source_origin.zw) / vec2(max(target_origin.zw, ivec2(1)));
  vec2 center = vec2(source_origin.xy) + v_uv * vec2(source_origin.zw);
  ivec2 taps = max(ivec2(ceil(footprint * 0.5 - 0.001)), ivec2(1));
  vec2 spacing = footprint / vec2(taps);
  vec2 first = center - 0.5 * footprint + 0.5 * spacing;
  vec4 c = vec4(0.0);
  for (int y = 0; y < taps.y; ++y) {
    for (int x = 0; x < taps.x; ++x) c += textureLod(source, (first + vec2(x, y) * spacing) / size, 0.0);
  }
  c /= float(taps.x * taps.y);
  if (options.x != 0) c = c.bgra;
  c = GuestRange(c);
  vec4 swizzled;
  for (int i = 0; i < 4; ++i) {
    int component = (options.w >> (3 * i)) & 7;
    swizzled[i] = component < 4 ? c[component] : float(component & 1);
  }
  color = swizzled * scale.x;
}
)";

constexpr const char* kDepthScaledBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;
void main() {
  color = vec4(texelFetch(source, ivec2(vec2(source_origin.xy) + v_uv * vec2(source_origin.zw)), 0).r);
}
)";

constexpr const char* kDepthToDepthBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 v_uv;
void main() {
  gl_FragDepth = texelFetch(source, ivec2(vec2(source_origin.xy) + v_uv * vec2(source_origin.zw)), 0).r;
}
)";

// The 32-bit words a resolve of a depth-stencil surface into a k_24_8 or k_24_8_FLOAT texture writes, the
// depth in bits 8:31 and the stencil in 0:7, as 4 bytes, low first: what a fetch of that memory as
// k_8_8_8_8 reads (D64). Float24 depth is encoded as the SDK's Float32To20e4 does, rounding to nearest even.
constexpr const char* kDepthStencilPackedBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(set = 0, binding = 2) uniform usampler2D stencil;
layout(location = 0) out vec4 color;
uint Float32To20e4(float f) {
  if (!(f > 0.0)) return 0u;
  uint u = floatBitsToUint(f);
  if (u >= 0x3FFFFFF8u) return 0xFFFFFFu;
  if (u < 0x38800000u) {
    u = (0x800000u | (u & 0x7FFFFFu)) >> min(113u - (u >> 23u), 24u);
  } else {
    u += 0xC8000000u;
  }
  u += 3u + ((u >> 3u) & 1u);
  return (u >> 3u) & 0xFFFFFFu;
}
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy;
  float d = texelFetch(source, p, 0).r;
  uint s = texelFetch(stencil, p, 0).r & 0xFFu;
  uint d24 = depth.x != 0 ? Float32To20e4(d) : uint(clamp(d, 0.0, 1.0) * 16777215.0 + 0.5);
  color = vec4(uvec4(s, d24 & 0xFFu, (d24 >> 8u) & 0xFFu, d24 >> 16u)) / 255.0;
}
)";

// The other way (D113): such words, as a color target holds them after a draw wrote them (R the low byte), their
// depth into a depth target, each pixel from the other 40-pixel half of its 80-pixel EDRAM tile (a depth surface's
// tiles have their halves swapped from a color surface's; at 1x MSAA a sample is a pixel). Float24 depth is decoded
// as the SDK's Float20e4To32 does.
constexpr const char* kPackedToDepthBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 v_uv;
float Float20e4To32(uint f) {
  if (f == 0u) return 0.0;
  int exponent = int(f >> 20u);
  uint mantissa = f & 0xFFFFFu;
  if (exponent == 0) {
    int shift = 20 - findMSB(mantissa);
    exponent = 1 - shift;
    mantissa = (mantissa << uint(shift)) & 0xFFFFFu;
  }
  return uintBitsToFloat(uint(exponent + 112) << 23u | mantissa << 3u);
}
void main() {
  vec2 p = vec2(source_origin.xy) + v_uv * vec2(source_origin.zw);
  float guest_x = p.x / scale.z, tile = floor(guest_x / 80.0) * 80.0;
  p.x = (tile + mod(guest_x - tile + 40.0, 80.0)) * scale.z;
  vec4 c = texelFetch(source, ivec2(p), 0);
  uvec4 b = uvec4(c * 255.0 + 0.5);
  uint d24 = b.g | b.b << 8u | b.a << 16u;
  gl_FragDepth = depth.x != 0 ? Float20e4To32(d24) : float(d24) / 16777215.0;
}
)";

// A clear of a rectangle (D80): the constant color, or the depth (the stencil is the pipeline's reference).
constexpr const char* kFillColorBody = R"(
layout(location = 0) out vec4 color;
void main() {
  color = fill;
}
)";

constexpr const char* kFillDepthStencilBody = R"(
void main() {
  gl_FragDepth = fill.x;
}
)";

// The guest's display gamma ramp (gamma.h), as the SDK's apply_gamma shaders apply it: the table maps each
// 8-bit channel to 10 bits (red in bits 20:29, green 10:19, blue 0:9); the piecewise linear ramp takes the
// 10-bit value, its 7 high bits choose an entry per channel (base in bits 0:15, delta in 16:31) and the low
// 3 bits interpolate within it.
constexpr const char* kGammaBody = R"(
layout(set = 0, binding = 0) uniform sampler2D source;
layout(set = 0, binding = 2) uniform usampler2D ramp;
layout(location = 0) out vec4 color;
float ApplyRamp(float value, int channel) {
  // D901: never convert a NaN to an integer ramp coordinate.
  if ((floatBitsToUint(value) & 0x7FFFFFFFu) > 0x7F800000u) value = 0.0;
  value = clamp(value, 0.0, 1.0);
  if (gamma.x == 0) {
    uint entry = texelFetch(ramp, ivec2(clamp(int(value * 255.0 + 0.5), 0, 255), 0), 0).r;
    return float((entry >> uint(20 - 10 * channel)) & 1023u) / 1023.0;
  }
  uint v = min(uint(value * 1023.0 + 0.5), 1023u);
  uint entry = texelFetch(ramp, ivec2(int(v >> 3u), 1 + channel), 0).r;
  float result = float(entry & 0xFFFFu) + float((v & 7u) * (entry >> 16u)) * 0.125;
  return clamp(result * 1.52737048e-05, 0.0, 1.0);
}
float BfLuma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
float BfHash(vec2 p) {
  float h = sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453;
  return h - floor(h);
}
float BfNoise(vec2 p) {
  vec2 i = floor(p), f = p - i;
  vec2 u = f * f * (3.0 - 2.0 * f);
  float a = BfHash(i), b = BfHash(i + vec2(1.0, 0.0));
  float c = BfHash(i + vec2(0.0, 1.0)), d = BfHash(i + vec2(1.0, 1.0));
  return a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
}
vec4 FetchSwizzled(ivec2 p) {
  p = clamp(p, source_origin.xy, source_origin.xy + source_origin.zw - ivec2(1));
  vec4 c = texelFetch(source, p, 0);
  vec4 swizzled;
  for (int i = 0; i < 4; ++i) {
    int component = (options.w >> (3 * i)) & 7;
    swizzled[i] = component < 4 ? c[component] : float(component & 1);
  }
  return swizzled;
}
vec3 SampleRaw(ivec2 p) { return FetchSwizzled(p).rgb; }
void main() {
  ivec2 sp = ivec2(gl_FragCoord.xy) - target_origin.xy + source_origin.xy;
  vec4 c = texelFetch(source, sp, 0);
  vec4 swizzled;
  for (int i = 0; i < 4; ++i) {
    int component = (options.w >> (3 * i)) & 7;
    swizzled[i] = component < 4 ? c[component] : float(component & 1);
  }
  vec3 rgb = vec3(ApplyRamp(swizzled.r, 0), ApplyRamp(swizzled.g, 1), ApplyRamp(swizzled.b, 2));
  float mode = grade.x;
  if (mode > 0.5 || abs(grade.y - 1.0) > 0.001 || abs(grade.z) > 0.001) {
    vec2 look_pixel = vec2(sp - source_origin.xy) + 0.5;
    vec2 look_uv = look_pixel / vec2(source_origin.zw);
    vec3 look_color = rgb;
    if (mode > 0.5 && mode < 1.5) {
      // Enhanced: local contrast, S curve, vibrance, warm highlights and cool shadows.
      vec3 blur = vec3(0.0);
      for (int k = -2; k <= 2; k += 4) {
        blur += SampleRaw(sp + ivec2(k, 0)) + SampleRaw(sp + ivec2(0, k));
      }
      blur *= 0.25;
      vec3 g = clamp(look_color + (look_color - blur) * 0.3, 0.0, 1.0);
      vec3 curve = g * g * (3.0 - 2.0 * g);
      g += (curve - g) * 0.3;
      vec3 over = max(g - 0.72, vec3(0.0));
      g -= over * 0.45;
      g = clamp((g - 0.02) / 0.98, 0.0, 1.0);
      g *= vec3(1.0) + vec3(0.03, 0.005, -0.035);
      float luma = BfLuma(g);
      float sat = max(max(g.r, g.g), g.b) - min(min(g.r, g.g), g.b);
      float cyan = clamp((min(g.g, g.b) - g.r) * 6.0, 0.0, 1.0) *
                   (1.0 - clamp(abs(g.g - g.b) * 8.0, 0.0, 1.0));
      float boost = 1.0 + (0.12 + 0.25 * (1.0 - clamp(sat * 2.5, 0.0, 1.0))) * (1.0 - 0.8 * cyan);
      vec3 grey = vec3(luma);
      g = clamp(grey + (g - grey) * boost, 0.0, 1.0);
      float hi = smoothstep(0.45, 1.0, luma), lo = 1.0 - smoothstep(0.0, 0.35, luma);
      g *= vec3(1.0) + vec3(0.05, 0.02, -0.04) * hi + vec3(-0.02, 0.0, 0.03) * lo;
      look_color = clamp(g, 0.0, 1.0);
    } else if (mode > 1.5 && mode < 2.5) {
      // Vivid: grain smoothing, lifted midtones, vibrance, blue sky, S curve and warm highlights.
      vec3 look_smooth = look_color;
      vec3 c0 = SampleRaw(sp);
      vec3 n = c0;
      for (int k = 1; k <= 2; ++k) {
        n += SampleRaw(sp + ivec2(-k, 0)) + SampleRaw(sp + ivec2(k, 0)) +
             SampleRaw(sp + ivec2(0, -k)) + SampleRaw(sp + ivec2(0, k));
      }
      vec3 avg = n / 9.0;
      look_smooth = clamp(look_color + (avg - c0), 0.0, 1.0);
      float diff = abs(BfLuma(c0) - BfLuma(avg));
      look_color += (avg - c0) * (1.0 - smoothstep(0.04, 0.12, diff));
      vec3 s = pow(clamp(look_color, 0.0, 1.0), vec3(0.82));
      vec3 sm = pow(look_smooth, vec3(0.82));
      float l = BfLuma(sm);
      float sat0 = max(max(sm.r, sm.g), sm.b) - min(min(sm.r, sm.g), sm.b);
      float bluish = clamp((sm.b - sm.r) * 6.0, 0.0, 1.0);
      float sky = (1.0 - smoothstep(0.3, 0.62, look_uv.y)) * smoothstep(0.2, 0.36, l) *
                  max(1.0 - smoothstep(0.08, 0.2, sat0), bluish);
      float cloud = smoothstep(0.78, 0.95, l);
      vec3 pale = vec3(0.62, 0.78, 0.98), deep = vec3(0.36, 0.58, 0.95);
      vec3 blue = pale + (deep - pale) * clamp(1.0 - look_uv.y * 2.2, 0.0, 1.0);
      vec3 clear = blue * (0.85 + 0.35 * l);
      vec3 white = vec3(1.0) * min(1.0, l * 1.12);
      vec3 sky_color = clear + (white - clear) * cloud;
      s += (sky_color - s) * (sky * 0.75);
      float luma = BfLuma(s);
      float sat = max(max(s.r, s.g), s.b) - min(min(s.r, s.g), s.b);
      float boost = 1.25 + 0.45 * (1.0 - clamp(sat * 2.0, 0.0, 1.0));
      vec3 grey = vec3(luma);
      s = clamp(grey + (s - grey) * boost, 0.0, 1.0);
      vec3 curve = s * s * (3.0 - 2.0 * s);
      s += (curve - s) * 0.3;
      s *= vec3(1.0) + vec3(0.03, 0.01, -0.02) * smoothstep(0.4, 1.0, luma);
      look_color = clamp(s, 0.0, 1.0);
    } else if (mode > 2.5 && mode < 3.5) {
      // Toon: four colour bands and dark outlines from luminance edges.
      float luma = BfLuma(look_color);
      float steps = luma * 4.0;
      float band = (floor(steps) + smoothstep(0.4, 0.6, steps - floor(steps))) / 4.0;
      band = max(band, 0.08);
      vec3 flat_color = look_color * (band / max(luma, 0.02));
      vec3 grey = vec3(band);
      flat_color = clamp(grey + (flat_color - grey) * 1.35, 0.0, 1.0);
      float l_l = BfLuma(SampleRaw(sp + ivec2(-1, 0)));
      float l_r = BfLuma(SampleRaw(sp + ivec2(1, 0)));
      float l_u = BfLuma(SampleRaw(sp + ivec2(0, -1)));
      float l_d = BfLuma(SampleRaw(sp + ivec2(0, 1)));
      float edge = abs(l_r - l_l) + abs(l_d - l_u);
      float line_amount = smoothstep(0.12, 0.3, edge);
      look_color = flat_color * (1.0 - 0.85 * line_amount);
    } else if (mode > 3.5 && mode < 4.5) {
      // Noir: hard black and white, strong reds kept.
      float luma = BfLuma(look_color);
      float other = max(look_color.g, look_color.b) / max(look_color.r, 0.001);
      float red_amount = (1.0 - smoothstep(0.25, 0.42, other)) * smoothstep(0.18, 0.35, look_color.r);
      float g = clamp((luma - 0.45) * 1.45 + 0.5, 0.0, 1.0);
      g += (BfHash(look_pixel + floor(grade.w * 24.0) * 17.0) - 0.5) * 0.07;
      vec2 from_center = look_uv - 0.5;
      float vignette = 1.0 - 0.9 * dot(from_center, from_center);
      vec3 grey = vec3(g) * vignette;
      vec3 red = vec3(clamp(0.22 + luma * 1.7, 0.0, 1.0), 0.02, 0.03) * vignette;
      look_color = clamp(grey + (red - grey) * red_amount, 0.0, 1.0);
    } else if (mode > 4.5) {
      // WW2: muted colour newsreel film with grain, flicker, scratches and a vignette.
      float film_frame = floor(grade.w * 24.0);
      float luma = BfLuma(look_color);
      vec3 grey = vec3(luma);
      float blue = clamp((look_color.b - max(look_color.r, look_color.g)) * 4.0, 0.0, 1.0);
      vec3 muted = grey + (look_color - grey) * (0.55 - 0.4 * blue);
      muted *= vec3(1.1, 0.98, 0.78);
      muted += vec3(0.012, 0.0, -0.01) * (1.0 - luma);
      vec3 curve = muted * muted * (3.0 - 2.0 * muted);
      vec3 film = clamp(0.06 + (muted + (curve - muted) * 0.5) * 0.88, 0.0, 1.0);
      float grain = BfHash(floor(look_pixel * 0.5) + film_frame * 31.0) - 0.5;
      film += grain * (0.05 + 0.06 * luma * (1.0 - luma));
      film *= 1.0 + (BfHash(vec2(film_frame, 7.0)) - 0.5) * 0.05;
      float scratch_x = BfHash(vec2(film_frame, 3.0));
      if (BfHash(vec2(film_frame, 11.0)) > 0.875) {
        float width = 1.5 / float(source_origin.z);
        film += 0.12 * (1.0 - smoothstep(0.0, width, abs(look_uv.x - scratch_x))) *
                BfNoise(vec2(look_uv.y * 40.0, film_frame));
      }
      vec2 from_center = look_uv - 0.5;
      film *= 1.0 - 0.7 * dot(from_center, from_center);
      look_color = clamp(film, 0.0, 1.0);
    }
    if (grade.y > 0.0 && abs(grade.y - 1.0) > 0.001)
      look_color = pow(clamp(look_color, 0.0, 1.0), vec3(1.0 / grade.y));
    if (abs(grade.z) > 0.001)
      look_color = clamp(look_color * (1.0 + 0.5 * grade.z) + vec3(0.08) * grade.z, 0.0, 1.0);
    rgb = look_color;
  }
  color = vec4(rgb, 1.0);
  if (gamma.y != 0) {
    color.rg = unpackHalf2x16(packHalf2x16(color.rg));
    color.b = unpackHalf2x16(packHalf2x16(vec2(color.b, 0.0))).x;
  }
}
)";

struct Constants {
  int32_t source_origin[4];
  int32_t target_origin[4];
  int32_t options[4];
  float scale[4];
  int32_t gamma[4];
  int32_t depth[4];
  float fill[4];
  float grade[4];
};

RefCntAutoPtr<IShader> CreateShader(IRenderDevice* device, SHADER_TYPE type, const std::vector<uint32_t>& spirv,
                                    const char* name) {
  RefCntAutoPtr<IShader> shader;
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

// Ported from Battlefield 1943 Reborn (blit.cpp, D140).
// D140: one guest texel a thread, from the middle of its host texels, into the guest memory mirror (a raw buffer of
// 32-bit words) at the guest's address for it: linear rows, or the Xenos 2D tiling (the SDK's GetTiledOffset2D),
// each word in the guest's endianness.
const char kMirrorWriteShader[] = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2DArray XeMirrorSource;
layout(std430, set = 0, binding = 1) buffer XeMirrorDest { uint xe_mirror[]; };
layout(std140, set = 0, binding = 2) uniform XeMirrorConstants {
  uvec4 a;  // address in words, width, height, pitch (texels)
  uvec4 b;  // tiled, endian, words per texel, log2 of the bytes per texel
  vec4 s;   // host texels per guest texel across and down, the slice
};
uint Swap(uint v, uint endian) {
  if (endian == 1u) return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
  if (endian == 2u) return (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
  if (endian == 3u) return (v << 16) | (v >> 16);
  return v;
}
int TiledOffset2D(int x, int y, uint pitch, int bpb_log2) {
  int p = int((pitch + 31u) & ~31u);
  int macro_ = ((x >> 5) + (y >> 5) * (p >> 5)) << (bpb_log2 + 7);
  int micro = ((x & 7) + ((y & 0xE) << 2)) << bpb_log2;
  int offset = macro_ + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}
void main() {
  uvec2 p = gl_GlobalInvocationID.xy;
  if (p.x >= a.y || p.y >= a.z) return;
  ivec3 h = ivec3(int((float(p.x) + 0.5) * s.x), int((float(p.y) + 0.5) * s.y), int(s.z));
  vec4 v = texelFetch(XeMirrorSource, h, 0);
  uint words = b.z;
  uint offset = b.x != 0u ? uint(TiledOffset2D(int(p.x), int(p.y), a.w, int(b.w))) : (p.y * a.w + p.x) * words * 4u;
  uint w = a.x + offset / 4u;
  xe_mirror[w] = Swap(floatBitsToUint(v.x), b.y);
  if (words > 1u) xe_mirror[w + 1u] = Swap(floatBitsToUint(v.y), b.y);
  if (words > 2u) {
    xe_mirror[w + 2u] = Swap(floatBitsToUint(v.z), b.y);
    xe_mirror[w + 3u] = Swap(floatBitsToUint(v.w), b.y);
  }
}
)";

// BC2's particle light (see Blitter::WriteLinearOrder): each guest texel, from the middle of its host texels, stored
// where a linear fetch of the tiled memory finds it.
const char kLinearOrderShader[] = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2DArray XeMirrorSource;
layout(set = 0, binding = 1, rgba32f) uniform writeonly image2DArray XeLinearDest;
layout(std140, set = 0, binding = 2) uniform XeMirrorConstants {
  uvec4 a;  // -, width, height, pitch (texels)
  uvec4 b;  // -, -, -, log2 of the bytes per texel
  vec4 s;   // host texels per guest texel across and down, the slice
};
int TiledOffset2D(int x, int y, uint pitch, int bpb_log2) {
  int p = int((pitch + 31u) & ~31u);
  int macro_ = ((x >> 5) + (y >> 5) * (p >> 5)) << (bpb_log2 + 7);
  int micro = ((x & 7) + ((y & 0xE) << 2)) << bpb_log2;
  int offset = macro_ + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}
void main() {
  uvec2 p = gl_GlobalInvocationID.xy;
  if (p.x >= a.y || p.y >= a.z) return;
  ivec3 h = ivec3(int((float(p.x) + 0.5) * s.x), int((float(p.y) + 0.5) * s.y), int(s.z));
  vec4 v = texelFetch(XeMirrorSource, h, 0);
  // Each frame's light is made from the one before, so one that is no number (what an earlier level left in the memory)
  // would stay for as long as its particle lives. By its bits: a driver may take it that there is no such value.
  v = mix(v, vec4(0.0), equal(floatBitsToUint(v) & uvec4(0x7F800000u), uvec4(0x7F800000u)));
  uint texel = uint(TiledOffset2D(int(p.x), int(p.y), a.w, int(b.w))) >> b.w;
  uvec2 to = uvec2(texel % a.w, texel / a.w);
  if (to.x < a.y && to.y < a.z) imageStore(XeLinearDest, ivec3(ivec2(to), 0), v);
}
)";

struct MirrorConstants {
  uint32_t a[4];
  uint32_t b[4];
  float s[4];
};

}  // namespace

bool Blitter::Initialize(IRenderDevice* device) {
  device_ = device;
  vertex_shader_ = CreateShader(device, SHADER_TYPE_VERTEX, CompileGlsl(GlslStage::kVertex, kVertexShader, "blit vs"),
                                "NativeXRenderer blit VS");
  struct {
    Source kind;
    const char* body;
    const char* name;
  } pixel[] = {
      {Source::kColor, kColorBody, "NativeXRenderer blit color PS"},
      {Source::kColorMsaa, kColorMsaaBody, "NativeXRenderer blit color MSAA PS"},
      {Source::kDepth, kDepthBody, "NativeXRenderer blit depth PS"},
      {Source::kDepthMsaa, kDepthMsaaBody, "NativeXRenderer blit depth MSAA PS"},
      {Source::kColorScaled, kScaledBody, "NativeXRenderer blit scaled PS"},
      {Source::kColorBox, kBoxBody, "NativeXRenderer blit box PS"},
      {Source::kColorGamma, kGammaBody, "NativeXRenderer blit gamma PS"},
      {Source::kDepthScaled, kDepthScaledBody, "NativeXRenderer blit depth scaled PS"},
      {Source::kDepthToDepth, kDepthToDepthBody, "NativeXRenderer blit depth to depth PS"},
      {Source::kDepthStencilPacked, kDepthStencilPackedBody, "NativeXRenderer blit depth stencil packed PS"},
      {Source::kPackedToDepth, kPackedToDepthBody, "NativeXRenderer blit packed to depth PS"},
      {Source::kFillColor, kFillColorBody, "NativeXRenderer fill color PS"},
      {Source::kFillDepthStencil, kFillDepthStencilBody, "NativeXRenderer fill depth stencil PS"},
  };
  for (const auto& p : pixel) {
    std::string source = std::string("#version 450\n") + kConstants + p.body;
    pixel_shaders_[p.kind] = CreateShader(device, SHADER_TYPE_PIXEL, CompileGlsl(GlslStage::kPixel, source, p.name), p.name);
    if (!pixel_shaders_[p.kind]) return false;
  }
  BufferDesc constants;
  constants.Name = "NativeXRenderer blit constants";
  constants.Size = sizeof(Constants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  return vertex_shader_ && constants_;
}

Blitter::Pipeline* Blitter::GetPipeline(Source kind, TEXTURE_FORMAT target_format, uint8_t variant) {
  auto key = std::make_tuple(kind, target_format, variant);
  auto it = pipelines_.find(key);
  if (it != pipelines_.end()) return it->second.pso ? &it->second : nullptr;
  Pipeline& pipeline = pipelines_[key];

  GraphicsPipelineStateCreateInfo info;
  std::string name = "NativeXRenderer blit " + std::to_string(int(kind)) + "/" + std::to_string(int(target_format)) +
                     "/" + std::to_string(int(variant));
  info.PSODesc.Name = name.c_str();
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  // kDepthToDepth and kPackedToDepth write depth only, always; kFillDepthStencil the depth and/or the stencil, always.
  bool fill = kind == Source::kFillColor || kind == Source::kFillDepthStencil;
  bool depth_target =
      kind == Source::kDepthToDepth || kind == Source::kPackedToDepth || kind == Source::kFillDepthStencil;
  info.GraphicsPipeline.NumRenderTargets = depth_target ? 0 : 1;
  info.GraphicsPipeline.RTVFormats[0] = depth_target ? TEX_FORMAT_UNKNOWN : target_format;
  info.GraphicsPipeline.DSVFormat = depth_target ? target_format : TEX_FORMAT_UNKNOWN;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = depth_target;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable =
      kind == Source::kFillDepthStencil ? (variant & 1) != 0 : depth_target;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNC_ALWAYS;
  if (kind == Source::kFillDepthStencil && (variant & 2)) {
    auto& ds = info.GraphicsPipeline.DepthStencilDesc;
    ds.StencilEnable = True;
    ds.StencilReadMask = ds.StencilWriteMask = 0xFF;
    for (StencilOpDesc* face : {&ds.FrontFace, &ds.BackFace}) {
      face->StencilFunc = COMPARISON_FUNC_ALWAYS;
      face->StencilPassOp = face->StencilDepthFailOp = face->StencilFailOp = STENCIL_OP_REPLACE;
    }
  }
  info.pVS = vertex_shader_;
  info.pPS = pixel_shaders_[kind];

  // kColorGamma also reads the ramp, kDepthStencilPacked the stencil: integer textures, point sampling (they
  // are only fetched).
  const char* second = kind == Source::kColorGamma ? "ramp" : kind == Source::kDepthStencilPacked ? "stencil" : nullptr;
  ShaderResourceVariableDesc variables[] = {
      {SHADER_TYPE_PIXEL, "source", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
      {SHADER_TYPE_PIXEL, second, SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
  };
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "source", linear}, {SHADER_TYPE_PIXEL, second, point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = fill ? 0 : second ? 2 : 1;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = fill ? 0 : second ? 2 : 1;
  device_->CreateGraphicsPipelineState(info, &pipeline.pso);
  if (!pipeline.pso) {
    REXLOG_ERROR("[native_x_renderer] blit: no pipeline for source {} and target format {}", int(kind),
                 int(target_format));
    return nullptr;
  }
  if (auto* variable = pipeline.pso->GetStaticVariableByName(SHADER_TYPE_PIXEL, "BlitConstants")) {
    variable->Set(constants_);
  }
  pipeline.pso->CreateShaderResourceBinding(&pipeline.srb, true);
  return &pipeline;
}

void Blitter::Copy(IDeviceContext* context, ITextureView* source, Source kind, const Rect& from,
                   ITextureView* target, const Rect& to, const Options& options) {
  if (!source || !target || !to.width || !to.height) return;
  if (kind == Source::kColorGamma && !options.ramp) return;
  if (kind == Source::kDepthStencilPacked && !options.stencil) return;
  Pipeline* pipeline = GetPipeline(kind, target->GetDesc().Format);
  if (!pipeline) return;

  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    Constants c{};
    c.source_origin[0] = from.x;
    c.source_origin[1] = from.y;
    c.source_origin[2] = int32_t(from.width);
    c.source_origin[3] = int32_t(from.height);
    c.target_origin[0] = to.x;
    c.target_origin[1] = to.y;
    c.target_origin[2] = int32_t(to.width);
    c.target_origin[3] = int32_t(to.height);
    c.options[0] = options.swap_red_blue ? 1 : 0;
    c.options[1] = int32_t(options.samples);
    c.options[2] = options.sample;
    c.options[3] = int32_t(options.swizzle);
    c.scale[0] = options.scale;
    c.scale[1] = !options.float_7e3 ? 0.0f : options.float_7e3_alpha_bits ? 1.0f : 2.0f;
    c.scale[2] = options.tile_scale_x;
    c.scale[3] = options.fixed16 ? 1.0f : 0.0f;
    c.gamma[0] = options.gamma_pwl ? 1 : 0;
    c.gamma[1] = options.gamma_half ? 1 : 0;
    c.depth[0] = options.depth_float24 ? 1 : 0;
    c.depth[1] = options.cube_edge;
    c.grade[0] = float(options.look);
    c.grade[1] = options.look_gamma;
    c.grade[2] = options.look_brightness;
    c.grade[3] = options.look_time;
    std::memcpy(data, &c, sizeof(c));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }

  pipeline->srb->GetVariableByName(SHADER_TYPE_PIXEL, "source")->Set(source);
  if (kind == Source::kColorGamma) pipeline->srb->GetVariableByName(SHADER_TYPE_PIXEL, "ramp")->Set(options.ramp);
  if (kind == Source::kDepthStencilPacked) {
    pipeline->srb->GetVariableByName(SHADER_TYPE_PIXEL, "stencil")->Set(options.stencil);
  }
  Draw(context, pipeline, target, kind == Source::kDepthToDepth || kind == Source::kPackedToDepth, to);
}

void Blitter::FillColor(IDeviceContext* context, ITextureView* target, const Rect& to, const float color[4]) {
  if (!target || !to.width || !to.height) return;
  Pipeline* pipeline = GetPipeline(Source::kFillColor, target->GetDesc().Format);
  if (!pipeline) return;
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  Constants c{};
  std::memcpy(c.fill, color, sizeof(c.fill));
  std::memcpy(data, &c, sizeof(c));
  context->UnmapBuffer(constants_, MAP_WRITE);
  Draw(context, pipeline, target, false, to);
}

void Blitter::FillDepthStencil(IDeviceContext* context, ITextureView* target, const Rect& to, bool write_depth,
                               float depth, bool write_stencil, uint8_t stencil) {
  if (!target || !to.width || !to.height) return;
  write_stencil = write_stencil &&
                  GetTextureFormatAttribs(target->GetDesc().Format).ComponentType == COMPONENT_TYPE_DEPTH_STENCIL;
  if (!write_depth && !write_stencil) return;
  Pipeline* pipeline = GetPipeline(Source::kFillDepthStencil, target->GetDesc().Format,
                                   uint8_t((write_depth ? 1 : 0) | (write_stencil ? 2 : 0)));
  if (!pipeline) return;
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  Constants c{};
  c.fill[0] = depth;
  std::memcpy(data, &c, sizeof(c));
  context->UnmapBuffer(constants_, MAP_WRITE);
  if (write_stencil) context->SetStencilRef(stencil);
  Draw(context, pipeline, target, true, to);
}

void Blitter::Draw(IDeviceContext* context, Pipeline* pipeline, ITextureView* target, bool depth_target,
                   const Rect& to) {
  if (depth_target) {
    context->SetRenderTargets(0, nullptr, target, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  } else {
    context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
  Viewport viewport;
  viewport.TopLeftX = float(to.x);
  viewport.TopLeftY = float(to.y);
  viewport.Width = float(to.width);
  viewport.Height = float(to.height);
  viewport.MinDepth = 0.0f;
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  Diligent::Rect scissor{to.x, to.y, to.x + int32_t(to.width), to.y + int32_t(to.height)};
  context->SetScissorRects(1, &scissor, 0, 0);
  context->SetPipelineState(pipeline->pso);
  context->CommitShaderResources(pipeline->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
}

// Ported from Battlefield 1943 Reborn (blit.cpp, D140): GPU-only resolve data into the guest memory mirror.
bool Blitter::WriteToMirror(IDeviceContext* context, ITextureView* source_array, IBuffer* mirror,
                            IBufferView* mirror_uav, const MirrorWrite& write) {
  uint32_t words = 0, bytes_log2 = 0;
  switch (write.guest_format) {
    case 36: words = 1, bytes_log2 = 2; break;  // k_32_FLOAT
    case 37: words = 2, bytes_log2 = 3; break;  // k_32_32_FLOAT
    case 38: words = 4, bytes_log2 = 4; break;  // k_32_32_32_32_FLOAT
    default: return false;
  }
  if (!context || !source_array || !mirror || !mirror_uav || !write.width || !write.height) return false;
  if (!mirror_tried_) {
    mirror_tried_ = true;
    RefCntAutoPtr<IShader> shader =
        CreateShader(device_, SHADER_TYPE_COMPUTE, CompileGlsl(GlslStage::kCompute, kMirrorWriteShader, "mirror write"),
                     "NativeXRenderer mirror write CS");
    BufferDesc constants;
    constants.Name = "NativeXRenderer mirror write constants";
    constants.Size = sizeof(MirrorConstants);
    constants.Usage = USAGE_DYNAMIC;
    constants.BindFlags = BIND_UNIFORM_BUFFER;
    constants.CPUAccessFlags = CPU_ACCESS_WRITE;
    device_->CreateBuffer(constants, nullptr, &mirror_constants_);
    if (shader && mirror_constants_) {
      ComputePipelineStateCreateInfo info;
      info.PSODesc.Name = "NativeXRenderer mirror write";
      info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
      info.pCS = shader;
      ShaderResourceVariableDesc variables[] = {
          {SHADER_TYPE_COMPUTE, "XeMirrorSource", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
          {SHADER_TYPE_COMPUTE, "XeMirrorDest", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
      SamplerDesc point;
      point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
      point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
      ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "XeMirrorSource", point}};
      info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
      info.PSODesc.ResourceLayout.Variables = variables;
      info.PSODesc.ResourceLayout.NumVariables = 2;
      info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
      info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
      device_->CreateComputePipelineState(info, &mirror_.pso);
      if (mirror_.pso) {
        if (auto* variable = mirror_.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "XeMirrorConstants"))
          variable->Set(mirror_constants_);
        mirror_.pso->CreateShaderResourceBinding(&mirror_.srb, true);
      }
    }
    if (!mirror_.srb) REXLOG_ERROR("[native_x_renderer] mirror write (D140): the compute pass could not be made");
  }
  if (!mirror_.srb) return false;
  {
    void* data = nullptr;
    context->MapBuffer(mirror_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    if (!data) return false;
    MirrorConstants c{};
    c.a[0] = write.address >> 2, c.a[1] = write.width, c.a[2] = write.height, c.a[3] = write.pitch;
    c.b[0] = write.tiled ? 1u : 0u, c.b[1] = write.endian, c.b[2] = words, c.b[3] = bytes_log2;
    c.s[0] = write.scale_x, c.s[1] = write.scale_y, c.s[2] = float(write.slice);
    std::memcpy(data, &c, sizeof(c));
    context->UnmapBuffer(mirror_constants_, MAP_WRITE);
  }
  IShaderResourceVariable* source_var = mirror_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "XeMirrorSource");
  IShaderResourceVariable* dest_var = mirror_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "XeMirrorDest");
  if (!source_var || !dest_var) return false;
  source_var->Set(source_array);
  dest_var->Set(mirror_uav);
  context->SetPipelineState(mirror_.pso);
  context->CommitShaderResources(mirror_.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DispatchComputeAttribs dispatch((write.width + 7) / 8, (write.height + 7) / 8, 1);
  context->DispatchCompute(dispatch);
  // Back to the state the draws read the mirror in (GuestMemory::PrepareForRead), so its bookkeeping stays true.
  StateTransitionDesc barrier{mirror, RESOURCE_STATE_UNKNOWN,
                              RESOURCE_STATE_SHADER_RESOURCE | RESOURCE_STATE_INDEX_BUFFER,
                              STATE_TRANSITION_FLAG_UPDATE_STATE};
  context->TransitionResourceStates(1, &barrier);
  return true;
}

bool Blitter::WriteLinearOrder(IDeviceContext* context, ITextureView* source_array, ITexture* dest,
                               const MirrorWrite& write) {
  if (!context || !source_array || !dest || !write.width || !write.height || write.pitch < write.width) return false;
  if (!linear_tried_) {
    linear_tried_ = true;
    RefCntAutoPtr<IShader> shader =
        CreateShader(device_, SHADER_TYPE_COMPUTE, CompileGlsl(GlslStage::kCompute, kLinearOrderShader, "linear order"),
                     "NativeXRenderer linear order CS");
    BufferDesc constants;
    constants.Name = "NativeXRenderer linear order constants";
    constants.Size = sizeof(MirrorConstants);
    constants.Usage = USAGE_DYNAMIC;
    constants.BindFlags = BIND_UNIFORM_BUFFER;
    constants.CPUAccessFlags = CPU_ACCESS_WRITE;
    device_->CreateBuffer(constants, nullptr, &linear_constants_);
    if (shader && linear_constants_) {
      ComputePipelineStateCreateInfo info;
      info.PSODesc.Name = "NativeXRenderer linear order";
      info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
      info.pCS = shader;
      ShaderResourceVariableDesc variables[] = {
          {SHADER_TYPE_COMPUTE, "XeMirrorSource", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
          {SHADER_TYPE_COMPUTE, "XeLinearDest", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
      SamplerDesc point;
      point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
      point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
      ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "XeMirrorSource", point}};
      info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
      info.PSODesc.ResourceLayout.Variables = variables;
      info.PSODesc.ResourceLayout.NumVariables = 2;
      info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
      info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
      device_->CreateComputePipelineState(info, &linear_.pso);
      if (linear_.pso) {
        if (auto* variable = linear_.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "XeMirrorConstants"))
          variable->Set(linear_constants_);
        linear_.pso->CreateShaderResourceBinding(&linear_.srb, true);
      }
    }
    if (!linear_.srb) REXLOG_ERROR("[native_x_renderer] particle light order: the compute pass could not be made");
  }
  if (!linear_.srb) return false;
  IShaderResourceVariable* source_var = linear_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "XeMirrorSource");
  IShaderResourceVariable* dest_var = linear_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "XeLinearDest");
  ITextureView* dest_view = dest->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
  if (!source_var || !dest_var || !dest_view) return false;
  {
    void* data = nullptr;
    context->MapBuffer(linear_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    if (!data) return false;
    MirrorConstants c{};
    c.a[1] = write.width, c.a[2] = write.height, c.a[3] = write.pitch;
    c.b[3] = 4;  // k_32_32_32_32_FLOAT, 16 bytes
    c.s[0] = write.scale_x, c.s[1] = write.scale_y, c.s[2] = float(write.slice);
    std::memcpy(data, &c, sizeof(c));
    context->UnmapBuffer(linear_constants_, MAP_WRITE);
  }
  source_var->Set(source_array);
  dest_var->Set(dest_view);
  context->SetPipelineState(linear_.pso);
  context->CommitShaderResources(linear_.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DispatchComputeAttribs dispatch((write.width + 7) / 8, (write.height + 7) / 8, 1);
  context->DispatchCompute(dispatch);
  StateTransitionDesc barrier{dest, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE,
                              STATE_TRANSITION_FLAG_UPDATE_STATE};
  context->TransitionResourceStates(1, &barrier);
  return true;
}

}  // namespace native_x_renderer
