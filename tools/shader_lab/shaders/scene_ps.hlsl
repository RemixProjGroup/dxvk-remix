#ifndef EFFECT_CASE
#define EFFECT_CASE 0
#endif
sampler2D a : register(s0);
sampler2D b : register(s1);
sampler2D c : register(s2);
float4 d : register(c0); // Per-draw tint.
float4 e : register(c1); // Effect time and parameters.
float4 h : register(c2); // Filament twinkle enable.

struct Input {
  float2 uv : TEXCOORD0;
  float3 normal : TEXCOORD1;
  float3 tangent : TEXCOORD2;
  float4 color : COLOR0;
};

float4 main(Input input) : COLOR0 {
  float2 uv = input.uv;
#if EFFECT_CASE == 3
  uv = uv * 2 + float2(e.x * 0.12, sin(e.x) * 0.1);
#endif
  float4 color = tex2D(a, uv);
#if EFFECT_CASE == 0
  return color;
#elif EFFECT_CASE == 2
  return color * input.color;
#elif EFFECT_CASE == 4
  float weight = saturate(sin(uv.x * 18 + e.x) * 0.5 + 0.5);
  return lerp(color, tex2D(b, uv * 1.5), weight) * d;
#elif EFFECT_CASE == 5
  float3 n = normalize(input.normal);
  float3 t = normalize(input.tangent - n * dot(input.tangent, n));
  float3 bt = cross(n, t);
  float3 mapped = tex2D(c, uv).xyz * 2 - 1;
  n = normalize(t * mapped.x + bt * mapped.y + n * mapped.z);
  float lighting = 0.2 + 0.8 * saturate(dot(n, normalize(float3(-0.4, 0.8, -0.6))));
  return float4(color.rgb * d.rgb * lighting, color.a * d.a);
#elif EFFECT_CASE == 6
  clip(uv.x - (sin(e.x) * 0.35 + 0.5));
  clip(color.a - 0.4);
  return color * d;
#elif EFFECT_CASE == 7
  clip(color.a - 0.05);
  return color * d;
#elif EFFECT_CASE == 8 || EFFECT_CASE == 9 || EFFECT_CASE == 10
#if EFFECT_CASE == 10
  clip(color.a - 0.4);
#endif
  float3 n = normalize(input.normal);
  float key = saturate(dot(n, normalize(float3(-0.45, 0.8, -0.55))));
  float fill = saturate(dot(n, normalize(float3(0.7, 0.35, 0.5))));
  float3 lighting = float3(0.19, 0.23, 0.27) + key * float3(0.9, 0.79, 0.61) + fill * float3(0.12, 0.17, 0.23);
  lighting = lighting * (1 - e.z) + (0.018 + e.w * 0.982) * e.z;
  float3 surface = color.rgb * input.color.rgb * d.rgb * lighting;
#if EFFECT_CASE == 9
  float glint = pow(saturate(dot(n, normalize(float3(-0.3, 0.55, -0.78)))), 64);
  float edge = pow(1 - abs(n.z), 4);
  surface += (glint * float3(1.6, 1.35, 0.92) + edge * d.rgb * 0.12) * (1 - e.z);
#endif
  return float4(surface, 1);
#elif EFFECT_CASE == 11
  float dimming = h.x * (0.5 + 0.5 * sin(e.x * 0.9 + d.w * 23));
  float brightness = 1 - 0.07 * dimming;
  float warmth = 1 - 0.06 * dimming;
  float3 bulbColor = d.rgb * float3(1, warmth, warmth * warmth);
  return float4(color.rgb * bulbColor * brightness * 1.8, 1);
#else
  return color * d;
#endif
}
