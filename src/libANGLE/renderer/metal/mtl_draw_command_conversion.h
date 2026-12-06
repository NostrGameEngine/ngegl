// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_RENDERER_METAL_MTL_DRAW_COMMAND_CONVERSION_H_
#define LIBANGLE_RENDERER_METAL_MTL_DRAW_COMMAND_CONVERSION_H_

namespace rx::mtl
{
// Fixed-size GPU command packet for array topologies without a vertex-buffer bound.
inline constexpr char kProceduralArrayDrawShader[] = R"(
#include <metal_stdlib>
using namespace metal;
kernel void main0(const device uint *source [[buffer(0)]],
                  device uint *packet [[buffer(1)]], constant uint2 &params [[buffer(2)]])
{
    const uint mode = params.x;
    // MAX_ELEMENT_INDEX is UINT_MAX-1. Only out-of-range commands are clamped.
    const uint count = min(min(source[0],0x7fffffffu), 0xffffffffu-source[2]);
    const uint width = mode >= 4u ? 3u : 2u;
    const uint primitives = mode == 1u ? count/2u : mode == 4u ? count/3u :
                            mode == 3u ? (count > 1u ? count-1u : 0u) :
                            mode == 2u ? (count > 1u ? count : 0u) :
                                         (count > 2u ? count-2u : 0u);
    // Two consecutive native instances cover each GL instance. One native
    // draw preserves primitive/instance order even when expansion exceeds UINT_MAX.
    const uint perInstance = (primitives+1u)/2u;
    packet[0] = perInstance*width;
    packet[1] = min(source[1],0x7fffffffu)*2u;
    packet[2] = 0u;
    // EXT_base_instance defines the final GLES command word.
    packet[3] = source[3];
    packet[8] = source[2];
    packet[9] = count;
    packet[10] = mode;
    packet[11] = params.y;
    packet[12] = perInstance;
    packet[13] = primitives;
    packet[14] = source[3];
}
)";
}  // namespace rx::mtl

#endif  // LIBANGLE_RENDERER_METAL_MTL_DRAW_COMMAND_CONVERSION_H_
