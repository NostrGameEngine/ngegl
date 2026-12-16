// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#include "libGLESv2/mesh/MeshShader.h"
#include "common/utilities.h"
#include "libANGLE/Buffer.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/Program.h"
#include "libANGLE/VertexArray.h"
#include "libANGLE/renderer/ContextImpl.h"
#include "libGLESv2/entry_points_gles_2_0_autogen.h"
#include "libGLESv2/entry_points_gles_3_0_autogen.h"
#include "libGLESv2/entry_points_gles_3_1_autogen.h"
#include "libGLESv2/global_state.h"
#include "libGLESv2/mesh/MeshShaderTranslator.h"

#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>

namespace
{
using gl::MeshProgramNGE;
using gl::MeshShaderState;
using std::string;

// A draw larger than this transient working set is split, not rejected or truncated.
constexpr GLuint kBudget              = 8u << 20;
constexpr GLuint kMaxGroups           = 1u << 24;
constexpr GLuint kHeader              = 64;
constexpr GLuint kChildBytes          = 20;
constexpr GLuint kDirect              = 0xffffffffu;
constexpr GLbitfield kDispatchBarrier = GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT;

void Error(gl::Context *ctx, GLenum code, const char *why)
{
    ctx->getMutableErrorSetForValidation()->validationError(angle::EntryPoint::GLDispatchCompute,
                                                            code, why);
}

gl::Context *Current()
{
    auto *ctx = gl::GetValidGlobalContext();
    if (ctx && !ctx->getExtensions().meshShaderNGE)
    {
        Error(ctx, GL_INVALID_OPERATION, "GL_NGE_mesh_shader is unavailable");
        return nullptr;
    }
    return ctx;
}

GLuint FirstBinding(gl::Context *ctx)
{
    return static_cast<GLuint>(ctx->getCaps().maxShaderStorageBufferBindings) - 4u;
}

MeshProgramNGE *Find(gl::Context *ctx, GLuint id)
{
    auto &programs = ctx->getMeshShaders().programs;
    auto it        = programs.find(id);
    if (it == programs.end())
    {
        Error(ctx, GL_INVALID_VALUE, "Unknown mesh pipeline");
        return nullptr;
    }
    return &it->second;
}

void DiscardUnlinked(const MeshProgramNGE &p)
{
    if (p.task)
    {
        GL_DeleteProgram(p.task);
    }
    if (p.mesh)
    {
        GL_DeleteProgram(p.mesh);
    }
    if (p.graphics)
    {
        GL_DeleteProgram(p.graphics);
    }
}

bool Attach(GLuint program, GLenum stage, const char *src, string *log)
{
    GLuint shader = GL_CreateShader(stage);
    if (!shader)
    {
        return false;
    }
    GL_ShaderSource(shader, 1, &src, nullptr);
    GL_CompileShader(shader);
    GLint ok = 0;
    GL_GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok)
    {
        GL_AttachShader(program, shader);
    }
    else
    {
        std::array<char, 4096> text = {};
        GL_GetShaderInfoLog(shader, static_cast<GLsizei>(text.size()), nullptr, text.data());
        *log = text.data();
    }
    GL_DeleteShader(shader);
    return ok != 0;
}

GLuint Link(gl::Context *ctx, const string &src, const char *fragment, string *log)
{
    GLuint program = GL_CreateProgram();
    if (!program)
    {
        return 0;
    }
    if (!Attach(program, fragment ? GL_VERTEX_SHADER : GL_COMPUTE_SHADER, src.c_str(), log) ||
        (fragment && !Attach(program, GL_FRAGMENT_SHADER, fragment, log)))
    {
        GL_DeleteProgram(program);
        return 0;
    }
    GL_LinkProgram(program);
    GLint ok = 0;
    GL_GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        std::array<char, 4096> text = {};
        GL_GetProgramInfoLog(program, static_cast<GLsizei>(text.size()), nullptr, text.data());
        *log = text.data();
        GL_DeleteProgram(program);
        return 0;
    }
    // A user block must never alias the allocator, the payload or the indirect commands.
    GLint n = 0;
    GL_GetProgramInterfaceiv(program, GL_SHADER_STORAGE_BLOCK, GL_ACTIVE_RESOURCES, &n);
    constexpr GLenum prop = GL_BUFFER_BINDING;
    for (GLint i = 0; i < n; ++i)
    {
        GLint slot = -1;
        GL_GetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, i, 1, &prop, 1, nullptr, &slot);
        if (slot < static_cast<GLint>(FirstBinding(ctx)))
        {
            continue;
        }
        char name[64] = {};
        GL_GetProgramResourceName(program, GL_SHADER_STORAGE_BLOCK, i, sizeof(name), nullptr, name);
        // The fragment stage is supplied directly and must not be able to alias the
        // vertex puller's buffers, even by declaring an identical block.
        GLint fragmentUse = 0;
        if (fragment)
        {
            constexpr GLenum referenced = GL_REFERENCED_BY_FRAGMENT_SHADER;
            GL_GetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, i, 1, &referenced, 1, nullptr,
                                    &fragmentUse);
        }
        if (fragmentUse || std::strncmp(name, "ngeMesh", 7) != 0)
        {
            *log = "The last four SSBO bindings are reserved by GL_NGE_mesh_shader";
            GL_DeleteProgram(program);
            return 0;
        }
    }
    return program;
}

// Preserve range bindings (including bind-to-end semantics), the current VAO and its element
// buffer, both indirect bindings and even a current program pending deletion.
class ScopedDraw
{
  public:
    ScopedDraw(gl::Context *ctx, GLuint first, GLuint count, bool dispatchIndirect)
        : context(ctx), base(first), bindingCount(count), restoreDispatch(dispatchIndirect)
    {
        const auto &state = ctx->getState();
        program           = state.getLinkedProgram(ctx);
        if (program)
        {
            program->addRef();
        }
        vao = state.getVertexArrayId().value;
        if (bindingCount == 0)
        {
            return;
        }
        auto bufferName = [&state](gl::BufferBinding binding) {
            const gl::Buffer *buffer = state.getTargetBuffer(binding);
            return buffer ? buffer->id().value : 0u;
        };
        draw = bufferName(gl::BufferBinding::DrawIndirect);
        if (restoreDispatch)
        {
            dispatch = bufferName(gl::BufferBinding::DispatchIndirect);
        }
        storage = bufferName(gl::BufferBinding::ShaderStorage);
        for (GLuint i = 0; i < bindingCount; ++i)
        {
            const auto &b = state.getIndexedShaderStorageBuffer(base + i);
            if (b.get())
            {
                bindings[i] = {b.get()->id().value, b.getOffset(), b.getSize()};
            }
        }
    }
    ~ScopedDraw()
    {
        GL_BindVertexArray(vao);
        if (bindingCount)
        {
            GL_BindBuffer(GL_DRAW_INDIRECT_BUFFER, draw);
        }
        if (restoreDispatch)
        {
            GL_BindBuffer(GL_DISPATCH_INDIRECT_BUFFER, dispatch);
        }
        for (GLuint i = 0; i < bindingCount; ++i)
        {
            const auto &b = bindings[i];
            if (b.size)
            {
                GL_BindBufferRange(GL_SHADER_STORAGE_BUFFER, base + i, b.name, b.offset, b.size);
            }
            else
            {
                GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, base + i, b.name);
            }
        }
        if (bindingCount)
        {
            GL_BindBuffer(GL_SHADER_STORAGE_BUFFER, storage);
        }
        GL_UseProgram(program ? program->id().value : 0);
        if (program)
        {
            program->release(context);
        }
    }

  private:
    struct Binding
    {
        GLuint name;
        GLintptr offset;
        GLsizeiptr size;
    };
    gl::Context *context;
    gl::Program *program;
    std::array<Binding, 4> bindings = {};
    GLuint vao, base;
    GLuint bindingCount;
    bool restoreDispatch;
    GLuint draw = 0, dispatch = 0, storage = 0;
};

bool Reserve(gl::Context *ctx, MeshShaderState &s, GLuint i, GLuint bytes)
{
    if (s.capacities[i] >= bytes)
    {
        return true;
    }
    if (!s.buffers[i])
    {
        GL_GenBuffers(1, &s.buffers[i]);
    }
    if (!s.buffers[i])
    {
        return false;
    }
    // All pipelines in the context share these high water marks.
    const GLuint limit =
        static_cast<GLuint>(std::min<GLint64>(kBudget, ctx->getCaps().maxShaderStorageBlockSize));
    // A single large task may exceed the normal batching budget. Grow only
    // to its exact worst case, never past the device's SSBO limit.
    if (bytes > ctx->getCaps().maxShaderStorageBlockSize)
    {
        return false;
    }
    GLuint size = std::max(bytes, std::min(limit, s.capacities[i] + s.capacities[i] / 2));
    GL_BindBuffer(GL_SHADER_STORAGE_BUFFER, s.buffers[i]);
    GL_BufferData(GL_SHADER_STORAGE_BUFFER, size, nullptr, GL_DYNAMIC_COPY);
    auto *buf = ctx->getBuffer(gl::BufferID{s.buffers[i]});
    if (!buf || buf->getSize() != size)
    {
        s.capacities[i] = 0;
        return false;
    }
    s.capacities[i] = size;
    ++s.allocations;
    return true;
}

// Uniform locations on the public stage handles are stable even if a draw
// switches backend. All queries below read ANGLE's CPU shadow, never GPU data.
bool ResolveUniforms(MeshProgramNGE &p, const gl::NativeMeshSource &source)
{
    for (GLuint stage : {p.graphics, p.mesh, p.task})
    {
        if (!stage || (stage != p.graphics && source.values.empty()))
        {
            continue;
        }
        GLint count = 0, length = 0;
        GL_GetProgramiv(stage, GL_ACTIVE_UNIFORMS, &count);
        GL_GetProgramiv(stage, GL_ACTIVE_UNIFORM_MAX_LENGTH, &length);
        std::vector<char> name(length);
        for (GLint i = 0; i < count; ++i)
        {
            GLint size;
            GLenum type;
            GL_GetActiveUniform(stage, i, length, nullptr, &size, &type, name.data());
            const GLint from = GL_GetUniformLocation(stage, name.data());
            if (from < 0)
            {
                continue;
            }
            GLint to;
            if (stage == p.graphics)
            {
                if (size != 1 || gl::IsImageType(type) || type == GL_UNSIGNED_INT_ATOMIC_COUNTER ||
                    (gl::IsMatrixType(type) && type != GL_FLOAT_MAT2 && type != GL_FLOAT_MAT3 &&
                     type != GL_FLOAT_MAT4))
                {
                    return false;
                }
                to = GL_GetUniformLocation(p.nativeGraphics, name.data());
            }
            else
            {
                const auto it =
                    std::find_if(source.values.begin(), source.values.end(), [&](const auto &v) {
                        return v.task == (stage == p.task) && v.name == name.data();
                    });
                if (it == source.values.end())
                {
                    return false;
                }
                const string dest = it->slots ? "ngeMeshValues[" + std::to_string(it->slot) + "]"
                                              : (it->task ? "ngeMeshT_" : "ngeMeshM_") + it->name;
                to                = GL_GetUniformLocation(p.nativeGraphics, dest.c_str());
            }
            if (to < 0)
            {
                return false;
            }
            p.uniforms.push_back({stage, from, to, type});
        }
    }
    return true;
}

void ApplyUniforms(MeshProgramNGE &p)
{
    for (auto &u : p.uniforms)
    {
        std::array<GLuint, 16> bits = {};
        GLfloat floats[16]          = {};
        GLint ints[4]               = {};
        const GLenum type = gl::IsSamplerType(u.type) ? GL_INT : gl::VariableComponentType(u.type);
        if (type == GL_FLOAT)
        {
            GL_GetUniformfv(u.program, u.from, floats);
            std::memcpy(bits.data(), floats, sizeof(floats));
        }
        else if (type == GL_UNSIGNED_INT)
        {
            GL_GetUniformuiv(u.program, u.from, bits.data());
        }
        else
        {
            GL_GetUniformiv(u.program, u.from, ints);
            std::memcpy(bits.data(), ints, sizeof(ints));
        }
        if (u.valid && bits == u.last)
        {
            continue;
        }
        u.last  = bits;
        u.valid = true;

        if (u.program != p.graphics && !gl::IsSamplerType(u.type))
        {
            const int columns = gl::IsMatrixType(u.type) ? gl::VariableColumnCount(u.type) : 1;
            // Each column in a std140 matrix has a 16-byte stride.
            if (columns == 2 || columns == 3)
            {
                for (int c = columns - 1; c > 0; --c)
                {
                    std::memmove(&bits[c * 4], &bits[c * columns], columns * sizeof(GLuint));
                }
            }
            GL_Uniform4uiv(u.to, columns, bits.data());
            continue;
        }
        switch (u.type)
        {
            case GL_FLOAT:
                GL_Uniform1fv(u.to, 1, floats);
                break;
            case GL_FLOAT_VEC2:
                GL_Uniform2fv(u.to, 1, floats);
                break;
            case GL_FLOAT_VEC3:
                GL_Uniform3fv(u.to, 1, floats);
                break;
            case GL_FLOAT_VEC4:
                GL_Uniform4fv(u.to, 1, floats);
                break;
            case GL_FLOAT_MAT2:
                GL_UniformMatrix2fv(u.to, 1, GL_FALSE, floats);
                break;
            case GL_FLOAT_MAT3:
                GL_UniformMatrix3fv(u.to, 1, GL_FALSE, floats);
                break;
            case GL_FLOAT_MAT4:
                GL_UniformMatrix4fv(u.to, 1, GL_FALSE, floats);
                break;
            case GL_UNSIGNED_INT:
                GL_Uniform1uiv(u.to, 1, bits.data());
                break;
            case GL_UNSIGNED_INT_VEC2:
                GL_Uniform2uiv(u.to, 1, bits.data());
                break;
            case GL_UNSIGNED_INT_VEC3:
                GL_Uniform3uiv(u.to, 1, bits.data());
                break;
            case GL_UNSIGNED_INT_VEC4:
                GL_Uniform4uiv(u.to, 1, bits.data());
                break;
            case GL_BOOL_VEC2:
            case GL_INT_VEC2:
                GL_Uniform2iv(u.to, 1, ints);
                break;
            case GL_BOOL_VEC3:
            case GL_INT_VEC3:
                GL_Uniform3iv(u.to, 1, ints);
                break;
            case GL_BOOL_VEC4:
            case GL_INT_VEC4:
                GL_Uniform4iv(u.to, 1, ints);
                break;
            default:
                GL_Uniform1iv(u.to, 1, ints);
                break;
        }
    }
}

void Draw(gl::Context *ctx,
          MeshProgramNGE &p,
          GLuint x,
          GLuint y,
          GLuint z,
          GLuint total,
          GLuint indirect,
          GLuint word)
{
    if (!total)
    {
        return;
    }
    if (ctx->getStateCache().isTransformFeedbackActiveUnpaused())
    {
        Error(ctx, GL_INVALID_OPERATION, "Mesh rendering cannot capture transform feedback");
        return;
    }
    MeshShaderState &s = ctx->getMeshShaders();
    GLuint first       = FirstBinding(ctx);
    const gl::NativeMeshGrid grid{x, y, z, indirect != 0};
    auto *impl = ctx->getImplementation();
    // Bound all possible decompositions of the indirect count, without a readback.
    if (p.nativeGraphics && (indirect ? impl->acceptsMeshGrid(p, {total, 1, 1}) &&
                                            impl->acceptsMeshGrid(p, {1, total, 1}) &&
                                            impl->acceptsMeshGrid(p, {1, 1, total})
                                      : impl->acceptsMeshGrid(p, grid)))
    {
        ScopedDraw saved(ctx, first, indirect ? 2 : 0, false);
        if (!s.vao)
        {
            GL_GenVertexArrays(1, &s.vao);
        }
        if (!s.vao)
        {
            return;
        }
        GL_BindVertexArray(s.vao);
        if (indirect)
        {
            if (!Reserve(ctx, s, 0, kHeader))
            {
                Error(ctx, GL_OUT_OF_MEMORY, "Native mesh indirect allocation failed");
                return;
            }
            GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first, s.buffers[0]);
            GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 1, indirect);
            GL_UseProgram(s.reset);
            GL_Uniform4ui(p.batch, 0, 0, total, word);
            GL_DispatchCompute(1, 1, 1);
            GL_MemoryBarrier(kDispatchBarrier);
            GL_BindBuffer(GL_DRAW_INDIRECT_BUFFER, s.buffers[0]);
        }
        GL_UseProgram(p.nativeGraphics);
        ApplyUniforms(p);
        impl->nativeMeshGrid = &grid;
        if (indirect)
        {
            GL_DrawArraysIndirect(p.topology, nullptr);
        }
        else
        {
            GL_DrawArrays(p.topology, 0, 3);
        }
        impl->nativeMeshGrid = nullptr;
        p.lastBackend        = GL_MESH_BACKEND_NATIVE_NGE;
        return;
    }
    // The control SSBO doubles as the allocator. On Vulkan, fetching a dispatch
    // from it while the next stage writes the same buffer can read a stale grid.
    // Dispatch the batch bound and let whole workgroups exit on the GPU instead.
    const bool dispatchIndirect =
        (p.task || indirect) && ctx->getDisplay()->getAttributeMap().get(
                                    EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_DEFAULT_ANGLE) !=
                                    EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE;
    ScopedDraw saved(ctx, first, p.payloadBytes ? 4u : 3u, dispatchIndirect);
    p.lastBackend   = GL_MESH_BACKEND_COMPUTE_NGE;
    GLuint groups   = std::min(total, p.batchSize);
    GLuint children = groups * p.maxChildren;
    if (!Reserve(ctx, s, 0, kHeader + (p.task ? kChildBytes * children : 0)) ||
        !Reserve(ctx, s, 1, p.vertexBytes * children) ||
        !Reserve(ctx, s, 2, p.primitiveBytes * children) ||
        !Reserve(ctx, s, 3, p.payloadBytes * groups))
    {
        Error(ctx, GL_OUT_OF_MEMORY, "Mesh workspace allocation failed");
        return;
    }
    const auto &b = s.buffers;
    if (!s.vao)
    {
        GL_GenVertexArrays(1, &s.vao);
    }
    if (!s.vao)
    {
        return;
    }
    GL_BindVertexArray(s.vao);
    if (p.indexed && ctx->getState().getVertexArray()->getElementArrayBuffer() !=
                         ctx->getBuffer(gl::BufferID{b[2]}))
    {
        GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, b[2]);
    }
    GL_BindBuffer(GL_DRAW_INDIRECT_BUFFER, b[0]);
    if (dispatchIndirect)
    {
        GL_BindBuffer(GL_DISPATCH_INDIRECT_BUFFER, b[0]);
    }
    GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first, b[0]);
    if (!indirect)
    {
        GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 1, b[1]);
    }
    GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 2, b[2]);
    if (p.payloadBytes)
    {
        GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 3, b[3]);
    }

    for (GLuint offset = 0; offset < total; offset += groups)
    {
        const GLuint count = std::min(groups, total - offset);
        GL_UseProgram(s.reset);
        if (indirect)
        {
            GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 1, indirect);
        }
        else if (!offset)
        {
            GL_Uniform3ui(p.grid, x, y, z);
        }
        GL_Uniform4ui(p.batch, offset, count, total, word);
        GL_DispatchCompute(1, 1, 1);
        GL_MemoryBarrier(kDispatchBarrier);
        if (indirect)
        {
            GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 1, b[1]);
        }
        GL_UseProgram(p.task ? p.task : p.mesh);
        if (indirect && dispatchIndirect)
        {
            GL_DispatchComputeIndirect(13 * sizeof(GLuint));
        }
        else
        {
            GL_DispatchCompute(count, 1, 1);
        }
        if (p.task)
        {
            GL_MemoryBarrier(kDispatchBarrier);
            GL_UseProgram(p.mesh);
            if (dispatchIndirect)
            {
                GL_DispatchComputeIndirect(6 * sizeof(GLuint));
            }
            else
            {
                // batchSize already accounts for the device group limit and scratch budget.
                GL_DispatchCompute(count * p.maxChildren, 1, 1);
            }
        }
        GL_MemoryBarrier(kDispatchBarrier | GL_ELEMENT_ARRAY_BARRIER_BIT);
        GL_UseProgram(p.graphics);
        if (p.indexed)
        {
            GL_DrawElementsIndirect(p.topology, GL_UNSIGNED_INT, nullptr);
        }
        else
        {
            GL_DrawArraysIndirect(p.topology, nullptr);
        }
        GL_MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }
}
}  // namespace

GLuint GL_APIENTRY glCreateMeshProgramNGE(const GLchar *taskSource,
                                          const GLchar *meshSource,
                                          const GLchar *fragmentSource,
                                          GLuint maxMeshGroupsPerTask,
                                          GLsizei logSize,
                                          GLchar *log)
{
    auto *ctx = Current();
    if (!ctx)
    {
        return 0;
    }
    if (!meshSource || !fragmentSource || logSize < 0 || (logSize && !log) ||
        !maxMeshGroupsPerTask || maxMeshGroupsPerTask > 1024 ||
        (!taskSource && maxMeshGroupsPerTask != 1))
    {
        Error(ctx, GL_INVALID_VALUE, "Invalid mesh shader creation arguments");
        return 0;
    }
    if (logSize)
    {
        log[0] = 0;
    }
    MeshShaderState &s = ctx->getMeshShaders();
    MeshProgramNGE p;
    p.maxChildren = maxMeshGroupsPerTask;
    nge::MeshSources src;
    string info;
    const GLuint b = FirstBinding(ctx);
    auto fail      = [&](const char *stage) -> GLuint {
        DiscardUnlinked(p);
        if (logSize)
        {
            const string text = string(stage) + ": " + info;
            const size_t n    = std::min(text.size(), static_cast<size_t>(logSize - 1));
            std::memcpy(log, text.data(), n);
            log[n] = '\0';
        }
        return 0;
    };
    if (!nge::TranslateMesh(taskSource, meshSource, b, &p, &src, &info))
    {
        return fail("interface");
    }

    const auto &caps = ctx->getCaps();
    const GLuint budget =
        static_cast<GLuint>(std::min<GLint64>(kBudget, caps.maxShaderStorageBlockSize));
    const uint64_t bytes =
        p.payloadBytes + uint64_t(p.maxChildren) *
                             (p.vertexBytes + p.primitiveBytes + (taskSource ? kChildBytes : 0u));
    p.batchSize = std::min(static_cast<GLuint>((budget - kHeader) / bytes),
                           static_cast<GLuint>(caps.maxComputeWorkGroupCount[0]) / p.maxChildren);
    if (!p.batchSize)
    {
        // Keeping a parent intact preserves its payload and all child indices.
        const uint64_t maxBlock = std::min<GLint64>(caps.maxShaderStorageBlockSize,
                                                    std::numeric_limits<GLint>::max() / 4);
        if (uint64_t(p.maxChildren) * p.vertexBytes > maxBlock ||
            uint64_t(p.maxChildren) * p.primitiveBytes > maxBlock ||
            kHeader + uint64_t(p.maxChildren) * kChildBytes > maxBlock ||
            p.payloadBytes > maxBlock ||
            p.maxChildren > static_cast<GLuint>(caps.maxComputeWorkGroupCount[0]))
        {
            info = "one task exceeds the storage block or device dispatch limit";
            return fail("limits");
        }
        p.batchSize = 1;
    }
    if (taskSource && !(p.task = Link(ctx, src.task, nullptr, &info)))
    {
        return fail("task");
    }
    if (!(p.mesh = Link(ctx, src.mesh, nullptr, &info)))
    {
        return fail("mesh");
    }
    if (!(p.graphics = Link(ctx, src.vertex, fragmentSource, &info)))
    {
        return fail("raster");
    }
    if (!s.reset && !(s.reset = Link(ctx, nge::ResetShader(b), nullptr, &info)))
    {
        return fail("indirect initialization");
    }
    p.grid     = GL_GetUniformLocation(s.reset, "ngeMeshDimensions");
    p.batch    = GL_GetUniformLocation(s.reset, "ngeMeshBatch");
    auto *impl = ctx->getImplementation();
    if (!src.native.mesh.empty() && impl->canUseNativeMesh(src.native))
    {
        // Mutable interface block bindings cannot be aliased across programs.
        GLint blocks = 0;
        GL_GetProgramiv(p.graphics, GL_ACTIVE_UNIFORM_BLOCKS, &blocks);
        if (!blocks && src.native.slots <= static_cast<GLuint>(caps.maxVertexUniformVectors))
        {
            p.nativeGraphics = Link(ctx, src.native.vertex, fragmentSource, &info);
            if (p.nativeGraphics &&
                (!ResolveUniforms(p, src.native) || !impl->prepareNativeMesh(ctx, src.native, p)))
            {
                GL_DeleteProgram(p.nativeGraphics);
                p.nativeGraphics = 0;
                p.uniforms.clear();
            }
        }
    }
    while (!s.nextHandle || s.programs.count(s.nextHandle))
    {
        ++s.nextHandle;
    }
    const GLuint id = s.nextHandle++;
    p.retain(ctx);
    s.programs.emplace(id, p);
    return id;
}

void GL_APIENTRY glDeleteMeshProgramNGE(GLuint pipeline)
{
    auto *ctx = Current();
    if (!ctx || !pipeline)
    {
        return;
    }
    auto &s = ctx->getMeshShaders();
    if (auto *p = Find(ctx, pipeline))
    {
        p->destroy(ctx);
        s.programs.erase(pipeline);
        if (s.programs.empty())
        {
            if (s.vao)
            {
                GL_DeleteVertexArrays(1, &s.vao);
            }
            GL_DeleteBuffers(static_cast<GLsizei>(s.buffers.size()), s.buffers.data());
            if (s.reset)
            {
                GL_DeleteProgram(s.reset);
            }
            s.reset = s.vao = 0;
            s.buffers.fill(0);
            s.capacities.fill(0);
        }
    }
}

GLuint GL_APIENTRY glGetMeshProgramStageNGE(GLuint pipeline, GLenum stage)
{
    auto *ctx = Current();
    auto *p   = ctx ? Find(ctx, pipeline) : nullptr;
    if (!p)
    {
        return 0;
    }
    switch (stage)
    {
        case GL_TASK_SHADER_NGE:
            return p->task;
        case GL_MESH_SHADER_NGE:
            return p->mesh;
        case GL_FRAGMENT_SHADER:
            return p->graphics;
        default:
            Error(ctx, GL_INVALID_ENUM, "Unknown mesh stage");
            return 0;
    }
}

void GL_APIENTRY glGetMeshProgramivNGE(GLuint pipeline, GLenum pname, GLint *value)
{
    auto *ctx = Current();
    if (!ctx)
    {
        return;
    }
    if (!value)
    {
        Error(ctx, GL_INVALID_VALUE, "Missing mesh query output");
        return;
    }
    auto &s = ctx->getMeshShaders();
    switch (pname)
    {
        case GL_MESH_FIRST_RESERVED_BINDING_NGE:
            *value = FirstBinding(ctx);
            break;
        case GL_MESH_SCRATCH_BYTES_NGE:
            *value = std::accumulate(s.capacities.begin(), s.capacities.end(), 0);
            break;
        case GL_MESH_SCRATCH_ALLOCATIONS_NGE:
            *value = s.allocations;
            break;
        case GL_MESH_BACKEND_NGE:
        case GL_MESH_LAST_DRAW_BACKEND_NGE:
            if (auto *p = Find(ctx, pipeline))
            {
                *value = pname == GL_MESH_LAST_DRAW_BACKEND_NGE ? p->lastBackend
                         : p->nativeGraphics                    ? GL_MESH_BACKEND_NATIVE_NGE
                                                                : GL_MESH_BACKEND_COMPUTE_NGE;
            }
            break;
        case GL_MESH_BATCH_SIZE_NGE:
            if (auto *p = Find(ctx, pipeline))
            {
                *value = p->batchSize;
            }
            break;
        default:
            Error(ctx, GL_INVALID_ENUM, "Unknown mesh parameter");
    }
}

void GL_APIENTRY glDrawMeshTasksNGE(GLuint pipeline, GLuint x, GLuint y, GLuint z)
{
    auto *ctx = Current();
    auto *p   = ctx ? Find(ctx, pipeline) : nullptr;
    if (!p || !x || !y || !z)
    {
        return;
    }
    if (x > kMaxGroups / y || x * y > kMaxGroups / z)
    {
        Error(ctx, GL_INVALID_VALUE, "Mesh grid exceeds the portable draw limit");
        return;
    }
    Draw(ctx, *p, x, y, z, x * y * z, 0, kDirect);
}

void GL_APIENTRY glDrawMeshTasksIndirectNGE(GLuint pipeline, GLintptr offset, GLuint maxGroups)
{
    auto *ctx = Current();
    auto *p   = ctx ? Find(ctx, pipeline) : nullptr;
    if (!p)
    {
        return;
    }
    const auto *args = ctx->getState().getTargetBuffer(gl::BufferBinding::DrawIndirect);
    if (offset < 0 || (offset & 3) || maxGroups > kMaxGroups)
    {
        Error(ctx, GL_INVALID_VALUE, "Invalid mesh indirect offset or bound");
        return;
    }
    if (!args || args->isMapped() || offset > args->getSize() - 12 ||
        args->getSize() > ctx->getCaps().maxShaderStorageBlockSize)
    {
        Error(ctx, GL_INVALID_OPERATION, "Missing, mapped or incompatible mesh indirect buffer");
        return;
    }
    Draw(ctx, *p, 0, 0, 0, maxGroups, args->id().value, static_cast<GLuint>(offset / 4));
}
