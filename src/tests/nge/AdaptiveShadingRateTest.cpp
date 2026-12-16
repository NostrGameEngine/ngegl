// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Standalone EGL regression. Build instructions in doc/GL_NGE_adaptive_shading_rate.md.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES3/gl31.h>

#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

void check(bool ok, const char *s)
{
    if (!ok)
    {
        fprintf(stderr, "Failed %s EGL%x GL%x\n", s, eglGetError(), glGetError());
        exit(1);
    }
}
void checkGL(const char *operation, GLenum expected = GL_NO_ERROR)
{
    const GLenum error = glGetError();
    if (error != expected)
    {
        fprintf(stderr, "Failed %s GL%x (expected GL%x)\n", operation, error, expected);
        exit(1);
    }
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
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    bool hardware   = strstr(extensions, "GL_EXT_fragment_shading_rate_attachment") != nullptr;
    GLint tileWidth = 0, tileHeight = 0;
    if (hardware)
    {
        glGetIntegerv(GL_MAX_FRAGMENT_SHADING_RATE_ATTACHMENT_TEXEL_WIDTH_EXT, &tileWidth);
        glGetIntegerv(GL_MAX_FRAGMENT_SHADING_RATE_ATTACHMENT_TEXEL_HEIGHT_EXT, &tileHeight);
        checkGL("attachment tile size");
    }
    printf("attachment=%d deviceTile=%dx%d\n", hardware, tileWidth, tileHeight);
    check(!hardware ||
              (tileWidth == tileHeight && (tileWidth == 8 || tileWidth == 16 || tileWidth == 32)),
          "device tile size");
    check(strstr(extensions, "GL_NGE_adaptive_shading_rate"), "classifier");
    auto generate = reinterpret_cast<PFNGLGENERATEADAPTIVESHADINGRATENGEPROC>(
        eglGetProcAddress("glGenerateAdaptiveShadingRateNGE"));
    auto guided = reinterpret_cast<PFNGLGENERATEADAPTIVESHADINGRATEGUIDEDNGEPROC>(
        eglGetProcAddress("glGenerateAdaptiveShadingRateGuidedNGE"));
    check(generate && guided, "adaptive entry points");
    constexpr int w = 65, h = 47;
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    auto make = [](GLenum format, int width, int height) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        return t;
    };
    float rgba[w * h * 4] = {};
    for (auto &component : rgba)
    {
        component = 0.6f;
    }
    auto color = make(GL_RGBA16F, w, h);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT, rgba);
    for (auto &component : rgba)
    {
        component = 0.0f;
    }
    auto velocity = make(GL_RGBA16F, w, h);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT, rgba);
    auto depth = make(GL_DEPTH_COMPONENT32F, w, h);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_DEPTH_COMPONENT, GL_FLOAT, rgba);
    auto ids                  = make(GL_RGBA16F, w, h);
    rgba[(w * 2 + 2) * 4 + 2] = .25f;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT, rgba);
    // Keep the uniform input intact across tile sizes, including after a hardware draw.
    const GLuint drawTarget = make(GL_RGBA16F, w, h);
    checkGL("textures");
    // A uniform map must produce a shared fragment center across a 2x2 quad.
    // Check the draw result instead of relying on the extension string.
    auto compile = [](GLenum type, const char *code) {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &code, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        check(ok, "rate checker shader");
        return shader;
    };
    auto vertex =
        compile(GL_VERTEX_SHADER,
                "#version 310 es\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
                "gl_Position=vec4(2.0*p-1.0,0.0,1.0);}");
    auto fragment  = compile(GL_FRAGMENT_SHADER,
                             "#version 310 es\nprecision highp float;out vec4 c;void main(){"
                             "c=vec4(mod(floor(gl_FragCoord.xy),2.0),0.0,1.0);}");
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    check(linked, "rate checker link");
    glUseProgram(program);
    glViewport(0, 0, w, h);
    auto coarse = [] {
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float values[16] = {};
        glReadPixels(2, 2, 2, 2, GL_RGBA, GL_FLOAT, values);
        checkGL("rate checker draw");
        return values[0] == values[4] && values[1] == values[9];
    };

    for (int tile : {8, 16, 32})
    {
        auto out = make(GL_R8UI, (w + tile - 1) / tile, (h + tile - 1) / tile);
        generate(color, velocity, out, 7, tile);
        checkGL("bad tile", GL_INVALID_VALUE);
        generate(color, velocity, out, tile, tile);
        checkGL("classify");
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out, 0);
        GLuint pixel[4] = {};
        glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixel);
        printf("tile=%d uniform=%u ", tile, pixel[0]);
        checkGL("uniform tile");
        check(pixel[0] == 5, "uniform tile");
        glReadPixels((w - 1) / tile, (h - 1) / tile, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixel);
        checkGL("partial tile clamps at image edge");
        check(pixel[0] == 5, "partial tile clamps at image edge");
        guided(color, velocity, out, tile, tile, depth, velocity, ids, 1);
        glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixel);
        printf("edge=%u\n", pixel[0]);
        checkGL("material edge");
        check(pixel[0] == 0, "material edge");
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, drawTarget, 0);
        // Exercise the same checker even on Vulkan implementations without attachment VRS.
        check(!coarse(), "full-rate reference");
        if (hardware && tileWidth == tile)
        {
            auto attach = reinterpret_cast<PFNGLFRAMEBUFFERSHADINGRATEEXTPROC>(
                eglGetProcAddress("glFramebufferShadingRateEXT"));
            auto ops = reinterpret_cast<PFNGLSHADINGRATECOMBINEROPSEXTPROC>(
                eglGetProcAddress("glShadingRateCombinerOpsEXT"));
            check(attach && ops, "attach entry points");
            attach(GL_FRAMEBUFFER, GL_SHADING_RATE_ATTACHMENT_EXT, out, 0, 1, tile, tile);
            ops(GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT,
                GL_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_EXT);
            check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "complete");
            GLint name = 0;
            glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_SHADING_RATE_ATTACHMENT_EXT,
                                                  GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
            check(name == GLint(out), "query");
            check(!coarse(), "material edge retains pixel centers");
            generate(color, velocity, out, tile, tile);
            checkGL("update attached map");
            check(coarse(), "updated attached map produces 2x2 fragments");
            ops(GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT,
                GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT);
            check(!coarse(), "combiner ignores the attachment");
            attach(GL_FRAMEBUFFER, GL_SHADING_RATE_ATTACHMENT_EXT, 0, 0, 1, tile, tile);
            checkGL("detach");
            printf("NGE_VRS_DRAW_OK tile=%d edge=1x1 uniform=2x2 keep=1x1\n", tile);
        }
        glDeleteTextures(1, &out);
    }
    glUseProgram(0);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    glDeleteFramebuffers(1, &fbo);
    const GLuint textures[] = {color, velocity, depth, ids, drawTarget};
    glDeleteTextures(5, textures);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglDestroySurface(d, s);
    eglTerminate(d);
    puts("NGE_ADAPTIVE_SHADING_RATE_OK");
}
