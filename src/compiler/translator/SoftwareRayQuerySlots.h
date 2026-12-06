// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTS_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTS_H_

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace sh
{
class TIntermBlock;
class TVariable;

// Assign invocation-private state slots to query declarations. Function
// parameters do not allocate slots: the eventual lowering passes the caller's
// slot handle, preserving aliases and changes through nested function calls.
class SoftwareRayQuerySlots final
{
  public:
    struct Slot
    {
        const TVariable *variable;
        uint32_t base;
        uint32_t count;
    };

    // Returns false for unsized arrays or if the uint32 handle space overflows.
    bool collect(TIntermBlock *root);
    const Slot *find(const TVariable &variable) const;
    const std::vector<Slot> &slots() const { return mSlots; }
    uint32_t totalCount() const { return mTotalCount; }

    // Dimension zero is the outermost GLSL subscript. The result is measured
    // in slots, not bytes; both extent and stride are validated by collect().
    bool dimension(const Slot &slot,
                   size_t outerDimension,
                   uint32_t *extent,
                   uint32_t *stride) const;

  private:
    std::vector<Slot> mSlots;
    std::unordered_map<int, size_t> mById;
    uint32_t mTotalCount = 0;
};
}  // namespace sh

#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYSLOTS_H_
