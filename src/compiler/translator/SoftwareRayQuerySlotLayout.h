// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTLAYOUT_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTLAYOUT_H_

#include <cstddef>
#include <cstdint>
#include <limits>

namespace sh
{
// Check a statically sized query array and its addition to the existing slot
// count. This is a handle representation bound, not a GPU capability limit.
inline bool CheckedSoftwareRayQuerySlotCount(const unsigned int *sizes,
                                             size_t dimensions,
                                             uint32_t existingCount,
                                             uint32_t *countOut)
{
    if (!countOut || (dimensions && !sizes))
    {
        return false;
    }
    constexpr uint32_t kMaxHandles = std::numeric_limits<uint32_t>::max();
    uint32_t count                 = 1;
    for (size_t i = 0; i < dimensions; ++i)
    {
        if (sizes[i] == 0 || sizes[i] > kMaxHandles / count)
        {
            return false;
        }
        count *= sizes[i];
    }
    if (count > kMaxHandles - existingCount)
    {
        return false;
    }
    *countOut = count;
    return true;
}
}  // namespace sh

#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTLAYOUT_H_
