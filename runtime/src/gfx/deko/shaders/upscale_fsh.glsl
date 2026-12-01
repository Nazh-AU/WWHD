// (local, item 7 phase 2) The upscaler (surfaces.cpp upscale_scene, backend.cpp upscale_pass): the 3D scene, smaller
// than the picture (720p, 900p, dynamic resolution, the GamePad's picture in Off-TV Play), drawn into the picture's
// full-size image before sharpening and the HUD. mode.x 1: FSR 1 EASU (moved from present_fsh.glsl), 2: SGSR 1.
// Drawn with present_vsh.glsl
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scene;
layout(std140, binding = 0) uniform Upscale {
    ivec4 mode;  // x: 1 FSR 1 (EASU), 2 SGSR; y: the samples are linear light (the taps go to their square root, the
                 // result back: both filters expect perceptual values)
};

// ---- FSR 1 EASU (AMD FidelityFX Super Resolution 1.0, MIT; ffx_fsr1.h FsrEasuF, GLSL port): an edge-adaptive
// upscale from 12 taps (moved from present_fsh.glsl unchanged, `scan` renamed `scene`). The scene is UNORM (upscale_scene
// takes the blit otherwise), so the taps are in 0..1; the result is clamped at the end. The scene fills its whole
// image (surfaces are allocated at their scaled size), so textureSize is its size and the edge taps clamp to its edge.
vec4 easu_in(vec4 v) { return mode.y != 0 ? sqrt(v) : v; }
void easu_tap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c) {
    vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len;
    float d2 = min(dot(v, v), clp);
    float wB = 2.0 / 5.0 * d2 - 1.0, wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}
void easu_set(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {
    float lenX = max(abs(lD - lC), abs(lC - lB)), dirX = lD - lB;
    dir.x += dirX * w;
    // (AMD's approximate reciprocal gives a large finite number for a flat neighbourhood, 0 / 0 here: the epsilon
    // keeps it 0 instead of NaN, whose clamp is hardware-defined)
    lenX = clamp(abs(dirX) / (lenX + 1.0e-5), 0.0, 1.0);
    len += lenX * lenX * w;
    float lenY = max(abs(lE - lC), abs(lC - lA)), dirY = lE - lA;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) / (lenY + 1.0e-5), 0.0, 1.0);
    len += lenY * lenY * w;
}
vec3 easu() {
    vec2 size = vec2(textureSize(scene, 0)), inv = 1.0 / size;
    vec2 pp = uv * size - 0.5;  // the output pixel's centre in the picture's texel coordinates
    vec2 fp = floor(pp);
    pp -= fp;
    vec2 p0 = fp * inv + vec2(inv.x, -inv.y);
    vec2 p1 = p0 + vec2(-inv.x, 2.0 * inv.y), p2 = p0 + vec2(inv.x, 2.0 * inv.y), p3 = p0 + vec2(0.0, 4.0 * inv.y);
    //   b c        gathers: (x y z w) = (lower left, lower right, upper right, upper left) of the 2x2 texels
    // e f g h      around the gather point, row 0 at the top (p0 returns b c as x y, p1: i j f e as x y z w)
    // i j k l
    //   n o
    vec4 bcR = easu_in(textureGather(scene, p0, 0)), bcG = easu_in(textureGather(scene, p0, 1)), bcB = easu_in(textureGather(scene, p0, 2));
    vec4 ijR = easu_in(textureGather(scene, p1, 0)), ijG = easu_in(textureGather(scene, p1, 1)), ijB = easu_in(textureGather(scene, p1, 2));
    vec4 klR = easu_in(textureGather(scene, p2, 0)), klG = easu_in(textureGather(scene, p2, 1)), klB = easu_in(textureGather(scene, p2, 2));
    vec4 noR = easu_in(textureGather(scene, p3, 0)), noG = easu_in(textureGather(scene, p3, 1)), noB = easu_in(textureGather(scene, p3, 2));
    vec4 bcL = bcB * 0.5 + (bcR * 0.5 + bcG), ijL = ijB * 0.5 + (ijR * 0.5 + ijG);
    vec4 klL = klB * 0.5 + (klR * 0.5 + klG), noL = noB * 0.5 + (noR * 0.5 + noG);
    float bL = bcL.x, cL = bcL.y, iL = ijL.x, jL = ijL.y, fL = ijL.z, eL = ijL.w;
    float kL = klL.x, lL = klL.y, hL = klL.z, gL = klL.w, oL = noL.z, nL = noL.w;
    vec2 dir = vec2(0.0);
    float len = 0.0;
    easu_set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
    easu_set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    easu_set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
    easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
    float dirR = dot(dir, dir);
    bool zro = dirR < 1.0 / 32768.0;
    dirR = zro ? 1.0 : inversesqrt(dirR);
    dir.x = zro ? 1.0 : dir.x;
    dir *= dirR;
    len = len * 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len, clp = 1.0 / lob;
    vec3 fC = vec3(ijR.z, ijG.z, ijB.z), gC = vec3(klR.w, klG.w, klB.w), jC = vec3(ijR.y, ijG.y, ijB.y), kC = vec3(klR.x, klG.x, klB.x);
    vec3 min4 = min(min(fC, gC), min(jC, kC)), max4 = max(max(fC, gC), max(jC, kC));
    vec3 aC = vec3(0.0);
    float aW = 0.0;
    easu_tap(aC, aW, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, vec3(bcR.x, bcG.x, bcB.x));
    easu_tap(aC, aW, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, vec3(bcR.y, bcG.y, bcB.y));
    easu_tap(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijR.x, ijG.x, ijB.x));
    easu_tap(aC, aW, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, jC);
    easu_tap(aC, aW, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, fC);
    easu_tap(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijR.w, ijG.w, ijB.w));
    easu_tap(aC, aW, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, kC);
    easu_tap(aC, aW, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, vec3(klR.y, klG.y, klB.y));
    easu_tap(aC, aW, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, vec3(klR.z, klG.z, klB.z));
    easu_tap(aC, aW, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, gC);
    easu_tap(aC, aW, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, vec3(noR.z, noG.z, noB.z));
    easu_tap(aC, aW, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, vec3(noR.w, noG.w, noB.w));
    return clamp(min(max4, max(min4, aC / aW)), 0.0, 1.0);
}

// ---- SGSR 1 (Snapdragon Game Super Resolution 1.0, Qualcomm Innovation Center; snapdragon-gsr
// sgsr/v1/include/glsl/sgsr1_shader_mobile.frag, last changed in d926f07): a 12-tap Lanczos-like scale-up with its own
// edge sharpening, deciding on green (its OperationMode 1, RGBA). Changes from the original: its ViewportInfo from
// textureSize; uv for in_TEXCOORD0; the mode fixed to 1; on linear-light pictures the taps go to their square root and
// the result back (as EASU here); alpha kept from the centre texel instead of 1.
//
// Copyright (c) 2025, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause
//
// Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
// following conditions are met:
// 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
//    disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
//    following disclaimer in the documentation and/or other materials provided with the distribution.
// 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
//    products derived from this software without specific prior written permission.
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
// INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
// WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
float fastLanczos2(float x) {
    float wA = x - 4.0;
    float wB = x * wA - wA;
    wA *= wA;
    return wB * wA;
}
vec2 weightY(float dx, float dy, float c, float std) {
    float x = ((dx * dx) + (dy * dy)) * 0.55 + clamp(abs(c) * std, 0.0, 1.0);
    float w = fastLanczos2(x);
    return vec2(w, w * c);
}
vec4 sgsr_in(vec4 v) { return mode.y != 0 ? sqrt(v) : v; }
vec3 sgsr(vec3 c) {
    const float edgeThreshold = 8.0 / 255.0;  // (its EdgeThreshold, the mobile value)
    const float edgeSharpness = 2.0;          // (its EdgeSharpness, 1 to 2)
    const vec2 size = vec2(textureSize(scene, 0)), inv = 1.0 / size;  // its ViewportInfo[0]: xy inv, zw size
    if (mode.y != 0) c = sqrt(c);
    vec2 imgCoord = uv * size + vec2(-0.5, 0.5);
    vec2 imgCoordPixel = floor(imgCoord);
    vec2 coord = imgCoordPixel * inv;
    vec2 pl = imgCoord - imgCoordPixel;
    vec4 left = sgsr_in(textureGather(scene, coord, 1));
    float edgeVote = abs(left.z - left.y) + abs(c.g - left.y) + abs(c.g - left.z);
    if (edgeVote > edgeThreshold) {
        coord.x += inv.x;
        vec4 right = sgsr_in(textureGather(scene, coord + vec2(inv.x, 0.0), 1));
        vec4 upDown;
        upDown.xy = sgsr_in(textureGather(scene, coord + vec2(0.0, -inv.y), 1)).wz;
        upDown.zw = sgsr_in(textureGather(scene, coord + vec2(0.0, inv.y), 1)).yx;
        float mean = (left.y + left.z + right.x + right.w) * 0.25;
        left = left - vec4(mean);
        right = right - vec4(mean);
        upDown = upDown - vec4(mean);
        float w = c.g - mean;  // (its color.w)
        float sum = (((((abs(left.x) + abs(left.y)) + abs(left.z)) + abs(left.w)) +
                      (((abs(right.x) + abs(right.y)) + abs(right.z)) + abs(right.w))) +
                     (((abs(upDown.x) + abs(upDown.y)) + abs(upDown.z)) + abs(upDown.w)));
        float std = 2.181818 / sum;
        vec2 aWY = weightY(pl.x, pl.y + 1.0, upDown.x, std);
        aWY += weightY(pl.x - 1.0, pl.y + 1.0, upDown.y, std);
        aWY += weightY(pl.x - 1.0, pl.y - 2.0, upDown.z, std);
        aWY += weightY(pl.x, pl.y - 2.0, upDown.w, std);
        aWY += weightY(pl.x + 1.0, pl.y - 1.0, left.x, std);
        aWY += weightY(pl.x, pl.y - 1.0, left.y, std);
        aWY += weightY(pl.x, pl.y, left.z, std);
        aWY += weightY(pl.x + 1.0, pl.y, left.w, std);
        aWY += weightY(pl.x - 1.0, pl.y - 1.0, right.x, std);
        aWY += weightY(pl.x - 2.0, pl.y - 1.0, right.y, std);
        aWY += weightY(pl.x - 2.0, pl.y, right.z, std);
        aWY += weightY(pl.x - 1.0, pl.y, right.w, std);
        float finalY = aWY.y / aWY.x;
        float maxY = max(max(left.y, left.z), max(right.x, right.w));
        float minY = min(min(left.y, left.z), min(right.x, right.w));
        finalY = clamp(edgeSharpness * finalY, minY, maxY);
        float deltaY = finalY - w;
        deltaY = clamp(deltaY, -23.0 / 255.0, 23.0 / 255.0);  // (its "smooth high contrast input")
        c = clamp(c + deltaY, 0.0, 1.0);
    }
    return mode.y != 0 ? c * c : c;
}

void main() {
    vec4 centre = textureLod(scene, uv, 0.0);
    vec3 c;
    if (mode.x == 1) {
        c = easu();
        if (mode.y != 0) c = c * c;
    } else {
        c = sgsr(centre.rgb);
    }
    color = vec4(c, centre.a);
}
