// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_MSL_STORAGEBUFFER_H_
#define COMPILER_TRANSLATOR_MSL_STORAGEBUFFER_H_

#include "common/metal_shader_bindings.h"
#include "common/SoftwareRayQuerySceneABI.h"
#include "compiler/translator/IntermNode.h"
#include "compiler/translator/msl/Layout.h"

namespace sh
{
class SymbolEnv;
class TCompiler;
class DriverUniformMetal;

// Compute reserves slots 0..7 for storage, 19/17 for default/driver uniforms,
// and 24 for the UBO argument buffer. GL binding points are resolved at link time.
constexpr size_t kMetalComputeStorageBuffers = 8;
constexpr size_t kMetalGraphicsStorageBufferStart = angle::metal::kGraphicsStorageFirstBinding;
constexpr size_t kMetalGraphicsStorageBuffers = angle::metal::kGraphicsStorageBindingCount;
constexpr size_t kMetalGraphicsStorageSizeSlots = angle::metal::kGraphicsStorageSizeSlots;
// Compute does not use vertex attributes or transform feedback. Keep the driver
// and default uniform slots fixed so program stages retain their existing ABI.
constexpr size_t kMetalComputeUniformBuffers                            = 12;
constexpr size_t kMetalComputeUniformSlots[kMetalComputeUniformBuffers] = {
    8, 9, 10, 11, 12, 13, 14, 15, 16, angle::metal::kComputeUniformBufferExtraBinding, 20, 21};
constexpr bool ComputeUniformSlotsAreValid()
{
    for (size_t i = 0; i < kMetalComputeUniformBuffers; ++i)
    {
        if (kMetalComputeUniformSlots[i] >= angle::metal::kBufferArgumentCount ||
            kMetalComputeUniformSlots[i] == angle::metal::kRayQueryArgumentBufferBinding)
            return false;
        for (size_t j = 0; j < i; ++j)
            if (kMetalComputeUniformSlots[i] == kMetalComputeUniformSlots[j])
                return false;
    }
    return true;
}
static_assert(ComputeUniformSlotsAreValid(), "Compute UBO slots must be unique and avoid ray queries");

enum class StorageBufferKind
{
    Storage,
    Uniform,
    AtomicCounter
};

struct StorageBufferInfo
{
    size_t index;
    TLayoutBlockStorage storage;
    TLayoutMatrixPacking packing;
    bool readonly;
    std::string blockName;
    StorageBufferKind kind = StorageBufferKind::Storage;
    size_t descriptorCount = 1;
    bool descriptorArray   = false;
    size_t uniformIndex    = 0;
    // Private ray-query resources are fields in the scene argument buffer,
    // rather than ordinary stage buffer arguments.
    bool softwareScene     = false;
    bool sceneMetadata     = false;
};

inline size_t StorageBufferSlot(const StorageBufferInfo &info, size_t element)
{
    return info.softwareScene
               ? info.index + element * angle::software_ray::kScenePartCount
           : info.kind == StorageBufferKind::Uniform
               ? kMetalComputeUniformSlots[info.uniformIndex + element]
               : info.index + element;
}

struct StorageBufferAccess
{
    const StorageBufferInfo *buffer = nullptr;
    TIntermTyped *base              = nullptr;
    TIntermTyped *descriptorElement = nullptr;
    size_t offset                   = 0;
    std::vector<std::pair<TIntermTyped *, size_t>> indices;
    TLayoutBlockStorage storage  = EbsStd430;
    TLayoutMatrixPacking packing = EmpColumnMajor;
    // A row-major matrix column is not contiguous, unlike a GLSL vector.
    size_t componentStride = 4;
};

bool WrapStorageOutArguments(TCompiler &compiler, TIntermBlock &root, SymbolEnv &env);

bool LowerStorageArrayLength(TCompiler &compiler,
                             TIntermBlock &root,
                             SymbolEnv &env,
                             DriverUniformMetal &uniforms);

Layout StorageBufferLayout(const TType &type,
                           TLayoutBlockStorage storage,
                           TLayoutMatrixPacking packing);
size_t StorageBufferFieldOffset(const TFieldList &fields,
                                size_t index,
                                TLayoutBlockStorage storage,
                                TLayoutMatrixPacking packing);
size_t StorageBufferArrayStride(const TType &type,
                                TLayoutBlockStorage storage,
                                TLayoutMatrixPacking packing);
bool GetStorageBufferAccess(TIntermTyped *node, const SymbolEnv &env, StorageBufferAccess *access);
}  // namespace sh
#endif
