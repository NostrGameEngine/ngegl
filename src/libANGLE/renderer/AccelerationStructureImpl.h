// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_RENDERER_ACCELERATIONSTRUCTUREIMPL_H_
#define LIBANGLE_RENDERER_ACCELERATIONSTRUCTUREIMPL_H_
#include "libANGLE/AccelerationStructure.h"
namespace rx
{
class AccelerationStructureImpl : angle::NonCopyable
{
  public:
    virtual ~AccelerationStructureImpl()               = default;
    virtual void onDestroy(const gl::Context *context) = 0;
    virtual angle::Result buildTriangles(const gl::Context *context,
                                         const gl::AccelerationStructureTriangles &triangles) = 0;
    virtual angle::Result buildAabbs(const gl::Context *context,
                                    const gl::AccelerationStructureAabbs &aabbs) = 0;
    virtual angle::Result buildTopLevel(
        const gl::Context *context,
        const std::deque<gl::AccelerationStructureInstance> &instances,
        GLsizei count,
        GLbitfield flags) = 0;
};
}  // namespace rx
#endif
