// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYLOWERING_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYLOWERING_H_

namespace sh
{
class TCompiler;
class TIntermBlock;
class TSymbolTable;
class TVariable;
class SoftwareRayQueryFunctions;
class SoftwareRayQuerySlots;

// Normalize the combined user and helper tree before lowering. The helper
// parser may leave empty or multi-declarator nodes after the regular frontend
// normalization has run. Backend passes require both forms to be normalized.
// On failure the caller must discard the modified tree.
bool PrepareSoftwareRayQueryUserTree(TCompiler *compiler,
                                     TIntermBlock *root,
                                     TSymbolTable *symbols,
                                     bool separateCompoundStructDeclarations);

// Rewrite a user tree after the caller has inserted the software library,
// state declaration and correctly mapped backend resources. Reflection must
// already be collected from the original opaque uniforms. Query/scene handles
// must be planned from the unmodified user tree. Nested operations are lowered
// before their parents. On failure the caller must discard the modified tree.
// This pass does not create or validate backend resources and must not be used
// as evidence that the public software extension can be exposed.
bool RewriteSoftwareRayQueryUserTree(TCompiler *compiler,
                                     TIntermBlock *root,
                                     TSymbolTable *symbols,
                                     const TIntermBlock *library,
                                     const TVariable *state,
                                     const SoftwareRayQuerySlots &slots,
                                     const SoftwareRayQueryFunctions &functions);
}  // namespace sh
#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYLOWERING_H_
