cbuffer DabFragUniforms : register(b0, space3) {
    float3 uColor;
    float  _pad;
};

struct PSInput {
    float4 position : SV_Position;
    float2 local    : TEXCOORD0;
    float  hardness : TEXCOORD1;
    float  alpha    : TEXCOORD2;
};

float3 linearToSRGB(float3 c) {
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

float4 main(PSInput input) : SV_Target0 {
    // Tip profile matching BrushEngine::evalTipMask's soft falloff: solid to
    // `hardness`, smooth cubic ramp to 1.0. Preview only -- the commit pass
    // adds the authored grain.
    float dist = length(input.local);
    float mask = 0.0;
    if (dist <= input.hardness) {
        mask = 1.0;
    } else if (dist < 1.0) {
        float t = (dist - input.hardness) / (1.0 - input.hardness);
        mask = 1.0 - (t * t * (3.0 - 2.0 * t));
    }
    float a = saturate(mask * input.alpha);
    float3 mapped = linearToSRGB(uColor);
    return float4(mapped * a, a);
}
