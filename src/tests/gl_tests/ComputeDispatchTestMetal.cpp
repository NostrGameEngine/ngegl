// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/validationESEXT_autogen.h"
#include "test_utils/ANGLETest.h"
#include "test_utils/gl_raii.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

using namespace angle;
namespace
{
class ComputeDispatchTestMetal : public ANGLETest<>
{
  protected:
    ComputeDispatchTestMetal()
    {
        setWindowWidth(16);
        setWindowHeight(16);
    }

    void reloadProgram(GLuint source, GLuint destination)
    {
        GLint length = 0;
        glGetProgramiv(source, GL_PROGRAM_BINARY_LENGTH, &length);
        ASSERT_GT(length, 0);
        std::vector<uint8_t> bytes(length);
        GLenum format   = 0;
        GLsizei written = 0;
        glGetProgramBinary(source, length, &written, &format, bytes.data());
        glProgramBinary(destination, format, bytes.data(), written);
        GLint linked = GL_FALSE;
        glGetProgramiv(destination, GL_LINK_STATUS, &linked);
        ASSERT_EQ(linked, GL_TRUE);
        ASSERT_GL_NO_ERROR();
    }
};

// Exercise both sides of the flat-copy fast path with the same linked program.
// A disabled array and an instanced input are constant within a primitive.
// An enabled per-vertex input must honor both conventions after a VAO switch.
TEST_P(ComputeDispatchTestMetal, FlatCopyVertexArrayAndBinary)
{
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_ANGLE_provoking_vertex"));
    constexpr char vertex[]   = R"(#version 310 es
        layout(location=3) in float value;
        flat out highp float copied;
        void main() {
            vec2 p = gl_VertexID == 0 ? vec2(-1,-1) :
                     gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position = vec4(p,0,1);
            copied = value;
        })";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        flat in highp float copied;
        out vec4 color;
        void main() { color = vec4(copied, 0, 0, 1); })";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    GLProgram binary;
    reloadProgram(program, binary);
    GLBuffer values;
    GLVertexArray disabled, enabled;
    glBindVertexArray(enabled);
    const GLfloat inputs[] = {0, 0, 1};
    glBindBuffer(GL_ARRAY_BUFFER, values);
    glBufferData(GL_ARRAY_BUFFER, sizeof(inputs), inputs, GL_STATIC_DRAW);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 0, nullptr);
    glEnableVertexAttribArray(3);
    auto draw = [&](int expected) {
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
        std::array<GLubyte, 4> pixel;
        glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
        EXPECT_EQ(pixel[0], expected);
        EXPECT_EQ(pixel[3], 255);
        ASSERT_GL_NO_ERROR();
    };
    for (GLuint active : {program.get(), binary.get()})
    {
        glUseProgram(active);
        glProvokingVertexANGLE(GL_LAST_VERTEX_CONVENTION_ANGLE);
        glBindVertexArray(disabled);
        glVertexAttrib1f(3, 0.0f);
        draw(0);
        glVertexAttrib1f(3, 1.0f);
        draw(255);
        glBindVertexArray(enabled);
        glVertexAttribDivisor(3, 0);
        draw(255);
        glVertexAttribDivisor(3, 1);
        draw(0);
        glVertexAttribDivisor(3, 0);
        glProvokingVertexANGLE(GL_FIRST_VERTEX_CONVENTION_ANGLE);
        draw(0);
        glProvokingVertexANGLE(GL_LAST_VERTEX_CONVENTION_ANGLE);
        draw(255);
    }

    // A second write invalidates the proof even if the input array is disabled.
    constexpr char modified[] = R"(#version 310 es
        layout(location=3) in float value;
        flat out highp float copied;
        void main() {
            vec2 p = gl_VertexID == 0 ? vec2(-1,-1) :
                     gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position = vec4(p,0,1);
            copied = value;
            if (gl_VertexID == 2) copied = 1.0;
        })";
    ANGLE_GL_PROGRAM(overwritten, modified, fragment);
    glUseProgram(overwritten);
    glBindVertexArray(disabled);
    glVertexAttrib1f(3, 0.0f);
    glProvokingVertexANGLE(GL_FIRST_VERTEX_CONVENTION_ANGLE);
    draw(0);
    glProvokingVertexANGLE(GL_LAST_VERTEX_CONVENTION_ANGLE);
    draw(255);
}

// Compare a single GPU-generated command against separate draws for each run.
// Include runs crossing a scan block, two levels of the prefix tree, and runs
// surrounded by empty segments. The EBO is larger than the requested range.
TEST_P(ComputeDispatchTestMetal, ParallelRestartAcrossWorkgroups)
{
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_ANGLE_provoking_vertex"));
    constexpr char vertex[]   = R"(#version 310 es
        flat out highp int id;
        void main() {
            id = gl_VertexID;
            vec2 p = vec2(id % 4, (id / 4) % 4);
            gl_Position = vec4((p - vec2(1.5)) * 0.5 + 0.0625, 0, 1);
            gl_PointSize = 1.0;
        })";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        flat in highp int id;
        out vec4 color;
        void main() { color = vec4(float(id+1)/16.0, 0.5, 0.25, 0.5); })";
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Commands { uint data[]; };
        uniform uint count;
        void main() {
            data[0]=count; data[1]=1u; data[2]=3u; data[3]=0u; data[4]=0u;
        })";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    GLVertexArray vao;
    GLBuffer indices, command;
    glBindVertexArray(vao);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, 20, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, command);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const uint32_t first = 3;
    std::vector<uint32_t> data(40003, UINT32_MAX);
    for (uint32_t start : {0u, 126u, 255u, 1024u, 16381u, 32767u})
    {
        for (uint32_t i = 0; i < (start == 1024 ? 784u : 9u); ++i)
        {
            data[first + start + i] = (i * 7u + start) % 16;
        }
    }
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, data.size() * sizeof(uint32_t), data.data(),
                 GL_STATIC_DRAW);
    for (GLenum convention : {GL_FIRST_VERTEX_CONVENTION_ANGLE, GL_LAST_VERTEX_CONVENTION_ANGLE})
    {
        glProvokingVertexANGLE(convention);
        for (GLenum mode : {GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES,
                            GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN})
        {
            for (uint32_t count : {0u, 128u, 129u, 16384u, 16388u, 32776u, 40000u})
            {
                SCOPED_TRACE(testing::Message() << mode << " " << count << " " << convention);
                glUseProgram(program);
                glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                glClear(GL_COLOR_BUFFER_BIT);
                uint32_t start = 0;
                for (uint32_t i = 0; i <= count; ++i)
                {
                    if (i == count || data[first + i] == UINT32_MAX)
                    {
                        if (i > start)
                        {
                            glDrawElements(
                                mode, i - start, GL_UNSIGNED_INT,
                                reinterpret_cast<const void *>((first + start) * sizeof(uint32_t)));
                        }
                        start = i + 1;
                    }
                }
                std::array<GLColor, 256> expected, actual;
                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, expected.data());
                glUseProgram(compute);
                glUniform1ui(glGetUniformLocation(compute, "count"), count);
                glDispatchCompute(1, 1, 1);
                glMemoryBarrier(GL_COMMAND_BARRIER_BIT);
                glUseProgram(program);
                glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                glClear(GL_COLOR_BUFFER_BIT);
                glDrawElementsIndirect(mode, GL_UNSIGNED_INT, nullptr);
                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
                ASSERT_GL_NO_ERROR();
                ASSERT_EQ(actual, expected);
            }
        }
    }
}

// Attribute locations and buffer bindings are independent. Converted views of
// one GPU-written binding must all refresh, even when another bound attribute
// is disabled. Storage replacement must fan out to the same attribute set.
TEST_P(ComputeDispatchTestMetal, GPUVertexBindingFanoutToConvertedAttributes)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=6) in;
        layout(std430,binding=0) buffer Data { int words[]; } data;
        uniform uint base, phase;
        void main() {
            const vec2 p[6]=vec2[6](vec2(-1,-1),vec2(1,-1),vec2(-1,1),
                                   vec2(-1,1),vec2(1,-1),vec2(1,1));
            uint i=gl_LocalInvocationIndex, at=base+8u*i;
            data.words[at]=int(p[i].x*65536.); data.words[at+1u]=int(p[i].y*65536.);
            data.words[at+4u]=16384+8192*int(phase);
            data.words[at+5u]=32768; data.words[at+6u]=65536; data.words[at+7u]=65536;
        }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        layout(location=0) in vec2 position;
        layout(location=1) in vec4 color;
        out vec4 paint;
        void main() { gl_Position=vec4(position,0,1); paint=color; }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        in vec4 paint; out vec4 color;
        void main() { color=paint; }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer allocation;
    glBindBuffer(GL_ARRAY_BUFFER, allocation);
    std::vector<uint32_t> expected(128, 0xcdcdcdcdu);
    glBufferData(GL_ARRAY_BUFFER, expected.size() * 4, expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glVertexAttribFormat(0, 2, GL_FIXED, GL_FALSE, 0);
    glVertexAttribFormat(1, 4, GL_FIXED, GL_FALSE, 16);
    glVertexAttribBinding(0, 10);
    glVertexAttribBinding(1, 10);
    glVertexAttribBinding(2, 10);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindVertexBuffer(10, allocation, 256, 32);
    for (uint32_t phase = 0; phase < 4; ++phase)
    {
        SCOPED_TRACE(phase);
        const uint32_t base = phase >= 2 ? 128u : 64u;
        if (phase == 2)
        {
            expected.assign(256, 0xcdcdcdcdu);
            glBufferData(GL_ARRAY_BUFFER, expected.size() * 4, expected.data(), GL_DYNAMIC_DRAW);
            glBindVertexBuffer(10, allocation, base * 4, 32);
        }
        glUseProgram(compute);
        glUniform1ui(glGetUniformLocation(compute, "phase"), phase);
        glUniform1ui(glGetUniformLocation(compute, "base"), base);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
        glUseProgram(render);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        ASSERT_GL_NO_ERROR();
        EXPECT_PIXEL_NEAR(8, 8, static_cast<int>(std::round((.25f + .125f * phase) * 255.f)), 128,
                          255, 255, 1);
        constexpr int32_t p[6][2] = {{-65536, -65536}, {65536, -65536}, {-65536, 65536},
                                     {-65536, 65536},  {65536, -65536}, {65536, 65536}};
        for (size_t i = 0; i < 6; ++i)
        {
            expected[base + i * 8]     = static_cast<uint32_t>(p[i][0]);
            expected[base + i * 8 + 1] = static_cast<uint32_t>(p[i][1]);
            expected[base + i * 8 + 4] = 16384 + 8192 * phase;
            expected[base + i * 8 + 5] = 32768;
            expected[base + i * 8 + 6] = 65536;
            expected[base + i * 8 + 7] = 65536;
        }
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, expected.size() * 4, GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t word = 0; word < expected.size(); ++word)
        {
            EXPECT_EQ(actual[word], expected[word]) << word;
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    }
}

// Gather uses compute's sampler/texture bindings, not the graphics-stage maps.
// Check channels, offsets, clamped layers, shadow comparisons and binary reload.
TEST_P(ComputeDispatchTestMetal, TextureGatherCoreSamplersAndBinary)
{
    constexpr char source[] = R"(#version 310 es
        precision highp float;
        precision highp int;
        layout(local_size_x=1) in;
        layout(binding=0) uniform highp usampler2D colors;
        layout(binding=1) uniform highp sampler2DArray layers;
        layout(binding=2) uniform highp sampler2DShadow depths;
        layout(std430,binding=0) buffer Results {
            uvec4 prefix[4]; uvec4 values[6]; uvec4 suffix[4];
        } outputData;
        void main() {
            outputData.values[0]=textureGather(colors,vec2(.5),2);
            outputData.values[1]=textureGatherOffset(colors,vec2(.5),ivec2(1,-1),2);
            outputData.values[2]=uvec4(textureGather(layers,vec3(.5,.5,1.5),0));
            outputData.values[3]=uvec4(textureGather(layers,vec3(.5,.5,-1.5),0));
            outputData.values[4]=uvec4(textureGather(depths,vec2(.5),.5));
            outputData.values[5]=uvec4(textureGatherOffset(depths,vec2(.5),.5,ivec2(1,-1)));
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLProgram binary;
    reloadProgram(program, binary);
    GLTexture colors, layers, depths;
    const std::array<uint8_t, 16> texels = {1, 11, 21, 31, 2, 12, 22, 32,
                                            3, 13, 23, 33, 4, 14, 24, 34};
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, colors);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8UI, 2, 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    std::array<float, 32> arrayTexels;
    for (size_t i = 0; i < 8; ++i)
    {
        arrayTexels[i * 4]     = float(i < 4 ? 10 + i : 16 + i);
        arrayTexels[i * 4 + 1] = 0;
        arrayTexels[i * 4 + 2] = 0;
        arrayTexels[i * 4 + 3] = 1;
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, layers);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA32F, 2, 2, 2);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 2, 2, 2, GL_RGBA, GL_FLOAT,
                    arrayTexels.data());
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const std::array<float, 4> depthValues = {.125f, .375f, .625f, .875f};
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, depths);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, 2, 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_DEPTH_COMPONENT, GL_FLOAT, depthValues.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LESS);
    const std::array<uint32_t, 24> gathered = {23, 24, 22, 21, 22, 21, 23, 24, 22, 23, 21, 20,
                                               12, 13, 11, 10, 1,  1,  0,  0,  0,  0,  1,  1};
    std::array<uint32_t, 56> expected, initial;
    expected.fill(0xcdcdcdcdu);
    initial.fill(0xcdcdcdcdu);
    std::copy(gathered.begin(), gathered.end(), expected.begin() + 16);
    GLBuffer output;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, output);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, output);
    for (GLuint active : {program.get(), binary.get()})
    {
        SCOPED_TRACE(active);
        glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
        glUseProgram(active);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t word = 0; word < expected.size(); ++word)
        {
            EXPECT_EQ(actual[word], expected[word]) << word;
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    }
}

// Keep the quadrant of atan(y,x) when x is either sign of zero. Inputs
// come from storage so constant folding cannot hide fast-math edge cases.
TEST_P(ComputeDispatchTestMetal, AtanZeroAbscissaAndBinary)
{
    constexpr char source[] = R"(#version 310 es
        precision lowp float;
        precision highp int;
        layout(local_size_x=1) in;
        layout(std430,binding=3) readonly buffer Input { vec2 values[]; } inputData;
        layout(std430,binding=0) buffer Output {
            uvec4 prefix[4]; float values[6]; uvec4 suffix[4];
        } outputData;
        void main() {
            uint i=gl_GlobalInvocationID.x;
            outputData.values[i]=atan(inputData.values[i].x,inputData.values[i].y);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLProgram binary;
    reloadProgram(program, binary);
    const std::array<float, 12> inputs  = {1, 0.0f, 1, -0.0f, -1, 0.0f, -1, -0.0f, 2, 2, 2, -2};
    constexpr float pi                  = 3.14159265358979323846f;
    const std::array<float, 6> expected = {pi / 2, pi / 2, -pi / 2, -pi / 2, pi / 4, 3 * pi / 4};
    GLBuffer input, output;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, input);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(inputs), inputs.data(), GL_STATIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, input);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, output);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, output);
    std::array<uint32_t, 40> initial;
    initial.fill(0xcdcdcdcdu);
    for (GLuint active : {program.get(), binary.get()})
    {
        glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
        glUseProgram(active);
        glDispatchCompute(6, 1, 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(initial), GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t i = 0; i < initial.size(); ++i)
        {
            if (i >= 16 && i < 22)
            {
                float angle;
                memcpy(&angle, actual + i, sizeof(angle));
                EXPECT_NEAR(angle, expected[i - 16], 0.001f) << i;
            }
            else
            {
                EXPECT_EQ(actual[i], initial[i]) << i;
            }
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    }
}

// Validate the complete command interval without encoding a native draw. This
// also reproduces missing frontend checks safely with Metal validation enabled.
TEST_P(ComputeDispatchTestMetal, MultiDrawCommandRanges)
{
    constexpr char vertex[]   = R"(#version 310 es
        void main() { gl_Position=vec4(0,0,0,1); }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(1); }
    )";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    glUseProgram(program);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer commands, indices;
    const std::array<uint32_t, 16> zeros = {};
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(zeros), zeros.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(zeros), zeros.data(), GL_STATIC_DRAW);
    auto *display          = static_cast<egl::Display *>(getEGLWindow()->getDisplay());
    const gl::ContextID id = {
        static_cast<GLuint>(reinterpret_cast<uintptr_t>(getEGLWindow()->getContext()))};
    gl::Context *context = display->getContext(id);
    ASSERT_NE(context, nullptr);
    ASSERT_GL_NO_ERROR();
    for (bool indexed : {false, true})
    {
        SCOPED_TRACE(indexed);
        const GLsizei commandSize = indexed ? 20 : 16;
        auto validate = [&](uintptr_t offset, GLsizei count, GLsizei stride, bool expected,
                            GLenum error) {
            SCOPED_TRACE(offset);
            SCOPED_TRACE(count);
            SCOPED_TRACE(stride);
            const void *at = reinterpret_cast<const void *>(offset);
            const bool actual =
                indexed ? gl::ValidateMultiDrawElementsIndirectEXT(
                              context, angle::EntryPoint::GLMultiDrawElementsIndirectEXT,
                              gl::PrimitiveMode::Triangles, gl::DrawElementsType::UnsignedInt, at,
                              count, stride)
                        : gl::ValidateMultiDrawArraysIndirectEXT(
                              context, angle::EntryPoint::GLMultiDrawArraysIndirectEXT,
                              gl::PrimitiveMode::Triangles, at, count, stride);
            EXPECT_EQ(actual, expected);
            EXPECT_GL_ERROR(error);
        };
        validate(64 - commandSize, 1, 0, true, GL_NO_ERROR);
        validate(0, 64 / commandSize, 0, true, GL_NO_ERROR);
        validate(0, 64 / commandSize + 1, 0, false, GL_INVALID_OPERATION);
        validate(0, 2, 64, false, GL_INVALID_OPERATION);
        validate(commandSize * 2, 3, -commandSize, false, GL_INVALID_VALUE);
        validate(commandSize, 3, -commandSize, false, GL_INVALID_VALUE);
        validate(0, 3, 4, true, GL_NO_ERROR);
        validate(8, 3, -4, false, GL_INVALID_VALUE);
        validate(0, 1, std::numeric_limits<GLsizei>::min(), false, GL_INVALID_VALUE);
        validate(0, std::numeric_limits<GLsizei>::max(), std::numeric_limits<GLsizei>::max() - 3,
                 false, GL_INVALID_OPERATION);
        validate(std::numeric_limits<uintptr_t>::max() - 3, 1, 0, false, GL_INVALID_OPERATION);
        validate(2, 1, 0, false, GL_INVALID_VALUE);
        validate(0, 0, 0, false, GL_INVALID_VALUE);
        validate(0, -1, 0, false, GL_INVALID_VALUE);
        validate(0, 1, 2, false, GL_INVALID_VALUE);

        // The public entry point must reject the entire invalid sequence before
        // encoding any native command. Negative strides are rejected; valid
        // overlapping packets are zero-filled and produce no fragments.
        auto draw = [&](uintptr_t offset, GLsizei count, GLsizei stride) {
            const void *at = reinterpret_cast<const void *>(offset);
            if (indexed)
            {
                glMultiDrawElementsIndirectEXT(GL_TRIANGLES, GL_UNSIGNED_INT, at, count, stride);
            }
            else
            {
                glMultiDrawArraysIndirectEXT(GL_TRIANGLES, at, count, stride);
            }
        };
        draw(0, 64 / commandSize + 1, 0);
        EXPECT_GL_ERROR(GL_INVALID_OPERATION);
        draw(0, 2, 64);
        EXPECT_GL_ERROR(GL_INVALID_OPERATION);
        draw(commandSize, 3, -commandSize);
        EXPECT_GL_ERROR(GL_INVALID_VALUE);
        draw(commandSize * 2, 3, -commandSize);
        EXPECT_GL_ERROR(GL_INVALID_VALUE);
        draw(0, 3, 4);
        EXPECT_GL_NO_ERROR();
        draw(8, 3, -4);
        EXPECT_GL_ERROR(GL_INVALID_VALUE);
    }
}

// The cached native render-pass descriptor survives encoder restarts. Changing
// from attachmentless rendering to an MSAA attachment must replace its samples.
TEST_P(ComputeDispatchTestMetal, AttachmentlessToMultisampleRenderPass)
{
    constexpr char vertex[]   = R"(#version 310 es
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=vec4(p,0,1);
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(0,1,0,1); }
    )";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    glUseProgram(program);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLFramebuffer target, resolve;
    GLRenderbuffer multisample, single;
    glBindRenderbuffer(GL_RENDERBUFFER, multisample);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, 16, 16);
    glBindRenderbuffer(GL_RENDERBUFFER, single);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 16, 16);
    glBindFramebuffer(GL_FRAMEBUFFER, resolve);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, single);
    ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 16, 16);
    for (GLint samples : {1, 4, 1, 2, 4, 1})
    {
        SCOPED_TRACE(samples);
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 0);
        glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, 16);
        glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, 16);
        glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_SAMPLES, samples);
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                                  multisample);
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolve);
        glBlitFramebuffer(0, 0, 16, 16, 0, 0, 16, 16, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, resolve);
        ASSERT_GL_NO_ERROR();
        EXPECT_PIXEL_RECT_EQ(0, 0, 16, 16, GLColor::green);
    }
}

// A GPU producer supplies std140 graphics uniforms whose native Metal layout
// requires matrix transposition, array repacking and boolean normalization.
TEST_P(ComputeDispatchTestMetal, GPUWrittenGraphicsUniformConversionAndBinary)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Allocation { uint words[]; } allocation;
        layout(std430,binding=1) buffer Commands { uint words[]; } commands;
        uniform uint base;
        uniform highp float seed;
        void put(uint word, float value) { allocation.words[base+word]=floatBitsToUint(value); }
        void main() {
            for (uint row=0u; row<3u; ++row)
                for (uint col=0u; col<2u; ++col)
                    put(row*4u+col, seed+float(col*3u+row+1u));
            allocation.words[base+12u]=0u;
            allocation.words[base+13u]=0x80000000u;
            allocation.words[base+14u]=0x01000000u;
            put(15u,seed+7.0);
            for (uint component=0u; component<4u; ++component)
                put(16u+component,seed+float(8u+component));
            for (uint element=0u; element<2u; ++element) {
                for (uint component=0u; component<2u; ++component)
                    put(20u+element*4u+component,seed+float(12u+element*2u+component));
                for (uint row=0u; row<2u; ++row)
                    for (uint col=0u; col<3u; ++col)
                        put(28u+element*8u+row*4u+col,
                            seed+float(20u+element*6u+col*2u+row));
            }
            for (uint component=0u; component<20u; ++component)
                put(44u+component,seed+float(40u+component));
            commands.words[0]=3u; commands.words[1]=1u;
            commands.words[2]=0u; commands.words[3]=0u;
        }
    )";
    const std::string block   = R"(
        layout(std140,row_major,binding=5) uniform Data {
            mat2x3 basis;
            bvec3 enabled;
            float weight;
            vec3 paint;
            float alpha;
            vec2 steps[2];
            mat3x2 rotations[2];
            vec4 tail[5];
        } data;
        uniform float expectedSeed;
        bool validData() {
            bool valid=all(equal(data.enabled,bvec3(false,true,true))) &&
                data.weight==expectedSeed+7.0 && data.alpha==expectedSeed+11.0;
            for (int row=0; row<3; ++row)
                for (int col=0; col<2; ++col)
                    valid=valid && data.basis[col][row]==expectedSeed+float(col*3+row+1);
            for (int component=0; component<3; ++component)
                valid=valid && data.paint[component]==expectedSeed+float(8+component);
            for (int element=0; element<2; ++element) {
                for (int component=0; component<2; ++component)
                    valid=valid && data.steps[element][component]==expectedSeed+float(12+element*2+component);
                for (int row=0; row<2; ++row)
                    for (int col=0; col<3; ++col)
                        valid=valid && data.rotations[element][col][row]==expectedSeed+float(20+element*6+col*2+row);
            }
            for (int element=0; element<5; ++element)
                for (int component=0; component<4; ++component)
                    valid=valid && data.tail[element][component]==expectedSeed+float(40+element*4+component);
            return valid;
        }
    )";
    const std::string vertex =
        std::string("#version 310 es\nprecision highp float;\n") + block + R"(
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=validData() ? vec4(p,0,1) : vec4(3,3,0,1);
        }
    )";
    const std::string fragment =
        std::string("#version 310 es\nprecision highp float;\n") + block + R"(
        out vec4 color;
        void main() { color=validData() ? vec4(0,1,0,1) : vec4(1,0,0,1); }
    )";
    constexpr char markerVertex[]   = R"(#version 310 es
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=vec4(p,0,1);
        }
    )";
    constexpr char markerFragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(0,0,1,1); }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex.c_str(), fragment.c_str());
    ANGLE_GL_PROGRAM(marker, markerVertex, markerFragment);
    GLProgram restored;
    GLBuffer allocation, commands;
    GLVertexArray vao;
    glBindVertexArray(vao);
    std::array<uint32_t, 528> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, commands);
    GLuint active = render;
    for (uint32_t frame = 0; frame < 6; ++frame)
    {
        SCOPED_TRACE(frame);
        if (frame == 3)
        {
            reloadProgram(render, restored);
            active = restored;
        }
        const uint32_t offset = frame % 3 == 2 ? 768 : 256;
        const uint32_t base   = offset / 4;
        const float seed      = 17.0f + frame * 7.0f;
        auto put              = [&](uint32_t word, float value) {
            std::memcpy(&expected[base + word], &value, sizeof(value));
        };
        for (uint32_t row = 0; row < 3; ++row)
        {
            for (uint32_t col = 0; col < 2; ++col)
            {
                put(row * 4 + col, seed + col * 3 + row + 1);
            }
        }
        expected[base + 12] = 0;
        expected[base + 13] = 0x80000000u;
        expected[base + 14] = 0x01000000u;
        put(15, seed + 7);
        for (uint32_t component = 0; component < 4; ++component)
        {
            put(16 + component, seed + 8 + component);
        }
        for (uint32_t element = 0; element < 2; ++element)
        {
            for (uint32_t component = 0; component < 2; ++component)
            {
                put(20 + element * 4 + component, seed + 12 + element * 2 + component);
            }
            for (uint32_t row = 0; row < 2; ++row)
            {
                for (uint32_t col = 0; col < 3; ++col)
                {
                    put(28 + element * 8 + row * 4 + col, seed + 20 + element * 6 + col * 2 + row);
                }
            }
        }
        for (uint32_t component = 0; component < 20; ++component)
        {
            put(44 + component, seed + 40 + component);
        }

        glUseProgram(compute);
        glUniform1ui(glGetUniformLocation(compute, "base"), base);
        glUniform1f(glGetUniformLocation(compute, "seed"), seed);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_UNIFORM_BARRIER_BIT | GL_COMMAND_BARRIER_BIT |
                        GL_BUFFER_UPDATE_BARRIER_BIT);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(marker);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glScissor(1, 1, 15, 15);
        glUseProgram(active);
        const GLuint blockIndex = glGetUniformBlockIndex(active, "Data");
        ASSERT_NE(blockIndex, GL_INVALID_INDEX);
        GLint blockSize = 0;
        glGetActiveUniformBlockiv(active, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
        ASSERT_EQ(blockSize, 256);
        glUniformBlockBinding(active, blockIndex, 7);
        glBindBufferRange(GL_UNIFORM_BUFFER, 7, allocation, offset, 256);
        glUniform1f(glGetUniformLocation(active, "expectedSeed"), seed);
        if (frame & 1)
        {
            glDrawArraysIndirect(GL_TRIANGLES, nullptr);
        }
        else
        {
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        glDisable(GL_SCISSOR_TEST);
        ASSERT_GL_NO_ERROR();
        EXPECT_PIXEL_COLOR_EQ(0, 0, GLColor::blue);
        EXPECT_PIXEL_COLOR_EQ(8, 8, GLColor::green);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t word = 0; word < expected.size(); ++word)
    {
        EXPECT_EQ(actual[word], expected[word]) << "source/guard word " << word;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, GPUIndexedPrimitiveRestartAndProvokingVertex)
{
    constexpr char producer[]       = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Commands { uint words[]; } commands;
        layout(std430,binding=1) buffer Indices { uint words[]; } indices;
        uniform uint indexSize, requestedCount, instances, second;
        uniform bool restarting;
        void main() {
            const uint pattern[14]=uint[14](0xffffffffu,1u,2u,3u,0xffffffffu,
                0xffffffffu,5u,6u,7u,8u,0xffffffffu,9u,10u,0xffffffffu);
            uint mask=indexSize==1u ? 0xffu : indexSize==2u ? 0xffffu : 0xffffffffu;
            for (uint i=0u; i<14u; ++i) {
                uint value=pattern[i]==0xffffffffu ? (restarting || indexSize<4u ? mask : 12u) : pattern[i];
                uint byteOffset=(i+2u)*indexSize;
                uint word=byteOffset/4u, shift=(byteOffset&3u)*8u;
                indices.words[word]=(indices.words[word]&~(mask<<shift))|(value<<shift);
            }
            commands.words[64]=requestedCount; commands.words[65]=instances;
            commands.words[66]=2u; commands.words[67]=0xffffffffu; commands.words[68]=0u;
            commands.words[second]=0u; commands.words[second+1u]=instances;
            commands.words[second+2u]=2u; commands.words[second+3u]=0xffffffffu;
            commands.words[second+4u]=0u;
        }
    )";
    constexpr char vertex[]         = R"(#version 310 es
        flat out highp int identity;
        void main() {
            const vec2 p[12]=vec2[12](vec2(-.9,-.9),vec2(-.1,-.9),vec2(-.9,-.1),vec2(-.1,-.1),
                vec2(.1,-.9),vec2(.9,-.9),vec2(.1,-.1),vec2(.9,-.1),
                vec2(-.9,.1),vec2(-.1,.1),vec2(-.9,.9),vec2(-.1,.9));
            // With restart disabled, the all-ones byte/short index remains a
            // valid vertex. baseVertex=-1 makes those IDs 254 and 65534.
            int vertex=gl_VertexID==254 || gl_VertexID==65534 ? 11 : gl_VertexID;
            gl_Position=vec4(p[vertex]*.45+vec2(gl_InstanceID==0 ? -.5 : .5,0),0,1);
            gl_PointSize=1.0;
            identity=vertex+gl_InstanceID*12;
        }
    )";
    constexpr char fragment[]       = R"(#version 310 es
        precision highp float;
        flat in highp int identity;
        out vec4 color;
        void main() { color=vec4(float(identity&3)/3.0,float((identity>>2)&3)/3.0,1,.5); }
    )";
    constexpr char markerVertex[]   = R"(#version 310 es
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=vec4(p,0,1);
        }
    )";
    constexpr char markerFragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(0,0,1,1); }
    )";
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_multi_draw_indirect"));
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_ANGLE_provoking_vertex"));
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    ANGLE_GL_PROGRAM(marker, markerVertex, markerFragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer commands, indices, referenceIndices;
    std::array<uint32_t, 96> expectedCommands;
    std::array<uint32_t, 16> expectedIndices;
    expectedCommands.fill(0xcdcdcdcdu);
    expectedIndices.fill(0xcdcdcdcdu);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(expectedCommands), expectedCommands.data(),
                 GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, commands);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(expectedIndices), expectedIndices.data(),
                 GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, indices);
    const std::array<uint32_t, 14> pattern = {
        UINT32_MAX, 1, 2, 3, UINT32_MAX, UINT32_MAX, 5, 6, 7, 8, UINT32_MAX, 9, 10, UINT32_MAX};
    auto beginFrame = [&]() {
        glDisable(GL_BLEND);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(marker);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(render);
    };
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    uint32_t frames = 0;
    for (GLenum provoking : {GL_FIRST_VERTEX_CONVENTION_ANGLE, GL_LAST_VERTEX_CONVENTION_ANGLE})
    {
        glProvokingVertexANGLE(provoking);
        for (bool restarting : {false, true})
        {
            if (restarting)
            {
                glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            }
            else
            {
                glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            }
            for (GLenum type : {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT})
            {
                const uint32_t indexSize = type == GL_UNSIGNED_BYTE    ? 1
                                           : type == GL_UNSIGNED_SHORT ? 2
                                                                       : 4;
                const uint32_t mask      = indexSize == 1   ? 0xffu
                                           : indexSize == 2 ? 0xffffu
                                                            : UINT32_MAX;
                std::array<uint32_t, 14> reference;
                for (size_t i = 0; i < pattern.size(); ++i)
                {
                    reference[i] =
                        pattern[i] == UINT32_MAX ? (restarting ? UINT32_MAX : 11u) : pattern[i] - 1;
                }
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, referenceIndices);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(reference), reference.data(),
                             GL_DYNAMIC_DRAW);
                for (GLenum mode : {GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES,
                                    GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN})
                {
                    for (uint32_t scenario = 0; scenario < 5; ++scenario)
                    {
                        SCOPED_TRACE(::testing::Message()
                                     << "mode=" << mode << " type=" << type
                                     << " restart=" << restarting << " provoking=" << provoking
                                     << " scenario=" << scenario);
                        if (std::getenv("ANGLE_TRACE_INDEXED_TEST"))
                        {
                            std::cout << "Indexed case " << frames << " mode=" << mode
                                      << " type=" << type << " restart=" << restarting
                                      << " provoking=" << provoking << " scenario=" << scenario
                                      << std::endl;
                        }
                        const bool multi         = scenario == 1 || scenario >= 3;
                        const uint32_t count     = scenario == 2 ? 0 : scenario == 3 ? 2 : 14;
                        const uint32_t instances = scenario == 4 ? 0 : 2;
                        const uint32_t stride    = frames & 1 ? 32 : 0;
                        const uint32_t second    = 64 + (stride ? stride : 20) / 4;
                        for (uint32_t i = 0; i < pattern.size(); ++i)
                        {
                            const uint32_t value = pattern[i] == UINT32_MAX
                                                       ? (restarting || indexSize < 4 ? mask : 12u)
                                                       : pattern[i];
                            const uint32_t byteOffset = (i + 2) * indexSize;
                            const uint32_t word = byteOffset / 4, shift = (byteOffset & 3) * 8;
                            expectedIndices[word] =
                                (expectedIndices[word] & ~(mask << shift)) | (value << shift);
                        }
                        for (uint32_t command : {64u, second})
                        {
                            expectedCommands[command]     = command == 64 ? count : 0;
                            expectedCommands[command + 1] = instances;
                            expectedCommands[command + 2] = 2;
                            expectedCommands[command + 3] = UINT32_MAX;
                            expectedCommands[command + 4] = 0;
                        }
                        // The legacy direct fan/loop emulation does not handle all
                        // flat-shading conventions. Assemble those two references
                        // independently using ANGLE_provoking_vertex table 2.12.
                        GLenum referenceMode = mode;
                        std::vector<uint32_t> referenceList(reference.begin(),
                                                            reference.begin() + count);
                        if (mode == GL_TRIANGLE_FAN || mode == GL_LINE_LOOP)
                        {
                            referenceList.clear();
                            std::vector<uint32_t> segment;
                            auto finishSegment = [&]() {
                                if (mode == GL_LINE_LOOP && segment.size() > 1)
                                {
                                    for (size_t element = 0; element < segment.size(); ++element)
                                    {
                                        referenceList.push_back(segment[element]);
                                        referenceList.push_back(
                                            segment[(element + 1) % segment.size()]);
                                    }
                                }
                                else if (mode == GL_TRIANGLE_FAN)
                                {
                                    for (size_t element = 2; element < segment.size(); ++element)
                                    {
                                        if (provoking == GL_FIRST_VERTEX_CONVENTION_ANGLE)
                                        {
                                            referenceList.insert(referenceList.end(),
                                                                 {segment[element - 1],
                                                                  segment[element], segment[0]});
                                        }
                                        else
                                        {
                                            referenceList.insert(referenceList.end(),
                                                                 {segment[0], segment[element - 1],
                                                                  segment[element]});
                                        }
                                    }
                                }
                                segment.clear();
                            };
                            for (uint32_t element = 0; element < count; ++element)
                            {
                                if (restarting && reference[element] == UINT32_MAX)
                                {
                                    finishSegment();
                                }
                                else
                                {
                                    segment.push_back(reference[element]);
                                }
                            }
                            finishSegment();
                            referenceMode = mode == GL_TRIANGLE_FAN ? GL_TRIANGLES : GL_LINES;
                        }
                        beginFrame();
                        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, referenceIndices);
                        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                                     referenceList.size() * sizeof(uint32_t), referenceList.data(),
                                     GL_DYNAMIC_DRAW);
                        // The actual indirect command always executes. Avoid asking
                        // legacy direct conversion to allocate an empty primitive list.
                        const size_t minimum =
                            referenceMode == GL_POINTS                                    ? 1
                            : referenceMode == GL_LINES || referenceMode == GL_LINE_STRIP ? 2
                                                                                          : 3;
                        size_t run    = 0;
                        bool complete = false;
                        for (uint32_t value : referenceList)
                        {
                            if (restarting && value == UINT32_MAX)
                            {
                                run = 0;
                            }
                            else if (++run >= minimum)
                            {
                                complete = true;
                            }
                        }
                        if (complete && instances != 0)
                        {
                            glDrawElementsInstanced(referenceMode,
                                                    static_cast<GLsizei>(referenceList.size()),
                                                    GL_UNSIGNED_INT, nullptr, instances);
                        }
                        std::array<GLColor, 256> expectedImage, actualImage;
                        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, expectedImage.data());
                        glUseProgram(compute);
                        glUniform1ui(glGetUniformLocation(compute, "indexSize"), indexSize);
                        glUniform1ui(glGetUniformLocation(compute, "requestedCount"), count);
                        glUniform1ui(glGetUniformLocation(compute, "instances"), instances);
                        glUniform1ui(glGetUniformLocation(compute, "second"), second);
                        glUniform1i(glGetUniformLocation(compute, "restarting"), restarting);
                        glDispatchCompute(1, 1, 1);
                        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT |
                                        GL_SHADER_STORAGE_BARRIER_BIT |
                                        GL_BUFFER_UPDATE_BARRIER_BIT);

                        beginFrame();
                        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
                        if (multi)
                        {
                            glMultiDrawElementsIndirectEXT(
                                mode, type, reinterpret_cast<const void *>(256), 2, stride);
                        }
                        else
                        {
                            glDrawElementsIndirect(mode, type, reinterpret_cast<const void *>(256));
                        }
                        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, actualImage.data());
                        ASSERT_GL_NO_ERROR();
                        ASSERT_EQ(actualImage[0], GLColor::blue);
                        for (size_t pixel = 0; pixel < actualImage.size(); ++pixel)
                        {
                            ASSERT_EQ(actualImage[pixel], expectedImage[pixel])
                                << "pixel " << pixel;
                        }
                        if (scenario < 2)
                        {
                            size_t visible = 0;
                            for (const auto &pixel : expectedImage)
                            {
                                visible += pixel != GLColor::red && pixel != GLColor::blue;
                            }
                            ASSERT_GT(visible, 0u);
                        }
                        ++frames;
                    }
                }
            }
        }
    }
    EXPECT_EQ(frames, 420u);
    RecordProperty("ComparedFrames", frames);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, indices);
    auto *actualIndices = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expectedIndices), GL_MAP_READ_BIT));
    ASSERT_NE(actualIndices, nullptr);
    for (size_t i = 0; i < expectedIndices.size(); ++i)
    {
        EXPECT_EQ(actualIndices[i], expectedIndices[i]) << "source index/guard word " << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, commands);
    auto *actualCommands = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expectedCommands), GL_MAP_READ_BIT));
    ASSERT_NE(actualCommands, nullptr);
    for (size_t i = 0; i < expectedCommands.size(); ++i)
    {
        EXPECT_EQ(actualCommands[i], expectedCommands[i]) << "source command/guard word " << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, NullImagesClearBindingsBinaryAndDeletion)
{
    constexpr char source[] = R"(#version 310 es
        precision highp float;
        precision highp int;
        layout(local_size_x=1) in;
        layout(r32ui,binding=0) uniform highp uimage2D planar;
        layout(r32i,binding=1) uniform highp iimage3D volume;
        layout(r32f,binding=2) uniform highp image2DArray layers;
        layout(r32ui,binding=3) uniform highp uimageCube faces;
        layout(std430,binding=0) buffer Results { uvec4 records[]; } result;
        uniform uint phase;
        void main() {
            uint base=phase*12u;
            result.records[base]=uvec4(uvec2(imageSize(planar)),0u,0u);
            result.records[base+1u]=uvec4(uvec3(imageSize(volume)),0u);
            result.records[base+2u]=uvec4(uvec3(imageSize(layers)),0u);
            result.records[base+3u]=uvec4(uvec2(imageSize(faces)),0u,0u);
            result.records[base+4u]=imageLoad(planar,ivec2(0));
            result.records[base+5u]=uvec4(imageLoad(volume,ivec3(0)));
            result.records[base+6u]=floatBitsToUint(imageLoad(layers,ivec3(0)));
            result.records[base+7u]=imageLoad(faces,ivec3(0));
            imageStore(planar,ivec2(0),uvec4(101u+phase*11u,0u,0u,1u));
            imageStore(volume,ivec3(0),ivec4(-int(201u+phase*13u),0,0,1));
            imageStore(layers,ivec3(0),vec4(.5+float(phase),0,0,1));
            imageStore(faces,ivec3(0),uvec4(301u+phase*17u,0u,0u,1u));
            memoryBarrierImage();
            result.records[base+8u]=imageLoad(planar,ivec2(0));
            result.records[base+9u]=uvec4(imageLoad(volume,ivec3(0)));
            result.records[base+10u]=floatBitsToUint(imageLoad(layers,ivec3(0)));
            result.records[base+11u]=imageLoad(faces,ivec3(0));
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLProgram restored;
    GLTexture planarTexture, volumeTexture, layerTexture, cubeTexture;
    GLBuffer allocation;
    std::array<uint32_t, 512> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 5 * 12 * 16);
    auto floatWord = [](float value) {
        uint32_t word;
        std::memcpy(&word, &value, sizeof(word));
        return word;
    };
    auto record = [&](uint32_t phaseIndex, uint32_t entry, std::array<uint32_t, 4> words) {
        const size_t offset = 256 / 4 + (phaseIndex * 12 + entry) * 4;
        std::copy(words.begin(), words.end(), expected.begin() + offset);
    };
    auto bindImages = [&](bool bound) {
        glBindImageTexture(0, bound ? planarTexture.get() : 0, 0, GL_FALSE, 0, GL_READ_WRITE,
                           GL_R32UI);
        glBindImageTexture(1, bound ? volumeTexture.get() : 0, 0, GL_TRUE, 0, GL_READ_WRITE,
                           GL_R32I);
        glBindImageTexture(2, bound ? layerTexture.get() : 0, 0, GL_TRUE, 0, GL_READ_WRITE,
                           GL_R32F);
        glBindImageTexture(3, bound ? cubeTexture.get() : 0, 0, GL_TRUE, 0, GL_READ_WRITE,
                           GL_R32UI);
    };
    GLuint active = program;
    for (uint32_t phaseIndex = 0; phaseIndex < 5; ++phaseIndex)
    {
        SCOPED_TRACE(phaseIndex);
        const bool bound = phaseIndex == 1 || phaseIndex == 3;
        if (phaseIndex == 1)
        {
            const uint32_t planarValue = 11, cubeValue = 17;
            const int32_t volumeValue = -13;
            const float layerValue    = .5f;
            glBindTexture(GL_TEXTURE_2D, planarTexture);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 1, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT,
                            &planarValue);
            glBindTexture(GL_TEXTURE_3D, volumeTexture);
            glTexStorage3D(GL_TEXTURE_3D, 1, GL_R32I, 1, 1, 1);
            glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 1, 1, 1, GL_RED_INTEGER, GL_INT,
                            &volumeValue);
            glBindTexture(GL_TEXTURE_2D_ARRAY, layerTexture);
            glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, 1, 1, 1);
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 1, 1, 1, GL_RED, GL_FLOAT,
                            &layerValue);
            glBindTexture(GL_TEXTURE_CUBE_MAP, cubeTexture);
            glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_R32UI, 1, 1);
            for (uint32_t face = 0; face < 6; ++face)
            {
                glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 1, 1,
                                GL_RED_INTEGER, GL_UNSIGNED_INT, &cubeValue);
            }
        }
        if (phaseIndex == 3)
        {
            reloadProgram(program, restored);
            active = restored;
        }
        if (phaseIndex == 4)
        {
            // Delete while the preceding dispatch is still queued. GL detaches
            // the units, and command tracking must keep the old views alive.
            planarTexture.reset();
            volumeTexture.reset();
            layerTexture.reset();
            cubeTexture.reset();
            for (uint32_t unit = 0; unit < 4; ++unit)
            {
                GLint name = -1;
                glGetIntegeri_v(GL_IMAGE_BINDING_NAME, unit, &name);
                EXPECT_EQ(name, 0);
            }
        }
        else
        {
            bindImages(bound);
        }
        glUseProgram(active);
        glUniform1ui(glGetUniformLocation(active, "phase"), phaseIndex);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                        GL_BUFFER_UPDATE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
        for (uint32_t image = 0; image < 4; ++image)
        {
            record(phaseIndex, image,
                   !bound                     ? std::array<uint32_t, 4>{0, 0, 0, 0}
                   : image == 0 || image == 3 ? std::array<uint32_t, 4>{1, 1, 0, 0}
                                              : std::array<uint32_t, 4>{1, 1, 1, 0});
            if (!bound)
            {
                record(phaseIndex, image + 4, {0, 0, 0, 0});
                record(phaseIndex, image + 8, {0, 0, 0, 0});
            }
        }
        if (bound)
        {
            record(phaseIndex, 4, {phaseIndex == 1 ? 11u : 112u, 0, 0, 1});
            record(phaseIndex, 5, {static_cast<uint32_t>(phaseIndex == 1 ? -13 : -214), 0, 0, 1});
            record(phaseIndex, 6, {floatWord(phaseIndex == 1 ? .5f : 1.5f), 0, 0, floatWord(1)});
            record(phaseIndex, 7, {phaseIndex == 1 ? 17u : 318u, 0, 0, 1});
            record(phaseIndex, 8, {101u + phaseIndex * 11u, 0, 0, 1});
            record(phaseIndex, 9,
                   {static_cast<uint32_t>(-static_cast<int32_t>(201 + phaseIndex * 13)), 0, 0, 1});
            record(phaseIndex, 10, {floatWord(.5f + phaseIndex), 0, 0, floatWord(1)});
            record(phaseIndex, 11, {301u + phaseIndex * 17u, 0, 0, 1});
        }
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t word = 0; word < expected.size(); ++word)
    {
        EXPECT_EQ(actual[word], expected[word]) << "image result/source/guard word " << word;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// GPU array commands have no CPU-readable count. Compare primitive conversion
// against independent list assembly for finite and unbounded attribute layouts.
TEST_P(ComputeDispatchTestMetal, GPUArrayPrimitiveConversionAndAttributeBounds)
{
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_multi_draw_indirect"));
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_base_instance"));
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_ANGLE_provoking_vertex"));
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Commands { uint words[]; } commands;
        uniform uint base, count, instances, stride, multi, baseInstance;
        void main() {
            for(uint draw=0u;draw<1u+multi;++draw) {
                uint at=base+draw*stride;
                commands.words[at]=count; commands.words[at+1u]=instances;
                commands.words[at+2u]=3u+8u*draw; commands.words[at+3u]=baseInstance;
            }
        }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        layout(location=0) in vec2 position;
        uniform int fetchMode, referenceBase;
        flat out int identity;
        void main() {
            int i=gl_VertexID;
            vec2 p=vec2(float(i%4)*.5-.75,float((i/4)%4)*.5-.75);
            p=(fetchMode==1 || fetchMode==4 || fetchMode==5) ? position :
                p+(fetchMode>1 ? position : vec2(0));
            if(fetchMode==-2) p+=vec2(.0625,.03125)*float(gl_InstanceID+referenceBase);
            if(fetchMode==-6) p+=vec2(.0625,.03125)*float(gl_InstanceID/3+referenceBase);
            if(fetchMode==-7) p+=vec2(.0625,.03125)*float(referenceBase);
            if(fetchMode==-3) p+=vec2(.0625,.03125);
            gl_Position=vec4(p+vec2(float(gl_InstanceID)*.03,0),0,1);
            gl_PointSize=1.; identity=i;
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        flat in int identity;
        out vec4 color;
        void main() { color=vec4(float(identity&3)/3.,float((identity>>2)&3)/3.,1,.5); }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLProgram binary;
    reloadProgram(render, binary);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer positions, offsets, relative, fixed, commands, minimal, reference;
    std::array<float, 128> points;
    for (size_t i = 0; i < 64; ++i)
    {
        points[2 * i]     = float(i % 4) * .5f - .75f;
        points[2 * i + 1] = float((i / 4) % 4) * .5f - .75f;
    }
    glBindBuffer(GL_ARRAY_BUFFER, positions);
    glBufferData(GL_ARRAY_BUFFER, sizeof(points), points.data(), GL_STATIC_DRAW);
    std::array<float, 256> relativePoints;
    std::array<int32_t, 256> fixedPoints;
    relativePoints.fill(12345.f);
    fixedPoints.fill(0x13579bdf);
    for (size_t i = 0; i < 64; ++i)
    {
        relativePoints[4 * i + 2] = points[2 * i];
        relativePoints[4 * i + 3] = points[2 * i + 1];
        fixedPoints[4 * i + 1]    = static_cast<int32_t>(points[2 * i] * 65536.f);
        fixedPoints[4 * i + 2]    = static_cast<int32_t>(points[2 * i + 1] * 65536.f);
    }
    glBindBuffer(GL_ARRAY_BUFFER, relative);
    glBufferData(GL_ARRAY_BUFFER, sizeof(relativePoints), relativePoints.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, fixed);
    glBufferData(GL_ARRAY_BUFFER, sizeof(fixedPoints), fixedPoints.data(), GL_STATIC_DRAW);
    std::array<float, 16> displacement;
    for (size_t i = 0; i < 8; ++i)
    {
        displacement[2 * i]     = float(i) * .0625f;
        displacement[2 * i + 1] = float(i) * .03125f;
    }
    glBindBuffer(GL_ARRAY_BUFFER, offsets);
    glBufferData(GL_ARRAY_BUFFER, sizeof(displacement), displacement.data(), GL_STATIC_DRAW);
    glVertexAttribFormat(0, 2, GL_FLOAT, GL_FALSE, 0);
    glVertexAttribBinding(0, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    size_t compared = 0;
    for (GLenum mode : {GL_POINTS, GL_LINES, GL_LINE_LOOP, GL_LINE_STRIP, GL_TRIANGLES,
                        GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN})
    {
        for (int fetchMode = 0; fetchMode < 8; ++fetchMode)
        {
            for (bool last : {false, true})
            {
                for (bool restarting : {false, true})
                {
                    for (uint32_t scenario = 0; scenario < 10; ++scenario)
                    {
                        SCOPED_TRACE(testing::Message() << "mode=" << mode << " fetch=" << fetchMode
                                                        << " last=" << last << " restart="
                                                        << restarting << " scenario=" << scenario);
                        if (std::getenv("ANGLE_TRACE_ARRAY_TEST"))
                        {
                            std::cout << "ARRAY mode=" << mode << " fetch=" << fetchMode
                                      << " last=" << last << " restart=" << restarting
                                      << " scenario=" << scenario << std::endl;
                        }
                        const uint32_t count        = scenario == 3   ? 0u
                                                      : scenario == 4 ? 1u
                                                      : scenario == 5 ? 2u
                                                      : scenario == 6 ? 3u
                                                      : scenario == 7 ? 4u
                                                                      : 14u;
                        const uint32_t instances    = scenario == 9   ? 5u
                                                      : scenario == 8 ? 0u
                                                      : scenario >= 4 ? 1u
                                                                      : 2u;
                        const uint32_t baseInstance = scenario == 9 ? 3u : 0u;
                        const bool multi            = scenario == 1 || scenario == 2;
                        const uint32_t stride       = scenario == 2 ? 8u : 4u;
                        const uint32_t base         = scenario == 0 ? 0u : 64u;
                        const GLuint active         = (scenario & 1u) ? binary.get() : render.get();
                        glUseProgram(active);
                        glUniform1i(glGetUniformLocation(active, "fetchMode"), -fetchMode);
                        glUniform1i(glGetUniformLocation(active, "referenceBase"), baseInstance);
                        glDisableVertexAttribArray(0);
                        glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                        glProvokingVertexANGLE(GL_FIRST_VERTEX_CONVENTION_ANGLE);
                        glClearColor(0, 0, 1, 1);
                        glClear(GL_COLOR_BUFFER_BIT);
                        for (uint32_t draw = 0; draw < 1u + uint32_t(multi); ++draw)
                        {
                            std::vector<uint32_t> list;
                            const uint32_t first = 3u + 8u * draw;
                            auto line            = [&](uint32_t a, uint32_t b) {
                                list.push_back(first + (last ? b : a));
                                list.push_back(first + (last ? a : b));
                            };
                            auto triangle = [&](uint32_t a, uint32_t b, uint32_t c,
                                                uint32_t provoking) {
                                const uint32_t values[3] = {a, b, c};
                                for (uint32_t corner = 0; corner < 3; ++corner)
                                {
                                    list.push_back(first + values[(provoking + corner) % 3]);
                                }
                            };
                            for (uint32_t i = 0; i < count; ++i)
                            {
                                switch (mode)
                                {
                                    case GL_POINTS:
                                        list.push_back(first + i);
                                        break;
                                    case GL_LINES:
                                        if (i % 2)
                                        {
                                            line(i - 1, i);
                                        }
                                        break;
                                    case GL_LINE_STRIP:
                                    case GL_LINE_LOOP:
                                        if (i)
                                        {
                                            line(i - 1, i);
                                        }
                                        break;
                                    case GL_TRIANGLES:
                                        if (i % 3 == 2)
                                        {
                                            triangle(i - 2, i - 1, i, last ? 2u : 0u);
                                        }
                                        break;
                                    case GL_TRIANGLE_STRIP:
                                        if (i >= 2)
                                        {
                                            triangle(i % 2 ? i - 1 : i - 2, i % 2 ? i - 2 : i - 1,
                                                     i,
                                                     last    ? 2u
                                                     : i % 2 ? 1u
                                                             : 0u);
                                        }
                                        break;
                                    case GL_TRIANGLE_FAN:
                                        if (i >= 2)
                                        {
                                            triangle(0, i - 1, i, last ? 2u : 1u);
                                        }
                                        break;
                                }
                            }
                            if (mode == GL_LINE_LOOP && count >= 2)
                            {
                                line(count - 1, 0);
                            }
                            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, reference);
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                                         std::max<size_t>(4, list.size() * 4),
                                         list.empty() ? nullptr : list.data(), GL_STATIC_DRAW);
                            const GLenum nativeMode = mode == GL_POINTS      ? GL_POINTS
                                                      : mode >= GL_TRIANGLES ? GL_TRIANGLES
                                                                             : GL_LINES;
                            if (!list.empty() && instances)
                            {
                                glDrawElementsInstanced(nativeMode, list.size(), GL_UNSIGNED_INT,
                                                        nullptr, instances);
                            }
                        }
                        std::array<GLColor, 256> expectedPixels, actualPixels;
                        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE,
                                     expectedPixels.data());
                        ASSERT_GL_NO_ERROR();
                        std::vector<uint32_t> expectedWords(scenario == 0 ? 4u : 128u, 0xcdcdcdcdu);
                        for (uint32_t draw = 0; draw < 1u + uint32_t(multi); ++draw)
                        {
                            const uint32_t at     = base + draw * stride;
                            expectedWords[at]     = count;
                            expectedWords[at + 1] = instances;
                            expectedWords[at + 2] = 3u + 8u * draw;
                            expectedWords[at + 3] = baseInstance;
                        }
                        const GLuint arguments = scenario == 0 ? minimal.get() : commands.get();
                        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, arguments);
                        std::vector<uint32_t> initial(expectedWords.size(), 0xcdcdcdcdu);
                        glBufferData(GL_DRAW_INDIRECT_BUFFER, initial.size() * 4, initial.data(),
                                     GL_DYNAMIC_DRAW);
                        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, arguments);
                        glUseProgram(compute);
                        for (const auto &uniform : std::array<std::pair<const char *, uint32_t>, 6>{
                                 {{"base", base},
                                  {"count", count},
                                  {"instances", instances},
                                  {"stride", stride},
                                  {"multi", multi ? 1u : 0u},
                                  {"baseInstance", baseInstance}}})
                        {
                            glUniform1ui(glGetUniformLocation(compute, uniform.first),
                                         uniform.second);
                        }
                        glDispatchCompute(1, 1, 1);
                        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
                        // No host readback between command production and the actual draw.
                        glUseProgram(active);
                        glUniform1i(glGetUniformLocation(active, "fetchMode"), fetchMode);
                        if (fetchMode)
                        {
                            glEnableVertexAttribArray(0);
                        }
                        glVertexAttribFormat(0, 2, fetchMode == 5 ? GL_FIXED : GL_FLOAT, GL_FALSE,
                                             fetchMode == 4   ? 8u
                                             : fetchMode == 5 ? 4u
                                                              : 0u);
                        const GLuint vertexBuffer = fetchMode == 1   ? positions.get()
                                                    : fetchMode == 4 ? relative.get()
                                                    : fetchMode == 5 ? fixed.get()
                                                                     : offsets.get();
                        glBindVertexBuffer(0, vertexBuffer, fetchMode == 3 ? 8 : 0,
                                           fetchMode == 3                     ? 0
                                           : fetchMode == 4 || fetchMode == 5 ? 16
                                                                              : 8);
                        glVertexBindingDivisor(0, fetchMode == 2   ? 1u
                                                  : fetchMode == 6 ? 3u
                                                  : fetchMode == 7 ? 0x80000001u
                                                                   : 0u);
                        glProvokingVertexANGLE(last ? GL_LAST_VERTEX_CONVENTION_ANGLE
                                                    : GL_FIRST_VERTEX_CONVENTION_ANGLE);
                        if (restarting)
                        {
                            glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                        }
                        glClear(GL_COLOR_BUFFER_BIT);
                        if (multi)
                        {
                            glMultiDrawArraysIndirectEXT(
                                mode, reinterpret_cast<const void *>(base * 4), 2, stride * 4);
                        }
                        else
                        {
                            glDrawArraysIndirect(mode, reinterpret_cast<const void *>(base * 4));
                        }
                        ASSERT_GL_NO_ERROR();
                        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, actualPixels.data());
                        ASSERT_EQ(actualPixels, expectedPixels);
                        glBindBuffer(GL_SHADER_STORAGE_BUFFER, arguments);
                        const auto *actual = static_cast<const uint32_t *>(glMapBufferRange(
                            GL_SHADER_STORAGE_BUFFER, 0, initial.size() * 4, GL_MAP_READ_BIT));
                        ASSERT_NE(actual, nullptr);
                        for (size_t word = 0; word < expectedWords.size(); ++word)
                        {
                            EXPECT_EQ(actual[word], expectedWords[word])
                                << "command/source/guard word " << word;
                        }
                        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
                        ++compared;
                    }
                }
            }
        }
    }
    EXPECT_EQ(compared, 2240u);
    RecordProperty("ComparedArrayIndirectFrames", compared);
    ASSERT_GL_NO_ERROR();
}

// Boolean storage uses GL uint-sized components even for packed vectors.
// Cover noncanonical inputs, assignment values, swizzles and helper copy-out.
TEST_P(ComputeDispatchTestMetal, BooleanStorageCopiesNormalizeEachComponent)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Allocation { uint words[]; } data;
        void main() {
            data.words[64]=0x80000000u;
            data.words[66]=0u; data.words[67]=0x01000000u;
            data.words[68]=0xffffffffu; data.words[69]=0u; data.words[70]=7u;
            data.words[71]=123u;
            data.words[72]=0u; data.words[73]=7u; data.words[74]=0u;
            data.words[75]=0x80000000u;
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) readonly buffer Input {
            bool one; bvec2 two; bvec3 three; uint tag; bvec4 four;
        } inputData;
        layout(std430,binding=1) buffer Output {
            bool one; bvec2 two; bvec3 three; uint tag; bvec4 four;
        } result;
        void invert(inout bvec3 value) { value=not(value); }
        void main() {
            result.one=inputData.one;
            result.two=inputData.two;
            result.three=inputData.three;
            result.four=inputData.four;
            result.tag=(result.one=inputData.one) &&
                all(equal((result.two=inputData.two),bvec2(false,true))) ? inputData.tag : 0u;
            invert(result.three);
            result.four.yx=inputData.two;
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(produce, producer);
    ANGLE_GL_COMPUTE_PROGRAM(consume, consumer);
    GLProgram binary;
    reloadProgram(consume, binary);
    GLBuffer allocation;
    std::array<uint32_t, 512> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glUseProgram(produce);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 48);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 768, 48);
    glUseProgram(binary);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const std::array<uint32_t, 12> input  = {0x80000000u, 0xcdcdcdcdu, 0u, 0x01000000u,
                                             0xffffffffu, 0u,          7u, 123u,
                                             0u,          7u,          0u, 0x80000000u};
    const std::array<uint32_t, 12> output = {1u, 0xcdcdcdcdu, 0u, 1u, 0u, 1u,
                                             0u, 123u,        1u, 0u, 0u, 1u};
    std::copy(input.begin(), input.end(), expected.begin() + 64);
    std::copy(output.begin(), output.end(), expected.begin() + 192);
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t word = 0; word < expected.size(); ++word)
    {
        EXPECT_EQ(actual[word], expected[word]) << "source/result/guard word " << word;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// Check every byte of the advertised 64 KB UBO, after a GPU producer and
// binary reload, then consume the same storage in both graphics stages.
TEST_P(ComputeDispatchTestMetal, LargeGPUWrittenUniformBlockAllStages)
{
    GLint limit = 0;
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &limit);
    RecordProperty("UniformBlockSize", limit);
    ASSERT_GE(limit, 65536);
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x=256) in;
        layout(std430,binding=0) buffer Data { uvec4 values[]; } data;
        void main() {
            uint i=gl_GlobalInvocationID.x;
            data.values[i]=uvec4(i,i^0x5a5a1234u,~i,i*i);
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x=256) in;
        layout(std140,binding=7) uniform Large { uvec4 values[4096]; } data;
        layout(std430,binding=1) buffer Copy { uvec4 values[]; } result;
        void main() { uint i=gl_GlobalInvocationID.x; result.values[i]=data.values[i]; }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        layout(std140,binding=7) uniform Large { uvec4 values[4096]; } data;
        uniform uint index;
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=vec4(data.values[index].x==index ? p : vec2(4),0,1);
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        layout(std140,binding=7) uniform Large { uvec4 values[4096]; } data;
        uniform highp uint index;
        out vec4 color;
        void main() {
            bool valid=all(equal(data.values[index],uvec4(index,index^0x5a5a1234u,~index,index*index)));
            color=valid ? vec4(0,1,0,1) : vec4(1,0,0,1);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(produce, producer);
    ANGLE_GL_COMPUTE_PROGRAM(consume, consumer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLProgram binary;
    reloadProgram(consume, binary);
    constexpr size_t words = 4096 * 4 + 128;
    std::vector<uint32_t> expected(words, 0xcafebabeu);
    GLBuffer sourceBuffer, resultBuffer;
    for (GLuint buffer : {sourceBuffer.get(), resultBuffer.get()})
    {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, words * 4, expected.data(), GL_DYNAMIC_DRAW);
    }
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sourceBuffer, 256, 65536);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, resultBuffer, 256, 65536);
    glBindBufferRange(GL_UNIFORM_BUFFER, 7, sourceBuffer, 256, 65536);
    glUseProgram(produce);
    glDispatchCompute(16, 1, 1);
    glMemoryBarrier(GL_UNIFORM_BARRIER_BIT);
    glUseProgram(binary);
    glDispatchCompute(16, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glUseProgram(render);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (uint32_t index : {0u, 2048u, 4095u})
    {
        glUniform1ui(glGetUniformLocation(render, "index"), index);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        EXPECT_PIXEL_COLOR_EQ(8, 8, GLColor::green);
    }
    ASSERT_GL_NO_ERROR();
    for (uint32_t i = 0; i < 4096; ++i)
    {
        const size_t offset  = 64 + 4 * i;
        expected[offset]     = i;
        expected[offset + 1] = i ^ 0x5a5a1234u;
        expected[offset + 2] = ~i;
        expected[offset + 3] = i * i;
    }
    for (GLuint buffer : {sourceBuffer.get(), resultBuffer.get()})
    {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, words * 4, GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t word = 0; word < expected.size(); ++word)
        {
            EXPECT_EQ(actual[word], expected[word]) << "buffer " << buffer << " word " << word;
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    }
    ASSERT_GL_NO_ERROR();
}

// Non-layered image2D bindings must alias the original 3D storage, including
// writes observed through a second image in the same invocation.
TEST_P(ComputeDispatchTestMetal, VolumeSliceAliasesArraysAndBinary)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(r32ui,binding=0) uniform highp uimage2D views[1][2];
        layout(r32ui,binding=2) uniform highp uimage3D volume;
        layout(std430,binding=0) buffer Results { uvec4 words[]; } result;
        uniform uint phase;
        uint fetch(highp uimage2D image) { return imageLoad(image,ivec2(0)).x; }
        uint fetchArray(highp uimage2D images[1][2]) { return fetch(images[0][0]); }
        void main() {
            uint base=phase*4u;
            result.words[base]=uvec4(imageSize(views[0][0]),imageSize(views[0][1]));
            result.words[base+1u]=uvec4(fetchArray(views),fetch(views[0][1]),0u,0u);
            imageStore(views[0][0],ivec2(0),uvec4(100u+phase));
            imageStore(views[0][1],ivec2(0),uvec4(200u+phase));
            memoryBarrierImage();
            result.words[base+2u]=uvec4(fetch(views[0][0]),fetch(views[0][1]),
                                      imageLoad(volume,ivec3(0,0,0)).x,
                                      imageLoad(volume,ivec3(0,0,1)).x);
            // Out-of-bounds stores must not cross into a neighboring volume slice.
            imageStore(views[0][0],ivec2(0,2),uvec4(0xffffffffu));
            result.words[base+3u]=uvec4(imageSize(volume),0u);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLProgram binary;
    reloadProgram(program, binary);
    GLTexture volume, planar;
    glBindTexture(GL_TEXTURE_3D, volume);
    glTexStorage3D(GL_TEXTURE_3D, 2, GL_R32UI, 4, 4, 4);
    std::array<uint32_t, 8> initialVolume;
    initialVolume.fill(11u);
    std::fill(initialVolume.begin() + 4, initialVolume.end(), 22u);
    glTexSubImage3D(GL_TEXTURE_3D, 1, 0, 0, 0, 2, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT,
                    initialVolume.data());
    glBindTexture(GL_TEXTURE_2D, planar);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 2, 2);
    const std::array<uint32_t, 4> initialPlanar = {777u, 777u, 777u, 777u};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT,
                    initialPlanar.data());
    GLBuffer allocation;
    std::array<uint32_t, 256> expected;
    expected.fill(0x13579bdfu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 7 * 64);
    uint32_t slice0 = 11u, slice1 = 22u, plane = 777u;
    for (uint32_t phase = 0; phase < 7; ++phase)
    {
        SCOPED_TRACE(phase);
        const GLuint active = phase >= 5 ? binary : program;
        glUseProgram(active);
        glUniform1ui(glGetUniformLocation(active, "phase"), phase);
        // Slice 1/0, 0/1, 1/1, planar/0, null/1, null/1, then deleted/null.
        const bool firstNull       = phase >= 4;
        const bool firstPlanar     = phase == 3;
        const uint32_t firstSlice  = phase == 1 ? 0u : 1u;
        const uint32_t secondSlice = (phase == 0 || phase == 3) ? 0u : 1u;
        glBindImageTexture(0,
                           firstNull     ? 0u
                           : firstPlanar ? planar.get()
                                         : volume.get(),
                           firstPlanar ? 0 : 1, GL_FALSE, firstSlice, GL_READ_WRITE, GL_R32UI);
        glBindImageTexture(1, volume, 1, GL_FALSE, secondSlice, GL_READ_WRITE, GL_R32UI);
        glBindImageTexture(2, volume, 1, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
        const uint32_t before0 = firstNull     ? 0u
                                 : firstPlanar ? plane
                                 : firstSlice  ? slice1
                                               : slice0;
        const uint32_t before1 = secondSlice ? slice1 : slice0;
        if (phase == 6)
        {
            volume.reset();
            for (GLuint unit = 0; unit < 3; ++unit)
            {
                GLint name = -1;
                glGetIntegeri_v(GL_IMAGE_BINDING_NAME, unit, &name);
                EXPECT_EQ(name, 0);
            }
        }
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
        if (phase < 6)
        {
            if (!firstNull)
            {
                if (firstPlanar)
                {
                    plane = 100u + phase;
                }
                else
                {
                    (firstSlice ? slice1 : slice0) = 100u + phase;
                }
            }
            (secondSlice ? slice1 : slice0) = 200u + phase;
        }
        const size_t base                     = 64 + phase * 16;
        const std::array<uint32_t, 16> record = {firstNull ? 0u : 2u,
                                                 firstNull ? 0u : 2u,
                                                 phase == 6 ? 0u : 2u,
                                                 phase == 6 ? 0u : 2u,
                                                 phase == 6 ? 0u : before0,
                                                 phase == 6 ? 0u : before1,
                                                 0u,
                                                 0u,
                                                 firstNull     ? 0u
                                                 : firstPlanar ? plane
                                                 : firstSlice  ? slice1
                                                               : slice0,
                                                 phase == 6    ? 0u
                                                 : secondSlice ? slice1
                                                               : slice0,
                                                 phase == 6 ? 0u : slice0,
                                                 phase == 6 ? 0u : slice1,
                                                 phase == 6 ? 0u : 2u,
                                                 phase == 6 ? 0u : 2u,
                                                 phase == 6 ? 0u : 2u,
                                                 0u};
        std::copy(record.begin(), record.end(), expected.begin() + base);
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t word = 0; word < expected.size(); ++word)
    {
        EXPECT_EQ(actual[word], expected[word]) << "result/guard word " << word;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// Exercise actual GL compilation, linking, remapping, uniforms, program binary
// reload and dispatch. Two SSBO ranges alias one allocation; readback is final.
TEST_P(ComputeDispatchTestMetal, StorageRangesUniformsAndBinary)
{
    RecordProperty("GLVersion", reinterpret_cast<const char *>(glGetString(GL_VERSION)));
    RecordProperty("GLRenderer", reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    RecordProperty("Profile", "internal integration profile; not GLES 3.1 conformance");
    for (auto limit : {GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, GL_MAX_COMPUTE_SHARED_MEMORY_SIZE,
                       GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, GL_MAX_COMPUTE_UNIFORM_BLOCKS,
                       GL_MAX_COMPUTE_IMAGE_UNIFORMS})
    {
        GLint value = 0;
        glGetIntegerv(limit, &value);
        RecordProperty("Limit_" + std::to_string(limit), value);
    }
    GLint units = 0, bindings = 0, blocks = 0;
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &bindings);
    glGetIntegerv(GL_MAX_COMBINED_UNIFORM_BLOCKS, &blocks);
    EXPECT_EQ(units, 48);
    EXPECT_EQ(bindings, 48);
    EXPECT_EQ(blocks, 44);
    RecordProperty("CombinedTextureImageUnits", units);
    RecordProperty("UniformBufferBindings", bindings);
    RecordProperty("CombinedUniformBlocks", blocks);
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 8) in;
        layout(std430, binding = 5) readonly buffer InputData { uint prefix; uint values[]; } inputData;
        layout(std430, binding = 2) buffer OutputData { uvec4 header; uint values[]; } outputData;
        uniform uint scale;
        uniform highp vec4 bias;
        void main() {
            uint i = gl_LocalInvocationIndex;
            bool valid = inputData.values.length() == 8 && outputData.values.length() == 8;
            outputData.values[i] = valid ? (inputData.values[i] + inputData.prefix) * scale + uint(bias.x) : 0xffffffffu;
            if (i == 0u) outputData.header = uvec4(1, 2, 3, 4);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    std::array<uint32_t, 1024> expected;
    expected.fill(0xcdcdcdcdu);
    expected[256 / 4] = 13;
    for (uint32_t i = 0; i < 8; ++i)
    {
        expected[256 / 4 + 1 + i] = 100 + i;
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 5, allocation, 256, 36);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 2, allocation, 768, 48);
    ASSERT_GL_NO_ERROR();
    GLProgram restored;
    GLuint active = program;
    for (uint32_t frame = 0; frame < 4; ++frame)
    {
        if (frame == 2)
        {
            GLint length;
            glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
            ASSERT_GT(length, 0);
            std::vector<uint8_t> bytes(length);
            GLenum format;
            GLsizei written;
            glGetProgramBinary(program, length, &written, &format, bytes.data());
            glProgramBinary(restored, format, bytes.data(), written);
            GLint linked;
            glGetProgramiv(restored, GL_LINK_STATUS, &linked);
            ASSERT_EQ(linked, GL_TRUE);
            active = restored;
        }
        glUseProgram(active);
        glUniform1ui(glGetUniformLocation(active, "scale"), 7 + frame);
        glUniform4f(glGetUniformLocation(active, "bias"), 3, 0, 0, 0);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
    }
    for (uint32_t i = 0; i < 4; ++i)
    {
        expected[768 / 4 + i] = i + 1;
    }
    for (uint32_t i = 0; i < 8; ++i)
    {
        expected[768 / 4 + 4 + i] = (113 + i) * 10 + 3;
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, GPUGeneratedIndirectDispatch)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Arguments { uint prefix[64]; uint x; uint y; uint z; } arguments;
        void main() { arguments.x = 3u; arguments.y = 2u; arguments.z = 2u; }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 4, local_size_y = 3, local_size_z = 2) in;
        layout(std430, binding = 1) buffer Results { uvec4 values[]; } results;
        void main() {
            uvec3 p = gl_GlobalInvocationID;
            uint i = p.x + 12u * (p.y + 6u * p.z);
            bool valid = all(equal(gl_NumWorkGroups, uvec3(3,2,2))) && results.values.length() == 288;
            results.values[i] = uvec4(p, valid ? gl_LocalInvocationIndex : 0xffffffffu);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer);
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    GLBuffer arguments, results;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, arguments);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 512, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, arguments);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 288 * 16, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, results);
    glUseProgram(a);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, arguments);
    glUseProgram(b);
    glDispatchComputeIndirect(256);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 288 * 16, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (uint32_t z = 0; z < 4; ++z)
    {
        for (uint32_t y = 0; y < 6; ++y)
        {
            for (uint32_t x = 0; x < 12; ++x)
            {
                const size_t i = 4 * (x + 12 * (y + 6 * z));
                EXPECT_EQ(actual[i], x);
                EXPECT_EQ(actual[i + 1], y);
                EXPECT_EQ(actual[i + 2], z);
                EXPECT_EQ(actual[i + 3], x % 4 + 4 * (y % 3 + 3 * (z % 2)));
            }
        }
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, SharedAndStorageAtomics)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 64) in;
        layout(std430, binding = 0) buffer Data {
            uint count; int minimum; int maximum; uint mask;
            uint groups[4]; uint tickets[256]; uint globalTickets[256];
        } data;
        shared uint count;
        void main() {
            uint local = gl_LocalInvocationIndex;
            uint index = gl_GlobalInvocationID.x;
            if (local == 0u) count = 0u;
            barrier();
            uint ticket = atomicAdd(count, 1u);
            data.tickets[index] = ticket;
            data.globalTickets[index] = atomicAdd(data.count, 1u);
            atomicMin(data.minimum, int(index) - 128);
            atomicMax(data.maximum, int(index) - 128);
            atomicOr(data.mask, 1u << (index % 32u));
            barrier();
            if (local == 0u) data.groups[gl_WorkGroupID.x] = atomicAdd(count, 0u);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer buffer;
    std::array<uint32_t, 4 + 4 + 256 + 256> initial = {};
    initial[1]                                      = 0x7fffffffu;
    initial[2]                                      = 0x80000000u;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glUseProgram(program);
    glDispatchCompute(4, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(initial), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(actual[0], 256u);
    EXPECT_EQ(static_cast<int32_t>(actual[1]), -128);
    EXPECT_EQ(static_cast<int32_t>(actual[2]), 127);
    EXPECT_EQ(actual[3], 0xffffffffu);
    std::array<bool, 256> globalSeen = {};
    for (uint32_t group = 0; group < 4; ++group)
    {
        EXPECT_EQ(actual[4 + group], 64u);
        std::array<bool, 64> localSeen = {};
        for (uint32_t i = 0; i < 64; ++i)
        {
            uint32_t ticket = actual[8 + group * 64 + i];
            ASSERT_LT(ticket, 64u);
            EXPECT_FALSE(localSeen[ticket]);
            localSeen[ticket] = true;
            uint32_t global   = actual[8 + 256 + group * 64 + i];
            ASSERT_LT(global, 256u);
            EXPECT_FALSE(globalSeen[global]);
            globalSeen[global] = true;
        }
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// The producer writes std140 bytes directly. The consumer changes the UBO's
// GL binding point and reads the same allocation, including bools, array strides,
// vec3 tail packing and a row-major matrix. Only final validation maps the buffer.
TEST_P(ComputeDispatchTestMetal, GPUWrittenUniformBuffer)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std140, row_major, binding = 0) buffer Data {
            bool enabled; uint prefix; vec3 normal; float weight;
            float coefficients[3]; mat2 matrix;
        } data;
        void main() {
            data.enabled = true; data.prefix = 13u;
            data.normal = vec3(2,3,4); data.weight = 7.0;
            data.coefficients[0] = 11.0; data.coefficients[1] = 17.0; data.coefficients[2] = 19.0;
            data.matrix[0][0] = 23.0; data.matrix[1][0] = 29.0;
            data.matrix[0][1] = 31.0; data.matrix[1][1] = 37.0;
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 3) in;
        layout(std140, row_major, binding = 3) uniform Data {
            bool enabled; uint prefix; vec3 normal; float weight;
            float coefficients[3]; mat2 matrix;
        } data;
        layout(std430, binding = 1) buffer Results { uint values[]; } results;
        void main() {
            uint i = gl_LocalInvocationIndex;
            results.values[i] = data.enabled ? data.prefix + uint(dot(data.normal,vec3(1)) +
                data.weight + data.coefficients[i] + data.matrix[0][0] + data.matrix[1][0] +
                data.matrix[0][1] + data.matrix[1][1]) : 0xffffffffu;
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer);
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    GLBuffer allocation;
    std::array<uint32_t, 256> initial;
    initial.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 112);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 768, 12);
    const GLuint index = glGetUniformBlockIndex(b, "Data");
    ASSERT_NE(index, GL_INVALID_INDEX);
    glUniformBlockBinding(b, index, 7);
    glBindBufferRange(GL_UNIFORM_BUFFER, 7, allocation, 256, 112);
    glUseProgram(a);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_UNIFORM_BARRIER_BIT);
    glUseProgram(b);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 768, 12, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    const std::array<uint32_t, 3> expected = {160, 166, 168};
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]);
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// GLES image bindings come from layout(binding); sampler units can be changed
// after link. Store an image, then sample it without an intermediate readback.
TEST_P(ComputeDispatchTestMetal, ImageToSamplerWithSamplerRemapping)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 8) in;
        layout(rgba32ui, binding = 2) uniform writeonly highp uimage2D destination;
        void main() {
            uint i = gl_GlobalInvocationID.x;
            imageStore(destination, ivec2(i, 0), uvec4(i+3u, i*7u, 19u, 23u));
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 8) in;
        uniform highp usampler2D sourceImage;
        layout(std430, binding = 0) buffer Results { uvec4 values[]; } results;
        void main() {
            uint i = gl_GlobalInvocationID.x;
            results.values[i] = texelFetch(sourceImage, ivec2(i,0),0);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer);
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    GLTexture image;
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, image);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 8, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GLBuffer results;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 8 * 16, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glBindImageTexture(2, image, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32UI);
    GLProgram restored;
    reloadProgram(a, restored);
    glUseProgram(restored);
    GLint imageUnit = -1;
    glGetUniformiv(restored, glGetUniformLocation(restored, "destination"), &imageUnit);
    ASSERT_EQ(imageUnit, 2);
    ASSERT_GL_NO_ERROR();
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    glUseProgram(b);
    glUniform1i(glGetUniformLocation(b, "sourceImage"), 3);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 8 * 16, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (uint32_t i = 0; i < 8; ++i)
    {
        EXPECT_EQ(actual[4 * i], i + 3);
        EXPECT_EQ(actual[4 * i + 1], i * 7);
        EXPECT_EQ(actual[4 * i + 2], 19u);
        EXPECT_EQ(actual[4 * i + 3], 23u);
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, GPUGeneratedDrawAndMultiDrawIndirect)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Commands { uint words[]; } commands;
        layout(std430, binding = 1) buffer Indices { uint values[]; } indices;
        uniform bool indexed;
        uniform bool visible;
        void main() {
            // Two commands at offset 256, stride 32. The second is always empty.
            commands.words[64] = 3u;
            commands.words[65] = visible ? 1u : 0u;
            commands.words[66] = indexed ? 2u : 3u;
            commands.words[67] = indexed ? 0xffffffffu : 0u;
            commands.words[68] = 0u;
            commands.words[72] = 0u; commands.words[73] = 1u;
            commands.words[74] = 0u; commands.words[75] = 0u; commands.words[76] = 0u;
            indices.values[2] = 4u; indices.values[3] = 5u; indices.values[4] = 6u;
        }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        void main() {
            int i = gl_VertexID - 3;
            vec2 p = i == 0 ? vec2(-1,-1) : i == 1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position = vec4(p,0,1);
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color = vec4(0,1,0,1); }
    )";
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_multi_draw_indirect"));
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer commands, indices;
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, 512, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, commands);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 128, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, indices);
    for (uint32_t frame = 0; frame < 8; ++frame)
    {
        const bool indexed = (frame & 1) != 0;
        const bool multi   = (frame & 2) != 0;
        const bool visible = frame < 4;
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(compute);
        glUniform1i(glGetUniformLocation(compute, "indexed"), indexed);
        glUniform1i(glGetUniformLocation(compute, "visible"), visible);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT);
        glUseProgram(render);
        const void *offset = reinterpret_cast<const void *>(256);
        if (indexed)
        {
            if (multi)
            {
                glMultiDrawElementsIndirectEXT(GL_TRIANGLES, GL_UNSIGNED_INT, offset, 2, 32);
            }
            else
            {
                glDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, offset);
            }
        }
        else
        {
            if (multi)
            {
                glMultiDrawArraysIndirectEXT(GL_TRIANGLES, offset, 2, 32);
            }
            else
            {
                glDrawArraysIndirect(GL_TRIANGLES, offset);
            }
        }
        ASSERT_GL_NO_ERROR();
        EXPECT_PIXEL_RECT_EQ(0, 0, 16, 16, visible ? GLColor::green : GLColor::red);
    }
}

// Each branch executes memory-only fences before a common execution barrier.
// Replacing a fence with a rendezvous can hang this valid divergent shader.
TEST_P(ComputeDispatchTestMetal, DivergentMemoryFences)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 64) in;
        layout(std430, binding = 0) coherent buffer Data { uint values[64]; uint result[64]; } data;
        shared uint scratch[64];
        void main() {
            uint i = gl_LocalInvocationIndex;
            data.values[i] = i + 13u; scratch[i] = i + 17u;
            if ((i & 1u) == 0u) {
                memoryBarrier();
            } else {
                memoryBarrierShared(); memoryBarrierBuffer();
                memoryBarrierAtomicCounter(); memoryBarrierImage(); groupMemoryBarrier();
            }
            barrier();
            data.result[i] = data.values[63u-i] + scratch[63u-i];
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 128 * 4, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glUseProgram(program);
    GLProgram restored;
    for (uint32_t frame = 0; frame < 8; ++frame)
    {
        if (frame == 4)
        {
            reloadProgram(program, restored);
            glUseProgram(restored);
        }
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 128 * 4, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (uint32_t i = 0; i < 64; ++i)
    {
        EXPECT_EQ(actual[i], i + 13);
        EXPECT_EQ(actual[64 + i], 2 * (63 - i) + 30);
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, AtomicReturnValuesAndCompareSwap)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Data { uint memory; uint results[8]; } data;
        shared int memory;
        void main() {
            data.memory = 0xf0u;
            data.results[0] = atomicAnd(data.memory, 0x3fu);
            data.results[1] = atomicXor(data.memory, 0x0fu);
            data.results[2] = atomicExchange(data.memory, 17u);
            data.results[3] = atomicCompSwap(data.memory, 16u, 2u);
            data.results[4] = atomicCompSwap(data.memory, 17u, 3u);
            memory = -7;
            data.results[5] = uint(atomicExchange(memory, -11));
            data.results[6] = uint(atomicCompSwap(memory, -11, -19));
            data.results[7] = uint(atomicAdd(memory, 0));
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 9 * 4, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 9 * 4, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    const std::array<uint32_t, 9> expected = {3,
                                              0xf0,
                                              0x30,
                                              0x3f,
                                              17,
                                              17,
                                              static_cast<uint32_t>(-7),
                                              static_cast<uint32_t>(-11),
                                              static_cast<uint32_t>(-19)};
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]);
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// Descriptor arrays select independent ranges. Exercise all twelve compute UBO
// slots, including the holes reserved for driver and default uniforms.
TEST_P(ComputeDispatchTestMetal, StorageAndUniformBlockArrays)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 3) buffer Data { uint prefix; uint values[]; } data[2];
        layout(std140, binding = 0) uniform UniformData { uint values[2]; } uniforms[12];
        uint inputLength() { return uint(data[0].values.length()); }
        void main() {
            uint sum = uniforms[0].values[1] + uniforms[1].values[1] + uniforms[2].values[1] +
                uniforms[3].values[1] + uniforms[4].values[1] + uniforms[5].values[1] +
                uniforms[6].values[1] + uniforms[7].values[1] + uniforms[8].values[1] +
                uniforms[9].values[1] + uniforms[10].values[1] + uniforms[11].values[1];
            data[1].prefix = inputLength()*100u + uint(data[1].values.length());
            for (uint i=0u; i<3u; ++i)
                data[1].values[i] = data[0].prefix + data[0].values[i] + sum;
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    std::array<uint32_t, 2048> expected;
    expected.fill(0xcdcdcdcdu);
    expected[256 / 4] = 13;
    for (uint32_t i = 0; i < 8; ++i)
    {
        expected[256 / 4 + 1 + i] = 100 + i;
    }
    for (uint32_t i = 0; i < 12; ++i)
    {
        expected[(1536 + i * 256 + 16) / 4] = 200 + i;
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 3, allocation, 256, 36);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 4, allocation, 768, 16);
    GLProgram restored;
    reloadProgram(program, restored);
    for (uint32_t i = 0; i < 12; ++i)
    {
        const std::string name = "UniformData[" + std::to_string(i) + "]";
        const GLuint block     = glGetUniformBlockIndex(restored, name.c_str());
        ASSERT_NE(block, GL_INVALID_INDEX) << name;
        GLint initialBinding = -1;
        glGetActiveUniformBlockiv(restored, block, GL_UNIFORM_BLOCK_BINDING, &initialBinding);
        EXPECT_EQ(initialBinding, static_cast<GLint>(i));
        glUniformBlockBinding(restored, block, 36 + i);
        glBindBufferRange(GL_UNIFORM_BUFFER, 36 + i, allocation, 1536 + i * 256, 32);
    }
    glUseProgram(restored);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    expected[768 / 4] = 803;
    for (uint32_t i = 0; i < 3; ++i)
    {
        expected[768 / 4 + 1 + i] = 13 + 100 + i + 2466;
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, AtomicCountersRangesAndWraparound)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 64) in;
        layout(binding = 0, offset = 8) uniform atomic_uint counters[2];
        layout(std430, binding = 0) buffer Results { uvec2 tickets[]; } results;
        uint take(atomic_uint counter) { return atomicCounterIncrement(counter); }
        void main() {
            results.tickets[gl_GlobalInvocationID.x] =
                uvec2(take(counters[0]), atomicCounterDecrement(counters[1]));
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(binding = 0, offset = 8) uniform atomic_uint counters[2];
        layout(std430, binding = 1) buffer Snapshot { uvec2 counters; } result;
        void main() { result.counters = uvec2(atomicCounter(counters[0]), atomicCounter(counters[1])); }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer);
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    GLBuffer allocation;
    std::array<uint32_t, 1024> expected;
    expected.fill(0xcdcdcdcdu);
    expected[3] = 7;
    expected[4] = 9;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_ATOMIC_COUNTER_BUFFER, 0, allocation, 4, 32);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 256 * 8);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 2560, 8);
    glUseProgram(a);
    glDispatchCompute(4, 1, 1);
    glMemoryBarrier(GL_ATOMIC_COUNTER_BARRIER_BIT);
    GLProgram restored;
    reloadProgram(b, restored);
    glUseProgram(restored);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    const uint32_t finalIncrement    = 263;
    const uint32_t finalDecrement    = 9u - 256u;
    expected[3]                      = finalIncrement;
    expected[4]                      = finalDecrement;
    expected[2560 / 4]               = finalIncrement;
    expected[2560 / 4 + 1]           = finalDecrement;
    std::array<bool, 256> increments = {}, decrements = {};
    for (uint32_t i = 0; i < 256; ++i)
    {
        const uint32_t increment = actual[256 / 4 + 2 * i] - 7u;
        const uint32_t decrement = 8u - actual[256 / 4 + 2 * i + 1];
        ASSERT_LT(increment, 256u);
        ASSERT_LT(decrement, 256u);
        EXPECT_FALSE(increments[increment]);
        EXPECT_FALSE(decrements[decrement]);
        increments[increment] = true;
        decrements[decrement] = true;
    }
    for (size_t i = 0; i < expected.size(); ++i)
    {
        if (i < 256 / 4 || i >= (256 + 256 * 8) / 4)
        {
            EXPECT_EQ(actual[i], expected[i]) << i;
        }
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

// A counter-only program must invalidate a cached vertex-format conversion.
// Merely marking the Metal resource as GPU-written does not invalidate GL caches.
TEST_P(ComputeDispatchTestMetal, AtomicCounterInvalidatesVertexConversion)
{
    constexpr char compute[]  = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(binding = 0, offset = 0) uniform atomic_uint counter;
        void main() { atomicCounterIncrement(counter); }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        layout(location = 0) in float state;
        out vec4 vertexColor;
        void main() {
            vec2 p = gl_VertexID == 0 ? vec2(-1,-1) : gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position = vec4(p,0,1);
            vertexColor = state < 0.5 ? vec4(1,0,0,1) : vec4(0,1,0,1);
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        in vec4 vertexColor;
        out vec4 color;
        void main() { color = vertexColor; }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(producer, compute);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer allocation;
    glBindBuffer(GL_ARRAY_BUFFER, allocation);
    const uint32_t fixed = 0x00007fffu;
    glBufferData(GL_ARRAY_BUFFER, 4, &fixed, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 1, GL_FIXED, GL_FALSE, 4, nullptr);
    glVertexAttribDivisor(0, 1);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, allocation);
    glUseProgram(render);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
    glUseProgram(producer);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
    glUseProgram(render);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
    ASSERT_GL_NO_ERROR();
    EXPECT_PIXEL_RECT_EQ(0, 0, 16, 16, GLColor::green);
}

TEST_P(ComputeDispatchTestMetal, StorageAggregatesPreserveLayoutsAndPadding)
{
    const std::string prefix = R"(#version 310 es
        layout(local_size_x = 1) in;
        struct Record { vec3 direction; float weight; bool flag; mat2 matrix; };
        layout(std430, row_major, binding = 0) readonly buffer InputData {
            Record records[2]; float values[3]; mat2x3 matrix;
        } inputData;
        layout(std140, )";
    const std::string suffix = R"(, binding = 1) buffer OutputData {
            Record records[2]; float values[3]; mat2x3 matrix;
        } outputData;
        void copyValues(in float source[3], out float destination[3]) {
            destination = source;
        }
        void tweak(inout Record value) {
            value.direction += vec3(10,20,30); value.weight += 2.0;
            value.flag = !value.flag; value.matrix += mat2(1);
            value.matrix[0][1] += 3.0;
        }
        void twice(inout mat2 value) { value *= 2.0; }
        void fillColumn(out vec3 value) { value = vec3(41,42,43); }
        void addColumn(inout vec3 value) { value += vec3(1,2,3); }
        void fillPair(out vec2 value) { value = vec2(70,80); }
        void bumpPair(inout vec2 value) { value += vec2(4,5); }
        void main() {
            outputData.records = inputData.records;
            Record value = inputData.records[1];
            outputData.records[0] = value;
            outputData.records[1] = inputData.records[0];
            tweak(outputData.records[0]);
            twice(outputData.records[1].matrix);
            ++outputData.records[1].matrix;
            mat2 before = outputData.records[1].matrix--;
            copyValues(inputData.values, outputData.values);
            outputData.values[0] = before[0][0];
            outputData.matrix = inputData.matrix;
            fillColumn(outputData.matrix[1]); addColumn(outputData.matrix[1]);
            outputData.matrix[0] += vec3(1);
            vec3 old = outputData.matrix[0]++;
            outputData.values[1] = old.z;
            outputData.matrix[0].yx = vec2(50,60);
            outputData.matrix[0].xz += vec2(2,3);
            fillPair(outputData.matrix[0].zy);
            bumpPair(outputData.matrix[0].xz);
            vec2 previous = outputData.matrix[0].zx++;
            --outputData.matrix[0].yz;
            outputData.values[2] = previous.x + previous.y;
        }
    )";
    for (bool rowMajor : {false, true})
    {
        const std::string shader = prefix + (rowMajor ? "row_major" : "column_major") + suffix;
        ANGLE_GL_COMPUTE_PROGRAM(program, shader.c_str());
        GLBuffer allocation;
        std::array<uint32_t, 1024> expected;
        expected.fill(0xcdcdcdcdu);
        const auto put = [&expected](size_t bytes, float value) {
            std::memcpy(&expected[bytes / 4], &value, sizeof(value));
        };
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t record = 256 + i * 48;
            for (size_t j = 0; j < 3; ++j)
            {
                put(record + j * 4, static_cast<float>(i * 10 + 1 + j));
            }
            put(record + 12, static_cast<float>(i * 10 + 4));
            expected[(record + 16) / 4] = i == 0 ? 0xffffffffu : 0u;
            for (size_t c = 0; c < 2; ++c)
            {
                for (size_t r = 0; r < 2; ++r)
                {
                    put(record + 24 + r * 8 + c * 4, static_cast<float>(i * 10 + 5 + c * 2 + r));
                }
            }
        }
        for (size_t i = 0; i < 3; ++i)
        {
            put(256 + 96 + i * 4, static_cast<float>(19 + i * 4 + (i == 2 ? 2 : 0)));
        }
        for (size_t c = 0; c < 2; ++c)
        {
            for (size_t r = 0; r < 3; ++r)
            {
                put(256 + 112 + r * 8 + c * 4, static_cast<float>(31 + c * 3 + r));
            }
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
        glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 256);
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 1024, 256);
        GLProgram restored;
        reloadProgram(program, restored);
        glUseProgram(restored);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        ASSERT_GL_NO_ERROR();
        const std::array<std::array<float, 3>, 2> directions = {{{21, 32, 43}, {1, 2, 3}}};
        const std::array<float, 2> weights                   = {16, 4};
        const std::array<std::array<float, 4>, 2> matrices = {{{16, 19, 17, 19}, {10, 12, 14, 16}}};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t record = 1024 + i * 64;
            for (size_t j = 0; j < 3; ++j)
            {
                put(record + j * 4, directions[i][j]);
            }
            put(record + 12, weights[i]);
            expected[(record + 16) / 4] = 1;
            for (size_t c = 0; c < 2; ++c)
            {
                for (size_t r = 0; r < 2; ++r)
                {
                    put(record + 32 + (rowMajor ? r * 16 + c * 4 : c * 16 + r * 4),
                        matrices[i][c * 2 + r]);
                }
            }
        }
        put(1024 + 128, 11);
        put(1024 + 144, 34);
        put(1024 + 160, 141);
        const std::array<std::array<float, 3>, 2> matrix = {{{67, 79, 75}, {42, 44, 46}}};
        for (size_t c = 0; c < 2; ++c)
        {
            for (size_t r = 0; r < 3; ++r)
            {
                put(1024 + 176 + (rowMajor ? r * 16 + c * 4 : c * 16 + r * 4), matrix[c][r]);
            }
        }
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t i = 0; i < expected.size(); ++i)
        {
            EXPECT_EQ(actual[i], expected[i]) << "row_major=" << rowMajor << ", word=" << i;
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
        ASSERT_GL_NO_ERROR();
    }
}

TEST_P(ComputeDispatchTestMetal, NestedStorageArrays)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) readonly buffer Input { uint values[2][3]; } inputData;
        layout(std140, binding = 1) buffer Output { uint values[2][3]; } outputData;
        void update(inout uint values[2][3]) { values[1][2] += 7u; }
        void main() {
            uint values[2][3] = inputData.values;
            values[0][1] += 9u;
            outputData.values = values;
            update(outputData.values);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    std::array<uint32_t, 512> expected;
    expected.fill(0xcdcdcdcdu);
    for (size_t i = 0; i < 6; ++i)
    {
        expected[256 / 4 + i] = static_cast<uint32_t>(i + 1);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 24);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 1024, 96);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    for (size_t r = 0; r < 2; ++r)
    {
        for (size_t c = 0; c < 3; ++c)
        {
            expected[(1024 + r * 48 + c * 16) / 4] = static_cast<uint32_t>(1 + r * 3 + c);
        }
    }
    expected[(1024 + 16) / 4]      = 11;
    expected[(1024 + 48 + 32) / 4] = 13;
    const auto *actual             = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, PartialStorageWritesAndSignedIncrement)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 64) in;
        layout(std430, row_major, binding = 0) coherent buffer Data {
            mat2x3 values[32]; ivec3 signedValues; int tail; ivec4 returned;
        } data;
        void main() {
            uint i = gl_LocalInvocationIndex;
            uint record = i % 32u;
            for (uint value=1u; value<=64u; ++value) {
                if (i<32u) data.values[record][0].xy = vec2(value,value+1u);
                else data.values[record][0].z = float(value+2u);
                memoryBarrierBuffer();
            }
            if(i==0u) {
                data.tail = 2147483647;
                int oldTail = data.tail++;
                int preTail = --data.tail;
                data.signedValues = ivec3(2147483647,5,(-2147483647-1));
                ivec2 old = data.signedValues.zx++;
                --data.signedValues.xy;
                data.returned = ivec4(old,oldTail,preTail);
            }
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer allocation;
    std::array<uint32_t, 256> expected;
    expected.fill(0xcdcdcdcdu);
    for (size_t i = 0; i < 192; ++i)
    {
        expected[i] = 0;
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    for (size_t i = 0; i < 32; ++i)
    {
        for (size_t component = 0; component < 3; ++component)
        {
            const float value = static_cast<float>(64 + component);
            std::memcpy(&expected[i * 6 + component * 2], &value, sizeof(value));
        }
    }
    expected[192]      = 0x7fffffffu;
    expected[193]      = 4;
    expected[194]      = 0x80000001u;
    expected[195]      = 0x7fffffffu;
    expected[196]      = 0x80000000u;
    expected[197]      = 0x7fffffffu;
    expected[198]      = 0x7fffffffu;
    expected[199]      = 0x7fffffffu;
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, SixteenSamplersAndFourImages)
{
    std::string producer = R"(#version 310 es
        layout(local_size_x = 1) in;
        uniform highp usampler2D sources[16];
        layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D outputs[4];
        void main() {
            uvec4 sum = uvec4(0);
    )";
    for (uint32_t i = 0; i < 16; ++i)
    {
        producer += "sum += texture(sources[" + std::to_string(i) + "],vec2(0.5)) * " +
                    std::to_string(i + 1) + "u;\n";
    }
    for (uint32_t i = 0; i < 4; ++i)
    {
        producer += "imageStore(outputs[" + std::to_string(i) + "],ivec2(0)," +
                    "all(equal(imageSize(outputs[" + std::to_string(i) + "]),ivec2(1))) ? " +
                    "sum + uvec4(" + std::to_string(i) + "," + std::to_string(2 * i) + "," +
                    std::to_string(3 * i) + "," + std::to_string(4 * i) +
                    ") : uvec4(0xffffffffu));\n";
    }
    producer += "}";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        uniform highp usampler2D sources[4];
        layout(std430, binding = 0) buffer Results { uvec4 values[4]; } results;
        void main() {
            results.values[0] = texelFetch(sources[0],ivec2(0),0);
            results.values[1] = texelFetch(sources[1],ivec2(0),0);
            results.values[2] = texelFetch(sources[2],ivec2(0),0);
            results.values[3] = texelFetch(sources[3],ivec2(0),0);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer.c_str());
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    std::array<GLTexture, 16> inputs;
    std::array<GLTexture, 4> outputs;
    std::array<GLint, 16> inputUnits;
    const std::array<GLint, 4> outputUnits = {20, 21, 22, 23};
    for (uint32_t i = 0; i < 16; ++i)
    {
        inputUnits[i] = 47 - static_cast<GLint>(i);
        glActiveTexture(GL_TEXTURE0 + inputUnits[i]);
        glBindTexture(GL_TEXTURE_2D, inputs[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 1, 1);
        const std::array<uint32_t, 4> pixel = {i + 1, i + 17, i + 33, i + 49};
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
                        pixel.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    for (uint32_t i = 0; i < 4; ++i)
    {
        glActiveTexture(GL_TEXTURE0 + outputUnits[i]);
        glBindTexture(GL_TEXTURE_2D, outputs[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 1, 1);
        const std::array<uint32_t, 4> zero = {};
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
                        zero.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindImageTexture(i, outputs[i], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32UI);
    }
    ASSERT_GL_NO_ERROR();
    GLProgram restored;
    reloadProgram(a, restored);
    glUseProgram(restored);
    glUniform1iv(glGetUniformLocation(restored, "sources[0]"), 16, inputUnits.data());
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    GLBuffer results;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 64, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glUseProgram(b);
    glUniform1iv(glGetUniformLocation(b, "sources[0]"), 4, outputUnits.data());
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 64, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (uint32_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(actual[4 * i], 1496 + i);
        EXPECT_EQ(actual[4 * i + 1], 3672 + 2 * i);
        EXPECT_EQ(actual[4 * i + 2], 5848 + 3 * i);
        EXPECT_EQ(actual[4 * i + 3], 8024 + 4 * i);
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, NestedImageArraysAndAliases)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(r32ui, binding = 0) uniform highp uimage2D images[2][2];
        layout(std430, binding = 0) buffer Results { uvec4 values[4]; } results;
        void main() {
            imageStore(images[0][0],ivec2(0),uvec4(100,200,300,400));
            imageStore(images[0][1],ivec2(0),uvec4(101,201,301,401));
            imageStore(images[1][0],ivec2(0),uvec4(102,202,302,402));
            imageStore(images[1][1],ivec2(0),uvec4(103,203,303,403));
            memoryBarrierImage();
            results.values[0]=imageLoad(images[0][0],ivec2(0));
            results.values[1]=imageLoad(images[0][1],ivec2(0));
            results.values[2]=imageLoad(images[1][0],ivec2(0));
            results.values[3]=imageLoad(images[1][1],ivec2(0));
        }
    )";
    constexpr char consumer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        uniform highp usampler2D images[4];
        layout(std430, binding = 0) buffer Results { uvec4 values[4]; } results;
        void main() {
            results.values[0]=texelFetch(images[0],ivec2(0),0);
            results.values[1]=texelFetch(images[1],ivec2(0),0);
            results.values[2]=texelFetch(images[2],ivec2(0),0);
            results.values[3]=texelFetch(images[3],ivec2(0),0);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(a, producer);
    ANGLE_GL_COMPUTE_PROGRAM(b, consumer);
    std::array<GLTexture, 4> textures;
    const std::array<uint32_t, 4> permutation = {2, 0, 3, 1};
    const std::array<uint32_t, 4> inverse     = {1, 3, 0, 2};
    const std::array<GLint, 4> samplerUnits   = {20, 21, 22, 23};
    for (size_t i = 0; i < 4; ++i)
    {
        glActiveTexture(GL_TEXTURE0 + samplerUnits[i]);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 1, 1);
        const std::array<uint32_t, 4> zero = {};
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, zero.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    for (size_t i = 0; i < 4; ++i)
    {
        glBindImageTexture(static_cast<GLuint>(i), textures[permutation[i]], 0, GL_FALSE, 0,
                           GL_READ_WRITE, GL_R32UI);
    }
    GLBuffer allocation;
    std::array<uint32_t, 128> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 0, 64);
    GLProgram restored;
    reloadProgram(a, restored);
    glUseProgram(restored);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 256, 64);
    glUseProgram(b);
    glUniform1iv(glGetUniformLocation(b, "images[0]"), 4, samplerUnits.data());
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    for (uint32_t image = 0; image < 4; ++image)
    {
        for (uint32_t channel = 0; channel < 4; ++channel)
        {
            expected[4 * image + channel] = channel == 0 ? 100 + image : channel == 3 ? 1 : 0;
            expected[256 / 4 + 4 * image + channel] = channel == 0   ? 100 + inverse[image]
                                                      : channel == 3 ? 1
                                                                     : 0;
        }
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, GPUGeneratedLineLoopIndirectAndMultiDraw)
{
    constexpr char producer[]       = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Commands { uint words[]; } commands;
        layout(std430,binding=1) buffer Indices { uint words[]; } indices;
        uniform uint indexSize, count, instances, second;
        void main() {
            for (uint i=0u;i<6u;++i) indices.words[i]=0xcdcdcdcdu;
            if (indexSize==1u) { indices.words[0]=0x0504fbfau; indices.words[1]=0xfdfc0706u; }
            if (indexSize==2u) { indices.words[1]=0x00050004u; indices.words[2]=0x00070006u; }
            if (indexSize==4u) for (uint i=0u;i<4u;++i) indices.words[2u+i]=4u+i;
            commands.words[64]=count;
            commands.words[65]=instances;
            commands.words[66]=indexSize==0u ? 3u : 2u;
            commands.words[67]=indexSize==0u ? 0u : 0xffffffffu;
            commands.words[68]=0u;
            commands.words[second]=0u;
            commands.words[second+1u]=1u;
            commands.words[second+2u]=0u;
            commands.words[second+3u]=0u;
            commands.words[second+4u]=0u;
        }
    )";
    constexpr char vertex[]         = R"(#version 310 es
        uniform bool gridMode;
        void main() {
            int i=gl_VertexID-3;
            vec2 p=vec2(i==0 || i==3 ? -0.75 : 0.5, i<2 ? -0.5 : 0.5);
            p.x+=float(gl_InstanceID)*0.25;
            if (gridMode) {
                int slot=(gl_VertexID-3)/4, corner=(gl_VertexID-3)%4;
                vec2 cell=vec2(slot%8,slot/8);
                vec2 pixel=vec2(corner==1 || corner==2 ? 1.6 : .4,corner>=2 ? 1.6 : .4);
                gl_Position=vec4((cell*2.0+pixel)/8.0-1.0,0,1);
            } else gl_Position=vec4(p,0,1);
        }
    )";
    constexpr char fragment[]       = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(0,1,0,1); }
    )";
    constexpr char markerVertex[]   = R"(#version 310 es
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            gl_Position=vec4(p,0,1);
        }
    )";
    constexpr char markerFragment[] = R"(#version 310 es
        precision highp float;
        out vec4 color;
        void main() { color=vec4(0,0,1,1); }
    )";
    constexpr char tinyProducer[]   = R"(#version 310 es
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Command { uint words[]; } command;
        uniform bool indexed;
        void main() {
            command.words[0]=4u; command.words[1]=2u;
            command.words[2]=indexed ? 2u : 3u;
            command.words[3]=indexed ? 0xffffffffu : 0u;
            if (indexed) command.words[4]=0u;
        }
    )";
    constexpr char stressProducer[] = R"(#version 310 es
        layout(local_size_x=8) in;
        layout(std430,binding=0) buffer Commands { uint words[]; } commands;
        void main() {
            uint i=gl_GlobalInvocationID.x;
            commands.words[64u+4u*i]=4u;
            commands.words[65u+4u*i]=i%3u==0u ? 0u : 1u;
            commands.words[66u+4u*i]=3u+4u*i;
            commands.words[67u+4u*i]=0u;
        }
    )";
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_multi_draw_indirect"));
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_COMPUTE_PROGRAM(tinyCompute, tinyProducer);
    ANGLE_GL_COMPUTE_PROGRAM(stressCompute, stressProducer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    ANGLE_GL_PROGRAM(marker, markerVertex, markerFragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer commands, indices, referenceIndices;
    std::array<uint32_t, 128> expectedCommands;
    expectedCommands.fill(0xcdcdcdcdu);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(expectedCommands), expectedCommands.data(),
                 GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, commands);
    std::array<uint32_t, 32> expectedIndices;
    expectedIndices.fill(0xcdcdcdcdu);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(expectedIndices), expectedIndices.data(),
                 GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, indices);
    const std::array<uint32_t, 4> reference = {3, 4, 5, 6};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, referenceIndices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(reference), reference.data(), GL_STATIC_DRAW);
    auto begin = [&]() {
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(marker);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_SCISSOR_TEST);
        glUseProgram(render);
    };
    const std::array<GLenum, 4> types = {GL_NONE, GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT,
                                         GL_UNSIGNED_INT};
    for (uint32_t format = 0; format < 4; ++format)
    {
        for (uint32_t multi = 0; multi < 2; ++multi)
        {
            for (uint32_t scenario = 0; scenario < 4; ++scenario)
            {
                const uint32_t count     = scenario == 1 ? 1 : scenario == 2 ? 0 : 4;
                const uint32_t instances = scenario == 3 ? 0 : 2;
                const uint32_t indexSize = format == 0 ? 0 : format == 1 ? 1 : format == 2 ? 2 : 4;
                const uint32_t stride    = scenario % 2 == 0 ? 0 : 32;
                const uint32_t second    = 64 + (stride ? stride / 4 : indexSize ? 5 : 4);
                begin();
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, referenceIndices);
                if (format == 0)
                {
                    glDrawArraysInstanced(GL_LINE_LOOP, 3, count, instances);
                }
                else
                {
                    glDrawElementsInstanced(GL_LINE_LOOP, count, GL_UNSIGNED_INT, nullptr,
                                            instances);
                }
                std::array<GLColor, 256> referencePixels;
                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, referencePixels.data());
                ASSERT_GL_NO_ERROR();
                EXPECT_EQ(referencePixels[0], GLColor::blue);
                if (count == 4 && instances != 0)
                {
                    EXPECT_GT(
                        std::count(referencePixels.begin(), referencePixels.end(), GLColor::green),
                        20);
                }
                glUseProgram(compute);
                glUniform1ui(glGetUniformLocation(compute, "indexSize"), indexSize);
                glUniform1ui(glGetUniformLocation(compute, "count"), count);
                glUniform1ui(glGetUniformLocation(compute, "instances"), instances);
                glUniform1ui(glGetUniformLocation(compute, "second"), second);
                glDispatchCompute(1, 1, 1);
                glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT);
                begin();
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
                const void *offset = reinterpret_cast<const void *>(256);
                if (format == 0)
                {
                    if (multi)
                    {
                        glMultiDrawArraysIndirectEXT(GL_LINE_LOOP, offset, 2, stride);
                    }
                    else
                    {
                        glDrawArraysIndirect(GL_LINE_LOOP, offset);
                    }
                }
                else
                {
                    if (multi)
                    {
                        glMultiDrawElementsIndirectEXT(GL_LINE_LOOP, types[format], offset, 2,
                                                       stride);
                    }
                    else
                    {
                        glDrawElementsIndirect(GL_LINE_LOOP, types[format], offset);
                    }
                }
                ASSERT_GL_NO_ERROR();
                std::array<GLColor, 256> pixels;
                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                EXPECT_EQ(pixels, referencePixels) << format << ' ' << multi << ' ' << scenario;
                EXPECT_EQ(pixels[0], GLColor::blue);
                expectedCommands[64] = count;
                expectedCommands[65] = instances;
                expectedCommands[66] = indexSize ? 2 : 3;
                expectedCommands[67] = indexSize ? 0xffffffffu : 0u;
                expectedCommands[68] = 0;
                for (uint32_t i = 0; i < 5; ++i)
                {
                    expectedCommands[second + i] = i == 1 ? 1 : 0;
                }
            }
        }
    }
    for (uint32_t i = 0; i < 4; ++i)
    {
        expectedIndices[2 + i] = 4 + i;
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    auto check = [&](GLuint buffer, const auto &expected) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        const auto *actual = static_cast<const uint32_t *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
        ASSERT_NE(actual, nullptr);
        for (size_t i = 0; i < expected.size(); ++i)
        {
            EXPECT_EQ(actual[i], expected[i]) << i;
        }
        EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    };
    check(indices, expectedIndices);
    check(commands, expectedCommands);
    // Minimal argument allocations exercise the array kernel branch without
    // an extra fifth argument word, and the complete 20-byte indexed packet.
    GLBuffer tiny;
    for (bool indexed : {false, true})
    {
        begin();
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, referenceIndices);
        if (indexed)
        {
            glDrawElementsInstanced(GL_LINE_LOOP, 4, GL_UNSIGNED_INT, nullptr, 2);
        }
        else
        {
            glDrawArraysInstanced(GL_LINE_LOOP, 3, 4, 2);
        }
        std::array<GLColor, 256> referencePixels;
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, referencePixels.data());
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, tiny);
        glBufferData(GL_DRAW_INDIRECT_BUFFER, indexed ? 20 : 16, nullptr, GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, tiny);
        glUseProgram(tinyCompute);
        glUniform1i(glGetUniformLocation(tinyCompute, "indexed"), indexed);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT);
        begin();
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
        if (indexed)
        {
            glDrawElementsIndirect(GL_LINE_LOOP, GL_UNSIGNED_INT, nullptr);
        }
        else
        {
            glDrawArraysIndirect(GL_LINE_LOOP, nullptr);
        }
        ASSERT_GL_NO_ERROR();
        std::array<GLColor, 256> pixels;
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        EXPECT_EQ(pixels, referencePixels);
        EXPECT_EQ(pixels[0], GLColor::blue);
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const std::array<uint32_t, 5> expectedTiny = {4, 2, 2, 0xffffffffu, 0};
    check(tiny, expectedTiny);

    // Reuse one private closing packet across more commands than the old
    // dynamic pool's in-flight limit. Distinct grid cells expose lost draws.
    GLBuffer stressCommands;
    std::array<uint32_t, 320> expectedStress;
    expectedStress.fill(0xcdcdcdcdu);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, stressCommands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(expectedStress), expectedStress.data(),
                 GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, stressCommands);
    glUseProgram(render);
    glUniform1i(glGetUniformLocation(render, "gridMode"), GL_TRUE);
    begin();
    for (uint32_t command = 0; command < 64; ++command)
    {
        const uint32_t instances = command % 3 == 0 ? 0 : 1;
        if (instances)
        {
            glDrawArraysInstanced(GL_LINE_LOOP, 3 + 4 * command, 4, 1);
        }
        expectedStress[64 + 4 * command] = 4;
        expectedStress[65 + 4 * command] = instances;
        expectedStress[66 + 4 * command] = 3 + 4 * command;
        expectedStress[67 + 4 * command] = 0;
    }
    std::array<GLColor, 256> stressReference, stressPixels;
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, stressReference.data());
    glUseProgram(stressCompute);
    glDispatchCompute(8, 1, 1);
    glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

    begin();
    glMultiDrawArraysIndirectEXT(GL_LINE_LOOP, reinterpret_cast<const void *>(256), 64, 0);
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, stressPixels.data());
    for (size_t pixel = 0; pixel < stressPixels.size(); ++pixel)
    {
        EXPECT_EQ(stressPixels[pixel], stressReference[pixel]) << "MDI stress pixel " << pixel;
    }
    EXPECT_EQ(stressPixels[0], GLColor::blue);
    check(stressCommands, expectedStress);
    RecordProperty("ReusedScratchMDICommands", 64);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, ZeroDispatchAndFrontendValidation)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Output { uint value; } outputData;
        void main() { outputData.value = 99u; }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLBuffer buffer;
    const std::array<uint32_t, 8> sentinel = {17, 0, 0, 0, 0, 0, 0, 0};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(sentinel), sentinel.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glUseProgram(program);
    glDispatchCompute(0, 1, 1);
    glDispatchCompute(1, 0, 1);
    glDispatchCompute(1, 1, 0);
    GLint limit;
    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &limit);
    glDispatchCompute(static_cast<GLuint>(limit) + 1, 1, 1);
    EXPECT_GL_ERROR(GL_INVALID_VALUE);
    glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, buffer);
    glDispatchComputeIndirect(2);
    EXPECT_GL_ERROR(GL_INVALID_VALUE);
    auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 4, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(*actual, sentinel[0]);
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}
TEST_P(ComputeDispatchTestMetal, LayeredImagesMipViewsAndCubeAliases)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 2, local_size_y = 2) in;
        layout(r32ui, binding = 0) uniform highp uimage3D volume;
        layout(r32i, binding = 1) uniform highp iimage2DArray layers;
        layout(rgba32ui, binding = 2) writeonly uniform highp uimageCube faces;
        layout(std430, binding = 0) buffer Results {
            uvec4 sizes[3]; uvec4 observed[24];
        } result;
        void main() {
            ivec3 p = ivec3(gl_GlobalInvocationID);
            uint i = uint((p.z * 2 + p.y) * 2 + p.x);
            if (p.z < 2) {
                imageStore(volume, p, uvec4(1000u + i));
                memoryBarrierImage();
                result.observed[i] = imageLoad(volume, p);
            }
            if (p.z < 3) imageStore(layers, p, ivec4(-2000 - int(i)));
            imageStore(faces, p, uvec4(3000,4000,5000,6000) + i);
            if (all(equal(p, ivec3(0)))) {
                result.sizes[0] = uvec4(imageSize(volume), 0);
                result.sizes[1] = uvec4(imageSize(layers), 0);
                result.sizes[2] = uvec4(imageSize(faces), 0, 0);
            }
        }
    )";
    constexpr char alias[]    = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(rgba32ui, binding = 0) writeonly uniform highp uimage2D face;
        void main() {
            if (imageSize(face) == ivec2(2)) imageStore(face, ivec2(1,0), uvec4(9001,9002,9003,9004));
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, producer);
    ANGLE_GL_COMPUTE_PROGRAM(aliasProgram, alias);
    GLTexture volume, layers, cube;
    glBindTexture(GL_TEXTURE_3D, volume);
    glTexStorage3D(GL_TEXTURE_3D, 2, GL_R32UI, 4, 4, 4);
    std::array<uint32_t, 64> volumeGuard;
    volumeGuard.fill(0x55555555u);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 4, 4, 4, GL_RED_INTEGER, GL_UNSIGNED_INT,
                    volumeGuard.data());
    glBindTexture(GL_TEXTURE_2D_ARRAY, layers);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 2, GL_R32I, 4, 4, 3);
    std::array<int32_t, 48> layerGuard;
    layerGuard.fill(-321);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 4, 4, 3, GL_RED_INTEGER, GL_INT,
                    layerGuard.data());
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, 2, GL_RGBA32UI, 4, 4);
    std::array<uint32_t, 64> cubeGuard;
    cubeGuard.fill(777);
    for (uint32_t face = 0; face < 6; ++face)
    {
        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 4, 4, GL_RGBA_INTEGER,
                        GL_UNSIGNED_INT, cubeGuard.data());
    }
    glBindImageTexture(0, volume, 1, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    glBindImageTexture(1, layers, 1, GL_TRUE, 0, GL_READ_WRITE, GL_R32I);
    glBindImageTexture(2, cube, 1, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA32UI);
    ASSERT_GL_NO_ERROR();
    GLBuffer buffer;
    std::array<uint32_t, 128> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    GLProgram restored;
    reloadProgram(program, restored);
    glUseProgram(restored);
    glDispatchCompute(1, 1, 6);
    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT |
                    GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const std::array<uint32_t, 12> sizes = {2, 2, 2, 0, 2, 2, 3, 0, 2, 2, 0, 0};
    std::copy(sizes.begin(), sizes.end(), expected.begin());
    for (uint32_t i = 0; i < 8; ++i)
    {
        expected[12 + 4 * i]     = 1000 + i;
        expected[12 + 4 * i + 1] = expected[12 + 4 * i + 2] = 0;
        expected[12 + 4 * i + 3]                            = 1;
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    GLFramebuffer framebuffer;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    for (uint32_t layer = 0; layer < 2; ++layer)
    {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 1, layer);
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        std::array<uint32_t, 16> pixels;
        glReadPixels(0, 0, 2, 2, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels.data());
        for (uint32_t p = 0; p < 4; ++p)
        {
            for (uint32_t c = 0; c < 4; ++c)
            {
                EXPECT_EQ(pixels[4 * p + c], c == 0 ? 1000 + 4 * layer + p : c == 3 ? 1 : 0);
            }
        }
    }
    for (uint32_t layer = 0; layer < 3; ++layer)
    {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, layers, 1, layer);
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        std::array<int32_t, 16> pixels;
        glReadPixels(0, 0, 2, 2, GL_RGBA_INTEGER, GL_INT, pixels.data());
        for (uint32_t p = 0; p < 4; ++p)
        {
            for (uint32_t c = 0; c < 4; ++c)
            {
                EXPECT_EQ(pixels[4 * p + c], c == 0   ? -2000 - static_cast<int32_t>(4 * layer + p)
                                             : c == 3 ? 1
                                                      : 0);
            }
        }
    }
    // A face view shares the cube allocation; changing one texel must retain
    // every other face and the independent lower mip level.
    glBindImageTexture(0, cube, 1, GL_FALSE, 4, GL_WRITE_ONLY, GL_RGBA32UI);
    glUseProgram(aliasProgram);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
    for (uint32_t face = 0; face < 6; ++face)
    {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, cube, 1);
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        std::array<uint32_t, 16> pixels;
        glReadPixels(0, 0, 2, 2, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels.data());
        for (uint32_t p = 0; p < 4; ++p)
        {
            for (uint32_t c = 0; c < 4; ++c)
            {
                EXPECT_EQ(pixels[4 * p + c],
                          face == 4 && p == 1 ? 9001 + c : 1000 * (c + 3) + 4 * face + p);
            }
        }
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, cube, 0);
        std::array<uint32_t, 64> guard;
        glReadPixels(0, 0, 4, 4, GL_RGBA_INTEGER, GL_UNSIGNED_INT, guard.data());
        EXPECT_EQ(guard, cubeGuard);
    }
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, 0);
    std::array<uint32_t, 64> vguard;
    glReadPixels(0, 0, 4, 4, GL_RGBA_INTEGER, GL_UNSIGNED_INT, vguard.data());
    for (uint32_t p = 0; p < 16; ++p)
    {
        EXPECT_EQ(vguard[4 * p], volumeGuard[p]);
    }
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, layers, 0, 0);
    std::array<int32_t, 64> lguard;
    glReadPixels(0, 0, 4, 4, GL_RGBA_INTEGER, GL_INT, lguard.data());
    for (uint32_t p = 0; p < 16; ++p)
    {
        EXPECT_EQ(lguard[4 * p], layerGuard[p]);
    }
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, ImageCoordinatesOutsideViews)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(r32ui, binding = 0) uniform highp uimage2D planar;
        layout(r32ui, binding = 1) uniform highp uimage3D volume;
        layout(r32ui, binding = 2) uniform highp uimage2DArray layers;
        layout(r32ui, binding = 3) uniform highp uimageCube faces;
        layout(std430, binding = 0) buffer Results { uvec4 values[8]; } result;
        void main() {
            imageStore(planar, ivec2(-1,0), uvec4(99));
            imageStore(planar, ivec2(2,0), uvec4(99));
            imageStore(volume, ivec3(0,0,-1), uvec4(99));
            imageStore(volume, ivec3(0,0,2), uvec4(99));
            imageStore(layers, ivec3(0,-1,0), uvec4(99));
            imageStore(layers, ivec3(0,0,2), uvec4(99));
            imageStore(faces, ivec3(0,0,-1), uvec4(99));
            imageStore(faces, ivec3(0,0,6), uvec4(99));
            memoryBarrierImage();
            result.values[0] = imageLoad(planar, ivec2(-1,0)) |
                               imageLoad(planar, ivec2(2,0)) |
                               imageLoad(planar, ivec2(2147483647));
            result.values[1] = imageLoad(volume, ivec3(0,0,-1)) |
                               imageLoad(volume, ivec3(0,0,2)) |
                               imageLoad(volume, ivec3(2147483647));
            result.values[2] = imageLoad(layers, ivec3(0,-1,0)) |
                               imageLoad(layers, ivec3(0,0,2)) |
                               imageLoad(layers, ivec3(2147483647));
            result.values[3] = imageLoad(faces, ivec3(0,0,-1)) |
                               imageLoad(faces, ivec3(0,0,6)) |
                               imageLoad(faces, ivec3(2147483647));
            result.values[4] = imageLoad(planar, ivec2(0));
            result.values[5] = imageLoad(volume, ivec3(0));
            result.values[6] = imageLoad(layers, ivec3(0));
            result.values[7] = imageLoad(faces, ivec3(0));
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLTexture planar, volume, layers, cube;
    std::array<uint32_t, 8> initial;
    initial.fill(777);
    glBindTexture(GL_TEXTURE_2D, planar);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 2, 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT, initial.data());
    glBindTexture(GL_TEXTURE_3D, volume);
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_R32UI, 2, 2, 2);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 2, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT,
                    initial.data());
    glBindTexture(GL_TEXTURE_2D_ARRAY, layers);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32UI, 2, 2, 2);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 2, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT,
                    initial.data());
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_R32UI, 2, 2);
    for (uint32_t f = 0; f < 6; ++f)
    {
        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, 0, 0, 2, 2, GL_RED_INTEGER,
                        GL_UNSIGNED_INT, initial.data());
    }
    // A 2D target ignores layered/layer, including a nonzero ignored layer.
    glBindImageTexture(0, planar, 0, GL_TRUE, 17, GL_READ_WRITE, GL_R32UI);
    glBindImageTexture(1, volume, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    glBindImageTexture(2, layers, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    glBindImageTexture(3, cube, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    GLBuffer results;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 128, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 128, GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < 16; ++i)
    {
        EXPECT_EQ(actual[i], 0u) << i;
    }
    for (size_t i = 16; i < 32; ++i)
    {
        EXPECT_EQ(actual[i], i % 4 == 0 ? 777u : i % 4 == 3 ? 1u : 0u) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    GLFramebuffer framebuffer;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    auto check = [&]() {
        ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
        std::array<uint32_t, 16> pixels;
        glReadPixels(0, 0, 2, 2, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels.data());
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            EXPECT_EQ(pixels[i], i % 4 == 0 ? 777u : i % 4 == 3 ? 1u : 0u) << i;
        }
    };
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, planar, 0);
    check();
    for (uint32_t l = 0; l < 2; ++l)
    {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, l);
        check();
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, layers, 0, l);
        check();
    }
    for (uint32_t f = 0; f < 6; ++f)
    {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, cube, 0);
        check();
    }
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeDispatchTestMetal, IntegerBuiltinsAndStorageOutArguments)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x = 32) in;
        layout(std430, binding = 0) readonly buffer InputData { uvec4 values[64]; } inputData;
        layout(std430, binding = 1) buffer Results {
            uvec4 values[768]; ivec4 signedPairs[32];
        } result;
        uniform highp ivec2 windows[8];
        void main() {
            uint i = gl_GlobalInvocationID.x;
            uint base = i * 24u;
            uvec4 x = inputData.values[2u*i], y = inputData.values[2u*i+1u];
            ivec4 sx = ivec4(x), sy = ivec4(y);
            ivec2 window = windows[i & 7u];
            result.values[base] = bitfieldExtract(x,window.x,window.y);
            result.values[base+1u] = uvec4(bitfieldExtract(sx,window.x,window.y));
            result.values[base+2u] = bitfieldInsert(x,y,window.x,window.y);
            result.values[base+3u] = uvec4(bitfieldInsert(sx,sy,window.x,window.y));
            result.values[base+4u] = bitfieldReverse(x);
            result.values[base+5u] = uvec4(bitfieldReverse(sx));
            result.values[base+6u] = uvec4(bitCount(x));
            result.values[base+7u] = uvec4(bitCount(sx));
            result.values[base+8u] = uvec4(findLSB(x));
            result.values[base+9u] = uvec4(findLSB(sx));
            result.values[base+10u] = uvec4(findMSB(x));
            result.values[base+11u] = uvec4(findMSB(sx));
            uvec4 carry, borrow, high, low;
            result.values[base+12u] = uaddCarry(x,y,carry);
            result.values[base+13u] = carry;
            result.values[base+14u] = usubBorrow(x,y,borrow);
            result.values[base+15u] = borrow;
            umulExtended(x,y,high,low);
            result.values[base+16u] = high;
            result.values[base+17u] = low;
            ivec4 signedHigh, signedLow;
            imulExtended(sx,sy,signedHigh,signedLow);
            result.values[base+18u] = uvec4(signedHigh);
            result.values[base+19u] = uvec4(signedLow);
            result.values[base+21u].xyz = uaddCarry(x.xyz,y.xyz,result.values[base+20u].xyz);
            result.values[base+22u].y = uaddCarry(x.x,y.x,result.values[base+22u].x);
            result.values[base+22u].w = usubBorrow(x.x,y.x,result.values[base+22u].z);
            umulExtended(x.x,y.x,result.values[base+23u].x,result.values[base+23u].y);
            uvec2 carry2;
            result.values[base+23u].zw = uaddCarry(x.xy,y.xy,carry2);
            imulExtended(sx.x,sy.x,result.signedPairs[i].x,result.signedPairs[i].y);
            result.signedPairs[i].zw = ivec2(carry2);
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    constexpr size_t resultOffset = 1280 / 4;
    constexpr size_t signedOffset = resultOffset + 768 * 4;
    std::array<uint32_t, 3584> expected;
    expected.fill(0xcdcdcdcdu);
    uint32_t random = 0x12345678u;
    for (size_t i = 0; i < 256; ++i)
    {
        random      = random * 1664525u + 1013904223u;
        expected[i] = random;
    }
    constexpr std::array<uint32_t, 16> edges = {0,           1,           2,           3,
                                                0xffffffffu, 0x80000000u, 0x7fffffffu, 0x80000001u,
                                                0xaaaaaaaau, 0x55555555u, 0xffff0000u, 0xffffu,
                                                0x40000000u, 0x10000u,    0x01010101u, 0xf1234567u};
    for (size_t i = 0; i < 16; ++i)
    {
        for (size_t lane = 0; lane < 4; ++lane)
        {
            expected[8 * i + lane]     = edges[(i + 5 * lane) % edges.size()];
            expected[8 * i + 4 + lane] = edges[(3 * i + 7 * lane + 1) % edges.size()];
        }
    }
    GLBuffer allocation;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, allocation, 0, 1024);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, allocation, 1280, 12800);
    GLProgram restored;
    reloadProgram(program, restored);
    glUseProgram(restored);
    constexpr std::array<GLint, 16> windows = {32, 0,  0, 32, 31, 1,  28, 4,
                                               7,  16, 0, 31, 1,  31, 24, 8};
    glUniform2iv(glGetUniformLocation(restored, "windows[0]"), 8, windows.data());
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    auto lsb = [](uint32_t v) {
        if (v == 0)
        {
            return 0xffffffffu;
        }
        uint32_t bit = 0;
        while ((v & 1u) == 0)
        {
            v >>= 1;
            ++bit;
        }
        return bit;
    };
    auto msb = [](uint32_t v) {
        if (v == 0)
        {
            return 0xffffffffu;
        }
        uint32_t bit = 0;
        while ((v >>= 1) != 0)
        {
            ++bit;
        }
        return bit;
    };
    auto signed32 = [](uint32_t v) -> int64_t {
        return (v & 0x80000000u) != 0 ? static_cast<int64_t>(v) - 0x100000000ll : v;
    };
    for (size_t i = 0; i < 32; ++i)
    {
        const uint32_t offset = windows[2 * (i & 7)], bits = windows[2 * (i & 7) + 1];
        const uint32_t mask =
            bits == 32 ? 0xffffffffu : static_cast<uint32_t>((uint64_t(1) << bits) - 1);
        for (size_t lane = 0; lane < 4; ++lane)
        {
            const uint32_t x = expected[8 * i + lane], y = expected[8 * i + 4 + lane];
            const uint32_t extracted = bits == 0 ? 0 : (x >> offset) & mask;
            uint32_t extended        = extracted;
            if (bits != 0 && bits < 32 && (extracted & (uint32_t(1) << (bits - 1))) != 0)
            {
                extended |= ~mask;
            }
            const uint32_t insertMask = bits == 0 ? 0 : mask << offset;
            const uint32_t inserted =
                bits == 0 ? x : (x & ~insertMask) | ((y << offset) & insertMask);
            uint32_t reversed = 0, count = 0;
            for (uint32_t bit = 0; bit < 32; ++bit)
            {
                reversed |= ((x >> bit) & 1u) << (31 - bit);
                count += (x >> bit) & 1u;
            }
            const uint64_t sum = uint64_t(x) + y, product = uint64_t(x) * y;
            const uint64_t signedProduct = static_cast<uint64_t>(signed32(x) * signed32(y));
            const std::array<uint32_t, 20> fields = {extracted,
                                                     extended,
                                                     inserted,
                                                     inserted,
                                                     reversed,
                                                     reversed,
                                                     count,
                                                     count,
                                                     lsb(x),
                                                     lsb(x),
                                                     msb(x),
                                                     msb((x & 0x80000000u) != 0 ? ~x : x),
                                                     static_cast<uint32_t>(sum),
                                                     static_cast<uint32_t>(sum >> 32),
                                                     x - y,
                                                     x < y ? 1u : 0u,
                                                     static_cast<uint32_t>(product >> 32),
                                                     static_cast<uint32_t>(product),
                                                     static_cast<uint32_t>(signedProduct >> 32),
                                                     static_cast<uint32_t>(signedProduct)};
            for (size_t f = 0; f < fields.size(); ++f)
            {
                expected[resultOffset + i * 96 + f * 4 + lane] = fields[f];
            }
            if (lane < 3)
            {
                expected[resultOffset + i * 96 + 20 * 4 + lane] = static_cast<uint32_t>(sum >> 32);
                expected[resultOffset + i * 96 + 21 * 4 + lane] = static_cast<uint32_t>(sum);
            }
            if (lane == 0)
            {
                expected[resultOffset + i * 96 + 22 * 4]     = static_cast<uint32_t>(sum >> 32);
                expected[resultOffset + i * 96 + 22 * 4 + 1] = static_cast<uint32_t>(sum);
                expected[resultOffset + i * 96 + 22 * 4 + 2] = x < y ? 1u : 0u;
                expected[resultOffset + i * 96 + 22 * 4 + 3] = x - y;
                expected[resultOffset + i * 96 + 23 * 4]     = static_cast<uint32_t>(product >> 32);
                expected[resultOffset + i * 96 + 23 * 4 + 1] = static_cast<uint32_t>(product);
                expected[signedOffset + i * 4]     = static_cast<uint32_t>(signedProduct >> 32);
                expected[signedOffset + i * 4 + 1] = static_cast<uint32_t>(signedProduct);
            }
            if (lane < 2)
            {
                expected[resultOffset + i * 96 + 23 * 4 + 2 + lane] = static_cast<uint32_t>(sum);
                expected[signedOffset + i * 4 + 2 + lane] = static_cast<uint32_t>(sum >> 32);
            }
        }
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

class ComputeLinkValidationTestMetal : public ComputeDispatchTestMetal
{};

TEST_P(ComputeLinkValidationTestMetal, RejectOversizedNativeSharedMemoryAtLink)
{
    GLint sharedLimit = 0;
    glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &sharedLimit);
    ASSERT_GE(sharedLimit, 16384);
    // std430 counts this record as 16 bytes. Native Metal float3 tail padding
    // makes it 32 bytes, exceeding the physical limit only after translation.
    const std::string source =
        "#version 310 es\n#define COUNT " + std::to_string(sharedLimit / 32 + 1) + R"(
        layout(local_size_x=128) in;
        struct SharedValue { vec3 v; float f; };
        shared SharedValue scratch[COUNT];
        layout(std430,binding=0) readonly buffer InputData { vec4 values[COUNT]; } inputData;
        layout(std430,binding=1) buffer Results { float values[128]; } result;
        void main() {
            uint i=gl_LocalInvocationIndex;
            for (uint j=i;j<uint(COUNT);j+=128u) {
                scratch[j].v=inputData.values[j].xyz;
                scratch[j].f=inputData.values[j].w;
            }
            barrier();
            float sum=0.0;
            for (uint j=i;j<uint(COUNT);j+=128u) {
                SharedValue v=scratch[(j+1u)%uint(COUNT)];
                sum+=dot(v.v,vec3(1.0))+v.f;
            }
            result.values[i]=sum;
        }
    )";
    GLShader shader(GL_COMPUTE_SHADER);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    ASSERT_EQ(compiled, GL_TRUE);
    GLProgram program;
    glAttachShader(program, shader);
    glLinkProgram(program);
    GLint linked = GL_TRUE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT_EQ(linked, GL_FALSE);
    GLint length = 0;
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    ASSERT_GT(length, 1);
    std::vector<char> bytes(length);
    glGetProgramInfoLog(program, length, nullptr, bytes.data());
    const std::string log(bytes.data());
    EXPECT_TRUE(log.find("threadgroup") != std::string::npos ||
                log.find("shared") != std::string::npos)
        << log;
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeLinkValidationTestMetal, BinaryCacheAndProgramDeletionBeforeReadback)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x=4) in;
        layout(std430,binding=0) buffer Results { uvec4 values[4]; } result;
        shared uvec4 scratch[4];
        uniform highp uvec4 payload[301];
        void main() {
            uint i=gl_LocalInvocationIndex;
            uvec4 sum=uvec4(0);
            for (uint j=0u;j<301u;++j) sum+=payload[j]*(j+1u);
            scratch[i]=sum+i;
            barrier();
            result.values[i]=scratch[3u-i];
        }
    )";
    ANGLE_GL_COMPUTE_PROGRAM(program, source);
    GLProgram restored;
    reloadProgram(program, restored);
    GLBuffer result;
    std::array<uint32_t, 128> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, result);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glUseProgram(restored);
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        // 4816 bytes exceeds inline constants and deliberately does not have
        // a 32-byte size. Consecutive pool uploads must remain independent.
        std::array<uint32_t, 301 * 4> payload;
        std::array<uint32_t, 4> sums = {};
        for (uint32_t j = 0; j < 301; ++j)
        {
            for (uint32_t lane = 0; lane < 4; ++lane)
            {
                const uint32_t value  = 0x10203040u + pass * 31u + j * 12345u + lane * 3u;
                payload[4 * j + lane] = value;
                sums[lane] += value * (j + 1u);
            }
        }
        glUniform4uiv(glGetUniformLocation(restored, "payload[0]"), 301, payload.data());
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, result, pass * 256, 64);
        glDispatchCompute(1, 1, 1);
        for (uint32_t i = 0; i < 4; ++i)
        {
            for (uint32_t lane = 0; lane < 4; ++lane)
            {
                expected[pass * 64 + 4 * i + lane] = sums[lane] + 3u - i;
            }
        }
    }
    glUseProgram(0);
    restored.reset();
    program.reset();
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    ASSERT_GL_NO_ERROR();
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

TEST_P(ComputeLinkValidationTestMetal, SeparableComputeUniformOwnershipAndBinary)
{
    constexpr char source[] = R"(#version 310 es
        layout(local_size_x=4) in;
        layout(std430,binding=5) buffer OutputData { uvec4 values[4]; } result;
        uniform uint seed;
        void main() {
            uint i=gl_LocalInvocationIndex;
            result.values[i]=uvec4(seed+i,seed,0,1);
        }
    )";
    GLShader shader(GL_COMPUTE_SHADER);
    const char *text = source;
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    ASSERT_EQ(compiled, GL_TRUE);
    GLProgram program;
    glProgramParameteri(program, GL_PROGRAM_SEPARABLE, GL_TRUE);
    glAttachShader(program, shader);
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    ASSERT_EQ(linked, GL_TRUE);
    GLProgramPipeline pipeline;
    glUseProgram(0);
    glBindProgramPipeline(pipeline);
    glUseProgramStages(pipeline, GL_COMPUTE_SHADER_BIT, program);
    glActiveShaderProgram(pipeline, program);
    GLBuffer result, commands;
    std::array<uint32_t, 192> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, result);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 5, result, 0, 64);
    GLuint block = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, "OutputData");
    ASSERT_NE(block, GL_INVALID_INDEX);
    const GLenum property = GL_BUFFER_BINDING;
    GLint binding         = -1;
    glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, block, 1, &property, 1, nullptr,
                           &binding);
    ASSERT_EQ(binding, 5);
    glUniform1ui(glGetUniformLocation(program, "seed"), 29);
    glValidateProgramPipeline(pipeline);
    GLint valid = GL_FALSE;
    glGetProgramPipelineiv(pipeline, GL_VALIDATE_STATUS, &valid);
    ASSERT_EQ(valid, GL_TRUE);
    glDispatchCompute(1, 1, 1);
    ASSERT_GL_NO_ERROR();
    GLProgram restored;
    glProgramParameteri(restored, GL_PROGRAM_SEPARABLE, GL_TRUE);
    reloadProgram(program, restored);
    glProgramUniform1ui(restored, glGetUniformLocation(restored, "seed"), 89);
    glUseProgramStages(pipeline, GL_COMPUTE_SHADER_BIT, restored);
    block = glGetProgramResourceIndex(restored, GL_SHADER_STORAGE_BLOCK, "OutputData");
    ASSERT_NE(block, GL_INVALID_INDEX);
    glGetProgramResourceiv(restored, GL_SHADER_STORAGE_BLOCK, block, 1, &property, 1, nullptr,
                           &binding);
    ASSERT_EQ(binding, 5);
    // The active uniform target remains the first program; execution must use
    // the newly installed compute component, including its local size of four.
    glUniform1ui(glGetUniformLocation(program, "seed"), 7);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 5, result, 256, 64);
    glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, commands);
    const std::array<uint32_t, 3> groups = {1, 1, 1};
    glBufferData(GL_DISPATCH_INDIRECT_BUFFER, sizeof(groups), groups.data(), GL_DYNAMIC_DRAW);
    glDispatchComputeIndirect(0);
    ASSERT_GL_NO_ERROR();
    // Update the component without changing the installed pipeline stage.
    glProgramUniform1ui(restored, glGetUniformLocation(restored, "seed"), 101);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 5, result, 512, 64);
    glDispatchCompute(1, 1, 1);
    ASSERT_GL_NO_ERROR();
    program.reset();
    restored.reset();
    glActiveShaderProgram(pipeline, 0);
    glUseProgramStages(pipeline, GL_COMPUTE_SHADER_BIT, 0);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    for (uint32_t pass = 0; pass < 3; ++pass)
    {
        for (uint32_t i = 0; i < 4; ++i)
        {
            const uint32_t seed             = pass == 0 ? 29 : pass == 1 ? 89 : 101;
            expected[pass * 64 + 4 * i]     = seed + i;
            expected[pass * 64 + 4 * i + 1] = seed;
            expected[pass * 64 + 4 * i + 2] = 0;
            expected[pass * 64 + 4 * i + 3] = 1;
        }
    }
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(actual[i], expected[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

class ComputeByteIndirectTestMetal : public ComputeDispatchTestMetal
{};

TEST_P(ComputeByteIndirectTestMetal, GPUGeneratedIndicesAndTightMultiDraw)
{
    constexpr char producer[] = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Commands { uint words[]; } commands;
        layout(std430, binding = 1) buffer Indices { uint words[]; } indices;
        uniform bool visible;
        uniform bool split;
        uniform uint second;
        void main() {
            // Two guard bytes precede the six indices. baseVertex is -1.
            indices.words[0] = visible ? 0x0201fbfau : 0x0101fbfau;
            indices.words[1] = visible ? 0x04020303u : 0x01010101u;
            commands.words[64] = split ? 3u : 6u;
            commands.words[65] = 1u;
            commands.words[66] = 2u;
            commands.words[67] = 0xffffffffu;
            commands.words[68] = 0u;
            commands.words[second] = 3u;
            commands.words[second + 1u] = 1u;
            commands.words[second + 2u] = 5u;
            commands.words[second + 3u] = 0xffffffffu;
            commands.words[second + 4u] = 0u;
        }
    )";
    constexpr char vertex[]   = R"(#version 310 es
        void main() {
            vec2 p = vec2((gl_VertexID & 1) == 0 ? -1 : 1,
                          (gl_VertexID & 2) == 0 ? -1 : 1);
            gl_Position = vec4(p, 0, 1);
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        uniform vec4 paint;
        out vec4 color;
        void main() { color = paint; }
    )";
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_EXT_multi_draw_indirect"));
    ANGLE_GL_COMPUTE_PROGRAM(compute, producer);
    ANGLE_GL_PROGRAM(render, vertex, fragment);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLBuffer commands, indices;
    std::array<uint32_t, 128> initial;
    initial.fill(0xcdcdcdcdu);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, commands);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, commands);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(initial), initial.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, indices);
    for (uint32_t frame = 0; frame < 6; ++frame)
    {
        const bool visible     = (frame & 1) == 0;
        const uint32_t variant = frame % 3;
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(compute);
        glUniform1i(glGetUniformLocation(compute, "visible"), visible);
        glUniform1i(glGetUniformLocation(compute, "split"), variant != 0);
        glUniform1ui(glGetUniformLocation(compute, "second"), variant == 1 ? 69 : 72);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT);
        glUseProgram(render);
        // Start a raster pass immediately before conversion. Its attachment
        // contents must survive even when the indirect geometry is degenerate.
        glUniform4f(glGetUniformLocation(render, "paint"), 1, 0, 0, 1);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_SCISSOR_TEST);
        glUniform4f(glGetUniformLocation(render, "paint"), 0, 1, 0, 1);
        const void *offset = reinterpret_cast<const void *>(256);
        if (variant == 0)
        {
            glDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_BYTE, offset);
        }
        else
        {
            glMultiDrawElementsIndirectEXT(GL_TRIANGLES, GL_UNSIGNED_BYTE, offset, 2,
                                           variant == 1 ? 0 : 32);
        }
        ASSERT_GL_NO_ERROR();
        EXPECT_PIXEL_RECT_EQ(1, 1, 15, 15, visible ? GLColor::green : GLColor::black);
        EXPECT_PIXEL_COLOR_EQ(0, 0, visible ? GLColor::green : GLColor::red);
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, indices);
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(initial), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(actual[0], 0x0101fbfau);
    EXPECT_EQ(actual[1], 0x01010101u);
    for (size_t i = 2; i < initial.size(); ++i)
    {
        EXPECT_EQ(actual[i], initial[i]) << i;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

class GraphicsPipelineTestMetal : public ComputeDispatchTestMetal
{};

// Keep mutable uniforms, bindings and conversion ranges with the installed
// stage owner, including one program shared by both stages and queued deletion.
TEST_P(GraphicsPipelineTestMetal, GPUUniformConversionsStageOwnershipAndBinary)
{
    constexpr char vertex[]   = R"(#version 310 es
        precision highp float;
        layout(std140) uniform Params {
            layout(row_major) mat2x3 basis; bvec3 enabled; vec4 color;
        } data;
        uniform float factor;
        layout(location=0) out vec4 carrier;
        layout(location=3) out mat2x3 matrices[2];
        void main() {
            vec2 p=gl_VertexID==0 ? vec2(-1,-1) : gl_VertexID==1 ? vec2(3,-1) : vec2(-1,3);
            bool valid=all(equal(data.enabled,bvec3(true,false,true))) &&
                all(equal(data.basis[0],vec3(1,2,3))) && all(equal(data.basis[1],vec3(4,5,6)));
            gl_Position=vec4(valid ? p : vec2(4),0,1);
            carrier=data.color*factor;
            matrices[0]=data.basis; matrices[1]=data.basis*2.;
        }
    )";
    constexpr char fragment[] = R"(#version 310 es
        precision highp float;
        layout(std140) uniform Params {
            layout(row_major) mat2x3 basis; bvec3 enabled; vec4 color;
        } data;
        uniform float factor;
        layout(location=0) in vec4 payload;
        layout(location=3) in mat2x3 received[2];
        out vec4 color;
        void main() {
            bool valid=all(equal(data.enabled,bvec3(true,false,true)));
            for(int m=0;m<2;++m) for(int c=0;c<2;++c)
                valid=valid && all(equal(received[m][c],data.basis[c]*float(m+1)));
            color=valid ? vec4(payload.rgb*data.color.rgb*factor,1) : vec4(1,0,0,1);
        }
    )";
    constexpr char producer[] = R"(#version 310 es
        precision highp float;
        layout(local_size_x=1) in;
        layout(std430,binding=0) buffer Allocation { uint words[]; } data;
        uniform vec4 colors[3];
        void put(uint index,float value) { data.words[index]=floatBitsToUint(value); }
        void block(uint base,vec4 color) {
            put(base,1.); put(base+1u,4.); put(base+4u,2.); put(base+5u,5.);
            put(base+8u,3.); put(base+9u,6.);
            data.words[base+12u]=0x80000000u; data.words[base+13u]=0u;
            data.words[base+14u]=0x01000000u;
            for(uint lane=0u;lane<4u;++lane) put(base+16u+lane,color[lane]);
        }
        void main() {
            block(64u,colors[0]); block(192u,colors[1]); block(320u,colors[2]);
            data.words[400]=3u; data.words[401]=1u; data.words[402]=0u; data.words[403]=0u;
        }
    )";
    auto link                 = [&](GLProgram &program, const char *vs, const char *fs) {
        glProgramParameteri(program, GL_PROGRAM_SEPARABLE, GL_TRUE);
        for (const auto &stage : std::array<std::pair<GLenum, const char *>, 2>{
                 {{GL_VERTEX_SHADER, vs}, {GL_FRAGMENT_SHADER, fs}}})
        {
            if (!stage.second)
            {
                continue;
            }
            GLShader shader(stage.first);
            glShaderSource(shader, 1, &stage.second, nullptr);
            glCompileShader(shader);
            GLint compiled = GL_FALSE;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
            ASSERT_EQ(compiled, GL_TRUE);
            glAttachShader(program, shader);
        }
        glLinkProgram(program);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        ASSERT_EQ(linked, GL_TRUE);
        ASSERT_GL_NO_ERROR();
    };
    GLProgram vs, fs, both, vsBinary, fsBinary, bothBinary;
    ASSERT_NO_FATAL_FAILURE(link(vs, vertex, nullptr));
    ASSERT_NO_FATAL_FAILURE(link(fs, nullptr, fragment));
    ASSERT_NO_FATAL_FAILURE(link(both, vertex, fragment));
    for (GLProgram *destination : {&vsBinary, &fsBinary, &bothBinary})
    {
        glProgramParameteri(*destination, GL_PROGRAM_SEPARABLE, GL_TRUE);
    }
    ASSERT_NO_FATAL_FAILURE(reloadProgram(vs, vsBinary));
    ASSERT_NO_FATAL_FAILURE(reloadProgram(fs, fsBinary));
    ASSERT_NO_FATAL_FAILURE(reloadProgram(both, bothBinary));
    ANGLE_GL_COMPUTE_PROGRAM(produce, producer);
    GLBuffer allocation;
    std::array<uint32_t, 512> expected;
    expected.fill(0xcdcdcdcdu);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(expected), expected.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, allocation);
    GLVertexArray vao;
    glBindVertexArray(vao);
    GLProgramPipeline pipeline;
    glBindProgramPipeline(pipeline);
    std::array<float, 12> colors;
    for (uint32_t phase = 0; phase < 8; ++phase)
    {
        SCOPED_TRACE(phase);
        colors = {
            .25f + .0625f * phase, .5f,  .75f, 1.f, .5f, 1.f, .25f + .0625f * phase, 1.f, .25f,
            .5f + .03125f * phase, .75f, 1.f};
        glUseProgram(produce);
        glUniform4fv(glGetUniformLocation(produce, "colors[0]"), 3, colors.data());
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_UNIFORM_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT |
                        GL_COMMAND_BARRIER_BIT);
        GLProgram *vertexOwner   = phase >= 3 ? &vsBinary : &vs;
        GLProgram *fragmentOwner = phase >= 2 ? &fsBinary : &fs;
        if (phase == 4 || phase == 5)
        {
            vertexOwner = fragmentOwner = &both;
        }
        if (phase == 6)
        {
            vertexOwner = fragmentOwner = &bothBinary;
        }
        const bool shared            = vertexOwner == fragmentOwner;
        const GLuint vertexBinding   = shared ? (phase == 6 ? 13u : 5u) : phase >= 3 ? 11u : 3u;
        const GLuint fragmentBinding = shared ? vertexBinding : phase >= 2 ? 9u : 7u;
        // Leave old bindings pointing at a different color to expose stale maps.
        for (GLuint binding : {3u, 7u, 5u})
        {
            glBindBufferRange(GL_UNIFORM_BUFFER, binding, allocation, 1280, 80);
        }
        glBindBufferRange(GL_UNIFORM_BUFFER, vertexBinding, allocation, shared ? 1280 : 256, 80);
        glBindBufferRange(GL_UNIFORM_BUFFER, fragmentBinding, allocation, shared ? 1280 : 768, 80);
        const float vertexFactor   = phase == 1 || phase == 6 ? .5f : 1.f;
        const float fragmentFactor = shared ? vertexFactor : 1.f;
        glUniformBlockBinding(*vertexOwner, glGetUniformBlockIndex(*vertexOwner, "Params"),
                              vertexBinding);
        glUniformBlockBinding(*fragmentOwner, glGetUniformBlockIndex(*fragmentOwner, "Params"),
                              fragmentBinding);
        glProgramUniform1f(*vertexOwner, glGetUniformLocation(*vertexOwner, "factor"),
                           vertexFactor);
        glProgramUniform1f(*fragmentOwner, glGetUniformLocation(*fragmentOwner, "factor"),
                           fragmentFactor);
        glUseProgramStages(pipeline, GL_VERTEX_SHADER_BIT, *vertexOwner);
        glUseProgramStages(pipeline, GL_FRAGMENT_SHADER_BIT, *fragmentOwner);
        glUseProgram(0);
        if (phase == 3)
        {
            glActiveShaderProgram(pipeline, fs);
            glUniform1f(glGetUniformLocation(fs, "factor"), 9.f);
        }
        if (phase == 5)
        {
            glUseProgram(both);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glUseProgram(0);
        }
        if (phase == 7)
        {
            glActiveShaderProgram(pipeline, 0);
            vsBinary.reset();
            fsBinary.reset();
            vs.reset();
            fs.reset();
        }
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (phase == 5 || phase == 6)
        {
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, allocation);
            glDrawArraysIndirect(GL_TRIANGLE_FAN, reinterpret_cast<const void *>(1600));
        }
        else
        {
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        ASSERT_GL_NO_ERROR();
        GLColor expectedPixel(0, 0, 0, 255);
        for (size_t lane = 0; lane < 3; ++lane)
        {
            const float a       = colors[(shared ? 8 : 0) + lane] * vertexFactor;
            const float b       = colors[(shared ? 8 : 4) + lane] * fragmentFactor;
            expectedPixel[lane] = static_cast<GLubyte>(std::lround(a * b * 255.f));
        }
        EXPECT_PIXEL_COLOR_NEAR(8, 8, expectedPixel, 1);
    }
    auto word = [](float value) {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        return bits;
    };
    for (size_t block = 0; block < 3; ++block)
    {
        const size_t base = 64 + 128 * block;
        for (size_t row = 0; row < 3; ++row)
        {
            expected[base + 4 * row]     = word(float(row + 1));
            expected[base + 4 * row + 1] = word(float(row + 4));
        }
        expected[base + 12] = 0x80000000u;
        expected[base + 13] = 0u;
        expected[base + 14] = 0x01000000u;
        for (size_t lane = 0; lane < 4; ++lane)
        {
            expected[base + 16 + lane] = word(colors[4 * block + lane]);
        }
    }
    expected[400] = 3u;
    expected[401] = 1u;
    expected[402] = 0u;
    expected[403] = 0u;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocation);
    const auto *actual = static_cast<const uint32_t *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(expected), GL_MAP_READ_BIT));
    ASSERT_NE(actual, nullptr);
    for (size_t index = 0; index < expected.size(); ++index)
    {
        EXPECT_EQ(actual[index], expected[index]) << "source/padding/guard word " << index;
    }
    EXPECT_EQ(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), GL_TRUE);
    ASSERT_GL_NO_ERROR();
}

}  // namespace
ANGLE_INSTANTIATE_TEST(ComputeDispatchTestMetal,
                       ES31_METAL().enable(Feature::AlwaysEnableEmulatedMultidrawExtensions));

ANGLE_INSTANTIATE_TEST(ComputeByteIndirectTestMetal,
                       ES31_METAL()
                           .enable(Feature::AlwaysEnableEmulatedMultidrawExtensions)
                           .disable(Feature::HasCheapRenderPass));

ANGLE_INSTANTIATE_TEST(ComputeLinkValidationTestMetal,
                       ES31_METAL(),
                       ES31_METAL().disable(Feature::EnableParallelMtlLibraryCompilation));

ANGLE_INSTANTIATE_TEST(GraphicsPipelineTestMetal,
                       ES31_METAL(),
                       ES31_METAL().disable(Feature::EnableParallelMtlLibraryCompilation));
