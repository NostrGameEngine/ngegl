// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#include "compiler/translator/SoftwareRayQueryLowering.h"

#include "compiler/translator/Compiler.h"
#include "compiler/translator/IntermNode.h"
#include "compiler/translator/SoftwareRayQueryBuiltins.h"
#include "compiler/translator/SoftwareRayQueryFunctions.h"
#include "compiler/translator/SoftwareRayQueryScenes.h"
#include "compiler/translator/SoftwareRayQuerySlots.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/tree_ops/PruneNoOps.h"
#include "compiler/translator/tree_ops/SeparateDeclarations.h"
#include "compiler/translator/tree_util/IntermTraverse.h"

namespace sh
{
namespace
{
bool IsOpaqueQueryType(TBasicType type)
{
    return type == EbtRayQueryNGE || type == EbtAccelerationStructureNGE;
}

class RemainingOpaque final : public TIntermTraverser
{
  public:
    RemainingOpaque() : TIntermTraverser(true, false, false) {}
    void visitSymbol(TIntermSymbol *node) override { found |= IsOpaqueQueryType(node->getBasicType()); }
    void visitFunctionPrototype(TIntermFunctionPrototype *node) override
    {
        const TFunction *function = node->getFunction();
        found |= IsOpaqueQueryType(function->getReturnType().getBasicType());
        for (size_t i = 0; i < function->getParamCount(); ++i)
            found |= IsOpaqueQueryType(function->getParam(i)->getType().getBasicType());
    }
    bool found = false;
};

class Rewrite final : public TIntermTraverser
{
  public:
    Rewrite(TSymbolTable *symbols, const TIntermBlock *library, const TVariable *state,
            const SoftwareRayQuerySlots &slots, const SoftwareRayQueryFunctions &functions)
        : TIntermTraverser(true, false, true, symbols), mLibrary(library), mState(state),
          mSlots(slots), mFunctions(functions)
    {}

    bool visitDeclaration(Visit visit, TIntermDeclaration *node) override
    {
        if (visit != PreVisit || node->getSequence()->empty())
            return true;
        bool anyOpaque = false;
        bool allOpaque = true;
        for (TIntermNode *declarator : *node->getSequence())
        {
            TIntermSymbol *symbol = declarator->getAsSymbolNode();
            // These opaque types do not permit initialization or copying.
            const bool opaque = symbol && IsOpaqueQueryType(symbol->getBasicType());
            anyOpaque |= opaque;
            allOpaque &= opaque;
        }
        if (!anyOpaque)
            return true;
        if (!allOpaque)
        {
            mFailed = true;
            return false;
        }
        TIntermNode *parent = getParentNode();
        if (TIntermBlock *block = parent ? parent->getAsBlock() : nullptr)
            mMultiReplacements.emplace_back(block, node, TIntermSequence{});
        else if (parent && parent->getAsLoopNode())
            queueReplacement(nullptr, OriginalNode::IS_DROPPED);
        else
            mFailed = true;
        return false;
    }

    void visitFunctionPrototype(TIntermFunctionPrototype *node) override
    {
        const TFunction *function = mFunctions.replacement(*node->getFunction());
        if (!function)
            return;
        auto *replacement = new TIntermFunctionPrototype(function);
        replacement->setLine(node->getLine());
        if (!getParentNode() || !getParentNode()->replaceChildNode(node, replacement))
            mFailed = true;
    }

    bool visitAggregate(Visit visit, TIntermAggregate *node) override
    {
        if (visit != PostVisit)
            return true;
        TIntermTyped *replacement = nullptr;
        const TOperator op = node->getOp();
        if (op >= EOpRayQueryInitializeEXT && op <= EOpRayQueryGetIntersectionCandidateAABBOpaqueEXT)
        {
            TIntermTyped *scene = nullptr;
            if (op == EOpRayQueryInitializeEXT)
            {
                if (node->getSequence()->size() < 2)
                {
                    mFailed = true;
                    return true;
                }
                scene = BuildSoftwareRayQueryScene((*node->getSequence())[1]->getAsTyped(),
                                                   mFunctions.sceneParameters());
                if (!scene)
                {
                    mFailed = true;
                    return true;
                }
            }
            replacement = BuildSoftwareRayQueryBuiltinCall(node, mLibrary, mState, mSlots,
                                                            mFunctions.parameters(), scene);
        }
        else if (node->getFunction() && mFunctions.replacement(*node->getFunction()))
        {
            replacement = mFunctions.buildCall(node, mSlots);
        }
        else
        {
            return true;
        }
        if (!replacement || !getParentNode() || !getParentNode()->replaceChildNode(node, replacement))
            mFailed = true;
        return true;
    }

    bool run(TCompiler *compiler, TIntermBlock *root)
    {
        root->traverse(this);
        if (mFailed || !updateTree(compiler, root))
            return false;
        RemainingOpaque remaining;
        root->traverse(&remaining);
        return !remaining.found;
    }

  private:
    const TIntermBlock *mLibrary;
    const TVariable *mState;
    const SoftwareRayQuerySlots &mSlots;
    const SoftwareRayQueryFunctions &mFunctions;
    bool mFailed = false;
};
}  // namespace

bool PrepareSoftwareRayQueryUserTree(TCompiler *compiler, TIntermBlock *root,
                                     TSymbolTable *symbols,
                                     bool separateCompoundStructDeclarations)
{
    if (!compiler || !root || !symbols)
        return false;
    // The first pass must tolerate empty declarations, which can be present in
    // the injected library. PruneNoOps then removes them before the optional
    // compound-struct separation used by Metal.
    return SeparateDeclarations(*compiler, *root, false) &&
           PruneNoOps(compiler, root, symbols) &&
           SeparateDeclarations(*compiler, *root, separateCompoundStructDeclarations);
}

bool RewriteSoftwareRayQueryUserTree(TCompiler *compiler, TIntermBlock *root, TSymbolTable *symbols,
                                     const TIntermBlock *library, const TVariable *state,
                                     const SoftwareRayQuerySlots &slots,
                                     const SoftwareRayQueryFunctions &functions)
{
    if (!compiler || !root || !symbols || !library || !state)
        return false;
    return Rewrite(symbols, library, state, slots, functions).run(compiler, root);
}
}  // namespace sh
