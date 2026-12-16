// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef COMPILER_TRANSLATOR_HIERARCHICALDEPTHSOURCE_H_
#define COMPILER_TRANSLATOR_HIERARCHICALDEPTHSOURCE_H_

namespace sh
{
constexpr char kHiZSource[] = R"HIZ(#version 310 es
precision highp float;
precision highp int;
bool ngeFinite(highp float x) { return !isnan(x) && !isinf(x); }
bool ngeFinite2(highp vec2 x) { return !any(isnan(x)) && !any(isinf(x)); }
bool ngeFinite3(highp vec3 x) { return !any(isnan(x)) && !any(isinf(x)); }
bool ngeFinite4(highp vec4 x) { return !any(isnan(x)) && !any(isinf(x)); }

bool angleHiZScreen(highp sampler2D pyramid, highp vec2 screenMin,
                 highp vec2 screenMax, highp float nearestDepth, bool reversedZ)
{
    if (!ngeFinite2(screenMin) || !ngeFinite2(screenMax) ||
        !ngeFinite(nearestDepth) || nearestDepth < 0.0 || nearestDepth > 1.0 ||
        any(greaterThan(screenMin, screenMax)) ||
        any(lessThan(screenMax, vec2(0.0))) ||
        any(greaterThan(screenMin, vec2(1.0)))) return false;
    highp ivec2 base = textureSize(pyramid, 0);
    if (any(lessThanEqual(base, ivec2(0)))) return false;
    highp vec2 guard = 1.0 / vec2(base);
    highp vec2 lo = clamp(screenMin - guard, 0.0, 1.0);
    highp vec2 hi = clamp(screenMax + guard, 0.0, 1.0);
    highp ivec2 size = base;
    // Complete chain and base-level zero are preconditions. Avoid textureQueryLevels
    // (not portable across the targeted ESSL versions).
    for (int lod = 0; lod < 32; ++lod) {
        highp ivec2 a = clamp(ivec2(floor(lo * vec2(size))), ivec2(0), size - 1);
        highp ivec2 b = clamp(ivec2(floor(hi * vec2(size))), ivec2(0), size - 1);
        if (all(lessThanEqual(b - a, ivec2(1)))) {
            highp float z = reversedZ ? 1.0 : 0.0;
            for (int y = a.y; y <= b.y; ++y) {
                for (int x = a.x; x <= b.x; ++x) {
                    highp float v = texelFetch(pyramid, ivec2(x,y), lod).r;
                    if (!ngeFinite(v) || v < 0.0 || v > 1.0) return false;
                    z = reversedZ ? min(z,v) : max(z,v);
                }
            }
            // Includes a full D16 quantization step plus FP32 comparison error.
            const highp float bias = 2.0e-5;
            return reversedZ ? nearestDepth < z - bias : nearestDepth > z + bias;
        }
        if (all(equal(size, ivec2(1)))) break;
        size = max(size / 2, ivec2(1));
    }
    return false;
}

bool angleHiZBox(highp sampler2D pyramid, highp vec3 boundsMin,
                 highp vec3 boundsMax, highp mat4 modelViewProjection, bool reversedZ)
{
    if (!ngeFinite3(boundsMin) || !ngeFinite3(boundsMax) ||
        any(greaterThan(boundsMin,boundsMax))) return false;
    highp vec2 lo = vec2(1.0); highp vec2 hi = vec2(0.0);
    highp float nearest = reversedZ ? 0.0 : 1.0;
    for (int i = 0; i < 8; ++i) {
        highp vec3 p = vec3((i & 1) != 0 ? boundsMax.x : boundsMin.x,
                            (i & 2) != 0 ? boundsMax.y : boundsMin.y,
                            (i & 4) != 0 ? boundsMax.z : boundsMin.z);
        highp vec4 c = modelViewProjection * vec4(p,1.0);
        // Bound dot-product error using absolute products, including cancellation.
        highp vec4 e = (abs(modelViewProjection[0]) * abs(p.x) +
                        abs(modelViewProjection[1]) * abs(p.y) +
                        abs(modelViewProjection[2]) * abs(p.z) +
                        abs(modelViewProjection[3])) * 2.0e-6 + 1.0e-30;
        if (!ngeFinite4(c) || !ngeFinite4(e) || c.w <= e.w ||
            abs(c.z) + e.z >= c.w - e.w) return false;
        highp vec3 ndc = c.xyz / c.w;
        highp vec3 guard = (e.xyz + abs(ndc) * e.w) / (c.w - e.w)
                           + (1.0 + abs(ndc)) * 1.0e-6;
        if (!ngeFinite3(ndc) || !ngeFinite3(guard)) return false;
        highp vec3 window = ndc * 0.5 + 0.5;
        lo = min(lo, window.xy - guard.xy);
        hi = max(hi, window.xy + guard.xy);
        nearest = reversedZ ? max(nearest, window.z + guard.z)
                            : min(nearest, window.z - guard.z);
    }
    return angleHiZScreen(pyramid,lo,hi,nearest,reversedZ);
}

bool angleHiZSphere(highp sampler2D pyramid, highp vec4 sphere,
                 highp mat4 modelViewProjection, bool reversedZ)
{
    if (!ngeFinite4(sphere) || sphere.w < 0.0) return false;
    highp vec3 r = vec3(sphere.w) + (abs(sphere.xyz) + sphere.w) * 1e-6;
    return angleHiZBox(pyramid,sphere.xyz-r,sphere.xyz+r,modelViewProjection,reversedZ);
}

)HIZ";

}  // namespace sh
#endif
