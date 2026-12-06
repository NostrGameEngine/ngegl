// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "compiler/translator/SoftwareRayQueryHandles.h"

#include "compiler/translator/IntermNode.h"
#include "compiler/translator/SoftwareRayQuerySlotLayout.h"
#include "compiler/translator/SoftwareRayQuerySlots.h"
#include "compiler/translator/StaticType.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/tree_util/IntermNode_util.h"

namespace sh
{
namespace
{
TIntermTyped *BuildHandle(TIntermTyped *expression,
                          const SoftwareRayQuerySlots &slots,
                          const SoftwareRayQueryParameterHandles &parameters)
{
    if (!expression || expression->getBasicType() != EbtRayQueryNGE)
    {
        return nullptr;
    }
    if (TIntermSymbol *symbol = expression->getAsSymbolNode())
    {
        if (const auto *slot = slots.find(symbol->variable()))
        {
            return CreateUIntNode(slot->base);
        }
        const auto parameter = parameters.find(symbol->uniqueId().get());
        if (parameter == parameters.end() || !parameter->second ||
            parameter->second->getType().getBasicType() != EbtUInt ||
            !parameter->second->getType().isScalar())
        {
            return nullptr;
        }
        return new TIntermSymbol(parameter->second);
    }
    if (TIntermBinary *binary = expression->getAsBinaryNode())
    {
        if (binary->getOp() == EOpComma)
        {
            TIntermTyped *left  = binary->getLeft()->getBasicType() == EbtRayQueryNGE
                                      ? BuildHandle(binary->getLeft(), slots, parameters)
                                      : binary->getLeft()->deepCopy();
            TIntermTyped *right = BuildHandle(binary->getRight(), slots, parameters);
            return left && right ? new TIntermBinary(EOpComma, left, right) : nullptr;
        }
        if (binary->getOp() == EOpIndexDirect || binary->getOp() == EOpIndexIndirect)
        {
            const auto &sizes = binary->getLeft()->getType().getArraySizes();
            if (sizes.empty())
            {
                return nullptr;
            }
            uint32_t stride = 0;
            if (!CheckedSoftwareRayQuerySlotCount(sizes.data(), sizes.size() - 1, 0, &stride))
            {
                return nullptr;
            }
            TIntermTyped *base  = BuildHandle(binary->getLeft(), slots, parameters);
            TIntermTyped *index = binary->getRight()->deepCopy();
            if (!base || (index->getBasicType() != EbtInt && index->getBasicType() != EbtUInt) ||
                !index->getType().isScalar())
            {
                return nullptr;
            }
            if (index->getBasicType() == EbtInt)
            {
                index = TIntermAggregate::CreateConstructor(
                    *StaticType::GetBasic<EbtUInt, EbpHigh>(), {index});
            }
            if (stride != 1)
            {
                index = new TIntermBinary(EOpMul, index, CreateUIntNode(stride));
            }
            return new TIntermBinary(EOpAdd, base, index);
        }
        return nullptr;
    }
    if (TIntermTernary *ternary = expression->getAsTernaryNode())
    {
        TIntermTyped *whenTrue  = BuildHandle(ternary->getTrueExpression(), slots, parameters);
        TIntermTyped *whenFalse = BuildHandle(ternary->getFalseExpression(), slots, parameters);
        return whenTrue && whenFalse
                   ? new TIntermTernary(ternary->getCondition()->deepCopy(), whenTrue, whenFalse)
                   : nullptr;
    }
    return nullptr;
}
}  // namespace

TIntermTyped *BuildSoftwareRayQueryHandle(TIntermTyped *expression,
                                          const SoftwareRayQuerySlots &slots,
                                          const SoftwareRayQueryParameterHandles &parameters)
{
    TIntermTyped *handle = BuildHandle(expression, slots, parameters);
    if (handle)
    {
        handle->setLine(expression->getLine());
    }
    return handle;
}
}  // namespace sh
