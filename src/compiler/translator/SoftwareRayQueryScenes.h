// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYSCENES_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYSCENES_H_

#include "compiler/translator/SoftwareRayQueryMetalResourceSource.h"
#include "compiler/translator/SoftwareRayQueryResourceSource.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sh
{
class TIntermTyped;
class TIntermBlock;
class TVariable;
class TInterfaceBlock;
using SoftwareRayQuerySceneParameters = std::unordered_map<int, const TVariable *>;

// Record original opaque uniforms before lowering removes their declarations.
// The backend must create resources for each entry and preserve the original
// reflected uniform. Binding values are logical GLES indices, not backend
// descriptor or argument-buffer locations.
class SoftwareRayQuerySceneBindings final
{
  public:
    struct Binding
    {
        const TVariable *variable;
        uint32_t first;
        uint32_t count;
    };
    // Reject invalid or unsized ranges against the actual context limit. The
    // linker handles overlap between active uniforms across shader stages.
    bool collect(TIntermBlock *root, uint32_t bindingLimit);
    // Match the active uniforms retained by frontend reflection, even when
    // inactive interface declarations remain in the AST.
    bool retainActiveUniforms(const std::vector<std::string> &activeNames);
    // Keep a non-overlapping helper resource plan if this shader declares
    // overlapping active scenes. Reflection must remain unchanged: the
    // program linker rejects such overlaps before an executable is created.
    void removeOverlapsForLinkValidation();
    const Binding *find(const TVariable &variable) const;
    // Map a logical GLES binding to the original uniform and its flattened
    // array element. Reject gaps, ambiguous overlaps and null outputs. Outputs
    // are unchanged on failure. Resource generation must still map the result
    // to the backend's physical slots after link.
    bool resolve(uint32_t logicalBinding, const Binding **bindingOut,
                 uint32_t *elementOut) const;
    const std::vector<Binding> &bindings() const { return mBindings; }
    // Generate resources for the collected uniforms in binding order. Each
    // allocation corresponds to the same element of bindings(), not its
    // sorted order. The caller supplies non-conflicting physical slots.
    bool makeResourceSource(
        const std::vector<std::array<uint32_t, angle::software_ray::kScenePartCount>> &allocations,
        uint32_t sceneLimit, std::string *out) const;
    struct ResourceMapping
    {
        // Per-compilation symbol IDs, not pointers into the temporary AST pool.
        int uniformId;
        int resourceId;
        int blockId;
        uint32_t first;
        uint32_t count;
        angle::software_ray::ScenePart part;
        uint32_t temporaryBinding;
        // Assigned by the SPIR-V translator only when the block is emitted.
        uint32_t spirvId = 0;
    };
    // Associate each original opaque uniform with each generated block by its
    // AST identity. Temporary parser bindings are not linked backend slots.
    // Outputs stay unchanged if the generated tree does not match the plan.
    bool collectResourceMappings(const TIntermBlock *library,
                                 std::vector<ResourceMapping> *out) const;
    // Argument IDs use the shared Metal scene ABI; no GLES SSBO slots are consumed.
    bool makeMetalResourceSource(uint32_t sceneLimit, std::string *out) const;

  private:
    std::vector<Binding> mBindings;
    std::unordered_map<int, size_t> mById;
};

// Convert an acceleration-structure expression to its GLES binding index.
// Array indices and comma operands are evaluated once. The expression must
// replace, rather than accompany, the original opaque operand. The index is a
// logical scene identifier; each backend must map it to its own descriptors.
// Function parameters must be supplied as scalar uint binding handles.
TIntermTyped *BuildSoftwareRayQueryScene(TIntermTyped *expression,
                                         const SoftwareRayQuerySceneParameters &parameters);
}  // namespace sh
#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYSCENES_H_
