// Editable SM3 source. All comment metadata is stripped from the compiled shader.
#ifndef CAMERA_MODE
#define CAMERA_MODE 0
#endif
#ifndef MATRIX_BASE
#define MATRIX_BASE 0
#endif
#ifndef TRANSPOSED
#define TRANSPOSED 0
#endif
#ifndef VERTEX_LIGHTS
#define VERTEX_LIGHTS 0
#endif
#if MATRIX_BASE == 0
row_major float4x4 a : register(c0);
row_major float4x4 b : register(c4);
row_major float4x4 c : register(c8);
row_major float4x4 d : register(c12);
#else
row_major float4x4 a : register(c48);
row_major float4x4 b : register(c52);
row_major float4x4 c : register(c56);
row_major float4x4 d : register(c60);
#endif
float4 e : register(c96);
float4 f[4] : register(c112); // xyz position, w inverse squared range.
float4 g[4] : register(c116); // RGB radiance factors.
float4 h : register(c120); // Filament twinkle enable.

struct Input {
  float3 position : POSITION0;
  float3 normal : NORMAL0;
  float4 color : COLOR0;
  float2 uv : TEXCOORD0;
};
struct Output {
  float4 position : POSITION0;
  float2 uv : TEXCOORD0;
  float3 normal : TEXCOORD1;
  float3 tangent : TEXCOORD2;
  float4 color : COLOR0;
};

float4 transformPosition(float4 p, float4x4 m) {
#if TRANSPOSED
  return mul(m, p);
#else
  return mul(p, m);
#endif
}

Output main(Input input) {
  Output output;
  float4 p = float4(input.position, 1);
  p.x += sin(e.x * 1.7 + p.y * 2.5) * e.y * p.y * p.y * 0.035;
#if CAMERA_MODE == 0
  output.position = transformPosition(transformPosition(transformPosition(p, a), b), c);
#elif CAMERA_MODE == 1
  output.position = transformPosition(transformPosition(p, a), b);
#elif CAMERA_MODE == 2
  output.position = transformPosition(transformPosition(p, a), b);
#else
  output.position = transformPosition(p, a);
#endif
  output.normal = normalize(transformPosition(float4(input.normal, 0), d).xyz);
  float3 tangent = abs(input.normal.y) < 0.99 ? normalize(cross(float3(0, 1, 0), input.normal)) : float3(1, 0, 0);
  output.tangent = normalize(transformPosition(float4(tangent, 0), d).xyz);
  output.uv = input.uv;
  output.color = input.color;
#if VERTEX_LIGHTS
  float3 worldPosition = transformPosition(p, d).xyz;
  float3 illumination = float3(0.015, 0.015, 0.015);
  [unroll] for (int i = 0; i < 4; ++i) {
    float3 delta = f[i].xyz - worldPosition;
    float distanceSquared = dot(delta, delta);
    float3 direction = delta * rsqrt(max(distanceSquared, 0.0001));
    float attenuation = saturate(1 - distanceSquared * f[i].w);
    float diffuse = saturate(dot(output.normal, direction));
    float dimming = h.x * (0.5 + 0.5 * sin(e.x * 0.9 + g[i].w * 23));
    float brightness = 1 - 0.07 * dimming;
    float warmth = 1 - 0.06 * dimming;
    float3 lightColor = g[i].rgb * float3(1, warmth, warmth * warmth) * brightness;
    illumination += lightColor * (attenuation * diffuse);
  }
  output.color.rgb = input.color.rgb * illumination;
#endif
  return output;
}
