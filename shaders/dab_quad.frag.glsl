#version 450
layout(set = 3, binding = 0) uniform DabFragUniforms {
    vec3 uColor;
    float _pad;
};
layout(location = 0) in vec2 inLocal;
layout(location = 1) in float inHardness;
layout(location = 2) in float inAlpha;
layout(location = 0) out vec4 outColor;
vec3 linearToSRGB(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}
void main() {
    float dist = length(inLocal);
    float mask = 0.0;
    if (dist <= inHardness) {
        mask = 1.0;
    } else if (dist < 1.0) {
        float t = (dist - inHardness) / (1.0 - inHardness);
        mask = 1.0 - (t * t * (3.0 - 2.0 * t));
    }
    float a = clamp(mask * inAlpha, 0.0, 1.0);
    vec3 mapped = linearToSRGB(uColor);
    outColor = vec4(mapped * a, a);
}
