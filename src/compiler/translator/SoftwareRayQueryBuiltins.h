// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYBUILTINS_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYBUILTINS_H_

#include "compiler/translator/Operator_autogen.h"
#include "compiler/translator/SoftwareRayQueryHandles.h"
#include <cstdint>

namespace sh
{
class TFunction;
class TIntermBlock;
class TIntermAggregate;
class TIntermTyped;
class TSymbolTable;
class TVariable;
class SoftwareRayQuerySlots;

// Resolve an NGE ray-query AST operator to the corresponding parsed software
// helper. Returns null if the operator, helper, or its signature is invalid.
const TFunction *FindSoftwareRayQueryHelper(const TIntermBlock *library, TOperator op);
// Create one invocation-private array element per declared query slot. The
// returned variable must be declared after the library struct definitions.
TVariable *CreateSoftwareRayQueryState(TSymbolTable *symbols,
                                       const TIntermBlock *library,
                                       uint32_t count);
// Replace an opaque query operation with a call to its typed software helper.
// sceneHandle is required only for Initialize; it replaces the entire original
// acceleration-structure operand and must preserve its side effects exactly
// once. Other arguments are reused, so replace the entire original call and
// lower nested calls first. Returns null for incompatible or unsupported input.
TIntermAggregate *BuildSoftwareRayQueryBuiltinCall(
    TIntermAggregate *call,
    const TIntermBlock *library,
    const TVariable *state,
    const SoftwareRayQuerySlots &slots,
    const SoftwareRayQueryParameterHandles &parameters,
    TIntermTyped *sceneHandle);
// Validate the complete mapping before using any part of the parsed library.
bool ValidateSoftwareRayQueryHelpers(const TIntermBlock *library, const char **failedHelper);
// Remove the parser-only main and reserve the library's global symbols for
// ANGLE. Call only after parsing and validation, before inserting into a shader.
bool InternalizeSoftwareRayQueryLibrary(TIntermBlock *library);
}  // namespace sh

#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYBUILTINS_H_
