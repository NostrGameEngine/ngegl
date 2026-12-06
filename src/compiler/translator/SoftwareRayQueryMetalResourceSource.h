// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYMETALRESOURCESOURCE_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYMETALRESOURCESOURCE_H_

#include "common/SoftwareRayQuerySceneABI.h"
#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace sh
{
struct SoftwareRayQueryMetalSceneRange
{
    uint32_t first;
    uint32_t count;
};

// Produce the Metal argument-buffer ABI and constant scene selectors. This is
// source for the MSL backend, not user GLSL or an application SSBO binding.
// The caller must thread the argument buffer through helper calls and ensure
// the encoder and shader use the same stage-specific resources. Failure does
// not modify the output.
inline bool BuildSoftwareRayQueryMetalResourceSource(
    std::vector<SoftwareRayQueryMetalSceneRange> ranges, uint32_t sceneLimit, std::string *out)
{
    if (!out || ranges.empty())
        return false;
    std::sort(ranges.begin(), ranges.end(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    });
    uint64_t previousEnd = 0;
    for (const auto &range : ranges)
    {
        const uint64_t end = uint64_t{range.first} + range.count;
        uint32_t lastId;
        if (!range.count || end > sceneLimit || uint64_t{range.first} < previousEnd ||
            !angle::software_ray::MetalArgumentIndex(static_cast<uint32_t>(end - 1),
                                                     angle::software_ray::ScenePart::Metadata,
                                                     &lastId))
            return false;
        previousEnd = end;
    }
    constexpr const char *names[] = {"World", "Nodes", "Geometry", "Indices", "Metadata"};
    static_assert(sizeof(names) / sizeof(names[0]) == angle::software_ray::kScenePartCount);
    std::ostringstream source;
    source << "struct SwSceneArguments {\n";
    for (const auto &range : ranges)
        for (uint32_t i = 0; i < range.count; ++i)
            for (uint32_t part = 0; part < angle::software_ray::kScenePartCount; ++part)
            {
                const uint32_t scene = range.first + i;
                uint32_t id;
                if (!angle::software_ray::MetalArgumentIndex(
                        scene, static_cast<angle::software_ray::ScenePart>(part), &id))
                    return false;
                source << (part == 4 ? "uint4 " : part < 2 ? "device const uint4 *" : "device const uint *")
                       << "swScene" << scene << names[part] << " [[id(" << id << ")]];\n";
            }
    source << "};\n";
    for (uint32_t part = 0; part < angle::software_ray::kScenePartCount; ++part)
    {
        const bool vector = part < 2 || part == 4;
        source << (vector ? "uint4" : "uint") << " swSceneLoad" << names[part]
               << "(constant SwSceneArguments &args,uint scene,uint index) {\n";
        for (const auto &range : ranges)
            for (uint32_t i = 0; i < range.count; ++i)
            {
                const uint32_t scene = range.first + i;
                source << "if(scene==" << scene << "u) return args.swScene" << scene << names[part]
                       << (part == 4 ? ";\n" : "[index];\n");
            }
        source << "return " << (vector ? "uint4(0u)" : "0u") << ";\n}\n";
    }
    *out = source.str();
    return true;
}
}  // namespace sh
#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYMETALRESOURCESOURCE_H_
