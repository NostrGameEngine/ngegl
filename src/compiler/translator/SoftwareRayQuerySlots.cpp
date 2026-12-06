// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "compiler/translator/SoftwareRayQuerySlots.h"

#include "compiler/translator/SoftwareRayQuerySlotLayout.h"

#include "compiler/translator/IntermNode.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/tree_util/IntermTraverse.h"

namespace sh
{
namespace
{
class FindQueryDeclarations final : public TIntermTraverser
{
  public:
    FindQueryDeclarations() : TIntermTraverser(true, false, false) {}

    bool visitDeclaration(Visit, TIntermDeclaration *declaration) override
    {
        for (TIntermNode *declarator : *declaration->getSequence())
        {
            TIntermSymbol *symbol = declarator->getAsSymbolNode();
            if (!symbol)
            {
                TIntermBinary *initializer = declarator->getAsBinaryNode();
                symbol = initializer ? initializer->getLeft()->getAsSymbolNode() : nullptr;
            }
            if (symbol && symbol->getBasicType() == EbtRayQueryNGE)
            {
                variables.push_back(&symbol->variable());
            }
        }
        return true;
    }

    std::vector<const TVariable *> variables;
};
}  // namespace

bool SoftwareRayQuerySlots::collect(TIntermBlock *root)
{
    mSlots.clear();
    mById.clear();
    mTotalCount = 0;
    if (!root)
    {
        return false;
    }
    FindQueryDeclarations collector;
    root->traverse(&collector);
    for (const TVariable *variable : collector.variables)
    {
        const int id = variable->uniqueId().get();
        if (mById.find(id) != mById.end())
        {
            continue;
        }
        const auto &sizes = variable->getType().getArraySizes();
        uint32_t count    = 0;
        if (!CheckedSoftwareRayQuerySlotCount(sizes.data(), sizes.size(), mTotalCount, &count))
        {
            return false;
        }
        mById.emplace(id, mSlots.size());
        mSlots.push_back({variable, mTotalCount, count});
        mTotalCount += count;
    }
    return true;
}

const SoftwareRayQuerySlots::Slot *SoftwareRayQuerySlots::find(const TVariable &variable) const
{
    auto found = mById.find(variable.uniqueId().get());
    return found == mById.end() ? nullptr : &mSlots[found->second];
}

bool SoftwareRayQuerySlots::dimension(const Slot &slot,
                                      size_t outerDimension,
                                      uint32_t *extent,
                                      uint32_t *stride) const
{
    const auto &sizes = slot.variable->getType().getArraySizes();
    if (outerDimension >= sizes.size() || !extent || !stride)
    {
        return false;
    }
    const size_t innerDimensions = sizes.size() - 1 - outerDimension;
    uint32_t result              = 1;
    for (size_t i = 0; i < innerDimensions; ++i)
    {
        result *= sizes[i];  // The full product was checked during collection.
    }
    *extent = sizes[innerDimensions];
    *stride = result;
    return true;
}
}  // namespace sh
