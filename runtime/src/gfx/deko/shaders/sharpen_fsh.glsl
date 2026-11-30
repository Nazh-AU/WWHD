// (local, item 7) Sharpening before the HUD (surfaces.cpp sharpen_scene, backend.cpp sharpen_pass): FSR 1's RCAS
// limiter (ffx_fsr1.h FsrRcasF) on brightness only. Green stands for brightness: two gathers bring the four
// neighbours' green and one fetch the centre's colour (3 texture reads; RCAS in the present pass takes 5 full
// colours). The brightness change is added to all three channels, so hue stays. Drawn with present_vsh.glsl
#version 460
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D image;
layout(std140, binding = 0) uniform Sharpen {
    vec4 p;  // x: sharpness, exp2(-stops) (Low 1, Medium 0.5, High 0.25 stops); y: 1 when the samples are linear light
};
void main() {
    const ivec2 xy = ivec2(gl_FragCoord.xy);
    const vec2 rcp = 1.0 / vec2(textureSize(image, 0));
    const vec2 uv = (vec2(xy) + 0.5) * rcp;
    // (GL gather order x (i0,j1), y (i1,j1), z (i1,j0), w (i0,j0); the sampler clamps at the picture's edge)
    const vec4 g0 = textureGather(image, uv - 0.5 * rcp, 1);  // x: left, z: above
    const vec4 g1 = textureGather(image, uv + 0.5 * rcp, 1);  // x: below, z: right
    const vec4 c = texelFetch(image, xy, 0);
    float b = g0.z, d = g0.x, e = c.g, f = g1.z, h = g1.x;
    if (p.y != 0.0) {  // linear light: decided on its square root (close to what the eye sees), as fxaa_fsh
        b = sqrt(b); d = sqrt(d); e = sqrt(e); f = sqrt(f); h = sqrt(h);
    }
    const float mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
    // RCAS's limit: the strongest negative lobe that clips neither to black nor to white (no halo past the neighbours)
    const float hitMin = min(mn4, e) / (4.0 * mx4 + 1.0e-5);
    const float hitMax = (1.0 - max(mx4, e)) / (4.0 * mn4 - 4.0 - 1.0e-5);
    const float lobe = max(-(0.25 - 1.0 / 16.0), min(max(-hitMin, hitMax), 0.0)) * p.x;
    const float e2 = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    const float delta = p.y != 0.0 ? e2 * e2 - c.g : e2 - c.g;
    color = vec4(clamp(c.rgb + delta, 0.0, 1.0), c.a);
}
