#version 450
layout(set = 2, binding = 0) uniform sampler2D uTileTex;
layout(set = 3, binding = 0) uniform FragUniforms {
    float uOpacity;
    float uExposure;
    vec2 _pad;
};
layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
vec3 linearToSRGB(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}
void main() {
    vec4 pm = texture(uTileTex, inUV);
    float a = clamp(pm.a * uOpacity, 0.0, 1.0);
    vec3 straight = (pm.a > 0.0001) ? (pm.rgb / pm.a) : vec3(0.0);
    vec3 mapped = linearToSRGB(straight * uExposure);
    outColor = vec4(mapped * a, a);
}
