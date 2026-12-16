// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_RENDERER_METAL_MTL_DRAW_COMMAND_CONVERSION_H_
#define LIBANGLE_RENDERER_METAL_MTL_DRAW_COMMAND_CONVERSION_H_

namespace rx::mtl
{
inline constexpr char kParallelIndexConversionShader[] = R"(
#include <metal_stdlib>
using namespace metal;

constant uint kWidth = 128u;

struct Stream
{
    const device uchar *bytes;
    ulong offset;
    uint begin;
    uint size;

    uint at(uint i) const thread
    {
        if (size == 0u) return begin + i;
        ulong address = offset + ulong(begin + i) * size;
        uint value = bytes[address];
        if (size >= 2u) value |= uint(bytes[address + 1u]) << 8u;
        if (size == 4u)
            value |= (uint(bytes[address + 2u]) << 16u) | (uint(bytes[address + 3u]) << 24u);
        return value;
    }
};

// Primitive counts in one run between restart markers, including loop closure.
uint primitives(uint mode, uint n)
{
    switch (mode)
    {
        case 0u: return n;
        case 1u: return n / 2u;
        case 2u: return n > 1u ? n : 0u;
        case 3u: return n > 1u ? n - 1u : 0u;
        case 4u: return n / 3u;
        default: return n > 2u ? n - 2u : 0u;
    }
}

void writeCommand(device uint *dest, const device uint *src, uint flags, uint width, uint n)
{
    dest[0] = n * width;
    dest[1] = src[1];
    dest[2] = 0u;
    dest[3] = (flags & 8u) ? 0u : src[3];
    dest[4] = (flags & 8u) ? src[3] : src[4];
}

// One output primitive per invocation. Cyclic rotations retain face winding.
// For a fan the first provoking vertex is the first rim vertex, not the pivot.
void emit(thread const Stream &src, device uint *out, uint mode, uint flags,
          uint start, uint length, uint p)
{
    const bool last = (flags & 2u) != 0u;
    if (mode == 0u)
    {
        out[0] = src.at(start + p);
        return;
    }
    if (mode <= 3u)
    {
        uint a = mode == 1u ? p * 2u : p;
        uint b = mode == 2u && a + 1u == length ? 0u : a + 1u;
        out[0] = src.at(start + (last ? b : a));
        out[1] = src.at(start + (last ? a : b));
        return;
    }
    uint i = mode == 4u ? p * 3u : p;
    bool odd = mode == 5u && (p & 1u);
    uint a = src.at(start + (mode == 6u ? 0u : i + uint(odd)));
    uint b = src.at(start + i + uint(!odd));
    uint c = src.at(start + i + 2u);
    bool rotate = (flags & 4u) && (mode == 6u || odd);
    out[0] = last ? c : rotate ? b : a;
    out[1] = last ? a : rotate ? c : b;
    out[2] = last ? b : rotate ? a : c;
}

// Associative summary of an index range: leading and trailing run lengths,
// whether the entire range is a single run, and its number of primitives.
// When joining adjacent ranges only the two touching runs need recomputation.
uint4 joinRuns(uint mode, uint4 a, uint4 b)
{
    uint n = a.w - primitives(mode, a.y) + b.w - primitives(mode, b.x);
    return uint4(a.x + a.z * b.x, b.y + b.z * a.y, a.z & b.z,
                 n + primitives(mode, a.y + b.x));
}

kernel void main0(const device uint *source [[buffer(0)]],
                  device uint *destination [[buffer(1)]],
                  const device uchar *input [[buffer(2)]],
                  constant uint *params [[buffer(3)]],
                  uint index [[thread_position_in_grid]],
                  uint lane [[thread_index_in_threadgroup]],
                  uint block [[threadgroup_position_in_grid]],
                  uint threads [[threads_per_grid]])
{
    const uint capacity = params[0], size = params[1], mode = params[2], flags = params[3];
    const uint width = mode == 0u ? 1u : mode < 4u ? 2u : 3u;
    const uint begin = source[2];
    const uint count = source[1] != 0u && begin < capacity
                           ? min(source[0], capacity - begin) : 0u;
    Stream src{input, ulong(params[4]) | (ulong(params[5]) << 32), begin, size};
    device uint *out = destination + 8;
    const uint pass = params[7];
    if (pass == 0u)
    {
        uint n = primitives(mode, count);
        if (index == 0u) writeCommand(destination, source, flags, width, n);
        for (ulong p = index; p < n; p += threads)
            emit(src, out + p * width, mode, flags, 0u, count, uint(p));
        return;
    }
    if (count == 0u)
    {
        if (pass == 3u && index == 0u) writeCommand(destination, source, flags, width, 0u);
        return;
    }

    // Only the block summaries are stored in device memory. Scan each level
    // inclusively within a group. The final pass reconstructs its incoming
    // prefix from at most one preceding sibling per level.
    const uint limit = pass == 2u ? ((count - 1u) >> params[10]) + 1u : count;
    if (block * kWidth >= limit) return;
    device uint4 *tree = reinterpret_cast<device uint4 *>(destination) + params[6];
    const uint4 empty(0u, 0u, 1u, 0u);
    const uint sentinel = size == 1u ? 0xffu : size == 2u ? 0xffffu : 0xffffffffu;
    threadgroup uint4 partial[kWidth];
    threadgroup uint4 carry;
    uint4 item = empty;
    if (index < limit)
    {
        if (pass == 2u)
            item = tree[params[8] + index];
        else
            item = src.at(index) == sentinel ? uint4(0u) : uint4(1u, 1u, 1u, uint(mode == 0u));
    }
    if (pass == 3u && lane == 0u)
    {
        uint4 before = empty;
        uint level = 0u;
        uint nodes = (capacity - 1u) / kWidth + 1u;
        for (uint b = block; b != 0u; b /= kWidth)
        {
            if (b % kWidth != 0u) before = joinRuns(mode, tree[level + b - 1u], before);
            level += nodes;
            nodes = (nodes - 1u) / kWidth + 1u;
        }
        carry = before;
    }
    partial[lane] = item;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint step = 1u; step < kWidth; step *= 2u)
    {
        uint4 prefix = partial[lane];
        if (lane >= step) prefix = joinRuns(mode, partial[lane - step], prefix);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        partial[lane] = prefix;
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (pass == 1u)
    {
        if (lane == kWidth - 1u) tree[block] = partial[lane];
        return;
    }
    if (pass == 2u)
    {
        if (index < limit) tree[params[8] + index] = partial[lane];
        if (lane == kWidth - 1u && params[9] > kWidth)
            tree[params[8] + params[9] + block] = partial[lane];
        return;
    }
    if (index >= count) return;
    uint4 prefix = joinRuns(mode, carry, partial[lane]);
    if (index == count - 1u) writeCommand(destination, source, flags, width, prefix.w);
    uint run = prefix.y;
    if (!run) return;
    uint start = index + 1u - run;
    if (mode == 2u)
    {
        if (run < 2u) return;
        emit(src, out + (prefix.w - 2u) * 2u, mode, flags, start, run, run - 2u);
        if (index + 1u == count || src.at(index + 1u) == sentinel)
            emit(src, out + (prefix.w - 1u) * 2u, mode, flags, start, run, run - 1u);
        return;
    }
    uint n = primitives(mode, run);
    if (n > primitives(mode, run - 1u))
        emit(src, out + (prefix.w - 1u) * width, mode, flags, start, run, n - 1u);
}
)";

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
