Texture2D<float4> uTileTex : register(t0, space2);
SamplerState      uTileSampler : register(s0, space2);

cbuffer FragUniforms : register(b0, space3) {
    float uOpacity;
    float uExposure;
    float2 _pad;
};

struct PSInput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

float3 linearToSRGB(float3 c) {
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

float4 main(PSInput input) : SV_Target0 {
    // Tile textures are uploaded premultiplied so bilinear filtering never bleeds dark transparent halos
    float4 pm = uTileTex.Sample(uTileSampler, input.uv);
    float a = saturate(pm.a * uOpacity);
    float3 straight = (pm.a > 0.0001) ? (pm.rgb / pm.a) : float3(0.0, 0.0, 0.0);
    float3 mapped = linearToSRGB(straight * uExposure);
    return float4(mapped * a, a);
}
