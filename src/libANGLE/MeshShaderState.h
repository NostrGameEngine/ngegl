// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBANGLE_MESHSHADERSTATE_H_
#define LIBANGLE_MESHSHADERSTATE_H_

#include <array>
#include <map>
#include <string>
#include <vector>
#include "angle_gl.h"

namespace gl
{
class Context;
struct NativeMeshSource
{
    struct Varying
    {
        std::string type, name;
        bool primitive;
        GLuint location;
    };
    std::string mesh, task, vertex;
    std::vector<Varying> fields;
    struct Value
    {
        std::string name;
        GLuint slot, slots;
        bool task;
    };
    std::vector<Value> values;
    std::string payload;
    GLuint slots = 0;
    GLuint vertices = 0, primitives = 0, degree = 0;
    bool cull = false, pointSize = false;
};
struct NativeMeshGrid
{
    GLuint x, y, z;
    bool indirect = false;
};
// Program names belong to the share group. The pipelines and reusable workspace
// belong to a single context, including when another context outlives it.
struct MeshProgramNGE
{
    GLuint task = 0, mesh = 0, graphics = 0;
    GLuint nativeGraphics = 0;
    GLenum lastBackend = GL_NONE;
    GLuint maxChildren = 1, batchSize = 0;
    GLuint vertexBytes = 0, primitiveBytes = 0, payloadBytes = 0;
    GLenum topology = GL_TRIANGLES;
    bool indexed = true;
    GLint grid = -1, batch = -1;
    // Stage handles keep the user-visible uniform state. The native raster
    // pair has its own locations, resolved once when linking the pipeline.
    struct Uniform
    {
        GLuint program;
        GLint from, to;
        GLenum type;
        std::array<GLuint, 16> last = {};
        bool valid = false;
    };
    std::vector<Uniform> uniforms;

    void retain(Context *context) const;
    void destroy(Context *context) const;
};

struct MeshShaderState
{
    std::map<GLuint, MeshProgramNGE> programs;
    GLuint nextHandle = 1;
    std::array<GLuint, 4> buffers = {};
    std::array<GLuint, 4> capacities = {};
    GLuint vao = 0;
    GLuint reset = 0;
    GLuint allocations = 0;
};
}  // namespace gl
#endif
