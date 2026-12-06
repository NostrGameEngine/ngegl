// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "compiler/translator/SoftwareRayQueryFunctions.h"

#include "compiler/translator/IntermNode.h"
#include "compiler/translator/StaticType.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/SymbolTable.h"
#include "compiler/translator/tree_util/IntermTraverse.h"

namespace sh
{
namespace
{
class FindQueryFunctions final : public TIntermTraverser
{
  public:
    FindQueryFunctions() : TIntermTraverser(true, false, false) {}
    void visitFunctionPrototype(TIntermFunctionPrototype *node) override
    {
        functions.push_back(node->getFunction());
    }
    std::vector<const TFunction *> functions;
};
}  // namespace

bool SoftwareRayQueryFunctions::collect(TIntermBlock *root, TSymbolTable *symbols)
{
    mFunctions.clear();
    mParameters.clear();
    mSceneParameters.clear();
    if (!root || !symbols)
        return false;
    FindQueryFunctions collector;
    root->traverse(&collector);
    for (const TFunction *function : collector.functions)
    {
        const int id = function->uniqueId().get();
        if (mFunctions.find(id) != mFunctions.end())
            continue;
        bool hasQuery = false;
        for (size_t i = 0; i < function->getParamCount(); ++i)
            hasQuery |= function->getParam(i)->getType().getBasicType() == EbtRayQueryNGE ||
                        function->getParam(i)->getType().getBasicType() == EbtAccelerationStructureNGE;
        if (!hasQuery)
            continue;
        // A fresh internal name avoids clashes with user overloads that already
        // accept uint, as well as clashes between query array dimensions.
        TFunction *replacement = new TFunction(symbols, kEmptyImmutableString,
                                                SymbolType::AngleInternal,
                                                &function->getReturnType(),
                                                function->isKnownToNotHaveSideEffects());
        for (size_t i = 0; i < function->getParamCount(); ++i)
        {
            const TVariable *parameter = function->getParam(i);
            const auto basicType = parameter->getType().getBasicType();
            if (basicType != EbtRayQueryNGE && basicType != EbtAccelerationStructureNGE)
            {
                replacement->addParameter(parameter);
                continue;
            }
            const TType *type = StaticType::Get<EbtUInt, EbpHigh, EvqParamIn, 1, 1>();
            TVariable *handle = new TVariable(symbols, kEmptyImmutableString, type,
                                               SymbolType::AngleInternal);
            auto &map = basicType == EbtRayQueryNGE ? mParameters : mSceneParameters;
            if (!map.emplace(parameter->uniqueId().get(), handle).second)
                return false;
            replacement->addParameter(handle);
        }
        if (function->isDefined()) replacement->setDefined();
        if (function->hasPrototypeDeclaration()) replacement->setHasPrototypeDeclaration();
        mFunctions.emplace(id, replacement);
    }
    return true;
}

TIntermAggregate *SoftwareRayQueryFunctions::buildCall(TIntermAggregate *call,
                                                       const SoftwareRayQuerySlots &slots) const
{
    if (!call || call->getOp() != EOpCallFunctionInAST || !call->getFunction())
        return nullptr;
    const TFunction *original = call->getFunction();
    const TFunction *target   = replacement(*original);
    const TIntermSequence &originalArgs = *call->getSequence();
    if (!target || originalArgs.size() != original->getParamCount())
        return nullptr;
    TIntermSequence arguments;
    arguments.reserve(originalArgs.size());
    for (size_t i = 0; i < originalArgs.size(); ++i)
    {
        const auto basicType = original->getParam(i)->getType().getBasicType();
        if (basicType != EbtRayQueryNGE && basicType != EbtAccelerationStructureNGE)
        {
            arguments.push_back(originalArgs[i]);
            continue;
        }
        TIntermTyped *query = originalArgs[i]->getAsTyped();
        TIntermTyped *handle = basicType == EbtRayQueryNGE
                                   ? BuildSoftwareRayQueryHandle(query, slots, mParameters)
                                   : BuildSoftwareRayQueryScene(query, mSceneParameters);
        if (!handle)
            return nullptr;
        arguments.push_back(handle);
    }
    TIntermAggregate *result = TIntermAggregate::CreateFunctionCall(*target, &arguments);
    result->setLine(call->getLine());
    return result;
}

const TFunction *SoftwareRayQueryFunctions::replacement(const TFunction &original) const
{
    auto it = mFunctions.find(original.uniqueId().get());
    return it == mFunctions.end() ? nullptr : it->second;
}
}  // namespace sh
