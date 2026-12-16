// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef COMPILER_TRANSLATOR_HIERARCHICALDEPTH_H_
#define COMPILER_TRANSLATOR_HIERARCHICALDEPTH_H_

#include "compiler/translator/HierarchicalDepthSource.h"
#include "compiler/translator/tree_util/IntermTraverse.h"

namespace sh
{
// Lower after overload resolution. No preprocessor substitution in application code.
class LowerHiZ final : public TIntermTraverser
{
  public:
    LowerHiZ() : TIntermTraverser(true, false, false) {}

    bool run(TCompiler *compiler, TIntermBlock *root, TIntermBlock *helpers)
    {
        if (helpers)
        {
            for (auto *node : *helpers->getSequence())
            {
                if (auto *definition = node->getAsFunctionDefinition())
                {
                    const TFunction *fn = definition->getFunction();
                    if (fn->name() == "angleHiZScreen")
                    {
                        mScreen = fn;
                    }
                    if (fn->name() == "angleHiZBox")
                    {
                        mBox = fn;
                    }
                    if (fn->name() == "angleHiZSphere")
                    {
                        mSphere = fn;
                    }
                }
            }
        }
        root->traverse(this);
        if (!mUsed)
        {
            return true;
        }
        if (!mScreen || !mBox || !mSphere)
        {
            return false;
        }
        auto *sequence = root->getSequence();
        sequence->insert(sequence->begin(), helpers->getSequence()->begin(),
                         helpers->getSequence()->end());
        return updateTree(compiler, root);
    }

  private:
    bool visitAggregate(Visit, TIntermAggregate *node) override
    {
        if (node->getOp() != EOpHiZQueryNGE)
        {
            return true;
        }
        mUsed = true;
        const TFunction *fn =
            node->getSequence()->size() == 4
                ? mSphere
                : (node->getSequence()->at(1)->getAsTyped()->getType().getNominalSize() == 2
                       ? mScreen
                       : mBox);
        if (!fn)
        {
            return false;
        }
        auto *call = TIntermAggregate::CreateFunctionCall(*fn, node->getSequence());
        call->setLine(node->getLine());
        queueReplacement(call, OriginalNode::IS_DROPPED);
        return false;
    }

    bool mUsed               = false;
    const TFunction *mScreen = nullptr;
    const TFunction *mBox    = nullptr;
    const TFunction *mSphere = nullptr;
};
}  // namespace sh
#endif
