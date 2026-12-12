#version 450
layout(set = 1, binding = 0) uniform DabUniforms {
    vec2 uViewportSize;
    vec2 uCamPos;
    float uZoom;
    float uCosRot;
    float uSinRot;
    float uFlipX;
    float uFlipY;
};
layout(location = 0) in vec2 inPos;
layout(location = 2) in vec2 inCenter;
layout(location = 3) in float inRadius;
layout(location = 4) in float inCosA;
layout(location = 5) in float inSinA;
layout(location = 6) in float inRoundness;
layout(location = 7) in float inHardness;
layout(location = 8) in float inAlpha;
layout(location = 0) out vec2 outLocal;
layout(location = 1) out float outHardness;
layout(location = 2) out float outAlpha;
void main() {
    vec2 local = (inPos - vec2(0.5)) * 2.0;
    float ry = local.y * inRoundness;
    vec2 offset;
    offset.x = (local.x * inCosA + ry * inSinA) * inRadius;
    offset.y = (-local.x * inSinA + ry * inCosA) * inRadius;
    vec2 worldPos = inCenter + offset;
    vec2 rel = worldPos - uCamPos;
    rel.x *= uFlipX;
    rel.y *= uFlipY;
    vec2 rot = vec2(rel.x * uCosRot - rel.y * uSinRot,
                    rel.x * uSinRot + rel.y * uCosRot);
    vec2 screenPos = rot * uZoom + uViewportSize * 0.5;
    vec2 ndc = vec2((screenPos.x / uViewportSize.x) * 2.0 - 1.0,
                    1.0 - (screenPos.y / uViewportSize.y) * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outLocal = local;
    outHardness = inHardness;
    outAlpha = inAlpha;
}
