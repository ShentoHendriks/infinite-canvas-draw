cbuffer DabUniforms : register(b0, space1) {
    float2 uViewportSize;
    float2 uCamPos;
    float  uZoom;
    float  uCosRot;
    float  uSinRot;
    float  uFlipX;
    float  uFlipY;
};

// Instance data: one dab per instance (see StrokePreviewDab).
struct VSInput {
    float2 pos      : TEXCOORD0; // unit quad corner in [0,1]
    float2 center   : TEXCOORD2; // canvas-space dab centre
    float  radius   : TEXCOORD3;
    float  cosA     : TEXCOORD4;
    float  sinA     : TEXCOORD5;
    float  roundness: TEXCOORD6;
    float  hardness : TEXCOORD7;
    float  alpha    : TEXCOORD8;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 local    : TEXCOORD0; // dab-normalised mask coords, matching BrushEngine
    float  hardness : TEXCOORD1;
    float  alpha    : TEXCOORD2;
};

VSOutput main(VSInput input) {
    VSOutput output;
    // Local coords in [-1,1]; the fragment evaluates distance against these
    // exactly like BrushEngine::evalTipMask (rx/ry after roundness).
    float2 local = (input.pos - 0.5) * 2.0;
    float ry = local.y * input.roundness;
    float2 offset;
    offset.x = (local.x * input.cosA + ry * input.sinA) * input.radius;
    offset.y = (-local.x * input.sinA + ry * input.cosA) * input.radius;
    float2 worldPos = input.center + offset;

    float2 rel = worldPos - uCamPos;
    rel.x *= uFlipX;
    rel.y *= uFlipY;
    float2 rot;
    rot.x = rel.x * uCosRot - rel.y * uSinRot;
    rot.y = rel.x * uSinRot + rel.y * uCosRot;
    float2 screenPos = rot * uZoom + uViewportSize * 0.5;
    float2 ndc;
    ndc.x = (screenPos.x / uViewportSize.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (screenPos.y / uViewportSize.y) * 2.0;

    output.position = float4(ndc, 0.0, 1.0);
    output.local = local;
    output.hardness = input.hardness;
    output.alpha = input.alpha;
    return output;
}
