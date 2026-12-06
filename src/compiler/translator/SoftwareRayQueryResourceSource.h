// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYRESOURCESOURCE_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYRESOURCESOURCE_H_

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "common/SoftwareRayQuerySceneABI.h"

namespace sh
{
// One original AS uniform, flattened in the same order as its logical GLES
// binding range. Bindings are supplied by the caller after reserving backend
// resources; they must not overlap application resources. Each part occupies
// count consecutive storage-buffer bindings in this intermediate GLSL form.
struct SoftwareRayQueryResourceRange
{
    uint32_t first;
    uint32_t count;
    std::array<uint32_t, angle::software_ray::kScenePartCount> partBindings;
};

// Generate explicit constant-index accesses for every logical scene. This
// avoids requiring Vulkan descriptor indexing for dynamically uniform GLES
// array indices. The caller must still connect the declared resources to the
// actual linked program's descriptor/argument-buffer allocations. Names are
// keyed by logical range, so the same declaration has a stable name per stage.
// On invalid ranges, overlapping slots, or overflow, do not modify *out.
inline bool BuildSoftwareRayQueryResourceSource(
    std::vector<SoftwareRayQueryResourceRange> ranges, uint32_t sceneLimit, std::string *out)
{
    if (!out)
        return false;
    std::sort(ranges.begin(), ranges.end(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    });
    std::vector<std::pair<uint64_t, uint64_t>> slots;
    uint64_t previousEnd = 0;
    for (const auto &range : ranges)
    {
        const uint64_t end = uint64_t{range.first} + range.count;
        if (!range.count || end > sceneLimit || uint64_t{range.first} < previousEnd)
            return false;
        previousEnd = end;
        for (uint32_t binding : range.partBindings)
        {
            const uint64_t bindingEnd = uint64_t{binding} + range.count;
            if (bindingEnd > uint64_t{std::numeric_limits<uint32_t>::max()} + 1)
                return false;
            for (const auto &slot : slots)
                if (binding < slot.second && slot.first < bindingEnd)
                    return false;
            slots.emplace_back(binding, bindingEnd);
        }
    }
    constexpr const char *names[] = {"World", "Nodes", "Geometry", "Indices", "Metadata"};
    static_assert(sizeof(names) / sizeof(names[0]) == angle::software_ray::kScenePartCount);
    std::ostringstream source;
    source << "struct Node { vec4 lo; vec4 hi; };\n";
    for (const auto &range : ranges)
        for (uint32_t part = 0; part < angle::software_ray::kScenePartCount; ++part)
        {
            const bool vector = part == 0 || part == 1 || part == 4;
            source << "layout(std430,binding=" << range.partBindings[part]
                   << ") readonly buffer SwScene" << range.first << names[part]
                   << "Block { " << (vector ? "uvec4" : "uint")
                   << (part == 4 ? " value; } " : " words[]; } ")
                   << "swScene" << range.first << names[part] << "[" << range.count << "];\n";
        }
    for (uint32_t part = 0; part < angle::software_ray::kScenePartCount; ++part)
    {
        const bool vector = part == 0 || part == 1 || part == 4;
        source << (vector ? "uvec4" : "uint") << " swSceneLoad" << names[part]
               << "(uint scene,uint index) {\n";
        for (const auto &range : ranges)
            for (uint32_t i = 0; i < range.count; ++i)
                source << "if(scene==" << uint64_t{range.first} + i << "u) return swScene"
                       << range.first << names[part] << "[" << i << "]."
                       << (part == 4 ? "value" : "words[index]") << ";\n";
        source << "return " << (vector ? "uvec4(0u)" : "0u") << ";\n}\n";
    }
    source << R"(Node swInternalLoadNode(uint scene,uint index) {
    Node n; n.lo=uintBitsToFloat(swSceneLoadNodes(scene,index*2u));
    n.hi=uintBitsToFloat(swSceneLoadNodes(scene,index*2u+1u)); return n;
}
#define SW_RAY_NO_SINGLE_BLAS_WRAPPER
#define SW_RAY_LOAD_GEOMETRY_WORD(scene,index) swSceneLoadGeometry(scene,index)
#define SW_RAY_LOAD_INDEX_WORD(scene,index) swSceneLoadIndices(scene,index)
#define SW_RAY_LOAD_NODE(scene,index) swInternalLoadNode(scene,index)
#define SW_RAY_LOAD_VERTEX(scene,element,offset,stride,indexOffset,type) swRayReadVertex(scene,element,offset,stride,indexOffset,type)
#define SW_WORLD_LOAD_WORD(scene,index) swSceneLoadWorld(scene,index)
#define SW_WORLD_LEAF_BASE(scene) swSceneLoadMetadata(scene,0u).x
#define SW_WORLD_INSTANCE_COUNT(scene) swSceneLoadMetadata(scene,0u).y
#define SW_WORLD_RECORD_OFFSET(scene) swSceneLoadMetadata(scene,0u).z
)";
    *out = source.str();
    return true;
}
}  // namespace sh
#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYRESOURCESOURCE_H_
