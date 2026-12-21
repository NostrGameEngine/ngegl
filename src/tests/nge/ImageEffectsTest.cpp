// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Standalone EGL regression. Build instructions in doc/GL_NGE_image_effects.md.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>
#include <GLES2/gl2ext_nge_denoiser.h>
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
// Compare query decisions against every covered pixel in the original depth
// image. A conservative miss is legal. A single false occlusion is a failure.
void checkConservativeQueries(PFNGLGENERATEHIZNGEPROC generate)
{
    constexpr GLint w = 31, h = 19;
    GLuint t[3];
    glGenTextures(3, t);
    for (GLuint i = 0; i < 3; i++)
    {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, t[i]);
        glTexStorage2D(GL_TEXTURE_2D, i == 2 ? 1 : 5, i == 2 ? GL_DEPTH_COMPONENT32F : GL_R32F, w,
                       h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    float z[w * h];
    for (int i = 0; i < w * h; ++i)
    {
        z[i] = 0.1f + 0.8f * float((i * 97 + i / 13) % 163) / 162.0f;
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_DEPTH_COMPONENT, GL_FLOAT, z);
    generate(t[2], t[0], GL_MAX);
    generate(t[2], t[1], GL_MIN);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, sh(GL_COMPUTE_SHADER, R"(#version 310 es
#extension GL_NGE_hierarchical_depth : require
precision highp float;
precision highp int;
layout(local_size_x=64) in;
layout(binding=0) uniform highp sampler2D maximumDepth;
layout(binding=1) uniform highp sampler2D minimumDepth;
layout(binding=2) uniform highp sampler2D original;
layout(std430,binding=0) buffer Decisions { uint result[]; };
void main() {
    int i=int(gl_GlobalInvocationID.x);
    ivec2 size=textureSize(original,0);
    ivec2 a=ivec2(i%size.x,(i/size.x)%size.y);
    ivec2 b=min(a+ivec2((i*13)%17,(i*7)%11),size-1);
    vec2 lo=(vec2(a)+0.25)/vec2(size);
    vec2 hi=(vec2(b)+0.75)/vec2(size);
    float nearest=float((i*53)%257)/256.0;
    bool normal=hiZQueryNGE(maximumDepth,lo,hi,nearest,false);
    bool reverse=hiZQueryNGE(minimumDepth,lo,hi,nearest,true);
    bool error=false;
    for(int y=a.y;y<=b.y;++y) for(int x=a.x;x<=b.x;++x) {
        float depth=texelFetch(original,ivec2(x,y),0).r;
        error=error || (normal && nearest<=depth) || (reverse && nearest>=depth);
    }
    result[i]=uint(normal) | (uint(reverse)<<1u) | (uint(error)<<2u);
})"));
    glLinkProgram(prog);
    GLint linked;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    check(linked, "conservative query link");
    glUseProgram(prog);
    GLuint storage;
    glGenBuffers(1, &storage);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, storage);
    constexpr int n     = 4096;
    constexpr int bytes = sizeof(GLuint) * n;
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_DYNAMIC_COPY);
    glDispatchCompute(n / 64, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    auto decisions = static_cast<const GLuint *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, bytes, GL_MAP_READ_BIT));
    check(decisions && !glGetError(), "read query decisions");
    int normal = 0, reverse = 0;
    for (int i = 0; i < n; ++i)
    {
        check(decisions[i] < 4, "false positive occlusion");
        normal += decisions[i] & 1;
        reverse += (decisions[i] >> 1) & 1;
    }
    check(normal && reverse, "must actually cull in both depth conventions");
    printf("HIZ_CONSERVATIVE_PASS queries=%d max=%d min=%d\n", n * 2, normal, reverse);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    glDeleteBuffers(1, &storage);
    glDeleteTextures(3, t);
    glUseProgram(0);
    glDeleteProgram(prog);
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
    auto c      = eglCreateContext(d, config, EGL_NO_CONTEXT, cs);
    auto s      = eglCreatePbufferSurface(d, config, ps);
    check(eglMakeCurrent(d, s, s, c), "make");
    printf("%s %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    check(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_hierarchical_depth"),
          "extension");
    auto generate = (PFNGLGENERATEHIZNGEPROC)eglGetProcAddress("glGenerateHiZNGE");
    check(generate, "getproc");
    const char *withoutExtension = R"(#version 310 es
precision highp float;
layout(local_size_x=1) in;
uniform highp sampler2D pyramid;
void main() {
 if (hiZQueryNGE(pyramid,vec2(0),vec2(1),0.9,false)) return;
})";
    GLuint invalid               = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(invalid, 1, &withoutExtension, nullptr);
    glCompileShader(invalid);
    GLint accepted;
    glGetShaderiv(invalid, GL_COMPILE_STATUS, &accepted);
    check(!accepted, "no implicit query without extension");
    glDeleteShader(invalid);
    const string shared = R"(#version 310 es
#extension GL_NGE_hierarchical_depth : require
precision highp float;
layout(binding=0) uniform highp sampler2D pyramid;
#define QUERY hiZQueryNGE
bool hidden() { return QUERY(pyramid,vec2(0),vec2(1),0.9,false); }
)";
    auto graphics       = glCreateProgram();
    glAttachShader(graphics, sh(GL_VERTEX_SHADER, shared + R"(
void main(){
    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
    if (!hidden()) gl_Position = vec4(3.0);
})"));
    glAttachShader(graphics, sh(GL_FRAGMENT_SHADER, shared + R"(
layout(location=0) out vec4 color;
void main(){color = hidden() ? vec4(0,1,0,1) : vec4(1,0,0,1);}
)"));
    glLinkProgram(graphics);
    GLint ok;
    glGetProgramiv(graphics, GL_LINK_STATUS, &ok);
    check(ok, "graphics link");
    const char *query = R"(#version 310 es
#extension GL_NGE_hierarchical_depth : require
precision highp float;
layout(local_size_x=1) in;
layout(binding=0) uniform highp sampler2D pyramid;
layout(binding=1) uniform highp sampler2D reversedPyramid;
layout(std430,binding=0) buffer Test { uint v[5]; };
void main() {
 v[0]=uint(hiZQueryNGE(pyramid,vec2(0),vec2(1),0.9,false));
 v[1]=uint(hiZQueryNGE(pyramid,vec3(-0.2),vec3(0.2),mat4(1),false));
 v[2]=uint(hiZQueryNGE(pyramid,vec4(0.0,0.0,0.85,0.05),mat4(1),false));
 v[4]=uint(hiZQueryNGE(reversedPyramid,vec2(0),vec2(1),0.05,true));
 v[3]=uint(hiZQueryNGE(pyramid,vec4(0.0,0.0,0.99,0.5),mat4(1),false));
})";
    auto program      = glCreateProgram();
    glAttachShader(program, sh(GL_COMPUTE_SHADER, query));
    glLinkProgram(program);
    int linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
    {
        char lg[1024] = {};
        glGetProgramInfoLog(program, sizeof(lg), nullptr, lg);
        puts(lg);
    }
    check(linked, "link");
    glUseProgram(program);
    GLuint ids[3];
    glGenTextures(3, ids);
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexStorage2D(GL_TEXTURE_2D, 3, GL_DEPTH_COMPONENT32F, 5, 3);
    float depth[] = {.1, .2, .3, .4, .5, .1, .2, .3, .4, .5, .1, .2, .7, .4, .8};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 5, 3, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
    glBindTexture(GL_TEXTURE_2D, ids[1]);
    glTexStorage2D(GL_TEXTURE_2D, 3, GL_R32F, 5, 3);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ids[2]);
    glTexStorage2D(GL_TEXTURE_2D, 3, GL_R32F, 5, 3);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GLenum e = glGetError();
    printf("setup %x\n", e);
    check(!e, "setup");
    GLuint fb;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    for (GLenum mode : {GL_MIN, GL_MAX})
    {
        auto dest = mode == GL_MIN ? ids[2] : ids[1];
        generate(ids[0], dest, mode);
        e = glGetError();
        printf("generate %x\n", e);
        check(!e, "generate");
        for (int i = 0; i < 3; i++)
        {
            float f[16] = {};
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dest, i);
            check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                  "framebuffer");
            int w = i == 0 ? 5 : i == 1 ? 2 : 1, h = i == 0 ? 3 : 1;
            glReadPixels(0, 0, w, h, GL_RED, GL_FLOAT, f);
            e = glGetError();
            printf("%d %x: ", i, e);
            for (int x = 0; x < w * h; x++)
            {
                printf(" %.2f", f[x]);
            }
            puts("");
            check(!e, "read");
            for (int x = 0; x < w * h; x++)
            {
                float want = i == 0           ? depth[x]
                             : mode == GL_MAX ? (i == 1 && x == 0 ? .7f : .8f)
                                              : (x == 0 ? .1f : .3f);
                check(abs(f[x] - want) < 1e-5, "mip");
            }
        }
    }
    GLuint ss;
    glGenBuffers(1, &ss);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ss);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 20, nullptr, GL_DYNAMIC_COPY);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    auto res = (const unsigned *)glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 20, GL_MAP_READ_BIT);
    check(res, "map");
    printf("query %u %u %u %u\n", res[0], res[1], res[2], res[3]);
    check(res[0] && !res[1] && res[2] && !res[3] && res[4], "query");
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    generate(0, ids[1], GL_MAX);
    check(glGetError() == GL_INVALID_VALUE, "missing name");
    generate(ids[0], ids[1], 0);
    check(glGetError() == GL_INVALID_ENUM, "bad reduction");
    generate(ids[0], ids[0], GL_MIN);
    check(glGetError() == GL_INVALID_OPERATION, "alias");
    GLint active;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    check(active == GL_TEXTURE1, "active");
    glGetIntegerv(GL_CURRENT_PROGRAM, &active);
    check(GLuint(active) == program, "program");
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &active);
    check(active == 1, "source level restored");
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, &active);
    check(active == GL_COMPARE_REF_TO_TEXTURE, "source compare restored");
    for (GLenum format : {GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT24})
    {
        GLuint t[2];
        glGenTextures(2, t);
        glBindTexture(GL_TEXTURE_2D, t[0]);
        glTexStorage2D(GL_TEXTURE_2D, 1, format, 1, 7);
        glBindTexture(GL_TEXTURE_2D, t[1]);
        glTexStorage2D(GL_TEXTURE_2D, 3, GL_R32F, 1, 7);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t[0], 0);
        check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "depth target");
        for (float z : {0.25f, 0.875f})
        {
            glClearDepthf(z);
            glClear(GL_DEPTH_BUFFER_BIT);
            generate(t[0], t[1], GL_MAX);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t[1], 2);
            float v = 0;
            glReadPixels(0, 0, 1, 1, GL_RED, GL_FLOAT, &v);
            check(!glGetError() && abs(z - v) < 2e-5, "1x7 clear and regenerate");
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t[0], 0);
        }
        glDeleteTextures(2, t);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glUseProgram(graphics);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLubyte rgba[4] = {};
    glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    check(!glGetError() && rgba[1] == 255 && rgba[0] == 0, "Hi-Z vertex and fragment");
    glUseProgram(program);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    puts("HIZ_PASS");
    auto create  = (PFNGLCREATEDENOISERNGEPROC)eglGetProcAddress("glCreateDenoiserNGE");
    auto release = (PFNGLDELETEDENOISERNGEPROC)eglGetProcAddress("glDeleteDenoiserNGE");
    auto filter  = (PFNGLDENOISEREFLECTIONSNGEPROC)eglGetProcAddress("glDenoiseReflectionsNGE");
    check(create && release && filter, "denoiser API");
    check(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_NGE_denoiser"),
          "denoiser capability");
    auto handle = create();
    check(handle, "create");
    auto make = [](float x, float y, float z, float a) {
        GLuint id;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, 5, 3);
        float data[60];
        for (int i = 0; i < 60; i += 4)
        {
            data[i]     = x;
            data[i + 1] = y;
            data[i + 2] = z;
            data[i + 3] = a;
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 5, 3, GL_RGBA, GL_FLOAT, data);
        return id;
    };
    GLReflectionInputsNGE r = {};
    r.radiance              = make(0.5, 0.25, 2, 0.75);
    r.depthHierarchy        = ids[1];
    r.normalRoughness       = make(0, 0, 1, .25);
    r.motion                = make(0, 0, 0, 0);
    r.hitDistance           = make(0, 0, 1, 0);
    r.outputTexture         = make(0, 0, 0, 0);
    for (int i : {0, 5, 10, 15})
    {
        r.inverseProjection[i] = r.inverseView[i] = r.previousViewProjection[i] = 1;
    }
    check(!glGetError(), "inputs");
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.outputTexture, 0);
    auto bad          = r;
    bad.outputTexture = r.radiance;
    check(!filter(handle, &bad) && glGetError() == GL_INVALID_OPERATION, "feedback loop");
    bad             = r;
    bad.hitDistance = r.depthHierarchy;
    check(!filter(handle, &bad) && glGetError() == GL_INVALID_OPERATION, "invalid ray length");
    for (int k = 0; k < 4; k++)
    {
        r.reset = k == 3;
        if (k == 3)
        {
            r.radiance = make(0.125, 0.25, 2, 0.75);
        }
        check(filter(handle, &r), "dispatch");
        e = glGetError();
        printf("filter error 0x%x\n", e);
        check(!e, "errors");
        float f[60] = {};
        glReadPixels(0, 0, 5, 3, GL_RGBA, GL_FLOAT, f);
        printf("signal %.4f %.4f %.4f %.4f\n", f[0], f[1], f[2], f[3]);
        for (int i = 0; i < 60; i += 4)
        {
            check(abs(f[i] - (k == 3 ? .125f : .5f)) < .02 && abs(f[i + 1] - .25f) < .02 &&
                      abs(f[i + 2] - 2) < .04 && abs(f[i + 3] - .75f) < .01,
                  "signal");
        }
    }
    auto reflectionMix = (PFNGLDENOISEREFLECTIONSWITHSTRENGTHNGEPROC)
        eglGetProcAddress("glDenoiseReflectionsWithStrengthNGE");
    auto diffuse = (PFNGLDENOISEDIFFUSENGEPROC)eglGetProcAddress("glDenoiseDiffuseNGE");
    auto diffuseMix = (PFNGLDENOISEDIFFUSEWITHSTRENGTHNGEPROC)
        eglGetProcAddress("glDenoiseDiffuseWithStrengthNGE");
    check(reflectionMix && diffuse && diffuseMix, "denoiser strength API");
    GLReflectionSettingsNGE spec = {r, -1.0f};
    check(!reflectionMix(handle, &spec) && glGetError() == GL_INVALID_VALUE, "negative strength");
    spec.strength = 1.0f;
    check(reflectionMix(handle, &spec), "explicit full reflection strength");
    float pixel[4];
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(abs(pixel[0] - .125f) < .02f && abs(pixel[3] - .75f) < .01f, "full reflection signal");

    // An isolated impulse on a flat surface exercises both GI and visibility.
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    for (float &value : depth) value = .5f;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 5, 3, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    GLuint signal = make(0, 0, 0, 1);
    float impulse[] = {1, 0, 0, .5f};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 1, 1, 1, GL_RGBA, GL_FLOAT, impulse);
    spec.inputs.radiance = signal;
    spec.inputs.normalRoughness = make(0, 0, 1, .9f);
    float fullSpec[4];
    check(filter(handle, &spec.inputs), "legacy impulse reflection");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, fullSpec);
    for (float strength : {0.0f, .6f, 1.0f})
    {
        spec.strength = strength;
        check(reflectionMix(handle, &spec), "reflection strength");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        for (int i = 0; i < 4; ++i)
            check(abs(pixel[i] - (impulse[i] + strength * (fullSpec[i] - impulse[i]))) < .002f,
                  "reflection signal mix");
    }
    GLDiffuseSettingsNGE gi = {{signal, ids[0], make(.5, .5, 0, 0), make(0, 0, 0, 0),
                                make(0, 0, 0, 0), make(0, 0, 0, 0), r.outputTexture,
                                make(0, 0, 0, 0), 1}, 2.0f};
    check(!diffuseMix(&gi) && glGetError() == GL_INVALID_VALUE, "excessive strength");
    check(diffuse(&gi.inputs), "legacy full diffuse strength");
    float full[4];
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, full);
    check(full[0] < .9f && full[3] > .1f, "diffuse impulse filtered");
    for (float strength : {0.0f, .4f, 1.0f})
    {
        gi.strength = strength;
        check(diffuseMix(&gi), "diffuse strength");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        for (int i = 0; i < 4; ++i)
            check(abs(pixel[i] - (impulse[i] + strength * (full[i] - impulse[i]))) < .002f,
                  "diffuse signal mix");
    }
    auto merged = (PFNGLDENOISEMERGEDREFLECTIONSNGEPROC)
        eglGetProcAddress("glDenoiseMergedReflectionsNGE");
    auto indirect = (PFNGLDENOISEDIFFUSEWITHSMOOTHINGNGEPROC)
        eglGetProcAddress("glDenoiseDiffuseWithSmoothingNGE");
    check(merged && indirect, "spatial denoise controls");
    GLMergedReflectionFilterNGE reflection = {spec.inputs, 1.f, -.1f};
    GLDiffuseFilterNGE bounce = {gi.inputs, 1.f, 1.1f};
    check(!merged(handle, &reflection) && glGetError() == GL_INVALID_VALUE, "negative smoothing");
    check(!indirect(&bounce) && glGetError() == GL_INVALID_VALUE, "excessive smoothing");
    float lastSpec = 2.f, lastGi = 2.f;
    for (float smoothing : {0.f, .5f, 1.f})
    {
        reflection.smoothing = bounce.smoothing = smoothing;
        check(merged(handle, &reflection), "spatial reflection filter");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        check(pixel[0] < lastSpec && pixel[3] == .5f, "smooth reflection without changing coverage");
        lastSpec = pixel[0];
        check(indirect(&bounce), "spatial diffuse filter");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        check(pixel[0] < lastGi && abs(pixel[0] + pixel[3] * 2.f - 2.f) < .003f,
              "smooth GI and visibility with the same weights");
        lastGi = pixel[0];
        printf("SMOOTHING %.1f spec %.5f indirect %.5f\n", smoothing, lastSpec, lastGi);
    }

    // The outer ring should reach the impulse two pixels away only on the same surface.
    glReadPixels(0, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[0] > .01f && pixel[3] < .99f, "wider diffuse footprint");
    bounce.smoothing = .5f;
    check(indirect(&bounce), "standard diffuse footprint");
    glReadPixels(0, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[0] == 0.f && pixel[3] == 1.f, "standard radius is one pixel");
    bounce.smoothing = 1.f;
    float discontinuity = .9f;
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 1, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &discontinuity);
    check(indirect(&bounce), "diffuse edge rejection");
    glReadPixels(0, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[0] == 0.f && pixel[3] == 1.f, "outer ring respects depth");
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 5, 3, GL_DEPTH_COMPONENT, GL_FLOAT, depth);

    // One missed ray must not erase a valid history. A disocclusion must.
    bounce.inputs.reset = 0;
    bounce.inputs.diffuse = make(0, 0, 0, 1);
    bounce.inputs.previousDiffuse = make(0, 0, 0, .85f);
    for (float previousDepth : {.5f, .8f})
    {
        bounce.inputs.previousSurface = make(.5f, .5f, previousDepth, 16);
        check(indirect(&bounce), "diffuse reprojection");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        check(previousDepth == .5f ? pixel[3] < .88f : pixel[3] == 1.f, "visibility history support");
    }
    auto history = (PFNGLDENOISEDIFFUSEWITHHISTORYNGEPROC)
        eglGetProcAddress("glDenoiseDiffuseWithHistoryNGE");
    check(history != nullptr, "diffuse history entry point");
    GLDiffuseHistoryNGE temporal = {bounce, 0, GL_TRUE};
    temporal.filter.inputs.previousDiffuse = make(0, 0, 0, .5f);
    temporal.filter.inputs.previousSurface = make(.5f, .5f, .5f, 64);
    for (int frames : {0, 1, 8, 32, 64, 65})
    {
        temporal.frames = frames;
        if (frames < 1 || frames > 64) {
            check(!history(&temporal) && glGetError() == GL_INVALID_VALUE, "history cap validation");
            continue;
        }
        check(history(&temporal), "single-ray diffuse reprojection");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        check(abs(pixel[3] - (.5f + .5f / frames)) < .001f, "stable visibility accumulation");
    }
    temporal.frames = 64;
    // The pixel two columns to the left is the only matching receiver.
    temporal.filter.inputs.normalMotion = make(.5f, .5f, .4f, 0);
    temporal.filter.inputs.material = make(0, 0, -1, .2f);
    temporal.filter.inputs.previousSurface = make(.5f, .5f, .5f, 64);
    float matching[] = {.5f, .5f, .6f, 64};
    glBindTexture(GL_TEXTURE_2D, temporal.filter.inputs.previousSurface);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, 1, 1, GL_RGBA, GL_FLOAT, matching);
    check(history(&temporal), "reproject moving receiver in XYZ");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(abs(pixel[3] - (.5f + .5f / 64)) < .002f, "motion retains valid visibility history");
    temporal.filter.inputs.material = bounce.inputs.material;
    temporal.filter.inputs.normalMotion = make(.5f, .5f, .3f, 0);
    glBindTexture(GL_TEXTURE_2D, temporal.filter.inputs.previousDiffuse);
    float bright[] = {32.f, 16.f, 8.f, 1.f};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, 1, 1, GL_RGBA, GL_FLOAT, bright);
    check(history(&temporal), "partial footprint across a depth boundary");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[0] == 0.f && pixel[3] > .5f && pixel[3] < 1.f, "exclude unrelated history taps");
    temporal.filter.inputs.normalMotion = bounce.inputs.normalMotion;
    temporal.filter.inputs.reset = 1;
    check(history(&temporal), "reset stable history");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[3] == 1.f, "reset ignores previous visibility");
    temporal.filter.inputs.reset = 0;
    temporal.filter.inputs.previousSurface = make(.5f, .5f, .8f, 64);
    check(history(&temporal), "reject disoccluded history");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(pixel[3] == 1.f, "history cap does not bypass depth rejection");
    // A rare emitter hit should retain its hue without overwriting visibility.
    temporal.filter.inputs.previousSurface = make(.5f, .5f, .5f, 64);
    temporal.filter.inputs.previousDiffuse = make(0, 0, 0, .5f);
    temporal.filter.inputs.diffuse = make(0, 0, 0, 1);
    glBindTexture(GL_TEXTURE_2D, temporal.filter.inputs.diffuse);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 1, 1, 1, GL_RGBA, GL_FLOAT, bright);
    for (GLuint reset : {0u, 1u})
    {
        temporal.filter.inputs.reset = reset;
        check(history(&temporal), "single HDR bounce");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        float frames = reset ? 1.f : 64.f;
        check(pixel[0] > 0.f && pixel[0]*frames < 1.7f && abs(pixel[0]-pixel[2]*4) < .002f,
              "limit isolated HDR energy without a color shift");
        check(abs(pixel[3] - (.5f + .5f / frames)) < .002f, "GI spike leaves visibility intact");
    }
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 1, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &discontinuity);
    for (float smoothing : {1.f, 0.f})
    {
        temporal.filter.smoothing = smoothing;
        check(history(&temporal), "single newly visible pixel");
        glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        check((smoothing > 0.f ? pixel[0] < 1.7f : pixel[0] == 32.f) && pixel[3] == 1.f,
              "an isolated pixel cannot validate its own peak when smoothing");
    }
    glBindTexture(GL_TEXTURE_2D, ids[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 5, 3, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    temporal.filter.smoothing = 1.f;
    temporal.filter.inputs.diffuse = make(32, 16, 8, 1);
    temporal.filter.inputs.previousDiffuse = make(32, 16, 8, 1);
    temporal.filter.inputs.reset = 0;
    check(history(&temporal), "sustained HDR bounce");
    glReadPixels(2, 1, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    check(abs(pixel[0] - 32.f) < .05f, "preserve sustained HDR light");
    puts("DIFFUSE_EDGE_AND_HISTORY_PASS");

    // SSR misses carry the probe's RGB. Even a neighboring bright hit must not erase it.
    reflection.inputs.radiance = make(.25, .125, 1, 0);
    reflection.inputs.hitDistance = make(0, 0, 0, 0);
    glBindTexture(GL_TEXTURE_2D, reflection.inputs.radiance);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 1, 1, 1, GL_RGBA, GL_FLOAT, impulse);
    for (float mix : {1.f, .5f, 0.f, 1.f})
    {
        reflection.strength = mix;
        check(merged(handle, &reflection), "merged SSR");
        reflection.inputs.reset = 0;
        float frame[60];
        glReadPixels(0, 0, 5, 3, GL_RGBA, GL_FLOAT, frame);
        for (int i = 0; i < 60; i += 4)
        {
            if (i == 28) continue;
            check(frame[i] == .25f && frame[i+1] == .125f && frame[i+2] == 1.f && frame[i+3] == 0.f,
                  "probe-only reflection survives denoising");
        }
    }
    puts("MERGED_REFLECTIONS_PASS");
    release(handle);
    check(filter(handle, &r) == GL_FALSE && glGetError() == GL_INVALID_VALUE, "history release");
    puts("DENOISER_PASS");
    checkConservativeQueries(generate);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    EGLint legacyAttrs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR,
                            3,
                            EGL_CONTEXT_MINOR_VERSION_KHR,
                            0,
                            EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE,
                            EGL_FALSE,
                            EGL_NONE};
    c                    = eglCreateContext(d, config, EGL_NO_CONTEXT, legacyAttrs);
    check(c && eglMakeCurrent(d, s, s, c), "ES 3.0 context");
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    check(
        !strstr(extensions, "GL_NGE_hierarchical_depth") && !strstr(extensions, "GL_NGE_denoiser"),
        "ES 3.0 capability leak");
    generate(1, 2, GL_MAX);
    check(glGetError() == GL_INVALID_OPERATION, "ES 3.0 dispatch");
    check(!create() && glGetError() == GL_INVALID_OPERATION, "ES 3.0 denoiser");
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglDestroySurface(d, s);
    eglTerminate(d);
    puts("ES30_GATING_PASS");
}
