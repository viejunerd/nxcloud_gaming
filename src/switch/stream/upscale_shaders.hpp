#pragma once

// Upscaling of the video: AMD FidelityFX Super Resolution 1, as OpenGL ES 3.0
// fragment shaders. Adapted from ffx_fsr1.h (v1.20210629), whose notice is:
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

namespace gnx::stream {

// EASU, the upscaling: edges are followed on the luma plane, which has the
// detail; chroma comes at half the size and is only interpolated. The result
// is RGB. vUv goes from the top left corner of the video.
// uDetail is not AMD's: it gives back the small differences that enlarging
// evens out, the grain of wood or stone, and leaves the large ones, which are
// edges, alone. 0 is AMD's own.
inline const char* const kEasuFragmentSrc = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
out vec4 outColor;

uniform sampler2D plane0;
uniform sampler2D plane1;
uniform mat3 uYuvMat;
uniform vec3 uOffset;
uniform float uDetail;

float rcpFast(float a) { return uintBitsToFloat(0x7ef07ebbu - floatBitsToUint(a)); }
float rsqFast(float a) { return uintBitsToFloat(0x5f347d74u - (floatBitsToUint(a) >> 1u)); }

ivec2 last;
float luma(ivec2 p) { return texelFetch(plane0, clamp(p, ivec2(0), last), 0).r; }

// One of the 12 texels: a stretched and turned approximation of lanczos 2.
void tap(inout float sum, inout float weight, vec2 off, vec2 dir, vec2 len,
         float lob, float clp, float c) {
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len;
    float d2 = min(dot(v, v), clp);
    float wB = 0.4 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = 1.5625 * wB - 0.5625;
    float w = wB * wA;
    sum += c * w;
    weight += w;
}

// Direction and length of the edge around c:   a
//                                            b c d
//                                              e
void edge(inout vec2 dir, inout float len, float w,
          float a, float b, float c, float d, float e) {
    float x = d - b;
    float lx = clamp(abs(x) * rcpFast(max(abs(d - c), abs(c - b))), 0.0, 1.0);
    dir.x += x * w;
    len += lx * lx * w;
    float y = e - a;
    float ly = clamp(abs(y) * rcpFast(max(abs(e - c), abs(c - a))), 0.0, 1.0);
    dir.y += y * w;
    len += ly * ly * w;
}

void main() {
    ivec2 size = textureSize(plane0, 0);
    last = size - 1;
    vec2 pp = vUv * vec2(size) - 0.5;
    vec2 fp = floor(pp);
    pp -= fp;
    ivec2 at = ivec2(fp);

    //     b c
    //   e f g h
    //   i j k l
    //     n o
    float b = luma(at + ivec2(0, -1)), c = luma(at + ivec2(1, -1));
    float e = luma(at + ivec2(-1, 0)), f = luma(at);
    float g = luma(at + ivec2(1, 0)),  h = luma(at + ivec2(2, 0));
    float i = luma(at + ivec2(-1, 1)), j = luma(at + ivec2(0, 1));
    float k = luma(at + ivec2(1, 1)),  l = luma(at + ivec2(2, 1));
    float n = luma(at + ivec2(0, 2)),  o = luma(at + ivec2(1, 2));

    vec2 dir = vec2(0.0);
    float len = 0.0;
    edge(dir, len, (1.0 - pp.x) * (1.0 - pp.y), b, e, f, g, j);
    edge(dir, len, pp.x * (1.0 - pp.y), c, f, g, h, k);
    edge(dir, len, (1.0 - pp.x) * pp.y, f, i, j, k, n);
    edge(dir, len, pp.x * pp.y, g, j, k, l, o);

    float dirR = dot(dir, dir);
    // AMD's luma is twice this one, so its limit is four times this.
    bool flat_ = dirR < 1.0 / 131072.0;
    dir = flat_ ? vec2(1.0, dir.y) : dir * rsqFast(dirR);

    len *= 0.5;
    len *= len;
    float stretch = dot(dir, dir) * rcpFast(max(abs(dir.x), abs(dir.y)));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = rcpFast(lob);

    float sum = 0.0, weight = 0.0;
    tap(sum, weight, vec2( 0.0, -1.0) - pp, dir, len2, lob, clp, b);
    tap(sum, weight, vec2( 1.0, -1.0) - pp, dir, len2, lob, clp, c);
    tap(sum, weight, vec2(-1.0,  1.0) - pp, dir, len2, lob, clp, i);
    tap(sum, weight, vec2( 0.0,  1.0) - pp, dir, len2, lob, clp, j);
    tap(sum, weight, vec2( 0.0,  0.0) - pp, dir, len2, lob, clp, f);
    tap(sum, weight, vec2(-1.0,  0.0) - pp, dir, len2, lob, clp, e);
    tap(sum, weight, vec2( 1.0,  1.0) - pp, dir, len2, lob, clp, k);
    tap(sum, weight, vec2( 2.0,  1.0) - pp, dir, len2, lob, clp, l);
    tap(sum, weight, vec2( 2.0,  0.0) - pp, dir, len2, lob, clp, h);
    tap(sum, weight, vec2( 1.0,  0.0) - pp, dir, len2, lob, clp, g);
    tap(sum, weight, vec2( 1.0,  2.0) - pp, dir, len2, lob, clp, o);
    tap(sum, weight, vec2( 0.0,  2.0) - pp, dir, len2, lob, clp, n);

    // Without ringing: never beyond the four texels around.
    float lo = min(min(f, g), min(j, k)), hi = max(max(f, g), max(j, k));
    float y = clamp(sum / weight, lo, hi);
    if (uDetail > 0.0) {
        float around = (b + c + e + f + g + h + i + j + k + l + n + o) / 12.0;
        float grain = y - around;
        float most = 0.5 * (hi - lo) + 0.004;
        y += clamp(grain * uDetail, -most, most) *
             (1.0 - smoothstep(0.08, 0.25, hi - lo));
    }

    vec2 px = 1.0 / vec2(size);
    vec2 uv = texture(plane1, clamp(vUv, px, 1.0 - px)).rg;
    outColor = vec4(clamp(uYuvMat * (vec3(y, uv) - uOffset), 0.0, 1.0), 1.0);
}
)";

// RCAS, the sharpening that goes after it, texel by texel over its result.
// uSharp goes from 0 to 1, AMD's maximum.
inline const char* const kRcasFragmentSrc = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
out vec4 outColor;

uniform sampler2D image;
uniform float uSharp;
uniform ivec2 uOrigin;  // where the result goes
uniform ivec2 uSize;    // and how much of the image there is

float rcpMedium(float a) {
    float b = uintBitsToFloat(0x7ef19fffu - floatBitsToUint(a));
    return b * (-b * a + 2.0);
}

ivec2 last;
vec3 load(ivec2 p) { return texelFetch(image, clamp(p, ivec2(0), last), 0).rgb; }

void main() {
    last = uSize - 1;
    ivec2 at = ivec2(gl_FragCoord.xy) - uOrigin;
    vec3 b = load(at + ivec2(0, -1));
    vec3 d = load(at + ivec2(-1, 0));
    vec3 e = load(at);
    vec3 f = load(at + ivec2(1, 0));
    vec3 h = load(at + ivec2(0, 1));

    // As much as can be without going out of the range. The limits are for
    // black and white, where AMD's own divides zero by zero.
    vec3 lo = min(min(b, d), min(f, h));
    vec3 hi = max(max(b, d), max(f, h));
    vec3 hitLo = min(lo, e) / max(4.0 * hi, 1e-5);
    vec3 hitHi = (1.0 - max(hi, e)) / min(4.0 * lo - 4.0, -1e-5);
    vec3 lobes = max(-hitLo, hitHi);
    float lobe = max(-(0.25 - 1.0 / 16.0),
                     min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * uSharp;
    outColor = vec4((lobe * (b + d + h + f) + e) * rcpMedium(4.0 * lobe + 1.0),
                    1.0);
}
)";

}  // namespace gnx::stream
