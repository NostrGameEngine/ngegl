// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYHANDLES_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYHANDLES_H_

#include <unordered_map>

namespace sh
{
class TIntermTyped;
class TVariable;
class SoftwareRayQuerySlots;

// Maps original opaque query parameter IDs to scalar uint handle parameters.
using SoftwareRayQueryParameterHandles = std::unordered_map<int, const TVariable *>;

// Construct a uint handle expression for an opaque query or query-array
// expression. Index and comma-expression side effects occur exactly once.
// Original non-query subexpressions are copied, so callers must replace the
// whole original query expression rather than evaluate both trees.
// Returns nullptr for an unsupported form or unrepresentable array stride.
TIntermTyped *BuildSoftwareRayQueryHandle(TIntermTyped *expression,
                                          const SoftwareRayQuerySlots &slots,
                                          const SoftwareRayQueryParameterHandles &parameters);
}  // namespace sh

#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYHANDLES_H_
