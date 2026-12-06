// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSCENEMAP_H_
#define LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSCENEMAP_H_
#include "common/SoftwareRayQuerySceneABI.h"
#include <cstdint>
#include <limits>
#include <vector>
namespace rx
{
namespace software_bvh
{
// Maps logical GLES AS bindings to five Vulkan descriptor arrays. A
// multidimensional uniform contributes ranges with the same descriptor bindings
// and distinct array offsets. Separate programs can refer to the same logical
// scene through different descriptor bindings.
class VulkanSceneMap final
{
  public:
    struct Descriptor
    {
        uint32_t firstBinding;
        uint32_t arrayElement;
    };
    void clear() { mRanges.clear(); }
    // limit comes from the GLES context. Reject ambiguous mappings and
    // overlapping descriptor bindings without imposing a hardcoded device limit.
    bool addRange(uint32_t logicalFirst, uint32_t descriptorFirst, uint32_t arrayFirst,
                  uint32_t count, uint32_t limit)
    {
        constexpr uint64_t kEnd = uint64_t{std::numeric_limits<uint32_t>::max()} + 1;
        const uint64_t logicalEnd = uint64_t{logicalFirst} + count;
        const uint64_t arrayEnd = uint64_t{arrayFirst} + count;
        if (count == 0 || logicalEnd > limit || logicalEnd > kEnd || arrayEnd > kEnd ||
            uint64_t{descriptorFirst} + angle::software_ray::kScenePartCount > kEnd)
            return false;
        for (const Range &range : mRanges)
        {
            const bool descriptorOverlap =
                uint64_t{descriptorFirst} < uint64_t{range.descriptorFirst} +
                                                angle::software_ray::kScenePartCount &&
                uint64_t{range.descriptorFirst} < uint64_t{descriptorFirst} +
                                                     angle::software_ray::kScenePartCount;
            if (!descriptorOverlap)
                continue;
            if (descriptorFirst != range.descriptorFirst)
                return false;
            if (logicalFirst == range.logicalFirst && arrayFirst == range.arrayFirst &&
                count == range.count)
                return true;
            if (uint64_t{logicalFirst} < uint64_t{range.logicalFirst} + range.count &&
                uint64_t{range.logicalFirst} < logicalEnd)
                return false;
            if (uint64_t{arrayFirst} < uint64_t{range.arrayFirst} + range.count &&
                uint64_t{range.arrayFirst} < arrayEnd)
                return false;
        }
        mRanges.push_back({logicalFirst, descriptorFirst, arrayFirst, count});
        return true;
    }
    bool resolve(uint32_t logicalBinding, uint32_t descriptorFirst, Descriptor *out) const
    {
        if (!out)
            return false;
        for (const Range &range : mRanges)
        {
            if (range.descriptorFirst == descriptorFirst && logicalBinding >= range.logicalFirst &&
                uint64_t{logicalBinding} < uint64_t{range.logicalFirst} + range.count)
            {
                *out = {range.descriptorFirst, range.arrayFirst + (logicalBinding - range.logicalFirst)};
                return true;
            }
        }
        return false;
    }
  private:
    struct Range
    {
        uint32_t logicalFirst;
        uint32_t descriptorFirst;
        uint32_t arrayFirst;
        uint32_t count;
    };
    std::vector<Range> mRanges;
};
}  // namespace software_bvh
}  // namespace rx
#endif  // LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSCENEMAP_H_
