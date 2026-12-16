// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Standalone EGL probe. Link against the fork's libEGL and libGLESv2.
#define GL_GLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#include <GLES2/gl2ext.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
void Check(bool ok, const char *expression, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%d: %s failed (EGL %x GL %x)\n", line, expression, eglGetError(),
                     glGetError());
        std::exit(1);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

bool Extension(const char *name)
{
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i)
    {
        if (!std::strcmp(reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, i)), name))
        {
            return true;
        }
    }
    return false;
}

GLuint Compile(GLenum stage, const char *source, bool expected = true)
{
    GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!!ok != expected)
    {
        char log[4096] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "%s\n%s\n", source, log);
        CHECK(false);
    }
    return shader;
}

GLuint Link(std::initializer_list<GLuint> shaders)
{
    GLuint program = glCreateProgram();
    glProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    for (auto shader : shaders)
    {
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[4096] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        std::fprintf(stderr, "%s\n", log);
        CHECK(false);
    }
    return program;
}

using Color            = std::array<GLubyte, 4>;
constexpr Color kRed   = {255, 0, 0, 255};
constexpr Color kGreen = {0, 255, 0, 255};
constexpr Color kBlue  = {0, 0, 255, 255};
constexpr Color kBlack = {0, 0, 0, 255};

GLuint Texture(GLenum target, Color color, int size)
{
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(target, id);
    glTexStorage2D(target, 1, GL_RGBA8, size, size);
    std::vector<Color> data(size * size, color);
    const bool cube = target == GL_TEXTURE_CUBE_MAP;
    for (int face = 0; face < (cube ? 6 : 1); ++face)
    {
        glTexSubImage2D(cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : target, 0, 0, 0, size, size,
                        GL_RGBA, GL_UNSIGNED_BYTE, data.data());
    }
    CHECK(glGetError() == GL_NO_ERROR);
    return id;
}

void Draw(Color first, Color second, Color third, Color fourth)
{
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(glGetError() == GL_NO_ERROR);
    std::array<Color, 4> pixels;
    glReadPixels(0, 0, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    CHECK(glGetError() == GL_NO_ERROR);
    for (auto &p : pixels)
    {
        std::printf(" %02x%02x%02x%02x", p[0], p[1], p[2], p[3]);
    }
    std::puts("");
    CHECK(pixels[0] == first && pixels[1] == second && pixels[2] == third && pixels[3] == fourth);
}

constexpr char kVertex[]   = R"(#version 310 es
void main() {
    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
})";
constexpr char kFragment[] = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;
layout(std430, binding=0) readonly buffer Materials { uint ids[4]; };
uniform highp sampler2D ordinary;
layout(location=0) out vec4 color;
vec4 material(uint id) {
    return textureGradNGE(id, vec2(0.5), vec2(0.01, 0.0), vec2(0.0, 0.01));
}
void main() {
    uint i = uint(gl_FragCoord.x);
    vec4 texel = material(ids[i]);
    if (i == 2u) texel = textureLodNGE(ids[i], vec3(1,0,0), 0.0);
    if (i == 3u) texel = textureLod(ordinary, vec2(0.5), 0.0);
    color = texel;
})";
constexpr char kCompute[]  = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;
layout(local_size_x=4) in;
layout(std430,binding=0) readonly buffer Materials { uint ids[4]; };
layout(std430,binding=1) writeonly buffer Result { uint result[4]; };
void main() {
    uint i = gl_LocalInvocationID.x;
    vec4 c = textureLodNGE(ids[i], vec2(0.5), 0.);
    if (i == 2u) c = textureGradNGE(ids[i], vec3(1,0,0), vec3(0), vec3(0));
    result[i] = packUnorm4x8(c);
})";
void MipSelection(PFNGLBINDTEXTURESLOTNGEPROC bind)
{
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexStorage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 2, 2);
    std::array<Color, 4> base = {kRed, kRed, kRed, kRed};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, base.data());
    glTexSubImage2D(GL_TEXTURE_2D, 1, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, kBlue.data());
    bind(GL_TEXTURE_2D, 3, texture);
    CHECK(glGetError() == GL_NO_ERROR);
    constexpr char fragment[] = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;
layout(location=0) out vec4 color;
void main() {
    uint i = uint(gl_FragCoord.x);
    float lod = float(i & 1u);
    float stepSize = lod == 0.0 ? 0.5 : 1.0;
    color = i < 2u ? textureLodNGE(3u, vec2(0.5), lod)
                   : textureGradNGE(3u, vec2(0.5), vec2(stepSize, 0), vec2(0, stepSize));
})";
    GLuint draw = Link({Compile(GL_VERTEX_SHADER, kVertex), Compile(GL_FRAGMENT_SHADER, fragment)});
    glUseProgram(draw);
    Draw(kRed, kBlue, kRed, kBlue);
    glUseProgram(0);
    glDeleteProgram(draw);
    glDeleteTextures(1, &texture);
    std::puts("NGE_BINDLESS_MIP_PASS");
}

void ManyTextures(PFNGLBINDTEXTURESLOTNGEPROC bind)
{
    // Exceed the GLES sampler budget with distinct, simultaneously live texture objects.
    std::array<GLuint, 256> textures;
    for (GLuint i = 0; i < textures.size(); ++i)
    {
        textures[i] = Texture(GL_TEXTURE_2D, {GLubyte(i), 0, 0, 255}, 1);
        bind(GL_TEXTURE_2D, i + 1, textures[i]);
    }
    GLuint result;
    glGenBuffers(1, &result);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, result);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(textures), nullptr, GL_DYNAMIC_READ);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, result);
    constexpr char source[] = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;
layout(local_size_x=64) in;
layout(std430,binding=1) writeonly buffer Result { uint result[256]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    uint slot = (i * 197u) & 255u;
    result[i] = packUnorm4x8(textureLodNGE(slot + 1u, vec2(0.5), 0.));
})";
    const GLuint program    = Link({Compile(GL_COMPUTE_SHADER, source)});
    glUseProgram(program);
    glDispatchCompute(4, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    CHECK(glGetError() == GL_NO_ERROR);
    auto *pixels = static_cast<GLuint *>(
        glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(textures), GL_MAP_READ_BIT));
    CHECK(pixels);
    for (GLuint i = 0; i < textures.size(); ++i)
    {
        CHECK(pixels[i] == (0xff000000u | ((i * 197u) & 255u)));
    }
    CHECK(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER));
    glUseProgram(0);
    glDeleteProgram(program);
    glDeleteBuffers(1, &result);

    constexpr char fragment[] = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;
layout(location=0) out vec4 color;
void main() {
    uint i = uint(gl_FragCoord.x);
    uint slot = (i * 197u) & 255u;
    color = textureLodNGE(slot + 1u, vec2(0.5), 0.);
})";
    const GLuint draw =
        Link({Compile(GL_VERTEX_SHADER, kVertex), Compile(GL_FRAGMENT_SHADER, fragment)});
    glUseProgram(draw);
    glViewport(0, 0, 256, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::array<Color, 256> colors;
    glReadPixels(0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, colors.data());
    CHECK(glGetError() == GL_NO_ERROR);
    for (GLuint i = 0; i < colors.size(); ++i)
    {
        const Color expected = {GLubyte((i * 197u) & 255u), 0, 0, 255};
        CHECK(colors[i] == expected);
    }
    glUseProgram(0);
    glDeleteProgram(draw);
    glViewport(0, 0, 4, 1);
    std::puts("NGE_BINDLESS_256_FRAGMENT_PASS");
    glDeleteTextures(textures.size(), textures.data());
    CHECK(glGetError() == GL_NO_ERROR);
    std::puts("NGE_BINDLESS_256_PASS");
}

void RayMaterial()
{
    if (!Extension("GL_NGE_ray_query"))
    {
        std::puts("Ray query unavailable, skipping the combined case");
        return;
    }
    const GLfloat vertices[] = {-1, -1, 2, 1, -1, 2, 0, 1, 2};
    const GLfloat identity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    GLuint vbo;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    GLuint structures[2];
    glGenAccelerationStructures(2, structures);
    glBuildTriangleAccelerationStructure(structures[0], vbo, 0, 12, 3, 0, 0, 0, 0,
                                         GL_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
    glSetAccelerationStructureInstance(structures[1], 0, structures[0], identity, 1, 255, 0);
    glBuildTopLevelAccelerationStructure(structures[1], 1,
                                         GL_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
    glBindAccelerationStructure(0, structures[1]);
    CHECK(glGetError() == GL_NO_ERROR);
    constexpr char fragment[] = R"(#version 310 es
#extension GL_NGE_bindless_texture : require
#extension GL_NGE_ray_query : require
precision highp float;
precision highp int;
layout(binding=0) uniform accelerationStructureEXT scene;
layout(std430,binding=0) readonly buffer Materials { uint ids[4]; };
layout(location=0) out vec4 color;
void main() {
    rayQueryEXT q;
    vec3 origin = vec3(gl_FragCoord.x < 2.0 ? 0.0 : 4.0, 0, 0);
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, 255u, origin, 0., vec3(0,0,1), 10.);
    while (rayQueryProceedEXT(q)) { rayQueryConfirmIntersectionEXT(q); }
    int material = 0;
    vec2 uv = vec2(0.5);
    if (rayQueryGetIntersectionTypeEXT(q,true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
        material = rayQueryGetIntersectionInstanceCustomIndexEXT(q,true);
        uv = rayQueryGetIntersectionBarycentricsEXT(q,true);
    }
    color = textureLodNGE(ids[material], uv, 0.0);
})";
    const GLuint program =
        Link({Compile(GL_VERTEX_SHADER, kVertex), Compile(GL_FRAGMENT_SHADER, fragment)});
    glUseProgram(program);
    Draw(kGreen, kGreen, kRed, kRed);
    glUseProgram(0);
    glDeleteProgram(program);
    glBindAccelerationStructure(0, 0);
    glDeleteAccelerationStructures(2, structures);
    glDeleteBuffers(1, &vbo);
    CHECK(glGetError() == GL_NO_ERROR);
    std::puts("NGE_RAY_MATERIAL_PASS");
}

void Binary(GLuint program)
{
    GLint length = 0;
    glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
    if (!length)
    {
        return;
    }
    std::vector<unsigned char> data(length);
    GLenum format;
    glGetProgramBinary(program, length, nullptr, &format, data.data());
    CHECK(glGetError() == GL_NO_ERROR);
    GLuint cached = glCreateProgram();
    glProgramBinary(cached, format, data.data(), length);
    GLint ok;
    glGetProgramiv(cached, GL_LINK_STATUS, &ok);
    CHECK(ok && glGetError() == GL_NO_ERROR);
    glUseProgram(cached);
    Draw(kRed, kGreen, kBlue, kRed);
    glDeleteProgram(cached);
    std::puts("NGE_BINDLESS_BINARY_PASS");
}
}  // namespace

int main(int argc, char **argv)
{
    std::setbuf(stdout, nullptr);
    const EGLint backend        = argc > 1 && !std::strcmp(argv[1], "metal")
                                      ? EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE
                                      : EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE;
    const EGLint displayAttrs[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, backend, EGL_NONE};
    auto getDisplay             = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    CHECK(getDisplay);
    EGLDisplay display = getDisplay(EGL_PLATFORM_ANGLE_ANGLE, nullptr, displayAttrs);
    CHECK(display && eglInitialize(display, nullptr, nullptr));
    EGLConfig config;
    EGLint count;
    const EGLint configAttrs[] = {EGL_RENDERABLE_TYPE,
                                  EGL_OPENGL_ES3_BIT_KHR,
                                  EGL_SURFACE_TYPE,
                                  EGL_PBUFFER_BIT,
                                  EGL_RED_SIZE,
                                  8,
                                  EGL_GREEN_SIZE,
                                  8,
                                  EGL_BLUE_SIZE,
                                  8,
                                  EGL_ALPHA_SIZE,
                                  8,
                                  EGL_NONE};
    CHECK(eglChooseConfig(display, configAttrs, &config, 1, &count) && count);
    const EGLint surfaceAttrs[] = {EGL_WIDTH, 256, EGL_HEIGHT, 1, EGL_NONE};
    EGLSurface surface          = eglCreatePbufferSurface(display, config, surfaceAttrs);
    CHECK(surface);
    auto bind =
        reinterpret_cast<PFNGLBINDTEXTURESLOTNGEPROC>(eglGetProcAddress("glBindTextureSlotNGE"));
    CHECK(bind);
    for (int minor : {0, 1})
    {
        const EGLint contextAttrs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR,
                                       3,
                                       EGL_CONTEXT_MINOR_VERSION_KHR,
                                       minor,
                                       EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE,
                                       EGL_FALSE,
                                       EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
        CHECK(context && eglMakeCurrent(display, surface, surface, context));
        std::printf("%s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        if (!minor)
        {
            CHECK(!Extension("GL_NGE_bindless_texture"));
            GLint limit = 0;
            glGetIntegerv(GL_MAX_TEXTURE_2D_SLOTS_NGE, &limit);
            CHECK(glGetError() == GL_INVALID_ENUM);
            bind(GL_TEXTURE_2D, 0, 0);
            CHECK(glGetError() == GL_INVALID_OPERATION);
            glDeleteShader(Compile(
                GL_FRAGMENT_SHADER,
                "#version 300 es\n#extension GL_NGE_bindless_texture : require\nvoid main(){}",
                false));
            CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
            CHECK(eglDestroyContext(display, context));
            continue;
        }
        CHECK(Extension("GL_NGE_bindless_texture"));
        glDeleteShader(Compile(GL_FRAGMENT_SHADER,
                               "#version 310 es\nprecision highp float; out vec4 c; void "
                               "main(){c=textureLodNGE(0u,vec2(0),0.);}",
                               false));
        glDeleteShader(Compile(GL_VERTEX_SHADER,
                               "#version 310 es\n#extension GL_NGE_bindless_texture : "
                               "require\nvoid main(){gl_Position=textureLodNGE(0u,vec2(0),0.);}",
                               false));
        GLint slots, cubes;
        glGetIntegerv(GL_MAX_TEXTURE_2D_SLOTS_NGE, &slots);
        glGetIntegerv(GL_MAX_TEXTURE_CUBE_SLOTS_NGE, &cubes);
        CHECK(slots > 256 && cubes > 1);
        std::printf("slots %d / %d\n", slots, cubes);
        GLuint red   = Texture(GL_TEXTURE_2D, kRed, 2);
        GLuint green = Texture(GL_TEXTURE_2D, kGreen, 7);
        GLuint blue  = Texture(GL_TEXTURE_CUBE_MAP, kBlue, 4);
        bind(GL_TEXTURE_3D, 0, red);
        CHECK(glGetError() == GL_INVALID_ENUM);
        GLuint invalid[2];
        glGenTextures(2, invalid);
        glBindTexture(GL_TEXTURE_2D, invalid[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, kRed.data());
        glBindTexture(GL_TEXTURE_2D, invalid[1]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8UI, 1, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        CHECK(glGetError() == GL_NO_ERROR);
        for (auto texture : invalid)
        {
            bind(GL_TEXTURE_2D, 0, texture);
            CHECK(glGetError() == GL_INVALID_OPERATION);
        }
        glDeleteTextures(2, invalid);
        bind(GL_TEXTURE_2D, slots, red);
        CHECK(glGetError() == GL_INVALID_VALUE);
        bind(GL_TEXTURE_CUBE_MAP, 0, red);
        CHECK(glGetError() == GL_INVALID_OPERATION);
        bind(GL_TEXTURE_2D, 0, red);
        bind(GL_TEXTURE_2D, slots - 1, green);
        bind(GL_TEXTURE_CUBE_MAP, cubes - 1, blue);
        glBindTexture(GL_TEXTURE_2D, red);
        const GLuint ids[] = {0, GLuint(slots - 1), GLuint(cubes - 1), 0xffffffffu};
        GLuint buffers[2];
        glGenBuffers(2, buffers);
        for (GLuint i = 0; i < 2; ++i)
        {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
            glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(ids), i ? nullptr : ids, GL_DYNAMIC_DRAW);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
        }
        CHECK(glGetError() == GL_NO_ERROR);
        GLuint draw =
            Link({Compile(GL_VERTEX_SHADER, kVertex), Compile(GL_FRAGMENT_SHADER, kFragment)});
        glUseProgram(draw);
        glViewport(0, 0, 4, 1);
        Draw(kRed, kGreen, kBlue, kRed);
        bind(GL_TEXTURE_2D, 0, green);
        Draw(kGreen, kGreen, kBlue, kRed);
        bind(GL_TEXTURE_2D, 0, red);
        GLuint cs = Link({Compile(GL_COMPUTE_SHADER, kCompute)});
        glUseProgram(cs);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        CHECK(glGetError() == GL_NO_ERROR);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[1]);
        auto *result = static_cast<GLuint *>(
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(ids), GL_MAP_READ_BIT));
        CHECK(result);
        std::printf("compute %08x %08x %08x %08x\n", result[0], result[1], result[2], result[3]);
        CHECK(result[0] == 0xff0000ffu && result[1] == 0xff00ff00u && result[2] == 0xffff0000u &&
              result[3] == 0);
        CHECK(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER));
        Binary(draw);
        RayMaterial();
        glUseProgram(draw);
        // A table entry tracks texture mutations without re-registration.
        glBindTexture(GL_TEXTURE_2D, green);
        std::array<Color, 49> replacement;
        replacement.fill(kBlue);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 7, 7, GL_RGBA, GL_UNSIGNED_BYTE,
                        replacement.data());
        glBindTexture(GL_TEXTURE_2D, red);
        Draw(kRed, kBlue, kBlue, kRed);
        glDeleteTextures(1, &green);
        Draw(kRed, kBlack, kBlue, kRed);
        bind(GL_TEXTURE_CUBE_MAP, cubes - 1, 0);
        Draw(kRed, kBlack, kBlack, kRed);
        MipSelection(bind);
        ManyTextures(bind);
        glDeleteProgram(cs);
        glDeleteProgram(draw);
        glDeleteTextures(1, &red);
        glDeleteTextures(1, &blue);
        glDeleteBuffers(2, buffers);
        CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
        CHECK(eglDestroyContext(display, context));
    }
    CHECK(eglDestroySurface(display, surface) && eglTerminate(display));
    std::puts("NGE_BINDLESS_TEXTURE_PASS");
}
