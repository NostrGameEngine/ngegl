// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_ACCELERATIONSTRUCTURE_H_
#define LIBANGLE_ACCELERATIONSTRUCTURE_H_
#include <array>
#include <deque>
#include <memory>
#include "libANGLE/RefCountObject.h"
namespace rx
{
class GLImplFactory;
class AccelerationStructureImpl;
}  // namespace rx
namespace gl
{
class Buffer;
class AccelerationStructure;
constexpr GLuint kMaxAccelerationStructureBindings = 4;
struct AccelerationStructureTriangles
{
    Buffer *vertexBuffer;
    GLintptr vertexOffset;
    GLsizei vertexStride;
    GLsizei vertexCount;
    Buffer *indexBuffer;
    GLintptr indexOffset;
    GLenum indexType;
    GLsizei indexCount;
    GLbitfield flags;
};
struct AccelerationStructureAabbs
{
    Buffer *buffer;
    GLintptr offset;
    GLsizei stride;
    GLsizei count;
    GLbitfield flags;
};
struct AccelerationStructureInstance
{
    BindingPointer<AccelerationStructure> blas;
    std::array<GLfloat, 12> transform = {};
    GLuint customIndex                = 0;
    GLuint mask                       = 0;
    GLbitfield flags                  = 0;
};
class AccelerationStructure final : public RefCountObject<AccelerationStructureID>
{
  public:
    enum class Kind
    {
        Unset,
        Bottom,
        Top
    };
    AccelerationStructure(rx::GLImplFactory *factory, AccelerationStructureID id);
    ~AccelerationStructure() override;
    void onDestroy(const Context *context) override;
    Kind getKind() const { return mKind; }
    bool isBuilt() const { return mBuilt; }
    rx::AccelerationStructureImpl *getImplementation() const { return mImplementation.get(); }
    const std::deque<AccelerationStructureInstance> &getInstances() const { return mInstances; }
    angle::Result buildTriangles(const Context *context,
                                 const AccelerationStructureTriangles &triangles);
    angle::Result buildAabbs(const Context *context, const AccelerationStructureAabbs &aabbs);
    void setInstance(const Context *context,
                     GLuint slot,
                     AccelerationStructure *blas,
                     const GLfloat *transform,
                     GLuint customIndex,
                     GLuint mask,
                     GLbitfield flags);
    angle::Result buildTopLevel(const Context *context, GLsizei count, GLbitfield flags);

  private:
    std::unique_ptr<rx::AccelerationStructureImpl> mImplementation;
    Kind mKind  = Kind::Unset;
    bool mBuilt = false;
    std::deque<AccelerationStructureInstance> mInstances;
};
}  // namespace gl
#endif
