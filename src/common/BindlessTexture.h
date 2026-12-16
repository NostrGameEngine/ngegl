// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMMON_BINDLESS_TEXTURE_H_
#define COMMON_BINDLESS_TEXTURE_H_

#include <cstdint>

namespace angle::bindless
{
// Fixed shader ABI. Backends must check the complete layout before advertising it.
constexpr uint32_t k2D             = 1024;
constexpr uint32_t kCube           = 128;
constexpr uint32_t kCount          = k2D + kCube;
constexpr uint32_t kDescriptorSet  = 4;
constexpr uint32_t kFragmentBuffer = 0;
constexpr uint32_t kComputeBuffer  = 26;
}  // namespace angle::bindless

#endif
