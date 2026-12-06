// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Backend tests for GPU argument buffers. These use native MSL kernels and do
// not establish public GLES compute or multi-draw-indirect support.

#include "test_utils/ANGLETest.h"
#include "test_utils/gl_raii.h"

#include <algorithm>
#include <array>
#include <vector>

#include <cstddef>
#include <cstring>

#ifdef UNSAFE_BUFFERS_BUILD
#    pragma allow_unsafe_buffers
#endif

#include "common/apple_platform_utils.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/DisplayMtl.h"
#include "libANGLE/renderer/metal/mtl_draw_command_conversion.h"

using namespace angle;
using namespace rx;

namespace
{

static_assert(sizeof(MTLDispatchThreadgroupsIndirectArguments) == 12);
static_assert(sizeof(MTLDrawPrimitivesIndirectArguments) == 16);
static_assert(sizeof(MTLDrawIndexedPrimitivesIndirectArguments) == 20);
static_assert(offsetof(MTLDrawIndexedPrimitivesIndirectArguments, baseVertex) == 12);

constexpr char kShaders[] = R"(
#include <metal_stdlib>
using namespace metal;

// All offsets are in uints, independently of Metal's host argument structs.
kernel void prepare(device uint *commands [[buffer(0)]])
{
    commands[4] = 3;
    commands[5] = 2;
    commands[6] = 2;
}

kernel void generate(device uint *commands [[buffer(0)]],
                     constant uint &mask [[buffer(1)]],
                     uint3 id [[thread_position_in_grid]],
                     uint3 groups [[threadgroups_per_grid]])
{
    if (id.x >= 2 || id.y != 0 || id.z != 0)
        return;
    uint slot = id.x;
    uint visible = ((mask >> slot) & 1u) * uint(all(groups == uint3(3, 2, 2)));
    uint count = (mask & 8u) != 0 ? 0 : 3;
    uint a = 16 + slot * 8;
    commands[a + 0] = count;
    commands[a + 1] = visible;
    commands[a + 2] = 3;
    commands[a + 3] = 0;
    uint e = 40 + slot * 8;
    commands[e + 0] = count;
    commands[e + 1] = visible;
    commands[e + 2] = 1;
    commands[e + 3] = as_type<uint>(-5);
    commands[e + 4] = 0;
}

constant float2 positions[] = {float2(-1, -1), float2(3, -1), float2(-1, 3)};
vertex float4 arraysVertex(uint id [[vertex_id]])
{
    return id >= 3 && id < 6 ? float4(positions[id - 3], 0, 1) : float4(4, 4, 0, 1);
}
vertex float4 indexedVertex(uint id [[vertex_id]])
{
    return id < 3 ? float4(positions[id], 0, 1) : float4(4, 4, 0, 1);
}
fragment float4 colorFragment() { return float4(1, 0, 0, 1); }
)";

class IndirectCommandTestMetal : public ANGLETest<>
{
  protected:
    IndirectCommandTestMetal()
    {
        setWindowWidth(8);
        setWindowHeight(8);
    }

    void runCommands(bool replaceStorage)
    {
        ANGLE_SKIP_TEST_IF(!IsMetalRendererAvailable());
        auto *display           = static_cast<egl::Display *>(getEGLWindow()->getDisplay());
        gl::ContextID contextID = {
            static_cast<GLuint>(reinterpret_cast<uintptr_t>(getEGLWindow()->getContext()))};
        gl::Context *glContext = display->getContext(contextID);
        ContextMtl *context    = mtl::GetImpl(glContext);
        ASSERT_NE(context, nullptr);

        NSError *error = nil;
        auto library   = angle::adoptObjCPtr([context->getMetalDevice()
            newLibraryWithSource:[NSString stringWithUTF8String:kShaders]
                         options:nil
                           error:&error]);
        ASSERT_NE(library.get(), nil) << (error ? error.localizedDescription.UTF8String : "");
        auto prepareFunction = angle::adoptObjCPtr([library.get() newFunctionWithName:@"prepare"]);
        auto generateFunction =
            angle::adoptObjCPtr([library.get() newFunctionWithName:@"generate"]);
        auto prepare = angle::adoptObjCPtr([context->getMetalDevice()
            newComputePipelineStateWithFunction:prepareFunction.get()
                                          error:&error]);
        ASSERT_NE(prepare.get(), nil) << (error ? error.localizedDescription.UTF8String : "");
        auto generate = angle::adoptObjCPtr([context->getMetalDevice()
            newComputePipelineStateWithFunction:generateFunction.get()
                                          error:&error]);
        ASSERT_NE(generate.get(), nil) << (error ? error.localizedDescription.UTF8String : "");

        auto fragment = angle::adoptObjCPtr([library.get() newFunctionWithName:@"colorFragment"]);
        std::array<angle::ObjCPtr<id<MTLRenderPipelineState>>, 2> pipelines;
        for (size_t indexed = 0; indexed < pipelines.size(); ++indexed)
        {
            auto vertex = angle::adoptObjCPtr(
                [library.get() newFunctionWithName:indexed ? @"indexedVertex" : @"arraysVertex"]);
            auto desc = angle::adoptObjCPtr([[MTLRenderPipelineDescriptor alloc] init]);
            desc.get().vertexFunction                  = vertex.get();
            desc.get().fragmentFunction                = fragment.get();
            desc.get().colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
            pipelines[indexed] = angle::adoptObjCPtr([context->getMetalDevice()
                newRenderPipelineStateWithDescriptor:desc.get()
                                               error:&error]);
            ASSERT_NE(pipelines[indexed].get(), nil)
                << (error ? error.localizedDescription.UTF8String : "");
        }

        constexpr size_t kFrames        = 16;
        constexpr size_t kBytesPerRow   = 256;
        constexpr size_t kBytesPerImage = kBytesPerRow * 8;
        mtl::BufferRef commands, indices, readback;
        ASSERT_EQ(
            mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, 256, &commands),
            angle::Result::Continue);
        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 5 * sizeof(uint32_t), &indices),
                  angle::Result::Continue);
        const std::array<uint32_t, 5> indexData = {99, 99, 5, 6, 7};
        auto mapped                             = indices->map(context);
        ASSERT_GE(mapped.size(), sizeof(indexData));
        std::memcpy(mapped.data(), indexData.data(), sizeof(indexData));
        indices->unmap(context);
        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, kFrames * kBytesPerImage, &readback),
                  angle::Result::Continue);

        mtl::TextureRef target;
        ASSERT_EQ(mtl::Texture::Make2DTexture(
                      context, context->getPixelFormat(angle::FormatID::R8G8B8A8_UNORM), 8, 8, 1,
                      true, false, &target),
                  angle::Result::Continue);

        // Queue every frame before the sole final CPU readback. This covers
        // render -> compute reuse of the same underlying allocation.
        for (uint32_t frame = 0; frame < kFrames; ++frame)
        {
            if (replaceStorage && frame != 0)
            {
                commands.reset();
                ASSERT_EQ(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate,
                                                                 256, &commands),
                          angle::Result::Continue);
            }
            auto *compute = context->getComputeCommandEncoder();
            compute->setComputePipelineState(prepare.get())
                .setBufferForWrite(commands, 0, 0)
                .dispatch(MTLSizeMake(1, 1, 1), MTLSizeMake(1, 1, 1));
            // Separate encoders establish the producer/consumer dependency
            // using ANGLE's tracked Metal resources, without a CPU wait.
            context->endEncoding(true);
            compute             = context->getComputeCommandEncoder();
            const uint32_t mask = frame;
            compute->setComputePipelineState(generate.get())
                .setBufferForWrite(commands, 0, 0)
                .setData(mask, 1)
                .dispatchIndirect(commands, 16, MTLSizeMake(2, 1, 1));

            auto *render =
                context->getTextureRenderCommandEncoder(target, mtl::MipmapNativeLevel(0), 0);
            render->setColorLoadAction(MTLLoadActionClear, MTLClearColorMake(0, 0, 1, 1), 0);
            render->setColorStoreAction(MTLStoreActionStore, 0);
            const bool indexed = (frame / 4) % 2 != 0;
            render->setRenderPipelineState(pipelines[indexed].get());
            render->setScissorRect(MTLScissorRect{0, 0, 8, 8});
            for (size_t slot = 0; slot < 2; ++slot)
            {
                render->setViewport(MTLViewport{double(slot * 4), 0, 4, 8, 0, 1});
                if (indexed)
                {
                    render->drawIndexedIndirect(MTLPrimitiveTypeTriangle, MTLIndexTypeUInt32,
                                                indices, sizeof(uint32_t), commands,
                                                160 + slot * 32);
                }
                else
                {
                    render->drawIndirect(MTLPrimitiveTypeTriangle, commands, 64 + slot * 32);
                }
            }
            // The render stream must retain each argument allocation until it
            // has replayed, even if the application drops its reference.
            if (replaceStorage)
            {
                commands.reset();
            }
            context->getBlitCommandEncoder()->copyTextureToBuffer(
                target, 0, mtl::MipmapNativeLevel(0), MTLOriginMake(0, 0, 0), MTLSizeMake(8, 8, 1),
                readback, frame * kBytesPerImage, kBytesPerRow, kBytesPerImage, MTLBlitOptionNone);
        }

        auto pixels = readback->mapReadOnly(context);
        ASSERT_GE(pixels.size(), kFrames * kBytesPerImage);
        for (size_t frame = 0; frame < kFrames; ++frame)
        {
            for (size_t y = 0; y < 8; ++y)
            {
                for (size_t x = 0; x < 8; ++x)
                {
                    const size_t offset = frame * kBytesPerImage + y * kBytesPerRow + x * 4;
                    const bool visible  = (frame & 8) == 0 && (((frame % 4) >> (x / 4)) & 1);
                    EXPECT_EQ(pixels[offset + 0], visible ? 255 : 0)
                        << frame << ":" << x << ":" << y;
                    EXPECT_EQ(pixels[offset + 1], 0);
                    EXPECT_EQ(pixels[offset + 2], visible ? 0 : 255)
                        << frame << ":" << x << ":" << y;
                    EXPECT_EQ(pixels[offset + 3], 255);
                }
            }
        }
        readback->unmap(context);
        EXPECT_EQ(context->checkCommandBufferError(), angle::Result::Continue);
        context->invalidateState(glContext);
    }
};

// Ordinary GLES 3.0 draws must use the specified provoking vertex even when
// their topology or index representation needs emulation. The reference uses
// independent primitive-list assembly, never the fan/loop backend being tested.
TEST_P(IndirectCommandTestMetal, DirectPrimitiveConversionAndIncompleteDraws)
{
    ASSERT_TRUE(EnsureGLExtensionEnabled("GL_ANGLE_provoking_vertex"));
    constexpr char vertex[]   = R"(#version 300 es
        layout(location=0) in vec2 position;
        uniform bool buffered;
        flat out int identity;
        void main() {
            int i=(gl_VertexID==255 || gl_VertexID==65535) ? 11 : gl_VertexID;
            vec2 p=vec2(float(i%4)*.5-.75,float((i/4)%4)*.5-.75);
            gl_Position=vec4((buffered ? position : p)+vec2(float(gl_InstanceID)*.03,0),0,1);
            gl_PointSize=1.; identity=i;
        }
    )";
    constexpr char fragment[] = R"(#version 300 es
        precision highp float;
        flat in int identity;
        out vec4 color;
        void main() { color=vec4(float(identity&3)/3.,float((identity>>2)&3)/3.,1,.5); }
    )";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    glUseProgram(program);
    GLTexture color;
    GLFramebuffer framebuffer;
    glBindTexture(GL_TEXTURE_2D, color);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    ASSERT_GLENUM_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 16, 16);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    GLBuffer source, reference, vertices;
    std::vector<float> positions(2 * 65536);
    for (size_t index = 0; index < 65536; ++index)
    {
        const size_t identity    = (index == 255 || index == 65535) ? 11 : index;
        positions[2 * index]     = float(identity % 4) * .5f - .75f;
        positions[2 * index + 1] = float((identity / 4) % 4) * .5f - .75f;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glBufferData(GL_ARRAY_BUFFER, positions.size() * sizeof(float), positions.data(),
                 GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    constexpr std::array<uint32_t, 14> pattern = {
        UINT32_MAX, 1, 2, 3, UINT32_MAX, UINT32_MAX, 5, 6, 7, 8, UINT32_MAX, 9, 10, UINT32_MAX};
    size_t compared = 0;
    for (bool buffered : {false, true})
    {
        for (GLenum mode : {GL_POINTS, GL_LINES, GL_LINE_LOOP, GL_LINE_STRIP, GL_TRIANGLES,
                            GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN})
        {
            for (uint32_t representation = 0; representation < 7; ++representation)
            {
                for (bool restarting : {false, true})
                {
                    for (bool last : {false, true})
                    {
                        glUniform1i(glGetUniformLocation(program, "buffered"), buffered ? 1 : 0);
                        if (buffered)
                        {
                            glEnableVertexAttribArray(0);
                        }
                        else
                        {
                            glDisableVertexAttribArray(0);
                        }
                        const bool arrays       = representation == 0;
                        const bool client       = representation >= 4;
                        const uint32_t width    = arrays ? 0u : 1u << ((representation - 1) % 3);
                        const GLenum type       = width == 1   ? GL_UNSIGNED_BYTE
                                                  : width == 2 ? GL_UNSIGNED_SHORT
                                                               : GL_UNSIGNED_INT;
                        const uint32_t sentinel = width == 1   ? 0xffu
                                                  : width == 2 ? 0xffffu
                                                               : UINT32_MAX;
                        std::vector<uint32_t> input;
                        const size_t prefix = client ? 3u : 3u * width;
                        std::vector<uint8_t> bytes(prefix + 14 * width + 5, 0xcdu);
                        for (size_t i = 0; i < pattern.size(); ++i)
                        {
                            uint32_t value = arrays ? static_cast<uint32_t>(i) + 3u : pattern[i];
                            if (!arrays && value == UINT32_MAX)
                            {
                                value = restarting || width < 4 ? sentinel : 12u;
                            }
                            input.push_back(value);
                            for (uint32_t byte = 0; byte < width; ++byte)
                            {
                                bytes[prefix + i * width + byte] =
                                    static_cast<uint8_t>(value >> (8 * byte));
                            }
                        }
                        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, source);
                        glBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes.size(), bytes.data(),
                                     GL_STATIC_DRAW);
                        for (GLsizei count : {0, 1, 2, 3, 4, 14})
                        {
                            for (GLsizei instances : {1, 2})
                            {
                                SCOPED_TRACE(testing::Message()
                                             << "mode=" << mode << " buffered=" << buffered
                                             << " source=" << representation
                                             << " restart=" << restarting << " last=" << last
                                             << " count=" << count << " instances=" << instances);
                                std::vector<uint32_t> list, segment;
                                auto emitSegment = [&]() {
                                    auto line = [&](uint32_t a, uint32_t b) {
                                        list.push_back(last ? b : a);
                                        list.push_back(last ? a : b);
                                    };
                                    auto triangle = [&](uint32_t a, uint32_t b, uint32_t c,
                                                        uint32_t provoking) {
                                        const uint32_t vertices[3] = {a, b, c};
                                        for (uint32_t corner = 0; corner < 3; ++corner)
                                        {
                                            list.push_back(vertices[(provoking + corner) % 3]);
                                        }
                                    };
                                    for (size_t i = 0; i < segment.size(); ++i)
                                    {
                                        switch (mode)
                                        {
                                            case GL_POINTS:
                                                list.push_back(segment[i]);
                                                break;
                                            case GL_LINES:
                                                if (i % 2)
                                                {
                                                    line(segment[i - 1], segment[i]);
                                                }
                                                break;
                                            case GL_LINE_LOOP:
                                            case GL_LINE_STRIP:
                                                if (i)
                                                {
                                                    line(segment[i - 1], segment[i]);
                                                }
                                                break;
                                            case GL_TRIANGLES:
                                                if (i % 3 == 2)
                                                {
                                                    triangle(segment[i - 2], segment[i - 1],
                                                             segment[i], last ? 2u : 0u);
                                                }
                                                break;
                                            case GL_TRIANGLE_STRIP:
                                                if (i >= 2)
                                                {
                                                    triangle(segment[i % 2 ? i - 1 : i - 2],
                                                             segment[i % 2 ? i - 2 : i - 1],
                                                             segment[i],
                                                             last    ? 2u
                                                             : i % 2 ? 1u
                                                                     : 0u);
                                                }
                                                break;
                                            case GL_TRIANGLE_FAN:
                                                if (i >= 2)
                                                {
                                                    triangle(segment[0], segment[i - 1], segment[i],
                                                             last ? 2u : 1u);
                                                }
                                                break;
                                        }
                                    }
                                    if (mode == GL_LINE_LOOP && segment.size() > 1)
                                    {
                                        line(segment.back(), segment.front());
                                    }
                                    segment.clear();
                                };
                                for (GLsizei i = 0; i < count; ++i)
                                {
                                    if (!arrays && restarting && input[i] == sentinel)
                                    {
                                        emitSegment();
                                    }
                                    else
                                    {
                                        segment.push_back(input[i]);
                                    }
                                }
                                emitSegment();
                                glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                                glProvokingVertexANGLE(GL_FIRST_VERTEX_CONVENTION_ANGLE);
                                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, reference);
                                glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                                             std::max<size_t>(4, list.size() * 4),
                                             list.empty() ? nullptr : list.data(), GL_STATIC_DRAW);
                                glClearColor(0, 0, 1, 1);
                                glClear(GL_COLOR_BUFFER_BIT);
                                const GLenum nativeMode = mode == GL_POINTS      ? GL_POINTS
                                                          : mode >= GL_TRIANGLES ? GL_TRIANGLES
                                                                                 : GL_LINES;
                                if (!list.empty())
                                {
                                    glDrawElementsInstanced(nativeMode, list.size(),
                                                            GL_UNSIGNED_INT, nullptr, instances);
                                }
                                std::array<GLColor, 256> expected, actual;
                                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE,
                                             expected.data());
                                glClear(GL_COLOR_BUFFER_BIT);
                                if (restarting)
                                {
                                    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                                }
                                glProvokingVertexANGLE(last ? GL_LAST_VERTEX_CONVENTION_ANGLE
                                                            : GL_FIRST_VERTEX_CONVENTION_ANGLE);
                                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, client ? 0u : source.get());
                                if (arrays)
                                {
                                    glDrawArraysInstanced(mode, 3, count, instances);
                                }
                                else
                                {
                                    glDrawElementsInstanced(
                                        mode, count, type,
                                        client ? static_cast<const void *>(bytes.data() + prefix)
                                               : reinterpret_cast<const void *>(prefix),
                                        instances);
                                }
                                ASSERT_GL_NO_ERROR();
                                glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE,
                                             actual.data());
                                ASSERT_EQ(actual, expected);
                                ++compared;
                            }
                        }
                    }
                }
            }
        }
    }
    RecordProperty("ComparedDirectFrames", compared);
    EXPECT_EQ(compared, 4704u);
}

// Exercise the real GPU conversion kernel at the GLsizei/uint expansion boundary
// without submitting billions of rasterized vertices. Readback is test-only.
TEST_P(IndirectCommandTestMetal, ProceduralArrayCommandBoundaries)
{
    auto *display                 = static_cast<egl::Display *>(getEGLWindow()->getDisplay());
    const gl::ContextID contextID = {
        static_cast<GLuint>(reinterpret_cast<uintptr_t>(getEGLWindow()->getContext()))};
    gl::Context *glContext = display->getContext(contextID);
    ContextMtl *context    = mtl::GetImpl(glContext);
    ASSERT_NE(context, nullptr);
    NSError *error = nil;
    auto library   = angle::adoptObjCPtr([context->getMetalDevice()
        newLibraryWithSource:[NSString stringWithUTF8String:mtl::kProceduralArrayDrawShader]
                     options:nil
                       error:&error]);
    ASSERT_NE(library.get(), nil) << (error ? error.localizedDescription.UTF8String : "");
    auto function = angle::adoptObjCPtr([library.get() newFunctionWithName:@"main0"]);
    auto pipeline = angle::adoptObjCPtr([context->getMetalDevice()
        newComputePipelineStateWithFunction:function.get()
                                      error:&error]);
    ASSERT_NE(pipeline.get(), nil) << (error ? error.localizedDescription.UTF8String : "");
    const std::array<uint32_t, 9> counts = {0u,          1u,          2u,          3u,         4u,
                                            0x55555555u, 0x55555556u, 0x7ffffffeu, 0x7fffffffu};
    constexpr uint32_t guard             = 0xcdcdcdcdu;
    size_t compared                      = 0;
    for (uint32_t mode : {1u, 2u, 3u, 4u, 5u, 6u})
    {
        for (uint32_t count : counts)
        {
            for (uint32_t first : {0u, 3u, 0x80000000u, 0xfffffffeu, 0xffffffffu})
            {
                for (uint32_t instances : {0u, 1u, 3u, 0x7fffffffu})
                {
                    for (uint32_t baseInstance : {0u, 3u})
                    {
                        SCOPED_TRACE(testing::Message()
                                     << mode << ":" << count << ":" << first << ":" << instances);
                        mtl::BufferRef source, output;
                        // The command ends at the end of its allocation: a fifth word is illegal.
                        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 272, &source),
                                  angle::Result::Continue);
                        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 128, &output),
                                  angle::Result::Continue);
                        std::array<uint32_t, 68> input;
                        input.fill(guard);
                        input[64]  = count;
                        input[65]  = instances;
                        input[66]  = first;
                        input[67]  = baseInstance;
                        auto write = source->map(context);
                        std::memcpy(write.data(), input.data(), sizeof(input));
                        source->unmap(context);
                        std::array<uint32_t, 32> expected;
                        expected.fill(guard);
                        write = output->map(context);
                        std::memcpy(write.data(), expected.data(), sizeof(expected));
                        output->unmap(context);
                        const std::array<uint32_t, 2> params = {mode, 2u};
                        auto *encoder                        = context->getComputeCommandEncoder();
                        encoder->setComputePipelineState(pipeline.get());
                        encoder->setBuffer(source, 256, 0);
                        encoder->setBufferForWrite(output, 32, 1);
                        encoder->setData(params, 2);
                        encoder->dispatch(MTLSizeMake(1, 1, 1), MTLSizeMake(1, 1, 1));
                        const uint64_t bounded =
                            std::min<uint64_t>(count, uint64_t(0xffffffffu) - first);
                        uint64_t primitives = 0;
                        switch (mode)
                        {
                            case 1:
                                primitives = bounded / 2;
                                break;
                            case 2:
                                primitives = bounded > 1 ? bounded : 0;
                                break;
                            case 3:
                                primitives = bounded > 1 ? bounded - 1 : 0;
                                break;
                            case 4:
                                primitives = bounded / 3;
                                break;
                            default:
                                primitives = bounded > 2 ? bounded - 2 : 0;
                                break;
                        }
                        const uint64_t chunk    = (primitives + 1) / 2;
                        const uint64_t vertices = chunk * (mode >= 4 ? 3 : 2);
                        ASSERT_LE(vertices, uint64_t(0xffffffffu));
                        expected[8]  = static_cast<uint32_t>(vertices);
                        expected[9]  = instances * 2u;
                        expected[10] = 0;
                        expected[11] = baseInstance;
                        expected[16] = first;
                        expected[17] = static_cast<uint32_t>(bounded);
                        expected[18] = mode;
                        expected[19] = 2;
                        expected[20] = static_cast<uint32_t>(chunk);
                        expected[21] = static_cast<uint32_t>(primitives);
                        expected[22] = baseInstance;
                        auto read    = output->mapReadOnly(context);
                        ASSERT_GE(read.size(), sizeof(expected));
                        EXPECT_EQ(std::memcmp(read.data(), expected.data(), sizeof(expected)), 0);
                        output->unmap(context);
                        read = source->mapReadOnly(context);
                        ASSERT_GE(read.size(), sizeof(input));
                        EXPECT_EQ(std::memcmp(read.data(), input.data(), sizeof(input)), 0);
                        source->unmap(context);
                        ++compared;
                    }
                }
            }
        }
    }
    EXPECT_EQ(compared, 2160u);
    RecordProperty("ComparedCommandPackets", compared);
    EXPECT_EQ(context->checkCommandBufferError(), angle::Result::Continue);
    context->invalidateState(glContext);
}

TEST_P(IndirectCommandTestMetal, ReuseGPUGeneratedArguments)
{
    runCommands(false);
}

TEST_P(IndirectCommandTestMetal, RetainGPUGeneratedArguments)
{
    runCommands(true);
}

}  // namespace

ANGLE_INSTANTIATE_TEST(IndirectCommandTestMetal, ES3_METAL());
