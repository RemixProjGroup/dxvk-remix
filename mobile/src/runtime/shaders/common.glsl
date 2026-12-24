// Shared by every pass. Layouts match the Gpu* structs in renderer.cpp.
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_samplerless_texture_functions : require

const float PI = 3.14159265358979;
const uint NO_TEXTURE = 0xffffffffu;

const uint ALPHA_OPAQUE = 0u, ALPHA_TEST = 1u, ALPHA_BLEND = 2u, ALPHA_ADDITIVE = 3u;
const uint MAT_ALPHA_MASK = 3u, MAT_CLAMP_U = 4u, MAT_CLAMP_V = 8u, MAT_ALBEDO_LINEAR = 16u, MAT_NEAREST = 32u;
const uint MASK_WORLD = 1u, MASK_SKY = 2u, MASK_ADDITIVE = 4u;
const uint FLAG_HAS_SKY = 1u, FLAG_HAS_ADDITIVE = 2u, FLAG_RESET = 4u;

struct Surface { uvec2 vertices; uvec2 indices; uint material; uint flags; uint pad0, pad1; vec4 prev0, prev1, prev2; };
struct Material { vec4 albedo; vec4 tint; vec4 emissive; float roughness, metallic, alphaRef, vertexColor; uint texAlbedo, texEmissive, texRoughness, texMetallic; uint flags, pad0, pad1, pad2; vec4 uvRow0, uvRow1; };
struct Light { vec4 posRadius; vec4 radianceType; vec4 dir; vec4 xAxis; vec4 yAxis; vec4 shapeDir; };

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 camToWorld;
  mat4 prevViewProj;
  vec4 projXY;       // p00, p11, p20, p21 of the D3D9/GL-layout projection
  vec4 camera;       // x = clip w per view z, y = tan of half a pixel, z = p30, w = p31
  vec4 skyZenith;    // rgb linear radiance
  vec4 skyHorizon;
  vec4 params;       // exposure, sky texture brightness, max history, emissive scale
  uvec4 size;        // width, height, bounces, samples per pixel
  uvec4 counts;      // local lights, distant lights, frame index, FLAG_*
  vec4 worldUp;
} F;

layout(set = 0, binding = 2, std430) readonly buffer Surfaces  { Surface surfaces[]; };
layout(set = 0, binding = 3, std430) readonly buffer Materials { Material materials[]; };
layout(set = 0, binding = 4, std430) readonly buffer Lights    { Light lights[]; };

uint rngState;
void seedRng(uvec2 p, uint frame) {
  rngState = p.x * 1973u + p.y * 9277u + frame * 26699u + 1u;
  rngState = (rngState ^ 61u) ^ (rngState >> 16); rngState *= 9u;
  rngState ^= rngState >> 4; rngState *= 0x27d4eb2du; rngState ^= rngState >> 15;
}
float rnd() {
  rngState = rngState * 747796405u + 2891336453u;
  uint w = ((rngState >> ((rngState >> 28u) + 4u)) ^ rngState) * 277803737u;
  return float(((w >> 22u) ^ w) >> 8) * (1.0 / 16777216.0);
}
vec2 rnd2() { float a = rnd(); return vec2(a, rnd()); }
float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
void basis(vec3 n, out vec3 t, out vec3 b) {
  float s = n.z >= 0.0 ? 1.0 : -1.0, a = -1.0 / (s + n.z), c = n.x * n.y * a;
  t = vec3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
  b = vec3(c, s + n.y * n.y * a, -n.y);
}
uvec2 uaddCarryAdd(uvec2 address, uint offset) { uint carry; uint lo = uaddCarry(address.x, offset, carry); return uvec2(lo, address.y + carry); }
