// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPILER_TRANSLATOR_SOFTWARERAYQUERYSOURCE_H_
#define COMPILER_TRANSLATOR_SOFTWARERAYQUERYSOURCE_H_

#include <string_view>

namespace sh
{
// Internal implementation text for the software ray-query lowering. These
// strings do not enable the extension or make names visible to a user shader.
struct SoftwareRayQuerySource
{
    std::string_view geometry;
    std::string_view triangle;
    std::string_view instances;
};

SoftwareRayQuerySource GetSoftwareRayQuerySource();
}  // namespace sh

#endif  // COMPILER_TRANSLATOR_SOFTWARERAYQUERYSOURCE_H_
