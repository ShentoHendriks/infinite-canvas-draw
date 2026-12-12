#version 450
layout(set = 1, binding = 0) uniform TileUniforms {
    vec2 uViewportSize;
    vec2 uCamPos;
    float uZoom;
    float uCosRot;
    float uSinRot;
    float uFlipX;
    float uFlipY;
    float _pad0;
    float _pad1;
    float _pad2;
};
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec2 inTileOrigin;
layout(location = 3) in vec2 inTileSize;
layout(location = 0) out vec2 outUV;
void main() {
    vec2 worldPos = inTileOrigin + inPos * inTileSize;
    vec2 rel = worldPos - uCamPos;
    rel.x *= uFlipX;
    rel.y *= uFlipY;
    vec2 rot = vec2(rel.x * uCosRot - rel.y * uSinRot, rel.x * uSinRot + rel.y * uCosRot);
    vec2 screenPos = rot * uZoom + uViewportSize * 0.5;
    vec2 ndc = vec2((screenPos.x / uViewportSize.x) * 2.0 - 1.0, 1.0 - (screenPos.y / uViewportSize.y) * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outUV = inUV;
}
