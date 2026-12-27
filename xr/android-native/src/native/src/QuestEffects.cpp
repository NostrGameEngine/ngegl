// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <android/log.h>
#include <jni.h>
#include <algorithm>
#include <array>
#include <string>
#include "libGLESv2/effects/ReflectionKernels.h"

namespace {
#include "QuestKernels.inc"

GLuint compile(std::string source) {
    for (std::string type : {"sampler2D", "image2D"}) {
        size_t pos = 0;
        while ((pos = source.find(type, pos)) != std::string::npos) {
            pos += type.size();
            source.insert(pos, "Array");
            pos += 5;
        }
    }
    const std::string matrices = "uniform mat4 invProjection, invView, previousVP;";
    auto index = source.find(matrices);
    if (index != std::string::npos) {
        source.replace(index, matrices.size(), R"(
uniform mat4 projections[2], views[2], previous[2];
#define invProjection projections[eyeIndex]
#define invView views[eyeIndex]
#define previousVP previous[eyeIndex]
)");
    }
    source.insert(source.find('\n') + 1, R"(
#define eyeIndex int(gl_GlobalInvocationID.z)
#define texelFetch(tex,p,lod) texelFetch(tex,ivec3(p,eyeIndex),lod)
#define textureLod(tex,p,lod) textureLod(tex,vec3(p,float(eyeIndex)),lod)
#define textureSize(tex,lod) textureSize(tex,lod).xy
#define imageSize(tex) imageSize(tex).xy
#define imageLoad(tex,p) imageLoad(tex,ivec3(p,eyeIndex))
#define imageStore(tex,p,v) imageStore(tex,ivec3(p,eyeIndex),v)
)");
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    GLuint program = 0;
    char log[2048] = {};
    if (ok) {
        program = glCreateProgram();
        glAttachShader(program, shader);
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            glDeleteProgram(program);
            program = 0;
        }
    } else glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    glDeleteShader(shader);
    if (!ok) __android_log_print(ANDROID_LOG_WARN, "NGE", "Stereo compute unavailable: %s", log);
    return program;
}

// Restore the bindings so the caller can keep using its cached GL state.
struct Bindings {
    GLint program, active, textures[14], samplers[14], images[4][6];
    int units, outputs;
    Bindings(int reads, int writes) : units(reads), outputs(writes) {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        for (int i = 0; i < units; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &textures[i]);
            glGetIntegerv(GL_SAMPLER_BINDING, &samplers[i]);
        }
        const GLenum fields[] = {GL_IMAGE_BINDING_NAME, GL_IMAGE_BINDING_LEVEL, GL_IMAGE_BINDING_LAYERED,
                                  GL_IMAGE_BINDING_LAYER, GL_IMAGE_BINDING_ACCESS, GL_IMAGE_BINDING_FORMAT};
        for (int i = 0; i < outputs; ++i)
            for (int j = 0; j < 6; ++j) glGetIntegeri_v(fields[j], i, &images[i][j]);
    }
    ~Bindings() {
        for (int i = 0; i < outputs; ++i) {
            auto &b = images[i];
            if (b[0]) glBindImageTexture(i, b[0], b[1], b[2], b[3], b[4], b[5]);
            else glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
        }
        for (int i = 0; i < units; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D_ARRAY, textures[i]);
            glBindSampler(i, samplers[i]);
        }
        glActiveTexture(active);
        glUseProgram(program);
    }
};

enum Slot { History, Guide, OldDepth, OldCount, Projected, Average, Variance, Count, Filtered, Result,
            GI, NextGI, Surface, NextSurface, Slots };

struct Stereo {
    EGLContext owner = eglGetCurrentContext();
    int width, height;
    GLuint programs[4] = {}, textures[Slots] = {}, samplers[2] = {};
    bool canReflect, canFilter, firstReflection = true, firstDiffuse = true;

    Stereo(int w, int h, int units, int images) : width(w), height(h),
        canReflect(units >= 14 && images >= 4), canFilter(units >= 6 && images >= 2) {
        glGenSamplers(2, samplers);
        for (int i = 0; i < 2; ++i) {
            glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
    ~Stereo() {
        if (owner != eglGetCurrentContext()) return;
        for (GLuint p : programs) if (p) glDeleteProgram(p);
        glDeleteTextures(Slots, textures);
        glDeleteSamplers(2, samplers);
    }
    bool allocate(int begin, int end) {
        glGenTextures(end - begin, textures + begin);
        for (int i = begin; i < end; ++i) {
            bool scalar = i == OldDepth || i == OldCount || i == Variance || i == Count;
            glBindTexture(GL_TEXTURE_2D_ARRAY, textures[i]);
            glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, scalar ? GL_R32F : GL_RGBA16F,
                           i == Average ? (width + 7) / 8 : width, i == Average ? (height + 7) / 8 : height, 2);
            if (glGetError() != GL_NO_ERROR) {
                glDeleteTextures(end - begin, textures + begin);
                std::fill(textures + begin, textures + end, 0);
                __android_log_print(ANDROID_LOG_WARN, "NGE", "Stereo allocation failed, using fragment denoise");
                return false;
            }
        }
        return true;
    }
    void input(int slot, GLuint name, bool linear = false) {
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D_ARRAY, name);
        glBindSampler(slot, samplers[linear]);
    }
    void output(int slot, Slot name, GLenum format = GL_RGBA16F) {
        glBindImageTexture(slot, textures[name], 0, GL_TRUE, 0, GL_WRITE_ONLY, format);
    }
    void dispatch() {
        glDispatchCompute((width + 7) / 8, (height + 7) / 8, 2);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    }
    GLuint indirect(GLuint signal, GLuint depth, GLuint normal, GLuint material,
                    bool reset, float strength, float smoothing, int frames, bool stochastic) {
        if (!canFilter || owner != eglGetCurrentContext()) return 0;
        Bindings state(6, 2);
        GLuint &p = programs[3];
        if (!p) {
            p = compile(diffuse);
            if (!p || !allocate(GI, Slots)) { canFilter = false; return 0; }
        }
        glUseProgram(p);
        glUniform1i(glGetUniformLocation(p, "resetHistory"), reset || firstDiffuse);
        glUniform1f(glGetUniformLocation(p, "historyFrames"), frames);
        glUniform1f(glGetUniformLocation(p, "spatialWeight"), 2.f * smoothing);
        glUniform1f(glGetUniformLocation(p, "strength"), strength);
        glUniform1i(glGetUniformLocation(p, "stochastic"), stochastic);
        input(0, signal); input(1, depth); input(2, normal); input(3, material);
        input(4, textures[GI]); input(5, textures[Surface]);
        output(0, NextGI); output(1, NextSurface);
        dispatch();
        if (glGetError() != GL_NO_ERROR) { canFilter = false; return 0; }
        std::swap(textures[GI], textures[NextGI]);
        std::swap(textures[Surface], textures[NextSurface]);
        firstDiffuse = false;
        return textures[GI];
    }
    GLuint reflections(GLuint signal, GLuint depth, GLuint normal, GLuint motion,
                       const float *matrices, bool reset, float strength, float smoothing) {
        if (!canReflect || owner != eglGetCurrentContext()) return 0;
        Bindings state(14, 4);
        if (!programs[0]) {
            for (int i = 0; i < 3; ++i) {
                programs[i] = compile(ReflectionKernel(i));
                if (!programs[i]) { canReflect = false; return 0; }
            }
            if (!allocate(History, GI)) { canReflect = false; return 0; }
        }
        // DNSR only reads mip zero. The array depth attachment already contains it.
        input(0, signal); input(1, depth); input(2, normal); input(3, motion); input(4, motion);
        input(5, textures[History], true); input(6, textures[Guide], true);
        input(7, textures[OldDepth]); input(8, textures[OldCount]);
        output(0, Projected); output(1, Average); output(2, Variance, GL_R32F); output(3, Count, GL_R32F);
        GLuint p = programs[0];
        glUseProgram(p);
        glUniform2i(glGetUniformLocation(p, "extent"), width, height);
        glUniform1i(glGetUniformLocation(p, "resetHistory"), reset || firstReflection);
        glUniformMatrix4fv(glGetUniformLocation(p, "projections[0]"), 2, GL_FALSE, matrices);
        glUniformMatrix4fv(glGetUniformLocation(p, "views[0]"), 2, GL_FALSE, matrices + 32);
        glUniformMatrix4fv(glGetUniformLocation(p, "previous[0]"), 2, GL_FALSE, matrices + 64);
        dispatch();

        p = programs[1];
        glUseProgram(p);
        glUniform2i(glGetUniformLocation(p, "extent"), width, height);
        glUniformMatrix4fv(glGetUniformLocation(p, "projections[0]"), 2, GL_FALSE, matrices);
        glUniform1f(glGetUniformLocation(p, "spatialWeight"), 2.f * smoothing);
        input(9, textures[Average], true); input(10, textures[Variance]);
        output(0, Filtered); output(1, OldCount, GL_R32F);
        dispatch();

        p = programs[2];
        glUseProgram(p);
        glUniform2i(glGetUniformLocation(p, "extent"), width, height);
        glUniform1i(glGetUniformLocation(p, "resetHistory"), reset || firstReflection);
        glUniform1i(glGetUniformLocation(p, "merged"), true);
        glUniform1f(glGetUniformLocation(p, "strength"), strength);
        input(0, textures[Filtered]); input(10, textures[OldCount]); input(11, textures[Count]);
        input(12, textures[Projected]); input(13, signal);
        output(0, Result); output(1, History); output(2, Guide); output(3, OldDepth, GL_R32F);
        dispatch();
        if (glGetError() != GL_NO_ERROR) { canReflect = false; return 0; }
        std::swap(textures[OldCount], textures[Count]);
        firstReflection = false;
        return textures[Result];
    }
};

using BindSlot = void (*)(GLenum, GLuint, GLuint);
} // namespace

#define QUEST(name) Java_com_onemillionworlds_tamarin_openxrbindings_thickc_QuestEffects_##name
extern "C" JNIEXPORT jboolean JNICALL QUEST(hasTextureSlots)(JNIEnv *, jclass) {
    return eglGetProcAddress("glBindTextureSlotNGE") != nullptr;
}
extern "C" JNIEXPORT void JNICALL QUEST(bindTextureSlot)(JNIEnv *, jclass, jint target, jint slot, jint texture) {
    auto bind = reinterpret_cast<BindSlot>(eglGetProcAddress("glBindTextureSlotNGE"));
    if (bind) bind(target, slot, texture);
}
extern "C" JNIEXPORT jlong JNICALL QUEST(create)(JNIEnv *, jclass, jint width, jint height) {
    GLint units = 0, images = 0, size = 0;
    glGetIntegerv(GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS, &units);
    glGetIntegerv(GL_MAX_COMPUTE_IMAGE_UNIFORMS, &images);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
    if (width <= 0 || height <= 0 || width > size || height > size || units < 6 || images < 2) return 0;
    return reinterpret_cast<jlong>(new Stereo(width, height, units, images));
}
extern "C" JNIEXPORT jboolean JNICALL QUEST(supportsReflections)(JNIEnv *, jclass, jlong view) {
    return view && reinterpret_cast<Stereo *>(view)->canReflect;
}
extern "C" JNIEXPORT jint JNICALL QUEST(reflections)(JNIEnv *env, jclass, jlong view, jint signal,
        jint depth, jint normal, jint motion, jobject matrices, jboolean reset, jfloat strength, jfloat smoothing) {
    if (!view || !matrices || env->GetDirectBufferCapacity(matrices) < 96) return 0;
    auto data = static_cast<const float *>(env->GetDirectBufferAddress(matrices));
    if (!data) return 0;
    return reinterpret_cast<Stereo *>(view)->reflections(signal, depth, normal, motion, data, reset, strength, smoothing);
}
extern "C" JNIEXPORT jint JNICALL QUEST(indirect)(JNIEnv *, jclass, jlong view, jint signal, jint depth,
        jint normal, jint material, jboolean reset, jfloat strength, jfloat smoothing, jint frames, jboolean stochastic) {
    return view ? reinterpret_cast<Stereo *>(view)->indirect(signal, depth, normal, material,
                                                             reset, strength, smoothing, frames, stochastic) : 0;
}
extern "C" JNIEXPORT void JNICALL QUEST(destroy)(JNIEnv *, jclass, jlong view) {
    delete reinterpret_cast<Stereo *>(view);
}
