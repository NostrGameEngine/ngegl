// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Standalone EGL regression. Run with ANGLE_FEATURE_OVERRIDES_ENABLED=useComputeRayQuery.
#define GL_GLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES3/gl31.h>

#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>
#include <cmath>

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
GLuint sh(GLenum type, string text)
{
    auto s        = glCreateShader(type);
    const char *p = text.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    int good;
    glGetShaderiv(s, GL_COMPILE_STATUS, &good);
    if (!good)
    {
        char b[8192] = {};
        glGetShaderInfoLog(s, sizeof(b), nullptr, b);
        fprintf(stderr, "%s\n%s\n", text.c_str(), b);
        exit(2);
    }
    return s;
}
int main()
{
    setbuf(stdout, nullptr);
    auto get    = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLint pa[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE, EGL_NONE};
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
    auto c      = eglCreateContext(d, config, EGL_NO_CONTEXT, cs);
    auto s      = eglCreatePbufferSurface(d, config, ps);
    check(eglMakeCurrent(d, s, s, c), "make");
    printf("%s %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    check(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_ray_query"), "ray query");
    GLuint program = glCreateProgram();
    glAttachShader(program, sh(GL_COMPUTE_SHADER, R"(#version 310 es
#extension GL_NGE_ray_query : require
precision highp float;
precision highp int;
layout(local_size_x=3) in;
layout(binding=0) uniform accelerationStructureEXT scene;
layout(std430,binding=0) buffer Results { vec2 hits[]; };
uniform int base;
void main() {
    int i = int(gl_LocalInvocationID.x);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, scene, 0u, 255u, vec3(float(i)*4.0,0,0), 0.001, vec3(0,0,1), 32.0);
    while (rayQueryProceedEXT(query)) {
        rayQueryConfirmIntersectionEXT(query);
    }
    hits[base+i] = rayQueryGetIntersectionTypeEXT(query,true) == gl_RayQueryCommittedIntersectionTriangleEXT
        ? vec2(float(rayQueryGetIntersectionInstanceCustomIndexEXT(query,true)),rayQueryGetIntersectionTEXT(query,true))
        : vec2(-1);
})"));
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    check(linked, "link");
    glUseProgram(program);
    GLuint buffers[4], objects[3];
    glGenBuffers(4, buffers);
    glGenAccelerationStructures(3, objects);
    constexpr int frames = 20;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffers[0]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 6 * frames * sizeof(float), nullptr, GL_DYNAMIC_COPY);
    float triangles[64][9];
    for (auto &t : triangles)
    {
        float v[] = {-1, -1, 1, 1, -1, 1, 0, 1, 1};
        memcpy(t, v, sizeof(v));
    }
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(triangles), triangles, GL_STATIC_DRAW);
    glBuildTriangleAccelerationStructure(objects[0], buffers[1], 0, 12, 192, 0, 0, GL_NONE, 0, 0);
    check(glGetError() == GL_NO_ERROR, "static BLAS");
    for (int frame = 0; frame < frames; ++frame)
    {
        if (frame % 2 == 0)
        {
            for (int i = 2; i < 9; i += 3)
            {
                triangles[0][i] = 2.0f + frame;
            }
            glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
            glBufferData(GL_ARRAY_BUFFER, sizeof(triangles[0]), triangles[0], GL_STREAM_DRAW);
            glBuildTriangleAccelerationStructure(objects[1], buffers[2], 0, 12, 3, 0, 0, GL_NONE, 0,
                                                 0);
        }
        // The last two instances must share the same updated bottom-level geometry.
        for (int i = 0; i < 3; ++i)
        {
            float m[] = {1, 0, 0, 4.0f * i, 0, 1, 0, 0, 0, 0, 1, 0.25f * frame};
            glSetAccelerationStructureInstance(objects[2], i, objects[i != 0], m, 10 + i, 255, 0);
        }
        glBuildTopLevelAccelerationStructure(objects[2], 3, 0);
        glBindAccelerationStructure(0, objects[2]);
        glUniform1i(glGetUniformLocation(program, "base"), frame * 3);
        glDispatchCompute(1, 1, 1);
        check(glGetError() == GL_NO_ERROR, "update and query");
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
    const auto *hits = static_cast<float *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 6 * frames * sizeof(float), GL_MAP_READ_BIT));
    check(hits, "map");
    for (int frame = 0; frame < frames; ++frame)
    {
        for (int i = 0; i < 3; ++i)
        {
            int k          = frame * 6 + 2 * i;
            float expected = (i == 0 ? 1 : 2 + frame - frame % 2) + 0.25f * frame;
            check(hits[k] == 10 + i && fabs(hits[k + 1] - expected) < 1e-4f,
                  "identity and distance");
        }
    }
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    unsigned bad[] = {0, 1, 3};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[3]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(bad), bad, GL_STATIC_DRAW);
    glBuildTriangleAccelerationStructure(objects[1], buffers[2], 0, 12, 3, buffers[3], 0,
                                         GL_UNSIGNED_INT, 3, 0);
    check(glGetError() == GL_INVALID_OPERATION, "index validation");
    glDeleteAccelerationStructures(3, objects);
    glDeleteBuffers(4, buffers);
    glDeleteProgram(program);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglDestroySurface(d, s);
    eglTerminate(d);
    puts("Software BVH update OK");
}
