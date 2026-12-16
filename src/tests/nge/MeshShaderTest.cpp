// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Standalone EGL regression. Build instructions in doc/GL_NGE_mesh_shader.md.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES3/gl31.h>

#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>
#include <chrono>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace std;
void check(bool ok, const char *s)
{
    if (!ok)
    {
        fprintf(stderr, "Failed %s EGL%x GL%x\n", s, eglGetError(), glGetError());
        exit(1);
    }
}
static const char kMesh[]     = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
#define MAX_VERT 3
layout(local_size_x=4) in;
layout(triangles) out;
layout(max_vertices=MAX_VERT,max_primitives=1) out;
out vec3 tint[];
uniform uvec3 target;
void main(){
    uint i=gl_LocalInvocationIndex;
    bool last = all(equal(gl_WorkGroupID, target)) && all(equal(gl_NumWorkGroups, target+1u));
    SetMeshOutputsEXT(last?3u:0u,last?1u:0u);
    if(!last) return;
    if(i<3u) {
        gl_MeshVerticesEXT[i].gl_Position=vec4(i==1u?3.:-1.,i==2u?3.:-1.,0.,1.);
        tint[i]=vec3(1.,0.,0.);
    }
    if(i==0u) gl_PrimitiveTriangleIndicesEXT[0]=uvec3(0,1,2);
})";
static const char kFragment[] = R"(#version 310 es
precision highp float;
in vec3 tint;
layout(location=0) out vec4 result;
void main() { result=vec4(tint,1.); })";
// Two triangles per group. No group can hide a hole or an index from another group.
static const char kGrid[]         = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
#pragma nge_direct_mesh_outputs(on)
layout(local_size_x=2,local_size_y=2) in;
layout(triangles,max_vertices=4,max_primitives=2) out;
layout(std430,binding=0) readonly buffer Palette { uint rgba[]; };
layout(location=0) out vec3 pos[];
void main(){
    SetMeshOutputsEXT(4u,2u);
    uint i=gl_LocalInvocationIndex;
    uvec2 cell=gl_WorkGroupID.xy;
    vec2 xy=vec2(cell+gl_LocalInvocationID.xy)/16.-1.;
    gl_MeshVerticesEXT[i].gl_Position=vec4(xy,0.,1.);
    pos[i]=unpackUnorm4x8(rgba[cell.y*32u+cell.x]).rgb;
    if(i<2u) gl_PrimitiveTriangleIndicesEXT[i]=i==0u?uvec3(0,1,2):uvec3(2,1,3);
})";
static const char kGridFragment[] = R"(#version 310 es
precision highp float;
layout(location=0) in vec3 pos;
layout(location=0) out vec4 result;
void main(){ result=vec4(pos,1.); })";
static const char kPoints[]       = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=1) in;
layout(points,max_vertices=1,max_primitives=1) out;
out vec3 tint[];
void main(){
    SetMeshOutputsEXT(1u,1u);
    tint[0]=vec3(1.,0.,0.);
    gl_MeshVerticesEXT[0].gl_Position=vec4(0.03125,0.03125,0.,1.);
    gl_MeshVerticesEXT[0].gl_PointSize=1.;
    gl_PrimitivePointIndicesEXT[0]=0u;
})";
static const char kLines[]        = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=2) in;
layout(lines,max_vertices=2,max_primitives=1) out;
out vec3 tint[];
void main(){
    uint i=gl_LocalInvocationIndex;
    SetMeshOutputsEXT(2u,1u);
    tint[i]=vec3(0.,1.,0.);
    gl_MeshVerticesEXT[i].gl_Position=vec4(i==0u?-1.:1.,0.03125,0.,1.);
    if(i==0u) gl_PrimitiveLineIndicesEXT[0]=uvec2(0,1);
})";
static const char kTask[]         = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=4) in;
struct Payload { uint foo[4]; };
taskPayloadSharedEXT Payload payload;
uniform uint groups;
void main(){
    payload.foo[gl_LocalInvocationIndex]=gl_GlobalInvocationID.x;
    EmitMeshTasksEXT(1u,groups,1u);
})";
static const char kChildren[]     = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=4) in;
layout(triangles,max_vertices=3,max_primitives=1) out;
struct Payload { uint foo[4]; };
taskPayloadSharedEXT Payload payload;
perprimitiveEXT out uint value[];
void main(){
    SetMeshOutputsEXT(3u,1u);
    uint i=gl_LocalInvocationIndex;
    if(i<3u) {
        gl_MeshVerticesEXT[i].gl_Position=vec4(i==1u?3.:-1.,i==2u?3.:-1.,0.,1.);
    }
    if(i==0u) {
        gl_PrimitiveTriangleIndicesEXT[0]=uvec3(0,1,2);
        value[0]=payload.foo[3];
        gl_MeshPrimitivesEXT[0].gl_CullPrimitiveEXT=gl_WorkGroupID.y!=1u || payload.foo[0]!=4u;
    }
})";
static const char kFlat[]         = R"(#version 310 es
precision highp float;
flat in highp uint value;
layout(location=0) out vec4 result;
void main(){ result=vec4(0.,float(value)/7.,0.,1.); })";
void pixel(int red, int green, const char *label)
{
    GLubyte out[4] = {};
    glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
    printf("%s rgba=%d %d %d %d\n", label, out[0], out[1], out[2], out[3]);
    check(out[0] == red && out[1] == green && !out[2] && glGetError() == GL_NO_ERROR, label);
    glClear(GL_COLOR_BUFFER_BIT);
}
int main()
{
    setbuf(stdout, nullptr);
    auto get    = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLint pa[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, NGE_PLATFORM, EGL_NONE};
    auto d      = get(EGL_PLATFORM_ANGLE_ANGLE, nullptr, pa);
    check(eglInitialize(d, nullptr, nullptr), "init");
    EGLint ca[] = {EGL_SURFACE_TYPE,
                   EGL_PBUFFER_BIT,
                   EGL_RENDERABLE_TYPE,
                   EGL_OPENGL_ES3_BIT_KHR,
                   EGL_RED_SIZE,
                   8,
                   EGL_GREEN_SIZE,
                   8,
                   EGL_BLUE_SIZE,
                   8,
                   EGL_ALPHA_SIZE,
                   8,
                   EGL_NONE};
    int n;
    EGLConfig config;
    check(eglChooseConfig(d, ca, &config, 1, &n) && n > 0, "config");
    EGLint cs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    EGLint ps[] = {EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE};
    EGLint legacyAttrs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR,
                            3,
                            EGL_CONTEXT_MINOR_VERSION_KHR,
                            0,
                            EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE,
                            EGL_FALSE,
                            EGL_NONE};
    auto legacy          = eglCreateContext(d, config, EGL_NO_CONTEXT, legacyAttrs);
    auto c               = eglCreateContext(d, config, EGL_NO_CONTEXT, cs);
    auto s               = eglCreatePbufferSurface(d, config, ps);
    check(legacy && eglMakeCurrent(d, s, s, legacy), "exact 3.0");
    check(!strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_mesh_shader"), "ES 3.0 gating");
    check(eglMakeCurrent(d, s, s, c), "make");
    printf("%s %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    check(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_mesh_shader"), "extension");
    auto create   = (PFNGLCREATEMESHPROGRAMNGEPROC)eglGetProcAddress("glCreateMeshProgramNGE");
    auto destroy  = (PFNGLDELETEMESHPROGRAMNGEPROC)eglGetProcAddress("glDeleteMeshProgramNGE");
    auto getStage = (PFNGLGETMESHPROGRAMSTAGENGEPROC)eglGetProcAddress("glGetMeshProgramStageNGE");
    auto query    = (PFNGLGETMESHPROGRAMIVNGEPROC)eglGetProcAddress("glGetMeshProgramivNGE");
    auto draw     = (PFNGLDRAWMESHTASKSNGEPROC)eglGetProcAddress("glDrawMeshTasksNGE");
    auto indirect =
        (PFNGLDRAWMESHTASKSINDIRECTNGEPROC)eglGetProcAddress("glDrawMeshTasksIndirectNGE");
    check(create && destroy && getStage && query && draw && indirect, "entry points");
    char log[4096];
    auto make = [&](const char *task, const char *mesh, const char *fs, GLuint limit) {
        GLuint p = create(task, mesh, fs, limit, sizeof(log), log);
        if (!p)
        {
            fprintf(stderr, "%s\n", log);
        }
        check(p && glGetError() == GL_NO_ERROR, "create");
        return p;
    };
    auto getInt = [&](GLenum name, GLuint id = 0) {
        GLint r = -1;
        query(id, name, &r);
        return r;
    };
    auto checkBackend = [&](const char *name, GLuint program) {
        const auto value  = getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, program);
        const bool native = value == GL_MESH_BACKEND_NATIVE_NGE;
        printf("NGE_%s_BACKEND=%s\n", name, native ? "native" : "compute");
        check(native || value == GL_MESH_BACKEND_COMPUTE_NGE, "missing draw");
        check(native || !getenv("NGE_EXPECT_ALL_NATIVE"), name);
        check(!native || !getenv("NGE_EXPECT_COMPUTE"), name);
    };
    glClear(GL_COLOR_BUFFER_BIT);
    check(!create(nullptr, "#version 310 es\nvoid main(){}", kFragment, 1, sizeof(log), log) &&
              log[0],
          "missing extension");
    check(!create(kTask, kMesh, kFragment, 2, sizeof(log), log) && log[0], "mismatched payload");
    check(!create(nullptr, kMesh, "#version 310 es\n#error intentional", 1, sizeof(log), log) &&
              log[0],
          "link cleanup");
    check(!getInt(GL_MESH_SCRATCH_BYTES_NGE), "lazy storage");
    string direct            = kMesh;
    const string declaration = "uniform uvec3 target;";
    direct.replace(direct.find(declaration), declaration.size(), "const uvec3 target=uvec3(0u);");
    GLuint automatic = make(nullptr, direct.c_str(), kFragment, 1);
    GLint backend    = getInt(GL_MESH_BACKEND_NGE, automatic);
    check(getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, automatic) == GL_NONE, "no draw yet");
    draw(automatic, 1, 1, 1);
    pixel(255, 0, "automatic");
    check(backend == getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, automatic), "direct backend");
    bool native = backend == GL_MESH_BACKEND_NATIVE_NGE;
    printf("NGE_MESH_BACKEND=%s\n", native ? "native" : "compute");
    check(native || !getenv("NGE_EXPECT_NATIVE"), "native shader expected");
    check(!native || !getenv("NGE_EXPECT_COMPUTE"), "forced compute expected");
    check(!native || !getInt(GL_MESH_SCRATCH_BYTES_NGE), "no native scratch");
    destroy(automatic);
    // The full-screen triangle has clip z = 0, w = 1. A second conversion
    // from GL to Vulkan depth leaves coverage intact but breaks deferred shading.
    const char *depthFragment = R"(#version 310 es
precision highp float;
in vec3 tint;
layout(location=0) out vec4 result;
void main() {
    result = abs(gl_FragCoord.z - 0.375) < 0.0001 ? vec4(tint,1.) : vec4(0.,1.,0.,1.);
})";
    GLuint depthProgram = make(nullptr, direct.c_str(), depthFragment, 1);
    glDepthRangef(0.125f, 0.625f);
    draw(depthProgram, 1, 1, 1);
    pixel(255, 0, "mesh window depth");
    checkBackend("DEPTH", depthProgram);
    glDepthRangef(0.f, 1.f);
    destroy(depthProgram);
    glClear(GL_COLOR_BUFFER_BIT);
    const char *taskSource = R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=2) in;
void main() { EmitMeshTasksEXT(1u,1u,1u); })";
    GLuint taskProgram     = make(taskSource, direct.c_str(), kFragment, 1);
    draw(taskProgram, 1, 1, 1);
    pixel(255, 0, "task automatic");
    checkBackend("TASK", taskProgram);
    destroy(taskProgram);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint simple = make(nullptr, kMesh, kFragment, 1);
    draw(simple, 1, 1, 1);
    pixel(255, 0, "direct");
    GLuint mesh  = getStage(simple, GL_MESH_SHADER_NGE);
    GLint target = glGetUniformLocation(mesh, "target");
    glProgramUniform3ui(mesh, target, 1, 2, 3);
    draw(simple, 2, 3, 4);
    pixel(255, 0, "3D direct");
    checkBackend("UNIFORM", simple);
    GLuint args;
    glGenBuffers(1, &args);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, args);
    GLuint data[] = {99, 2, 3, 4};
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(data), data, GL_DYNAMIC_COPY);
    GLint first = getInt(GL_MESH_FIRST_RESERVED_BINDING_NGE);
    GLuint vao;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, args);
    glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, args);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, first, args, 0, 12);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, first + 1, args);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    glUseProgram(mesh);
    indirect(simple, 4, 24);
    auto expect = [](GLenum key, GLuint value) {
        GLint v = -1;
        glGetIntegerv(key, &v);
        check(GLuint(v) == value, "state restored");
    };
    expect(GL_VERTEX_ARRAY_BINDING, vao);
    expect(GL_CURRENT_PROGRAM, mesh);
    expect(GL_DRAW_INDIRECT_BUFFER_BINDING, args);
    expect(GL_DISPATCH_INDIRECT_BUFFER_BINDING, args);
    expect(GL_ELEMENT_ARRAY_BUFFER_BINDING, args);
    expect(GL_SHADER_STORAGE_BUFFER_BINDING, 0);
    GLint64 range = 0;
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, first, &range);
    check(range == 12, "SSBO range preserved");
    GLint binding = 0;
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, first + 1, &binding);
    check(GLuint(binding) == args, "SSBO base preserved");
    glUseProgram(0);
    glDeleteVertexArrays(1, &vao);
    pixel(255, 0, "3D indirect");
    indirect(simple, 4, 23);
    pixel(0, 0, "bounded dispatch");
    indirect(simple, 8, 24);
    check(glGetError() == GL_INVALID_OPERATION, "indirect end validation");
    draw(simple, 0xffffffffu, 0xffffffffu, 2);
    check(glGetError() == GL_INVALID_VALUE, "overflow validation");
    string badBinding = kGrid;
    badBinding.replace(badBinding.find("binding=0"), 9, "binding=" + to_string(first));
    check(!create(nullptr, badBinding.c_str(), kGridFragment, 1, sizeof(log), log) && log[0],
          "internal binding conflict");
    GLuint points = make(nullptr, kPoints, kFragment, 1);
    draw(points, 1, 1, 1);
    pixel(255, 0, "point size");
    checkBackend("POINT", points);
    destroy(points);
    // A partial final mask and interleaved culled primitives exercise stable compaction.
    GLuint masked = make(nullptr, R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=8) in;
layout(points,max_vertices=19,max_primitives=19) out;
perprimitiveEXT out uint value[];
void main(){
    SetMeshOutputsEXT(19u,19u);
    for(uint i=gl_LocalInvocationIndex;i<19u;i+=8u){
        gl_MeshVerticesEXT[i].gl_Position=vec4((float(i)+0.5)/16.-1.,0.03125,0.,1.);
        gl_MeshVerticesEXT[i].gl_PointSize=1.;
        gl_PrimitivePointIndicesEXT[i]=i;
        gl_MeshPrimitivesEXT[i].gl_CullPrimitiveEXT=(i%3u)==1u;
        value[i]=i+1u;
    }
})",
                         R"(#version 310 es
precision highp float;
flat in highp uint value;
layout(location=0) out vec4 result;
void main(){ result=vec4(float(value)/255.,0.,0.,1.); })",
                         1);
    draw(masked, 1, 1, 1);
    GLubyte row[32][4];
    glReadPixels(0, 16, 32, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
    for (int i = 0; i < 32; ++i)
    {
        check(row[i][0] == (i < 19 && i % 3 != 1 ? i + 1 : 0), "compacted primitive attributes");
    }
    destroy(masked);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint lines = make(nullptr, kLines, kFragment, 1);
    draw(lines, 1, 1, 1);
    pixel(0, 255, "lines");
    checkBackend("LINE", lines);
    destroy(lines);
    GLuint palette;
    glGenBuffers(1, &palette);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, palette);
    GLuint colors[32 * 32];
    for (GLuint i = 0; i < 32 * 32; ++i)
    {
        colors[i] = 0xff000000u | i;
    }
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(colors), colors, GL_STATIC_DRAW);
    // Both stages see the same stream and the task suppresses the first parent.
    GLuint streamTask = make(R"(#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=1) in;
layout(std430,binding=0) readonly buffer Palette { uint rgba[]; };
void main(){ EmitMeshTasksEXT((rgba[gl_WorkGroupID.x]&255u)==1u?32u:0u,32u,1u); })",
                             kGrid, kGridFragment, 1024);
    draw(streamTask, 2, 1, 1);
    checkBackend("STREAM_TASK", streamTask);
    pixel(16, 2, "shared task and mesh input");
    destroy(streamTask);
    GLuint grid = make(nullptr, kGrid, kGridFragment, 1);
    draw(grid, 32, 32, 1);
    bool nativeGrid = getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, grid) == GL_MESH_BACKEND_NATIVE_NGE;
    printf("NGE_GRID_BACKEND=%s\n", nativeGrid ? "native" : "compute");
    check(nativeGrid || !getenv("NGE_EXPECT_NATIVE"), "native grid expected");
    check(!nativeGrid || !getenv("NGE_EXPECT_COMPUTE"), "forced compute grid expected");
    GLubyte result[32 * 32][4];
    glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, result);
    check(glGetError() == GL_NO_ERROR, "grid draw");
    for (GLuint i = 0; i < 32 * 32; ++i)
    {
        check(result[i][0] == (i & 255u) && result[i][1] == (i >> 8) && result[i][2] == 0 &&
                  result[i][3] == 255,
              "grid color");
    }
    if (getenv("NGE_MESH_BENCHMARK"))
    {
        for (int batchIndex = 0; batchIndex < 7; ++batchIndex)
        {
            glFinish();
            auto start = chrono::steady_clock::now();
            for (int i = 0; i < 256; ++i)
            {
                draw(grid, 32, 32, 1);
            }
            glFinish();
            double us =
                chrono::duration<double, micro>(chrono::steady_clock::now() - start).count() / 256;
            check(glGetError() == GL_NO_ERROR, "grid benchmark");
            printf("mesh grid batch %d %.3f us/draw\n", batchIndex, us);
        }
    }
    puts("1024 independent groups OK");
    // Exercise a change of dispatch path on one pipeline. This also catches stale
    // vertex-input state or stale stream bindings after a mesh pipeline was bound.
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, args);
    GLuint indirectGrid[] = {32, 32, 1};
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(indirectGrid), indirectGrid, GL_DYNAMIC_COPY);
    glClear(GL_COLOR_BUFFER_BIT);
    indirect(grid, 0, 1024);
    check((getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, grid) == GL_MESH_BACKEND_NATIVE_NGE) == nativeGrid,
          "bounded indirect backend");
    GLubyte comparison[32 * 32][4];
    glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, comparison);
    check(!glGetError() && !memcmp(comparison, result, sizeof(result)),
          "native and portable grid parity");
    glClear(GL_COLOR_BUFFER_BIT);
    indirect(grid, 0, 1023);
    pixel(0, 0, "oversized indirect grid ignored");
    glClear(GL_COLOR_BUFFER_BIT);
    draw(grid, 32, 32, 1);
    glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, comparison);
    check(!glGetError() && !memcmp(comparison, result, sizeof(result)),
          "direct grid after indirect");
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(data), data, GL_DYNAMIC_COPY);
    destroy(grid);
    glDeleteBuffers(1, &palette);
    glClear(GL_COLOR_BUFFER_BIT);
    if (strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_hierarchical_depth"))
    {
        auto generate = (PFNGLGENERATEHIZNGEPROC)eglGetProcAddress("glGenerateHiZNGE");
        check(generate, "Hi-Z generator");
        GLuint textures[2];
        glGenTextures(2, textures);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, 4, 4);
        GLfloat depth[16];
        for (auto &z : depth)
        {
            z = 0.5f;
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
        glBindTexture(GL_TEXTURE_2D, textures[1]);
        glTexStorage2D(GL_TEXTURE_2D, 3, GL_R32F, 4, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        generate(textures[0], textures[1], GL_MAX);
        GLuint occlusion = make(R"(#version 310 es
#extension GL_NGE_mesh_shader : require
#extension GL_NGE_hierarchical_depth : require
layout(local_size_x=1) in;
layout(binding=0) uniform highp sampler2D pyramid;
uniform float nearestDepth;
void main(){
    bool hidden=hiZQueryNGE(pyramid,vec2(0.),vec2(1.),nearestDepth,false);
    EmitMeshTasksEXT(hidden?0u:1u,1u,1u);
})",
                                kMesh, kFragment, 1);
        GLuint stage     = getStage(occlusion, GL_TASK_SHADER_NGE);
        GLint nearest    = glGetUniformLocation(stage, "nearestDepth");
        glProgramUniform1f(stage, nearest, 0.75f);
        draw(occlusion, 1, 1, 1);
        pixel(0, 0, "Hi-Z occluded");
        glProgramUniform1f(stage, nearest, 0.25f);
        draw(occlusion, 1, 1, 1);
        pixel(255, 0, "Hi-Z visible");
        checkBackend("HIZ", occlusion);
        destroy(occlusion);
        glDeleteTextures(2, textures);
    }
    GLuint amplified = make(kTask, kChildren, kFlat, 2);
    GLuint task      = getStage(amplified, GL_TASK_SHADER_NGE);
    GLint groups     = glGetUniformLocation(task, "groups");
    glProgramUniform1ui(task, groups, 2);
    draw(amplified, 2, 1, 1);
    pixel(0, 255, "task payload and culling");
    checkBackend("PAYLOAD", amplified);
    glProgramUniform1ui(task, groups, 0);
    draw(amplified, 2, 1, 1);
    pixel(0, 0, "zero children");
    glProgramUniform1ui(task, groups, 3);
    draw(amplified, 2, 1, 1);
    pixel(0, 0, "child bound");
    glProgramUniform1ui(task, groups, 2);
    indirect(amplified, 4, 24);
    pixel(0, 255, "indirect task amplification");
    // Reuse the same command buffer with changing counts. A stale child dispatch
    // either drops a green row or draws into an empty row. Read back only once.
    glEnable(GL_SCISSOR_TEST);
    for (GLuint row = 0; row < 32; ++row)
    {
        glScissor(0, row, 32, 1);
        glProgramUniform1ui(task, groups, (row & 1u) ? 2u : 0u);
        if (row & 2u)
        {
            indirect(amplified, 4, 32);
        }
        else
        {
            draw(amplified, 2, 1, 1);
        }
    }
    glDisable(GL_SCISSOR_TEST);
    GLubyte rows[32][4];
    glReadPixels(16, 0, 1, 32, GL_RGBA, GL_UNSIGNED_BYTE, rows);
    check(glGetError() == GL_NO_ERROR, "amplification readback");
    for (GLuint row = 0; row < 32; ++row)
    {
        check(rows[row][1] == ((row & 1u) ? 255 : 0), "repeated task count changes");
    }
    glClear(GL_COLOR_BUFFER_BIT);
    string wide = kMesh;
    wide.replace(wide.find("MAX_VERT 3"), 10, "MAX_VERT 128");
    GLuint big      = make(nullptr, wide.c_str(), kFragment, 1);
    GLuint batch    = getInt(GL_MESH_BATCH_SIZE_NGE, big);
    GLuint bigStage = getStage(big, GL_MESH_SHADER_NGE);
    glProgramUniform3ui(bigStage, glGetUniformLocation(bigStage, "target"), batch + 1, 0, 0);
    draw(big, batch + 2, 1, 1);
    pixel(255, 0, "output in second batch");
    destroy(big);
    // Interleave a deliberately portable workgroup with a native draw,
    // without a readback, fence or memory barrier between the two draws.
    string portable = direct;
    portable.insert(portable.find("void main"), "shared uint scratch;\n");
    GLuint mixed = make(nullptr, portable.c_str(), R"(#version 310 es
precision highp float;
in vec3 tint;
layout(location=0) out vec4 result;
void main(){ result=vec4(tint.grb,1.); })",
                        1);
    draw(simple, 2, 3, 4);
    draw(mixed, 1, 1, 1);
    check(getInt(GL_MESH_LAST_DRAW_BACKEND_NGE, mixed) == GL_MESH_BACKEND_COMPUTE_NGE,
          "unsupported stage must select portable draw");
    pixel(0, 255, "vertex draw after mesh pipeline");
    destroy(mixed);
    // Warm up both workspaces before recording the allocation counters.
    draw(simple, 2, 3, 4);
    draw(amplified, 2, 1, 1);
    pixel(0, 255, "pipeline switch");
    GLint allocations = getInt(GL_MESH_SCRATCH_ALLOCATIONS_NGE);
    GLint bytes       = getInt(GL_MESH_SCRATCH_BYTES_NGE);
    glFinish();
    auto begin = chrono::steady_clock::now();
    for (int i = 0; i < 256; i++)
    {
        draw(simple, 2, 3, 4);
        draw(amplified, 2, 1, 1);
    }
    glFinish();
    auto elapsed = chrono::duration<double, milli>(chrono::steady_clock::now() - begin);
    pixel(0, 255, "reused workspace");
    check(allocations == getInt(GL_MESH_SCRATCH_ALLOCATIONS_NGE) &&
              bytes == getInt(GL_MESH_SCRATCH_BYTES_NGE),
          "no workspace growth");
    printf("batch=%u bytes=%d allocations=%d draws=512 elapsed=%.2f ms\n", batch, bytes,
           allocations, elapsed.count());
    destroy(amplified);
    glDeleteProgram(mesh);
    check(glIsProgram(mesh), "pipeline retained borrowed stage");
    draw(simple, 2, 3, 4);
    pixel(255, 0, "pending deletion");
    destroy(simple);
    glDeleteBuffers(1, &args);
    check(getInt(GL_MESH_SCRATCH_BYTES_NGE) == 0, "cleanup");
    check(!glIsProgram(mesh) && !glIsProgram(task) && !glIsProgram(bigStage), "stage lifetime");
    for (int i = 0; i < 16; ++i)
    {
        GLuint p = make(nullptr, kMesh, kFragment, 1);
        draw(p, 1, 1, 1);
        destroy(p);
        check(getInt(GL_MESH_SCRATCH_BYTES_NGE) == 0 && !glGetError(), "draw and delete");
    }
    // A surviving context in the share group must not keep the dead context's programs.
    auto other = eglCreateContext(d, config, c, cs);
    check(other && eglMakeCurrent(d, s, s, other), "shared context");
    GLuint forgotten      = make(nullptr, kMesh, kFragment, 1);
    GLuint forgottenStage = getStage(forgotten, GL_MESH_SHADER_NGE);
    draw(forgotten, 1, 1, 1);
    glFinish();
    check(eglMakeCurrent(d, s, s, c) && eglDestroyContext(d, other), "destroy owner");
    check(!glIsProgram(forgottenStage), "release on context loss");
    check(eglMakeCurrent(d, s, s, legacy), "legacy context");
    check(!create(nullptr, kMesh, kFragment, 1, sizeof(log), log) &&
              glGetError() == GL_INVALID_OPERATION,
          "legacy call");
    eglDestroyContext(d, legacy);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglDestroySurface(d, s);
    eglTerminate(d);
    puts("NGE_MESH_SHADER_OK");
}
