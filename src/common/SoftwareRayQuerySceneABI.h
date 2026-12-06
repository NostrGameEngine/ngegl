// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef COMMON_SOFTWARERAYQUERYSCENEABI_H_
#define COMMON_SOFTWARERAYQUERYSCENEABI_H_

#include <cstdint>
#include <limits>

namespace angle
{
namespace software_ray
{
// These are parts of one software scene, not hardware capability limits.
// Metal uses consecutive argument IDs per logical GLES scene binding. Vulkan
// uses one descriptor array per part and selects an element within the array.
enum class ScenePart : uint32_t
{
    World = 0,
    Nodes,
    Geometry,
    Indices,
    Metadata,
    Count,
};
constexpr uint32_t kScenePartCount = static_cast<uint32_t>(ScenePart::Count);

inline bool MetalArgumentIndex(uint32_t sceneBinding, ScenePart part, uint32_t *out)
{
    const uint32_t index = static_cast<uint32_t>(part);
    if (!out || index >= kScenePartCount ||
        sceneBinding > (std::numeric_limits<uint32_t>::max() - index) / kScenePartCount)
        return false;
    *out = sceneBinding * kScenePartCount + index;
    return true;
}
}  // namespace software_ray
}  // namespace angle
#endif  // COMMON_SOFTWARERAYQUERYSCENEABI_H_
