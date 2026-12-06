// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Execute MSL translated from GLSL compute shaders without enabling an
// incomplete public GLES profile. GL program/dispatch tests are separate.

#ifdef UNSAFE_BUFFERS_BUILD
#    pragma allow_unsafe_buffers
#endif

#include "common/BinaryStream.h"
#include "libANGLE/renderer/metal/ProgramExecutableMtl.h"
#include "test_utils/ANGLETest.h"
#include "test_utils/gl_raii.h"

#include <cstring>
#include <memory>

#include "GLSLANG/ShaderLang.h"
#include "compiler/translator/msl/TranslatorMSL.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/DisplayMtl.h"

using namespace angle;
using namespace rx;

namespace
{

constexpr char kInvocationShader[] = R"(#version 310 es
precision highp int;
layout(local_size_x = 4, local_size_y = 3, local_size_z = 2) in;
layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D globalResult;
layout(rgba32ui, binding = 1) uniform writeonly highp uimage2D groupResult;

uvec4 globals() {
    bool gridMatches = all(equal(gl_NumWorkGroups, uvec3(3, 2, 2)));
    bool localSizeMatches = all(equal(gl_WorkGroupSize, uvec3(4, 3, 2)));
    return uvec4(gl_GlobalInvocationID,
                 gridMatches && localSizeMatches ? gl_LocalInvocationIndex : 0xffffffffu);
}
uvec4 groups() {
    uint localCode = gl_LocalInvocationID.x + 7u * gl_LocalInvocationID.y +
                     31u * gl_LocalInvocationID.z;
    return uvec4(gl_WorkGroupID, localCode);
}
void main() {
    ivec2 pixel = ivec2(gl_GlobalInvocationID.x,
                       gl_GlobalInvocationID.y + 6u * gl_GlobalInvocationID.z);
    imageStore(globalResult, pixel, globals());
    imageStore(groupResult, pixel, groups());
}
)";

constexpr char kDispatchProducer[] = R"(#version 310 es
precision highp int;
layout(local_size_x = 1) in;
layout(std430, binding = 0) buffer DispatchArguments {
    uint prefix[64];
    uint x; uint y; uint z; uint reserved;
} arguments;
void main() { arguments.x = 3u; arguments.y = 2u; arguments.z = 2u; arguments.reserved = 0u; }
)";

constexpr char kSharedProducer[] = R"(#version 310 es
precision highp int;
layout(local_size_x = 128) in;
layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D result;
void main() {
    imageStore(result, ivec2(gl_LocalInvocationIndex, gl_WorkGroupID.x),
               uvec4(1000u * gl_WorkGroupID.x + 17u));
}
)";

// 128 threads span multiple SIMD groups, including 64-wide Metal hardware. Each thread reads a
// different thread's value, twice, with group-specific seeds to detect leaks
// between groups as well as missing execution or memory synchronization.
constexpr char kSharedShader[] = R"(#version 310 es
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 2) in;
layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D result;
layout(rgba32ui, binding = 1) uniform readonly highp uimage2D sourceImage;
shared uint scratch[128];
uint readPartner(uint index) { return scratch[127u - index]; }
void writeValue(uint index, uint value) { scratch[index] = value; }
void synchronize() { barrier(); }
void main() {
    uint index = gl_LocalInvocationIndex;
    uint seed = imageLoad(sourceImage, ivec2(index, gl_WorkGroupID.x)).x;
    writeValue(index, seed + index);
    synchronize();
    uint first = readPartner(index);
    // Prevent a fast thread overwriting a value still needed by another.
    synchronize();
    writeValue(index, first + 100u);
    synchronize();
    uint second = readPartner(index);
    imageStore(result, ivec2(index, gl_WorkGroupID.x),
               uvec4(first, second, index, gl_WorkGroupID.x));
}
)";

constexpr char kStorageShader[] = R"(#version 310 es
precision highp float;
precision highp int;
layout(local_size_x = 8) in;
struct Record { vec3 direction; uint tag; };
layout(std430, binding = 0) readonly buffer InputData {
    uint prefix;
    bool enabled;
    vec3 normal;
    float weight;
    float coefficients[3];
    mat2x3 matrix;
    Record records[2];
    uint values[];
} inputData;
layout(std140, binding = 1) buffer OutputData {
    uvec3 header;
    bool tag;
    mat2 matrix;
    uint values[];
} outputData;
vec3 normal() { return inputData.normal; }
void storeValue(uint index, uint value) { outputData.values[index] = value; }
void fillHeader(out uvec3 value) { value = uvec3(7, 8, 9); }
void increment(inout uint value) { value += 3u; }
void setFlag(out bool value) { value = true; }
void main() {
    uint index = gl_LocalInvocationIndex;
    bool rangesMatch = inputData.values.length() == 8 && outputData.values.length() == 8;
    uint value = inputData.prefix + (inputData.enabled ? 9u : 0u) + uint(dot(normal(), vec3(1))) +
                 uint(inputData.weight) + uint(inputData.coefficients[index % 3u]) +
                 uint(inputData.matrix[1][2]) + inputData.records[index % 2u].tag +
                 inputData.values[index];
    storeValue(index, rangesMatch ? value : 0xffffffffu);
    increment(outputData.values[index]);
    if (index == 0u) {
        fillHeader(outputData.header);
        outputData.header += uvec3(1, 2, 3);
        setFlag(outputData.tag);
        outputData.matrix[0][0] = inputData.matrix[0][0];
        outputData.matrix[1][0] = inputData.matrix[1][2];
    }
}
)";

struct ComputeKernel
{
    angle::ObjCPtr<id<MTLLibrary>> library;
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    MTLSize localSize;
    std::array<int, 8> imageBindings;
    std::unordered_map<std::string, size_t> storageBindings;
};

class ComputeShaderTestMetal : public ANGLETest<>
{
  protected:
    ComputeShaderTestMetal()
    {
        setWindowWidth(8);
        setWindowHeight(8);
    }

    gl::Context *glContext()
    {
        auto *display    = static_cast<egl::Display *>(getEGLWindow()->getDisplay());
        gl::ContextID id = {
            static_cast<GLuint>(reinterpret_cast<uintptr_t>(getEGLWindow()->getContext()))};
        return display->getContext(id);
    }

    ContextMtl *contextMtl() { return mtl::GetImpl(glContext()); }

    void compileKernel(const char *source, ComputeKernel *result)
    {
        ASSERT_TRUE(sh::Initialize());
        ShBuiltInResources resources;
        sh::InitBuiltInResources(&resources);
        std::unique_ptr<void, decltype(&sh::Destruct)> compiler(
            sh::ConstructCompiler(GL_COMPUTE_SHADER, SH_GLES3_1_SPEC, SH_MSL_METAL_OUTPUT,
                                  &resources),
            sh::Destruct);
        ASSERT_NE(compiler, nullptr);
        ShCompileOptions options                     = {};
        options.metal.defaultUniformsBindingIndex    = mtl::kDefaultUniformsBindingIndex;
        options.metal.driverUniformsBindingIndex     = mtl::kDriverUniformsBindingIndex;
        options.metal.UBOArgumentBufferBindingIndex  = mtl::kUBOArgumentBufferBindingIndex;
        options.objectCode                           = true;
        options.validateAST                          = true;
        options.rescopeGlobalVariables               = true;
        options.simplifyLoopConditions               = true;
        options.initializeUninitializedLocals        = true;
        options.separateCompoundStructDeclarations   = true;
        options.forceDeferNonConstGlobalInitializers = true;
        options.removeInactiveVariables              = true;
        ASSERT_TRUE(sh::Compile(compiler.get(), &source, 1, options))
            << sh::GetInfoLog(compiler.get());
        const auto size = sh::GetComputeShaderLocalGroupSize(compiler.get());
        ASSERT_GT(size[0], 0);
        ASSERT_GT(size[1], 0);
        ASSERT_GT(size[2], 0);
        result->localSize = MTLSizeMake(size[0], size[1], size[2]);

        auto *translator = static_cast<sh::TShHandleBase *>(compiler.get())->getAsTranslatorMSL();
        ASSERT_NE(translator, nullptr);
        result->storageBindings =
            translator->getTranslatorMetalReflection()->getStorageBufferBindings();
        for (size_t binding = 0; binding < result->imageBindings.size(); ++binding)
        {
            result->imageBindings[binding] =
                translator->getTranslatorMetalReflection()->getRWTextureBinding(binding);
        }

        const std::string &msl             = sh::GetObjectCode(compiler.get());
        auto metalOptions                  = angle::adoptObjCPtr([[MTLCompileOptions alloc] init]);
        metalOptions.get().languageVersion = MTLLanguageVersion2_1;
        NSError *error                     = nil;
        result->library                    = angle::adoptObjCPtr([contextMtl()->getMetalDevice()
            newLibraryWithSource:[NSString stringWithUTF8String:msl.c_str()]
                         options:metalOptions.get()
                           error:&error]);
        ASSERT_NE(result->library.get(), nil)
            << (error ? error.localizedDescription.UTF8String : "") << "\n"
            << msl;
        auto function = angle::adoptObjCPtr([result->library.get() newFunctionWithName:@"main0"]);
        ASSERT_NE(function.get(), nil);
        // Exercise the program backend's stage selection, library/pipeline cache
        // and binary serialization, without advertising a partial GL profile.
        gl::InfoLog infoLog;
        auto destroy = [this](gl::ProgramExecutable *executable) {
            executable->destroy(glContext());
            delete executable;
        };
        std::unique_ptr<gl::ProgramExecutable, decltype(destroy)> executable(
            new gl::ProgramExecutable(contextMtl(), &infoLog), destroy);
        executable->setLinkedShaderStages(gl::ShaderType::Compute);
        gl::ShaderMap<std::string> sources;
        sources[gl::ShaderType::Compute] = msl;
        gl::ShaderMap<SharedCompiledShaderStateMtl> shaders;
        shaders[gl::ShaderType::Compute] = std::make_shared<CompiledShaderStateMtl>();
        shaders[gl::ShaderType::Compute]->translatorMetalReflection =
            *translator->getTranslatorMetalReflection();
        gl::ShaderMap<mtl::TranslatedShaderInfo> linked;
        ASSERT_EQ(mtl::MTLGetMSL(contextMtl()->getDisplay()->getFeatures(), *executable, sources,
                                 shaders, &linked),
                  angle::Result::Continue);
        auto *backend = static_cast<ProgramExecutableMtl *>(executable->getImplementation());
        backend->installLinkedShaders(std::move(linked));
        ASSERT_EQ(backend->getComputePipeline(contextMtl(), &result->pipeline),
                  angle::Result::Continue)
            << infoLog.str();
        angle::ObjCPtr<id<MTLComputePipelineState>> cached;
        ASSERT_EQ(backend->getComputePipeline(contextMtl(), &cached), angle::Result::Continue);
        EXPECT_EQ(cached.get(), result->pipeline.get());
        gl::BinaryOutputStream binary;
        backend->save(&binary);
        gl::BinaryInputStream input(binary);
        ASSERT_EQ(backend->load(contextMtl(), &input), angle::Result::Continue);
        ASSERT_FALSE(input.error());
        ASSERT_EQ(backend->getComputePipeline(contextMtl(), &result->pipeline),
                  angle::Result::Continue)
            << infoLog.str();
        for (size_t i = 0; i < result->imageBindings.size(); ++i)
        {
            EXPECT_EQ(backend->getComputeShaderInfo().actualImageBindings[i],
                      result->imageBindings[i]);
        }
    }

    mtl::TextureRef image(size_t width, size_t height)
    {
        auto desc              = angle::adoptObjCPtr([[MTLTextureDescriptor alloc] init]);
        desc.get().pixelFormat = MTLPixelFormatRGBA32Uint;
        desc.get().width       = width;
        desc.get().height      = height;
        desc.get().storageMode = MTLStorageModePrivate;
        desc.get().usage       = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        auto texture           = angle::adoptObjCPtr(
            [contextMtl()->getMetalDevice() newTextureWithDescriptor:desc.get()]);
        return mtl::Texture::MakeFromMetal(texture.get());
    }

    void runStorageLayout(bool rowMajor = false)
    {
        ComputeKernel kernel;
        std::string source = kStorageShader;
        if (rowMajor)
        {
            for (const std::string type : {"mat2x3", "mat2"})
            {
                std::string field = type + " matrix;";
                source.replace(source.find(field), field.size(), "layout(row_major) " + field);
            }
        }
        ASSERT_NO_FATAL_FAILURE(compileKernel(source.c_str(), &kernel));
        const auto inputSlot  = kernel.storageBindings.at("InputData");
        const auto outputSlot = kernel.storageBindings.at("OutputData");
        ASSERT_NE(inputSlot, outputSlot);
        ASSERT_LT(inputSlot, mtl::kMaxComputeStorageBuffers);
        ASSERT_LT(outputSlot, mtl::kMaxComputeStorageBuffers);
        ContextMtl *context = contextMtl();
        mtl::BufferRef allocation;
        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 2048, &allocation), angle::Result::Continue);
        constexpr size_t kInput  = 256;
        constexpr size_t kOutput = 768;
        std::array<uint8_t, 2048> expected;
        expected.fill(0xcd);
        auto putInput = [&](size_t offset, auto value) {
            std::memcpy(expected.data() + kInput + offset, &value, sizeof(value));
        };
        // Independent std430 offsets: vec3 at 16, following float at 28,
        // scalar array stride 4, matrix columns stride 16, record stride 16.
        putInput(0, uint32_t(5));
        putInput(4, uint32_t(1));
        putInput(16, 1.0f);
        putInput(20, 2.0f);
        putInput(24, 3.0f);
        putInput(28, 4.0f);
        putInput(32, 10.0f);
        putInput(36, 20.0f);
        putInput(40, 30.0f);
        putInput(48, 11.0f);
        putInput(rowMajor ? 68 : 72, 17.0f);
        putInput(92, uint32_t(100));
        putInput(108, uint32_t(200));
        for (uint32_t i = 0; i < 8; ++i)
        {
            putInput(112 + i * 4, uint32_t(300 + i));
        }
        auto initial = allocation->map(context);
        ASSERT_GE(initial.size(), expected.size());
        std::memcpy(initial.data(), expected.data(), expected.size());
        allocation->unmap(context);
        mtl::ComputeDriverUniforms driver;
        driver.storageBufferSizes[inputSlot]  = 144;
        driver.storageBufferSizes[outputSlot] = 176;
        context->getComputeCommandEncoder()
            ->setComputePipelineState(kernel.pipeline.get())
            .setBuffer(allocation, kInput, inputSlot)
            .setBufferForWrite(allocation, kOutput, outputSlot)
            .setData(driver, mtl::kDriverUniformsBindingIndex)
            .dispatch(MTLSizeMake(1, 1, 1), kernel.localSize);
        auto putOutput = [&](size_t offset, auto value) {
            std::memcpy(expected.data() + kOutput + offset, &value, sizeof(value));
        };
        // Independent std140 offsets: vec3+scalar share a 16-byte slot;
        // mat2 column stride and trailing scalar array stride are both 16.
        putOutput(0, uint32_t(8));
        putOutput(4, uint32_t(10));
        putOutput(8, uint32_t(12));
        putOutput(12, uint32_t(1));
        putOutput(16, 11.0f);
        putOutput(rowMajor ? 20 : 32, 17.0f);
        for (uint32_t i = 0; i < 8; ++i)
        {
            putOutput(48 + 16 * i, uint32_t(5 + 9 + 6 + 4 + 10 * (i % 3 + 1) + 17 +
                                            100 * (i % 2 + 1) + 300 + i + 3));
        }
        // This is the only GPU result readback. Verify source and guard/padding
        // bytes as well as outputs; both bindings alias the same allocation.
        auto actual = allocation->mapReadOnly(context);
        ASSERT_GE(actual.size(), expected.size());
        for (size_t i = 0; i < expected.size(); ++i)
        {
            EXPECT_EQ(actual[i], expected[i]) << "byte " << i;
        }
        allocation->unmap(context);
        EXPECT_EQ(context->checkCommandBufferError(), angle::Result::Continue);
    }

    void runSharedMemory()
    {
        ComputeKernel kernel, producer;
        ASSERT_NO_FATAL_FAILURE(compileKernel(kSharedShader, &kernel));
        ASSERT_NO_FATAL_FAILURE(compileKernel(kSharedProducer, &producer));
        ASSERT_GE(producer.imageBindings[0], 0);
        ASSERT_GE(kernel.imageBindings[0], 0);
        ASSERT_GE(kernel.imageBindings[1], 0);
        // Ensure this regression actually spans SIMD groups on the tested GPU.
        ASSERT_GT(kernel.localSize.width * kernel.localSize.height * kernel.localSize.depth,
                  kernel.pipeline.get().threadExecutionWidth);
        ASSERT_GT(kernel.pipeline.get().staticThreadgroupMemoryLength, 0u);
        ContextMtl *context = contextMtl();
        auto result         = image(128, 4);
        auto source         = image(128, 4);
        ASSERT_NE(result, nullptr);
        ASSERT_NE(source, nullptr);
        context->getComputeCommandEncoder()
            ->setComputePipelineState(producer.pipeline.get())
            .setData(std::array<uint32_t, 4>{}, mtl::kComputeImageLayerBuffer)
            .setTextureForWrite(source, producer.imageBindings[0])
            .dispatch(MTLSizeMake(4, 1, 1), producer.localSize);
        context->getComputeCommandEncoder()
            ->setComputePipelineState(kernel.pipeline.get())
            .setData(std::array<uint32_t, 4>{}, mtl::kComputeImageLayerBuffer)
            .setTextureForWrite(result, kernel.imageBindings[0])
            .setTexture(source, kernel.imageBindings[1])
            .dispatch(MTLSizeMake(4, 1, 1), kernel.localSize);
        constexpr size_t kRow = 128 * 4 * sizeof(uint32_t);
        mtl::BufferRef readback;
        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 4 * kRow, &readback), angle::Result::Continue);
        context->getBlitCommandEncoder()->copyTextureToBuffer(
            result, 0, mtl::MipmapNativeLevel(0), MTLOriginMake(0, 0, 0), MTLSizeMake(128, 4, 1),
            readback, 0, kRow, 4 * kRow, MTLBlitOptionNone);
        auto data = readback->mapReadOnly(context);
        ASSERT_GE(data.size(), 4 * kRow);
        for (uint32_t group = 0; group < 4; ++group)
        {
            for (uint32_t index = 0; index < 128; ++index)
            {
                std::array<uint32_t, 4> actual;
                std::memcpy(actual.data(), data.data() + group * kRow + index * sizeof(actual),
                            sizeof(actual));
                const uint32_t seed                    = 1000 * group + 17;
                const std::array<uint32_t, 4> expected = {seed + 127 - index, seed + index + 100,
                                                          index, group};
                EXPECT_EQ(actual, expected) << group << ":" << index;
            }
        }
        readback->unmap(context);
        EXPECT_EQ(context->checkCommandBufferError(), angle::Result::Continue);
    }

    void runInvocations(bool indirect)
    {
        ComputeKernel kernel;
        ASSERT_NO_FATAL_FAILURE(compileKernel(kInvocationShader, &kernel));
        ASSERT_GE(kernel.imageBindings[0], 0);
        ASSERT_GE(kernel.imageBindings[1], 0);
        ContextMtl *context = contextMtl();
        auto globalResult   = image(12, 24);
        auto groupResult    = image(12, 24);
        ASSERT_NE(globalResult, nullptr);
        ASSERT_NE(groupResult, nullptr);

        mtl::BufferRef arguments;
        if (indirect)
        {
            ComputeKernel producer;
            ASSERT_NO_FATAL_FAILURE(compileKernel(kDispatchProducer, &producer));
            const auto argumentSlot = producer.storageBindings.at("DispatchArguments");
            ASSERT_LT(argumentSlot, mtl::kMaxComputeStorageBuffers);
            ASSERT_EQ(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, 512,
                                                             &arguments),
                      angle::Result::Continue);
            context->getComputeCommandEncoder()
                ->setComputePipelineState(producer.pipeline.get())
                .setBufferForWrite(arguments, 0, argumentSlot)
                .dispatch(MTLSizeMake(1, 1, 1), producer.localSize);
        }

        auto *compute = context->getComputeCommandEncoder();
        compute->setComputePipelineState(kernel.pipeline.get())
            .setData(std::array<uint32_t, 4>{}, mtl::kComputeImageLayerBuffer)
            .setTextureForWrite(globalResult, kernel.imageBindings[0])
            .setTextureForWrite(groupResult, kernel.imageBindings[1]);
        if (indirect)
        {
            compute->dispatchIndirect(arguments, 256, kernel.localSize);
        }
        else
        {
            compute->dispatch(MTLSizeMake(3, 2, 2), kernel.localSize);
        }

        constexpr size_t kRow   = 256;
        constexpr size_t kImage = 24 * kRow;
        mtl::BufferRef readback;
        ASSERT_EQ(mtl::Buffer::MakeBuffer(context, 2 * kImage, &readback), angle::Result::Continue);
        auto *blit = context->getBlitCommandEncoder();
        blit->copyTextureToBuffer(globalResult, 0, mtl::MipmapNativeLevel(0),
                                  MTLOriginMake(0, 0, 0), MTLSizeMake(12, 24, 1), readback, 0, kRow,
                                  kImage, MTLBlitOptionNone);
        blit->copyTextureToBuffer(groupResult, 0, mtl::MipmapNativeLevel(0), MTLOriginMake(0, 0, 0),
                                  MTLSizeMake(12, 24, 1), readback, kImage, kRow, kImage,
                                  MTLBlitOptionNone);
        auto data = readback->mapReadOnly(context);
        ASSERT_GE(data.size(), 2 * kImage);
        for (uint32_t z = 0; z < 4; ++z)
        {
            for (uint32_t y = 0; y < 6; ++y)
            {
                for (uint32_t x = 0; x < 12; ++x)
                {
                    std::array<uint32_t, 4> global, group;
                    const size_t offset = (y + 6 * z) * kRow + x * sizeof(global);
                    std::memcpy(global.data(), data.data() + offset, sizeof(global));
                    std::memcpy(group.data(), data.data() + kImage + offset, sizeof(group));
                    const std::array<uint32_t, 4> expectedGlobal = {
                        x, y, z, x % 4 + 4 * (y % 3 + 3 * (z % 2))};
                    const std::array<uint32_t, 4> expectedGroup = {
                        x / 4, y / 3, z / 2, x % 4 + 7 * (y % 3) + 31 * (z % 2)};
                    EXPECT_EQ(global, expectedGlobal) << x << ":" << y << ":" << z;
                    EXPECT_EQ(group, expectedGroup) << x << ":" << y << ":" << z;
                }
            }
        }
        readback->unmap(context);
        EXPECT_EQ(context->checkCommandBufferError(), angle::Result::Continue);
    }
};

TEST_P(ComputeShaderTestMetal, GraphicsUniformAndBinaryRegression)
{
    constexpr char vertex[]   = R"(#version 300 es
        in vec4 position;
        uniform float offset;
        void main() { gl_Position = vec4(position.xy + vec2(offset), 0, 1); }
    )";
    constexpr char fragment[] = R"(#version 300 es
        precision highp float;
        uniform vec4 color;
        out vec4 result;
        void main() { result = color; }
    )";
    ANGLE_GL_PROGRAM(program, vertex, fragment);
    glUseProgram(program);
    glUniform1f(glGetUniformLocation(program, "offset"), 0);
    glUniform4f(glGetUniformLocation(program, "color"), 0, 1, 0, 1);
    drawQuad(program, "position", 0);
    ASSERT_GL_NO_ERROR();
    EXPECT_PIXEL_COLOR_EQ(0, 0, GLColor::green);
    GLint length = 0;
    glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
    ASSERT_GT(length, 0);
    std::vector<uint8_t> bytes(length);
    GLenum format   = 0;
    GLsizei written = 0;
    glGetProgramBinary(program, length, &written, &format, bytes.data());
    ASSERT_GL_NO_ERROR();
    ASSERT_GT(written, 0);
    GLProgram loaded;
    glProgramBinary(loaded, format, bytes.data(), written);
    GLint status = 0;
    glGetProgramiv(loaded, GL_LINK_STATUS, &status);
    ASSERT_EQ(status, GL_TRUE);
    glUseProgram(loaded);
    glUniform1f(glGetUniformLocation(loaded, "offset"), 0);
    glUniform4f(glGetUniformLocation(loaded, "color"), 1, 0, 0, 1);
    drawQuad(loaded, "position", 0);
    ASSERT_GL_NO_ERROR();
    EXPECT_PIXEL_COLOR_EQ(0, 0, GLColor::red);
}

TEST_P(ComputeShaderTestMetal, GLSLStorageRowMajorLayoutAndRanges)
{
    runStorageLayout(true);
}

TEST_P(ComputeShaderTestMetal, GLSLStorageLayoutAndRanges)
{
    runStorageLayout();
}

TEST_P(ComputeShaderTestMetal, GLSLSharedMemoryAcrossSIMDGroups)
{
    runSharedMemory();
}

TEST_P(ComputeShaderTestMetal, GLSLInvocationBuiltins)
{
    runInvocations(false);
}

TEST_P(ComputeShaderTestMetal, GLSLGPUGeneratedDispatch)
{
    runInvocations(true);
}

}  // namespace

ANGLE_INSTANTIATE_TEST(ComputeShaderTestMetal, ES3_METAL());
