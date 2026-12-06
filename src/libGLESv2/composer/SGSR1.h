// Adapted from Snapdragon GSR1, revision d926f074bcb9d714e179f1ce0fcb9ee2eeb5074e.
// Copyright (c) 2023, 2025 Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause. See SGSR1.LICENSE in this directory.
// Shared reconstruction kernel with guarded divisions and configurable sharpness.

#ifndef LIBGLESV2_COMPOSER_SGSR1_H_
#define LIBGLESV2_COMPOSER_SGSR1_H_

namespace egl::composer
{
inline constexpr char kSgsr1Kernel[] = R"GLSL(
float ngeSgsr1Luma(vec3 color) {
    return dot(color, vec3(0.25, 0.5, 0.25));
}

vec2 ngeSgsr1Weight(vec2 offset, float c, float deviation) {
    float x = dot(offset, offset) * 0.55 + clamp(abs(c) * deviation, 0.0, 1.0);
    float a = x - 4.0;
    float w = (x * a - a) * a * a;
    return vec2(w, w * c);
}

float ngeSgsr1Delta(vec2 f, vec4 left, vec4 right, vec4 vertical, float center, float sharpness) {
    float mean = (left.y + left.z + right.x + right.w) * 0.25;
    left -= mean;
    right -= mean;
    vertical -= mean;
    float deviation = 2.181818 / max(dot(abs(left) + abs(right) + abs(vertical), vec4(1.0)), 0.0001);
    vec2 sum = ngeSgsr1Weight(f + vec2(0, 1), vertical.x, deviation);
    sum += ngeSgsr1Weight(f + vec2(-1, 1), vertical.y, deviation);
    sum += ngeSgsr1Weight(f + vec2(-1, -2), vertical.z, deviation);
    sum += ngeSgsr1Weight(f + vec2(0, -2), vertical.w, deviation);
    sum += ngeSgsr1Weight(f + vec2(1, -1), left.x, deviation);
    sum += ngeSgsr1Weight(f + vec2(0, -1), left.y, deviation);
    sum += ngeSgsr1Weight(f, left.z, deviation);
    sum += ngeSgsr1Weight(f + vec2(1, 0), left.w, deviation);
    sum += ngeSgsr1Weight(f + vec2(-1, -1), right.x, deviation);
    sum += ngeSgsr1Weight(f + vec2(-2, -1), right.y, deviation);
    sum += ngeSgsr1Weight(f + vec2(-2, 0), right.z, deviation);
    sum += ngeSgsr1Weight(f + vec2(-1, 0), right.w, deviation);
    float low = min(min(left.y, left.z), min(right.x, right.w));
    float high = max(max(left.y, left.z), max(right.x, right.w));
    float resolved = abs(sum.x) > 0.0001 ? sum.y / sum.x : center - mean;
    return clamp(clamp(sharpness * resolved, low, high) - (center - mean), -23.0 / 255.0, 23.0 / 255.0);
}
)GLSL";
}  // namespace egl::composer

#endif  // LIBGLESV2_COMPOSER_SGSR1_H_
