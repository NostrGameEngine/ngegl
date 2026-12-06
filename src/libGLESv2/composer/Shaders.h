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

inline constexpr char kFragmentPreamble[] = R"GLSL(#version 300 es
precision highp float;
precision highp int;
in vec2 uv;
out vec4 outColor;
uniform sampler2D colorTex;
uniform sampler2D depthTex;
uniform int filterMode;
uniform int blendMode;
uniform int useDepth;
uniform float colorRange;
)GLSL";

inline constexpr char kFragmentBody[] = R"GLSL(
float sourceLuma(ivec2 p, ivec2 size)
{
    vec3 rgb = texelFetch(colorTex, clamp(p, ivec2(0), size - 1), 0).rgb;
    return ngeSgsr1Luma(sqrt(clamp(rgb / colorRange, 0.0, 1.0)));
}

vec3 sgsr1(vec3 linearColor)
{
    ivec2 size = textureSize(colorTex, 0);
    vec2 position = uv * vec2(size) - 0.5;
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
    float nw = ngeSgsr1Luma(texture(colorTex, uv + vec2(-1, 1) * stepSize).rgb);
    float ne = ngeSgsr1Luma(texture(colorTex, uv + vec2(1, 1) * stepSize).rgb);
    float sw = ngeSgsr1Luma(texture(colorTex, uv + vec2(-1, -1) * stepSize).rgb);
    float se = ngeSgsr1Luma(texture(colorTex, uv + vec2(1, -1) * stepSize).rgb);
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
    vec4 inner = 0.5 * (texture(colorTex, uv - direction / 6.0) +
                        texture(colorTex, uv + direction / 6.0));
    vec4 outer = inner * 0.5 + 0.25 * (texture(colorTex, uv - direction * 0.5) +
                                       texture(colorTex, uv + direction * 0.5));
    float y = ngeSgsr1Luma(outer.rgb);
    return y < low || y > high ? inner : outer;
}

void main()
{
    vec4 color = texture(colorTex, uv);
    if (filterMode == 1)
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
    gl_FragDepth = useDepth != 0 ? texture(depthTex, uv).r : 0.0;
    if (blendMode == 0)
    {
        color.a = 1.0;
    }
    else if (blendMode == 2)
    {
        color.rgb *= color.a;
    }
    outColor = color;
}
)GLSL";

}  // namespace egl::composer
#endif  // LIBGLESV2_COMPOSER_SHADERS_H_
