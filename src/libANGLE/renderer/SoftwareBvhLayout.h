// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Shared allocation and dispatch planning for the software ray-query BVH.
// Backends must supply their effective limits; this file does not advertise
// the extension or imply that a complete software backend is available.

#ifndef LIBANGLE_RENDERER_SOFTWAREBVHLAYOUT_H_
#define LIBANGLE_RENDERER_SOFTWAREBVHLAYOUT_H_

#include <cstddef>
#include <cstdint>
#include <limits>

namespace rx
{
namespace software_bvh
{
// std430: two vec4 values. Leaves are stored after all internal nodes.
// For leaves, minimum[3] is an exact float tag: 0.0 nonopaque triangle,
// 1.0 nonopaque AABB, 2.0 opaque triangle or 3.0 opaque AABB.
// Negative leaf tags signal build errors. Internal minimum[3] propagates the
// most negative child status; zero means no descendant reported an error.
// Maximum[3] is reserved. The root must be checked before publishing a build.
struct alignas(16) BoundsNode
{
    float minimum[4];
    float maximum[4];
};
static_assert(sizeof(BoundsNode) == 32, "Software BVH node must match the shader layout");
static_assert(alignof(BoundsNode) == 16, "Software BVH node alignment must match std430");
constexpr size_t kRootStatusOffset = offsetof(BoundsNode, minimum) + 3 * sizeof(float);
// Nine vectors for each instance record and three for its optional inverse exponents.
constexpr size_t kWorldBytesPerInstance = 12 * 4 * sizeof(uint32_t);

struct Limits
{
    uint64_t maxStorageBlockBytes;
    uint64_t maxAllocationBytes;
    uint32_t maxWorkGroupSizeX;
    uint32_t maxWorkGroupInvocations;
    uint32_t maxWorkGroupCountX;
};

struct Dispatch
{
    uint32_t firstInvocation;
    uint32_t invocationCount;
    uint32_t groupCountX;
};

struct Layout
{
    uint32_t primitiveCount;
    uint32_t leafCount;
    uint32_t nodeCount;
    uint32_t leafBase;
    uint64_t boundsBytes;
    uint32_t workGroupSize;
    uint32_t maxWorkGroupCountX;

    // Partition any leaf or level pass into device-sized dispatches. Shaders
    // must first check gl_GlobalInvocationID.x < invocationCount, then add
    // firstInvocation; the final workgroup can contain extra invocations.
    bool getDispatch(uint32_t passSize, uint32_t firstInvocation, Dispatch *out) const
    {
        if (!out || !workGroupSize || !maxWorkGroupCountX || passSize > leafCount ||
            firstInvocation >= passSize)
        {
            return false;
        }
        const uint64_t capacity = uint64_t(workGroupSize) * maxWorkGroupCountX;
        const uint64_t remaining = uint64_t(passSize) - firstInvocation;
        const uint64_t count = remaining < capacity ? remaining : capacity;
        const uint64_t groups = (count + workGroupSize - 1) / workGroupSize;
        *out = {firstInvocation, static_cast<uint32_t>(count), static_cast<uint32_t>(groups)};
        return true;
    }
};

// 2*leafCount-2 must fit int32_t: traversal uses a signed sentinel -1 and
// computes parent/child heap indices in signed arithmetic. No allocation or
// output mutation occurs on failure. Empty trees have no nodes or dispatches.
inline bool MakeLayout(uint32_t primitiveCount,
                       uint32_t workGroupSize,
                       const Limits &limits,
                       Layout *out)
{
    if (!out || !workGroupSize || workGroupSize > limits.maxWorkGroupSizeX ||
        workGroupSize > limits.maxWorkGroupInvocations || !limits.maxWorkGroupCountX)
    {
        return false;
    }
    constexpr uint32_t kMaxLeafCount = uint32_t{1} << 30;
    if (primitiveCount > kMaxLeafCount)
    {
        return false;
    }
    uint32_t leaves = primitiveCount ? 1 : 0;
    while (leaves < primitiveCount)
    {
        leaves *= 2;
    }
    const uint64_t nodes = leaves ? uint64_t(leaves) * 2 - 1 : 0;
    const uint64_t bytes = nodes * sizeof(BoundsNode);
    if (bytes > limits.maxStorageBlockBytes || bytes > limits.maxAllocationBytes ||
        bytes > static_cast<uint64_t>(std::numeric_limits<intptr_t>::max()))
    {
        return false;
    }
    *out = {primitiveCount, leaves, static_cast<uint32_t>(nodes), leaves ? leaves - 1 : 0,
            bytes, workGroupSize, limits.maxWorkGroupCountX};
    return true;
}
}  // namespace software_bvh
}  // namespace rx
#endif  // LIBANGLE_RENDERER_SOFTWAREBVHLAYOUT_H_
