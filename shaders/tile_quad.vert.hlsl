cbuffer TileUniforms : register(b0, space1) {
    float2 uViewportSize;
    float2 uCamPos;
    float  uZoom;
    float  uCosRot;
    float  uSinRot;
    float  uFlipX;
    float  uFlipY;
    float  _pad0;
    float  _pad1;
    float  _pad2;
};

struct VSInput {
    float2 pos        : TEXCOORD0;
    float2 uv         : TEXCOORD1;
    float2 tileOrigin : TEXCOORD2;
    float2 tileSize   : TEXCOORD3;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

VSOutput main(VSInput input) {
    VSOutput output;
    // Canvas world position
    float2 worldPos = input.tileOrigin + input.pos * input.tileSize;
    float2 rel = worldPos - uCamPos;
    // Apply flip
    rel.x *= uFlipX;
    rel.y *= uFlipY;
    // Apply rotation
    float2 rot;
    rot.x = rel.x * uCosRot - rel.y * uSinRot;
    rot.y = rel.x * uSinRot + rel.y * uCosRot;
    // Apply zoom and map to screen pixel coordinates (origin at center)
    float2 screenPos = rot * uZoom + uViewportSize * 0.5;
    // Convert screen pixels to NDC (-1..1, Y-up)
    float2 ndc;
    ndc.x = (screenPos.x / uViewportSize.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (screenPos.y / uViewportSize.y) * 2.0;

    output.position = float4(ndc, 0.0, 1.0);
    output.uv = input.uv;
    return output;
}
