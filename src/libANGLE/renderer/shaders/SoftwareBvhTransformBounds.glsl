// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Preliminary padding of transformed corners for the software BVH builder.
// This is not a proof of conservative bounds for every GPU arithmetic mode.
// Do not advertise software ray query until backend precision and overflow
// behavior are covered by the production capability contract and tests.

void swAccumulateTransformedCorner(vec4 row0, vec4 row1, vec4 row2, vec3 corner,
                                   inout vec3 lower, inout vec3 upper)
{
    vec4 point = vec4(corner, 1.0);
    vec3 transformed = vec3(dot(row0, point), dot(row1, point), dot(row2, point));
    vec4 absolutePoint = abs(point);
    vec3 magnitude = vec3(dot(abs(row0), absolutePoint), dot(abs(row1), absolutePoint),
                          dot(abs(row2), absolutePoint));
    // The relative padding covers ordinary binary32 rounding in the products,
    // sums and final bound update; the floor accounts for flushed subnormals.
    vec3 error = magnitude * 0.0000019073486328125 + vec3(1.17549435e-38);
    if (any(isnan(transformed)) || any(isinf(transformed)) ||
        any(isnan(error)) || any(isinf(error)))
    {
        float infinity = uintBitsToFloat(0x7f800000u);
        lower = vec3(-infinity);
        upper = vec3(infinity);
        return;
    }
    lower = min(lower, transformed - error);
    upper = max(upper, transformed + error);
}
