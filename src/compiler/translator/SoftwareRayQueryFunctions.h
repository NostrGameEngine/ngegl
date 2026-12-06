// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYFUNCTIONS_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYFUNCTIONS_H_

#include "compiler/translator/SoftwareRayQueryHandles.h"
#include "compiler/translator/SoftwareRayQueryScenes.h"
#include <unordered_map>

namespace sh
{
class TFunction;
class TIntermBlock;
class TIntermAggregate;
class SoftwareRayQuerySlots;
class TSymbolTable;

// Plans unique internal signatures for functions with opaque query parameters.
// Query arrays and scalar queries both pass their base handle by value; the
// original array type still determines subscript strides in the function body.
class SoftwareRayQueryFunctions final
{
  public:
    bool collect(TIntermBlock *root, TSymbolTable *symbols);
    const TFunction *replacement(const TFunction &original) const;
    // Build a call to a planned replacement, turning each query argument into
    // its caller-owned slot handle. Non-query argument nodes are reused: the
    // caller must replace the entire original call and evaluate it only once.
    // Lower nested calls first; unsupported expressions fail closed.
    TIntermAggregate *buildCall(TIntermAggregate *call,
                                const SoftwareRayQuerySlots &slots) const;
    const SoftwareRayQueryParameterHandles &parameters() const { return mParameters; }
    const SoftwareRayQuerySceneParameters &sceneParameters() const { return mSceneParameters; }
    size_t count() const { return mFunctions.size(); }

  private:
    std::unordered_map<int, const TFunction *> mFunctions;
    SoftwareRayQueryParameterHandles mParameters;
    SoftwareRayQuerySceneParameters mSceneParameters;
};
}  // namespace sh
#endif
