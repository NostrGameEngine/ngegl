// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMMON_METAL_SHADER_BINDINGS_H_
#define COMMON_METAL_SHADER_BINDINGS_H_

#include <cstdint>

namespace angle
{
namespace metal
{
// Metal's documented buffer-argument table has 31 entries per function on all
// GPU families accepted by the opt-in GLES 3.1 profile. This is an API/family
// limit, not an MTLDevice property.
constexpr uint32_t kBufferArgumentCount = 31;
// The ray-query argument buffer is shared by the native and software paths.
constexpr uint32_t kRayQueryArgumentBufferBinding = 18;
// Graphics uses this slot for array draw commands. Compute has no vertex
// input, so it can use the same slot for a uniform buffer.
constexpr uint32_t kComputeUniformBufferExtraBinding = 25;
// Slots preceding this index belong to ANGLE's vertex and internal resources.
constexpr uint32_t kGraphicsStorageFirstBinding = 26;
// The final table entry is reserved for a graphics atomic-counter buffer.
constexpr uint32_t kGraphicsStorageEndBinding = kBufferArgumentCount - 1;
constexpr uint32_t kGraphicsStorageBindingCount =
    kGraphicsStorageEndBinding - kGraphicsStorageFirstBinding;
// The driver uniform buffer uses a 16-byte-aligned array indexed by Metal slot.
constexpr uint32_t kGraphicsStorageSizeSlots = (kBufferArgumentCount + 3) / 4 * 4;
// Byte offset of storageBufferSizes in the graphics driver-uniform ABI.
constexpr uint32_t kGraphicsStorageSizeOffsetBytes = 64;
// Image slot reflection retains the GLSL access qualifiers in its high bits.
constexpr uint32_t kReadOnlyImageBindingBit = uint32_t{1} << 31;
constexpr uint32_t kReadWriteImageBindingBit = uint32_t{1} << 30;
constexpr uint32_t kImageBindingFlags = kReadOnlyImageBindingBit | kReadWriteImageBindingBit;
// The GLES 3.1 profile uses four image slots.  The additional arguments are
// inside the 128-entry table guaranteed for its Apple GPU family gate.
constexpr uint32_t kAliasImageSlot = 24;
constexpr uint32_t kAliasVolumeSlot = 28;
constexpr uint32_t kImageTextureArgumentCount = 32;
}  // namespace metal
}  // namespace angle

#endif  // COMMON_METAL_SHADER_BINDINGS_H_
