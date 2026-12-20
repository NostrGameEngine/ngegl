//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#ifndef LIBGLESV2_COMPOSER_SHADERS_H_
#define LIBGLESV2_COMPOSER_SHADERS_H_

namespace egl::composer
{

inline constexpr char kVertexShader[] = R"GLSL(#version 300 es
out highp vec2 uv;
void main()
{
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// The scene is already at display resolution. Composite the UI in linear light
// before applying the display range, without an intermediate HDR render target.
inline constexpr char kResolvedFragment[] = R"GLSL(#version 300 es
precision highp float;
precision highp int;
out vec4 outColor;
uniform highp sampler2D sceneTex;
uniform highp sampler2D overlayTex;
uniform highp sampler2D foregroundTex;
uniform ivec2 blendModes;
uniform vec2 hdrOutput;

vec3 over(vec3 rgb, vec4 overlay, int mode)
{
    if (mode == 2)
    {
        overlay.rgb *= overlay.a;
    }
    return overlay.rgb + (1.0 - overlay.a) * rgb;
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 rgb = texelFetch(sceneTex, pixel, 0).rgb;
    if (blendModes.x != 0)
    {
        rgb = over(rgb, texelFetch(overlayTex, pixel, 0), blendModes.x);
    }
    if (blendModes.y != 0)
    {
        rgb = over(rgb, texelFetch(foregroundTex, pixel, 0), blendModes.y);
    }
    outColor = vec4(clamp(rgb, 0.0, hdrOutput.x) * hdrOutput.y, 1.0);
}
)GLSL";

inline constexpr char kFragmentPreamble[] = R"GLSL(#version 300 es
precision highp float;
precision highp int;
in vec2 uv;
out vec4 outColor;
uniform highp sampler2D colorTex;
uniform highp sampler2D depthTex;
uniform int filterMode;
uniform int blendMode;
uniform int useDepth;
uniform float colorRange;
uniform vec4 sourceRect;
uniform vec2 hdrOutput;
)GLSL";

inline constexpr char kFragmentBody[] = R"GLSL(
vec2 sourceUV;
vec2 sourceMin;
vec2 sourceMax;

vec4 sampleColor(vec2 position)
{
    return texture(colorTex, clamp(position, sourceMin, sourceMax));
}

float sourceLuma(ivec2 p, ivec2 size)
{
    ivec2 lo = clamp(ivec2(sourceMin * vec2(size)), ivec2(0), size - 1);
    ivec2 hi = clamp(ivec2(sourceMax * vec2(size)), lo, size - 1);
    vec3 rgb = texelFetch(colorTex, clamp(p, lo, hi), 0).rgb;
    return ngeSgsr1Luma(sqrt(clamp(rgb / colorRange, 0.0, 1.0)));
}

vec3 sgsr1(vec3 linearColor)
{
    ivec2 size = textureSize(colorTex, 0);
    vec2 position = sourceUV * vec2(size) - 0.5;
    ivec2 p = ivec2(floor(position));
    vec3 base = sqrt(clamp(linearColor / colorRange, 0.0, 1.0));
    float y = ngeSgsr1Luma(base);
    float b = sourceLuma(p, size);
    float c = sourceLuma(p + ivec2(0, 1), size);
    if (abs(c - b) + abs(y - b) + abs(y - c) <= 8.0 / 255.0)
    {
        return linearColor;
    }

    // The twelve-tap SGSR1 footprint, with explicit fetches for GLES 3.
    vec4 left = vec4(sourceLuma(p + ivec2(-1, 1), size), c, b,
                     sourceLuma(p + ivec2(-1, 0), size));
    vec4 right = vec4(sourceLuma(p + ivec2(1, 1), size),
                      sourceLuma(p + ivec2(2, 1), size),
                      sourceLuma(p + ivec2(2, 0), size),
                      sourceLuma(p + ivec2(1, 0), size));
    vec4 vertical = vec4(sourceLuma(p + ivec2(0, -1), size),
                         sourceLuma(p + ivec2(1, -1), size),
                         sourceLuma(p + ivec2(1, 2), size),
                         sourceLuma(p + ivec2(0, 2), size));
    float delta = ngeSgsr1Delta(fract(position), left, right, vertical, y, 1.0);
    vec3 sharpened = clamp(base + delta, 0.0, 1.0);
    return max(vec3(0.0), linearColor + (sharpened * sharpened - base * base) * colorRange);
}

vec4 spatialAA(vec4 center)
{
    vec2 stepSize = 1.0 / vec2(textureSize(colorTex, 0));
    float nw = ngeSgsr1Luma(sampleColor(sourceUV + vec2(-1, 1) * stepSize).rgb);
    float ne = ngeSgsr1Luma(sampleColor(sourceUV + vec2(1, 1) * stepSize).rgb);
    float sw = ngeSgsr1Luma(sampleColor(sourceUV + vec2(-1, -1) * stepSize).rgb);
    float se = ngeSgsr1Luma(sampleColor(sourceUV + vec2(1, -1) * stepSize).rgb);
    float m = ngeSgsr1Luma(center.rgb);
    float low = min(m, min(min(nw, ne), min(sw, se)));
    float high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(1.0 / 32.0, high / 8.0))
    {
        return center;
    }
    vec2 direction = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) / 32.0, 1.0 / 128.0);
    direction *= 1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
    direction = clamp(direction, vec2(-8.0), vec2(8.0)) * stepSize;
    vec4 inner = 0.5 * (sampleColor(sourceUV - direction / 6.0) +
                        sampleColor(sourceUV + direction / 6.0));
    vec4 outer = inner * 0.5 + 0.25 * (sampleColor(sourceUV - direction * 0.5) +
                                       sampleColor(sourceUV + direction * 0.5));
    float y = ngeSgsr1Luma(outer.rgb);
    return y < low || y > high ? inner : outer;
}

// A limited cubic kernel keeps text and alpha edges inside the local color range.
vec4 uiCubic(vec4 a, vec4 b, vec4 c, vec4 d, float t)
{
    vec4 result = b + 0.5 * t * ((c - a) + t * (2.0*a - 5.0*b + 4.0*c - d +
                  t * (3.0*(b-c) + d-a)));
    return clamp(result, min(b, c), max(b, c));
}

vec4 filterUi(int mode)
{
    vec2 size = vec2(textureSize(colorTex, 0));
    vec2 p = sourceUV * size - 0.5;
    vec2 base = floor(p);
    vec2 f = fract(p);
    if (mode == 3)
    {
        vec2 weights = smoothstep(vec2(0), vec2(1), f);
        return sampleColor((base + 0.5 + weights) / size);
    }
    vec4 rows[4];
    for (int i = 0; i < 4; ++i)
    {
        vec2 row = base + vec2(0.5, float(i) - 0.5);
        rows[i] = uiCubic(sampleColor((row - vec2(1,0)) / size), sampleColor(row / size),
                          sampleColor((row + vec2(1,0)) / size),
                          sampleColor((row + vec2(2,0)) / size), f.x);
    }
    return uiCubic(rows[0], rows[1], rows[2], rows[3], f.y);
}

void main()
{
    sourceUV = sourceRect.xy + uv * sourceRect.zw;
    vec2 inset = min(0.5 / vec2(textureSize(colorTex, 0)), sourceRect.zw * 0.5);
    sourceMin = sourceRect.xy + inset;
    sourceMax = sourceRect.xy + sourceRect.zw - inset;
    vec4 color = sampleColor(sourceUV);
    if (filterMode >= 3)
    {
        color = filterUi(filterMode);
    }
    else if (filterMode == 1)
    {
        color.rgb = sgsr1(color.rgb);
    }
    else if (filterMode == 2)
    {
        color = spatialAA(color);
    }

    if (useDepth != 0 && blendMode != 0 && color.a <= 0.0)
    {
        discard;
    }
    float depth = useDepth != 0 ? texture(depthTex, sourceUV).r : 0.0;
    gl_FragDepth = useDepth == 2 ? 1.0 - depth : depth;
    if (blendMode == 0)
    {
        color.a = 1.0;
    }
    else if (blendMode == 2)
    {
        color.rgb *= color.a;
    }
    if (hdrOutput.y > 0.0)
    {
        color.rgb = clamp(color.rgb, 0.0, hdrOutput.x) * hdrOutput.y;
    }
    outColor = color;
}
)GLSL";

}  // namespace egl::composer
#endif  // LIBGLESV2_COMPOSER_SHADERS_H_
