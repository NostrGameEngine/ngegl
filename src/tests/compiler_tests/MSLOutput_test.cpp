//
// Copyright 2017 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MSLOutput_test.cpp:
//   Tests for MSL output.
//

#include <regex>
#include <utility>
#include "GLSLANG/ShaderLang.h"
#include "angle_gl.h"
#include "gtest/gtest.h"
#include "tests/test_utils/compiler_test.h"

using namespace sh;

class MSLOutputTestBase : public MatchOutputCodeTest
{
  public:
    MSLOutputTestBase(GLenum shaderType) : MatchOutputCodeTest(shaderType, SH_MSL_METAL_OUTPUT)
    {
        setDefaultCompileOptions(defaultOptions());
    }
    static ShCompileOptions defaultOptions()
    {
        ShCompileOptions options = {};
        // Default options that are forced for MSL output.
        options.rescopeGlobalVariables             = true;
        options.simplifyLoopConditions             = true;
        options.initializeUninitializedLocals      = true;
        options.separateCompoundStructDeclarations = true;
        options.removeInactiveVariables            = true;
        options.retainInactiveFragmentOutputs      = true;
        // The tests also test that validation succeeds. This should be also the
        // default forced option, but currently MSL backend does not generate
        // valid trees. Once validateAST is forced, move to above hunk.
        options.validateAST = true;
        return options;
    }
};

class MSLOutputTest : public MSLOutputTestBase
{
  public:
    MSLOutputTest() : MSLOutputTestBase(GL_FRAGMENT_SHADER) {}
};

class MSLVertexOutputTest : public MSLOutputTestBase
{
  public:
    MSLVertexOutputTest() : MSLOutputTestBase(GL_VERTEX_SHADER) {}
};

class MSLComputeOutputTest : public MSLOutputTestBase
{
  public:
    MSLComputeOutputTest() : MSLOutputTestBase(GL_COMPUTE_SHADER)
    {
        setDefaultCompileOptions(defaultOptions());
    }
    static ShCompileOptions defaultOptions()
    {
        auto options                                = MSLOutputTestBase::defaultOptions();
        options.metal.defaultUniformsBindingIndex   = 19;
        options.metal.driverUniformsBindingIndex    = 17;
        options.metal.UBOArgumentBufferBindingIndex = 24;
        return options;
    }
};

TEST_F(MSLComputeOutputTest, EmptyKernel)
{
    compile(R"(#version 310 es
        layout(local_size_x = 2, local_size_y = 3, local_size_z = 4) in;
        void main() {}
    )");
    EXPECT_TRUE(foundInCode("kernel void main0("));
}

// Kernel inputs must be forwarded through helper functions without creating
// module-scope per-invocation variables or graphics stage inputs.
TEST_F(MSLComputeOutputTest, InvocationBuiltinsInHelper)
{
    compile(R"(#version 310 es
        layout(local_size_x = 2, local_size_y = 3, local_size_z = 4) in;
        layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D result;
        uvec4 values() {
            return uvec4(gl_WorkGroupID + gl_LocalInvocationID + gl_NumWorkGroups,
                         gl_LocalInvocationIndex + gl_WorkGroupSize.z);
        }
        void main() {
            imageStore(result, ivec2(gl_GlobalInvocationID.xy), values());
        }
    )");
    EXPECT_TRUE(foundInCode("[[threadgroups_per_grid]]"));
    EXPECT_TRUE(foundInCode("[[threadgroup_position_in_grid]]"));
    EXPECT_TRUE(foundInCode("[[thread_position_in_threadgroup]]"));
    EXPECT_TRUE(foundInCode("[[thread_position_in_grid]]"));
    EXPECT_TRUE(foundInCode("[[thread_index_in_threadgroup]]"));
    EXPECT_TRUE(notFoundInCode("[[stage_in]]"));
    EXPECT_TRUE(notFoundInCode("gl_WorkGroupSize"));
}

TEST_F(MSLComputeOutputTest, SharedMemoryInHelpers)
{
    compile(R"(#version 310 es
        layout(local_size_x = 64) in;
        layout(rgba32ui, binding = 0) uniform writeonly highp uimage2D result;
        shared uint scratch[64];
        void storeValue(uint i) { scratch[i] = i; }
        uint loadValue(uint i) { return scratch[63u - i]; }
        void synchronize() { barrier(); }
        void main() {
            storeValue(gl_LocalInvocationIndex);
            synchronize();
            imageStore(result, ivec2(gl_LocalInvocationIndex, 0),
                       uvec4(loadValue(gl_LocalInvocationIndex)));
        }
    )");
    EXPECT_TRUE(foundInCode("threadgroup ANGLE_SharedGlobals"));
    EXPECT_TRUE(foundInCode("threadgroup_barrier(metal::mem_flags::mem_threadgroup)"));
    EXPECT_TRUE(notFoundInCode("simdgroup_barrier"));
}

TEST_F(MSLComputeOutputTest, StorageBufferScalarAndVectorAccess)
{
    compile(R"(#version 310 es
        layout(local_size_x = 8) in;
        layout(std430, binding = 0) buffer Data {
            vec3 normal;
            uint count;
            float weights[];
        } data;
        void storeValue(uint index, float value) { data.weights[index] = value; }
        void main() {
            uint index = gl_GlobalInvocationID.x;
            vec3 value = data.normal;
            storeValue(index, value.x + float(data.count) + float(data.weights.length()));
            if (index == 0u) data.normal = value * 2.0;
        }
    )");
    EXPECT_TRUE(foundInCode("device uchar *"));
    EXPECT_TRUE(foundInCode("reinterpret_cast<device"));
    EXPECT_TRUE(foundInCode("[[buffer(0)]]"));
    EXPECT_TRUE(notFoundInCode("constant Data"));
}

// Hosts targeting MSL 2.3 expose the concrete atomic types only.
TEST_F(MSLComputeOutputTest, PortableStorageAndSharedAtomics)
{
    compile(R"(#version 310 es
        layout(local_size_x = 8) in;
        layout(std430, binding = 0) buffer Data { int minimum; } data;
        shared uint count;
        void main() {
            if (gl_LocalInvocationIndex == 0u) count = 0u;
            barrier();
            uint previous = atomicAdd(count, 1u);
            atomicMin(data.minimum, -int(previous));
        }
    )");
    EXPECT_TRUE(foundInCode("metal::atomic_int"));
    EXPECT_TRUE(foundInCode("metal::atomic_uint"));
    EXPECT_TRUE(notFoundInCode("metal::atomic<"));
}

TEST_F(MSLComputeOutputTest, AnonymousStorageBlock)
{
    compile(R"(#version 310 es
        layout(local_size_x = 4) in;
        layout(std140, binding = 0) buffer Data { uint values[]; };
        void main() { values[gl_GlobalInvocationID.x] = gl_GlobalInvocationID.x; }
    )");
    EXPECT_TRUE(foundInCode("device uchar *"));
    EXPECT_TRUE(foundInCode("* 16u"));
}

TEST_F(MSLComputeOutputTest, StorageMatrixGatherScatter)
{
    compile(R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, row_major, binding = 0) buffer Data { mat2 value; } data;
        void main() { data.value = data.value * 2.0; }
    )");
    EXPECT_TRUE(foundInCode("::load("));
    EXPECT_TRUE(foundInCode("::store("));
}

TEST_F(MSLComputeOutputTest, StorageBlockArrayDescriptors)
{
    compile(R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Data { uint prefix; uint values[]; } data[2];
        void main() {
            data[1].values[0] = data[0].values[0] + uint(data[1].values.length());
        }
    )");
    EXPECT_TRUE(foundInCode("metal::array<device uchar *, 2>"));
    EXPECT_TRUE(foundInCode("[[buffer(0)]]"));
    EXPECT_TRUE(foundInCode("[[buffer(1)]]"));
}

TEST_F(MSLComputeOutputTest, RejectOverlappingComputeResourceSlots)
{
    const std::string source                 = R"(#version 310 es
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) buffer Data { uint value; } data;
        void main() { data.value = 7u; }
    )";
    auto options                             = defaultOptions();
    options.metal.driverUniformsBindingIndex = 0;
    std::string log;
    EXPECT_FALSE(compileTestShader(GL_COMPUTE_SHADER, SH_GLES3_1_SPEC, SH_MSL_METAL_OUTPUT, source,
                                   options, nullptr, &log));
    EXPECT_NE(log.find("overlap"), std::string::npos) << log;
}

// Test that having dynamic indexing of a vector inside the right hand side of logical or doesn't
// trigger asserts in MSL output.
TEST_F(MSLOutputTest, DynamicIndexingOfVectorOnRightSideOfLogicalOr)
{
    const std::string &shaderString =
        "#version 300 es\n"
        "precision highp float;\n"
        "out vec4 my_FragColor;\n"
        "uniform int u1;\n"
        "void main() {\n"
        "   bvec4 v = bvec4(true, true, true, false);\n"
        "   my_FragColor = vec4(v[u1 + 1] || v[u1]);\n"
        "}\n";
    compile(shaderString);
}

// Test that having an array constructor as a statement doesn't trigger an assert in MSL output.
TEST_F(MSLOutputTest, ArrayConstructorStatement)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;
        out vec4 outColor;
        void main()
        {
            outColor = vec4(0.0, 0.0, 0.0, 1.0);
            float[1](outColor[1]++);
        })";
    compile(shaderString);
}

// Test an array of arrays constructor as a statement.
TEST_F(MSLOutputTest, ArrayOfArraysStatement)
{
    const std::string &shaderString =
        R"(#version 310 es
        precision mediump float;
        out vec4 outColor;
        void main()
        {
            outColor = vec4(0.0, 0.0, 0.0, 1.0);
            float[2][2](float[2](outColor[1]++, 0.0), float[2](1.0, 2.0));
        })";
    compile(shaderString);
}

// Test dynamic indexing of a vector. This makes sure that helper functions added for dynamic
// indexing have correct data that subsequent traversal steps rely on.
TEST_F(MSLOutputTest, VectorDynamicIndexing)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;
        out vec4 outColor;
        uniform int i;
        void main()
        {
            vec4 foo = vec4(0.0, 0.0, 0.0, 1.0);
            foo[i] = foo[i + 1];
            outColor = foo;
        })";
    compile(shaderString);
}

// Test returning an array from a user-defined function. This makes sure that function symbols are
// changed consistently when the user-defined function is changed to have an array out parameter.
TEST_F(MSLOutputTest, ArrayReturnValue)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;
        uniform float u;
        out vec4 outColor;

        float[2] getArray(float f)
        {
            return float[2](f, f + 1.0);
        }

        void main()
        {
            float[2] arr = getArray(u);
            outColor = vec4(arr[0], arr[1], 0.0, 1.0);
        })";
    compile(shaderString);
}

// Test that writing parameters without a name doesn't assert.
TEST_F(MSLOutputTest, ParameterWithNoName)
{
    const std::string &shaderString =
        R"(precision mediump float;

        uniform vec4 v;

        vec4 s(vec4)
        {
            return v;
        }
        void main()
        {
            gl_FragColor = s(v);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, Macro)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        #define FOO vec4

        out vec4 outColor;

        void main()
        {
            outColor = FOO(1.0, 2.0, 3.0, 4.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, UniformSimple)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;
        uniform float x;

        void main()
        {
            outColor = vec4(x, x, x, x);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, FragmentOutSimple)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;

        void main()
        {
            outColor = vec4(1.0, 2.0, 3.0, 4.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, FragmentOutIndirect1)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;

        void foo()
        {
            outColor = vec4(1.0, 2.0, 3.0, 4.0);
        }

        void bar()
        {
            foo();
        }

        void main()
        {
            bar();
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, FragmentOutIndirect2)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;

        void foo();

        void bar()
        {
            foo();
        }

        void foo()
        {
            outColor = vec4(1.0, 2.0, 3.0, 4.0);
        }

        void main()
        {
            bar();
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, FragmentOutIndirect3)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;

        float foo(float x, float y)
        {
            outColor = vec4(x, y, 3.0, 4.0);
            return 7.0;
        }

        float bar(float x)
        {
            return foo(x, 2.0);
        }

        float baz()
        {
            return 13.0;
        }

        float identity(float x)
        {
            return x;
        }

        void main()
        {
            identity(bar(baz()));
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, VertexInOut)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;
        in float in0;
        out float out0;
        void main()
        {
            out0 = in0;
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, SymbolSharing)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out vec4 outColor;

        struct Foo {
            float x;
            float y;
        };

        void doFoo(Foo foo, float zw);

        void doFoo(Foo foo, float zw)
        {
            foo.x = foo.y;
            outColor = vec4(foo.x, foo.y, zw, zw);
        }

        void main()
        {
            Foo foo;
            foo.x = 2.0;
            foo.y = 2.0;
            doFoo(foo, 3.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, StructDecl)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        out float out0;

        struct Foo {
            float value;
        };

        void main()
        {
            Foo foo;
            out0 = foo.value;
        }
        )";
    compile(shaderString);
}

TEST_F(MSLOutputTest, Structs)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        struct Foo {
            float value;
        };

        out vec4 out0;

        struct Bar {
            Foo foo;
        };

        void go();

        uniform UniInstance {
            Bar bar;
            float instance;
        } uniInstance;

        uniform UniGlobal {
            Foo foo;
            float global;
        };

        void main()
        {
            go();
        }

        struct Baz {
            Bar bar;
        } baz;

        void go()
        {
            out0.x = baz.bar.foo.value;
            out0.y = global;
            out0.z = uniInstance.instance;
            out0.w = 0.0;
        }

        )";
    compile(shaderString);
}

TEST_F(MSLOutputTest, KeywordConflict)
{
    const std::string &shaderString =
        R"(#version 300 es
            precision highp float;

        struct fragment {
            float kernel;
        } device;

        struct Foo {
            fragment frag;
        } foo;

        out float vertex;
        float kernel;

        float stage_in(float x)
        {
            return x;
        }

        void metal(float metal, float fragment);
        void metal(float metal, float fragment)
        {
            vertex = metal * fragment * foo.frag.kernel;
        }

        void main()
        {
            metal(stage_in(stage_in(kernel * device.kernel)), foo.frag.kernel);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, CoreTextureGatherSamplersAndOffsets)
{
    compile(R"(#version 310 es
        precision highp float;
        precision highp int;
        uniform highp sampler2D color2D;
        uniform highp isampler2DArray integerArray;
        uniform highp usamplerCube integerCube;
        uniform highp sampler2DShadow depth2D;
        uniform highp sampler2DArrayShadow depthArray;
        uniform highp samplerCubeShadow depthCube;
        out vec4 color;
        void main() {
            color = textureGather(color2D,vec2(.3),2)
                + vec4(textureGather(integerArray,vec3(.3,.7,1),3))
                + vec4(textureGather(integerCube,vec3(1,0,1),1))
                + textureGather(depth2D,vec2(.3),.5)
                + textureGather(depthArray,vec3(.3,.7,1),.5)
                + textureGather(depthCube,vec3(1,0,1),.5);
            color += textureGatherOffset(color2D,vec2(.3),ivec2(-8,7),1)
                + vec4(textureGatherOffset(integerArray,vec3(.3,.7,1),ivec2(7,-8),0))
                + textureGatherOffset(depth2D,vec2(.3),.5,ivec2(1,-1))
                + textureGatherOffset(depthArray,vec3(.3,.7,1),.5,ivec2(-1,1));
        }
    )");
    EXPECT_TRUE(foundInCode("ANGLE_textureGatherOffset"));
    EXPECT_TRUE(foundInCode("gather_compare"));
}

// Arrays of vectors retain vector dimensions in the AST. Their constructor
// arguments are elements/arrays, never scalar operands for an explicit cast.
TEST_F(MSLVertexOutputTest, NestedVectorArrayConstructors)
{
    compile(R"(#version 310 es
        uniform bool enabled;
        void main() {
            bvec3 row[1] = bvec3[1](bvec3(enabled,true,false));
            bvec3 values[3][1] = bvec3[3][1](row,row,row);
            gl_Position = vec4(values[2][0].x ? 1.0 : 0.0);
        }
    )");
    EXPECT_TRUE(foundInCode("array<"));
}

TEST_F(MSLVertexOutputTest, Vertex)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;
        void main()
        {
            gl_Position = vec4(1.0,1.0,1.0,1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLVertexOutputTest, LastReturn)
{
    const std::string &shaderString =
        R"(#version 300 es
        in highp vec4 a_position;
        in highp vec4 a_coords;
        out highp vec4 v_color;

        void main (void)
        {
            gl_Position = a_position;
            v_color = vec4(a_coords.xyz, 1.0);
            return;
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, LastReturn)
{
    const std::string &shaderString =
        R"(#version 300 es
        in mediump vec4 v_coords;
        layout(location = 0) out mediump vec4 o_color;

        void main (void)
        {
            o_color = vec4(v_coords.xyz, 1.0);
            return;
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, FragColor)
{
    const std::string &shaderString = R"(
        void main ()
        {
            gl_FragColor = vec4(1.0, 0.0, 1.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, MatrixIn)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision highp float;

        in mat4 mat;
        out float out0;

        void main()
        {
            out0 = mat[0][0];
        }
        )";
    compile(shaderString);
}

TEST_F(MSLOutputTest, WhileTrue)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            while (true)
            {
                break;
            }
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, ForTrue)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            for (;true;)
            {
                break;
            }
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, ForEmpty)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            for (;;)
            {
                break;
            }
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, ForComplex)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            for (int i = 0, j = 2; i < j; ++i) {
                if (i == 0) continue;
                if (i == 42) break;
                my_FragColor.x += float(i);
            }
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, ForSymbol)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            bool cond = true;
            for (;cond;)
            {
                my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
                cond = false;
            }
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, DoWhileSymbol)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        uniform float uf;
        out vec4 my_FragColor;

        void main()
        {
            bool cond = false;
            do
            {
                my_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            } while (cond);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, AnonymousStruct)
{
    const std::string &shaderString =
        R"(
        precision mediump float;
        struct { vec4 v; } anonStruct;
        void main() {
            anonStruct.v = vec4(0.0,1.0,0.0,1.0);
            gl_FragColor = anonStruct.v;
        })";
    compile(shaderString);
    // TODO(anglebug.com/42264909): This success condition is expected to fail now.
    // When WebKit build is able to run the tests, this should be changed to something else.
    //    ASSERT_TRUE(foundInCode(SH_MSL_METAL_OUTPUT, "__unnamed"));
}

TEST_F(MSLOutputTest, GlobalRescopingSimple)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope uf into main

        float uf;
        out vec4 my_FragColor;

        void main()
        {
            uf += 1.0f;
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingNoRescope)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should not rescope any variable

        float uf;
        out vec4 my_FragColor;
        void modifyGlobal()
        {
            uf = 1.0f;
        }
        void main()
        {
            modifyGlobal();
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingInitializer)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope uf into main

        float uf = 1.0f;
        out vec4 my_FragColor;

        void main()
        {
            uf += 1.0;
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingInitializerNoRescope)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should not rescope any variable

        float uf = 1.0f;
        out vec4 my_FragColor;

        void modifyGlobal()
        {
            uf =+ 1.0f;
        }
        void main()
        {
            modifyGlobal();
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingNestedFunction)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope a info modifyGlobal

        float a = 1.0f;
        float uf = 1.0f;
        out vec4 my_FragColor;

        void modifyGlobal()
        {
            uf =+ a;
        }
        void main()
        {
            modifyGlobal();
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingMultipleUses)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope uf into main

        float uf = 1.0f;
        out vec4 my_FragColor;

        void main()
        {
            uf =+ 1.0;
            if (uf > 0.0)
            {
                uf =- 0.5;
            }
            my_FragColor = vec4(uf, 0.0, 0.0, 1.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingGloballyReferencedVar)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope uf into main

        const float a = 1.0f;
        float uf = a;
        out vec4 my_FragColor;

        void main()
        {
            my_FragColor = vec4(uf, 0.0, a, 0.0);
        })";
    compile(shaderString);
}

TEST_F(MSLOutputTest, GlobalRescopingDeclarationAfterFunction)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        // Should rescope c and b into main

        float a = 1.0f;
        float c = 1.0f;
        out vec4 my_FragColor;

        void modifyGlobal()
        {
            a =+ 1.0f;
        }

        float b = 1.0f;

        void main()
        {
            modifyGlobal();
            my_FragColor = vec4(a, b, c, 0.0);
        }

        )";
    compile(shaderString);
}

TEST_F(MSLOutputTest, ReusedOutVarName)
{
    const std::string &shaderString =
        R"(#version 300 es
        precision mediump float;

        out vec4 my_FragColor;

        void funcWith1Out(
        out float outC) {
            outC = 1.0;
        }

        void funcWith4Outs(
        out float outA,
        out float outB,
        out float outC,
        out float outD) {
            outA = 1.0;
            outB = 1.0;
            outD = 1.0;
        }


        void main()
        {
            funcWith1Out(my_FragColor.g);
            funcWith4Outs(my_FragColor.r, my_FragColor.g, my_FragColor.b, my_FragColor.a);
        }

        )";
    compile(shaderString);
}

// Test that for loops without body do not crash. At the time of writing, constant hoisting would
// traverse such ASTs and crash when loop bodies were not present.
TEST_F(MSLOutputTest, RemovedForBodyNoCrash)
{
    const char kShader[] = R"(#version 310 es
void main() {
    for(;;)if(2==0);
})";
    compile(kShader);
}

// Test that accessing array element of array of anonymous struct instances does not fail
// validation.
TEST_F(MSLOutputTest, AnonymousStructArrayValidationNoCrash)
{
    const char kShader[] = R"(
precision mediump float;
void main() {
    struct { vec4 field; } s1[1];
    gl_FragColor = s1[0].field;
})";
    compile(kShader);
}

// Tests that rewriting varyings for per-element element access does not cause crash.
// At the time of writing a_ would be confused with a due to matrixes being flattened
// for fragment inputs, and the new variables would be given semantic names separated
// with _. This would cause confusion because semantic naming would filter underscores.
TEST_F(MSLOutputTest, VaryingRewriteUnderscoreNoCrash)
{
    const char kShader[] = R"(precision mediump float;
varying mat2 a_;
varying mat3 a;
void main(){
    gl_FragColor = vec4(a_) + vec4(a);
})";
    compile(kShader);
}

// Tests that rewriting varyings for per-element element access does not cause crash.
// Test for a clash between a[0] and a_0. Both could be clashing at a_0.
TEST_F(MSLVertexOutputTest, VaryingRewriteUnderscoreNoCrash)
{
    const char kShader[] = R"(precision mediump float;
varying mat2 a_0;
varying mat3 a[1];
void main(){
    a_0 = mat2(0,1,2,3);
    a[0] = mat3(0,1,2,3,4,5,6,7,8);
    gl_Position = vec4(1);
})";
    compile(kShader);
}

// Tests that rewriting varyings for per-element element access does not cause crash.
// ES3 variant.
// Test for a clash between a[0] and a_0. Both could be clashing at a_0.
TEST_F(MSLVertexOutputTest, VaryingRewriteUnderscoreNoCrash2)
{
    const char kShader[] = R"(#version 300 es
precision mediump float;
out mat2 a_0;
out mat3 a[1];
void main(){
    a_0 = mat2(0,1,2,3);
    a[0] = mat3(0,1,2,3,4,5,6,7,8);
})";
    compile(kShader);
}

// Tests that rewriting varyings for per-element element access does not cause crash.
// Test for a clash between a_[0] and a._0. Both could be clashing at a__0.
TEST_F(MSLVertexOutputTest, VaryingRewriteUnderscoreNoCrash3)
{
    const char kShader[] = R"(#version 300 es
precision mediump float;
out mat3 a_[1];
struct s {
    mat2 _0;
};
out s a;
void main(){
    a._0 = mat2(0,1,2,3);
    a_[0] = mat3(0,1,2,3,4,5,6,7,8);
})";
    compile(kShader);
}

// Tests that rewriting attributes for per-element element access does not cause crash.
// At the time of writing a_ would be confused with a due to matrixes being flattened
// for fragment inputs, and the new variables would be given semantic names separated
// with _. This would cause confusion because semantic naming would filter underscores.
TEST_F(MSLVertexOutputTest, AttributeRewriteUnderscoreNoCrash)
{
    const char kShader[] = R"(precision mediump float;
attribute mat2 a_;
attribute mat3 a;
void main(){
    gl_Position = vec4(a_) + vec4(a);
})";
    compile(kShader);
}

// Test that emulated clip distance varying passes AST validation
TEST_F(MSLVertexOutputTest, ClipDistanceVarying)
{
    getResources()->ANGLE_clip_cull_distance = 1;
    const char kShader[]                     = R"(#version 300 es
#extension GL_ANGLE_clip_cull_distance:require
void main(){gl_ClipDistance[0];})";
    compile(kShader);
}

TEST_F(MSLVertexOutputTest, VertexIDIvecNoCrash)
{
    const char kShader[] = R"(#version 300 es
void main(){ivec2 xy=ivec2((+gl_VertexID));gl_Position=vec4((xy), 0,1);})";
    compile(kShader);
}

TEST_F(MSLVertexOutputTest, StructEqualityNoCrash)
{
    const char kShader[] = R"(#version 300 es
struct S{mediump vec2 i;};S a,b;void main(){if (a==b){}})";
    compile(kShader);
}

TEST_F(MSLOutputTest, StructAndVarDeclarationNoCrash)
{
    const char kShader[] = R"(#version 300 es
void main(){struct S{mediump vec4 v;};S a;a=a,1;})";
    compile(kShader);
}

TEST_F(MSLOutputTest, StructAndVarDeclarationSeparationNoCrash)
{
    const char kShader[] = R"(#version 300 es
void main(){struct S{mediump vec4 v;}a;a=a,1;})";
    compile(kShader);
}

TEST_F(MSLOutputTest, StructAndVarDeclarationSeparationNoCrash2)
{
    const char kShader[] = R"(#version 300 es
void main(){struct S{mediump vec4 v;}a,b;a=b,1;})";
    compile(kShader);
}

TEST_F(MSLOutputTest, StructAndVarDeclarationSeparationNoCrash3)
{
    const char kShader[] = R"(#version 300 es
 void main(){struct S1{mediump vec4 v;}l;struct S2{S1 s1;}s2;s2=s2,l=l,1;})";
    compile(kShader);
}

// Explicit precise math preserves the quadrant for zero x inputs.
TEST_F(MSLOutputTest, PreciseTwoArgumentAtan)
{
    compile(R"(#version 310 es
        precision lowp float;
        uniform vec2 inputValue;
        out vec4 color;
        void main() { color = vec4(atan(inputValue.x, inputValue.y)); }
    )");
    EXPECT_TRUE(foundInCode("metal::precise::atan2"));
}

// The GLSL builtin is a per-invocation Metal query, also inside user functions.
TEST_F(MSLOutputTest, FragmentHelperInvocation)
{
    compile(R"(#version 310 es
        precision highp float;
        out vec4 color;
        bool helper() { return gl_HelperInvocation; }
        void main() {
            color = vec4(helper() ? dFdx(gl_FragCoord.x) : 0.0);
        }
    )");
    EXPECT_TRUE(foundInCode("metal::simd_is_helper_thread()"));
    EXPECT_TRUE(notFoundInCode("gl_HelperInvocation"));
}

// Struct flattening must retain interpolation on every member and matrix column.
TEST_F(MSLOutputTest, StructVaryingInterpolationQualifiers)
{
    getResources()->OES_shader_multisample_interpolation = 1;
    for (const auto &test :
         {std::pair{"sample", "[[sample_perspective]]"},
          std::pair{"centroid", "[[centroid_perspective]]"}, std::pair{"flat", "[[flat]]"}})
    {
        SCOPED_TRACE(test.first);
        const std::string source = std::string(R"(#version 310 es
            #extension GL_OES_shader_multisample_interpolation : require
            precision highp float;
            struct Data { float x; vec2 y; mat2 basis; };
        )") + test.first + R"( in Data data;
            out vec4 color;
            void main() {
                color = vec4(data.x, data.y.x, data.y.y, data.basis[1][1]);
            }
        )";
        compile(source);
        EXPECT_TRUE(foundInCode(test.second));
    }
}

TEST_F(MSLOutputTest, MultisampleInterpolationNoCrash)
{
    getResources()->OES_shader_multisample_interpolation = 1;
    const char kShader[]                                 = R"(#version 300 es
#extension GL_OES_shader_multisample_interpolation : require
precision highp float;
in float i; out vec4 c; void main() { c = vec4(interpolateAtOffset(i, vec2(i))); })";
    compile(kShader);
}

TEST_F(MSLVertexOutputTest, ClipCullDistanceNoCrash)
{
    getResources()->ANGLE_clip_cull_distance = 1;
    const char kShader[]                     = R"(#version 300 es
#extension GL_ANGLE_clip_cull_distance : require
void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_ClipDistance[1] = 1.0;})";
    compile(kShader);
}

TEST_F(MSLOutputTest, UnnamedOutParameterNoCrash)
{
    const char kShader[] = R"(void f(out int){}void main(){int a;f(a);})";
    compile(kShader);
}

TEST_F(MSLOutputTest, ExplicitBoolCastsNoCrash)
{
    ShCompileOptions options     = defaultOptions();
    const char kShader[]         = R"(
precision mediump float;
void main(){vec2 c;bvec2 U=bvec2(c.xx);if (U.x) gl_FragColor = vec4(1);})";
    compile(kShader, options);
}

// The following tests check that the SeparateCompoundExpressions step during MSL shader translation
// handles comma expressions correctly when at least one of the operands is a function call.
TEST_F(MSLOutputTest, CommaOpTwoFunctionCallsWithGlobalsNoCrash)
{
    ShCompileOptions options = defaultOptions();
    const char kShader[]     = R"(
int g;
void F(int v) { g = v; }
void main() { F(g), F(g); })";
    compile(kShader, options);
}

TEST_F(MSLOutputTest, CommaOpLeftFunctionCallWithGlobalsNoCrash)
{
    ShCompileOptions options = defaultOptions();
    const char kShader[]     = R"(
int g;
void F(int v) { g = v; }
void main() { F(g), F(1); })";
    compile(kShader, options);
}

TEST_F(MSLOutputTest, CommaOpRightFunctionCallWithGlobalsNoCrash)
{
    ShCompileOptions options = defaultOptions();
    const char kShader[]     = R"(
int g;
void F(int v) { g = v; }
void main() { F(1), F(g); })";
    compile(kShader, options);
}
