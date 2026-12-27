// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
// Standalone Android pbuffer test, independent of headset/runtime availability.
#include "../../native/src/QuestEffects.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

constexpr int W = 17, H = 15;
using Pixel = std::array<float, 4>;
void check(bool condition, const char *what) {
    if (!condition || glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "Failed: %s\n", what);
        exit(1);
    }
}
GLuint texture(Pixel color, bool noisy = false) {
    GLuint name;
    glGenTextures(1, &name);
    glBindTexture(GL_TEXTURE_2D_ARRAY, name);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA16F, W, H, 2);
    std::vector<Pixel> data(W * H * 2, color);
    if (noisy) {
        for (int i = W * H; i < W * H * 2; ++i) data[i][0] += .5f;
        for (int eye = 0; eye < 2; ++eye) {
            Pixel &center = data[eye * W * H + W * 7 + 8];
            center[0] += .4f;
            center[3] = .1f;
        }
    }
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, W, H, 2, GL_RGBA, GL_FLOAT, data.data());
    check(name, "upload array");
    return name;
}
Pixel read(GLuint name, int eye, int x = 8) {
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, name, 0, eye);
    check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "readback attachment");
    Pixel value;
    glReadPixels(x, 7, 1, 1, GL_RGBA, GL_FLOAT, value.data());
    glDeleteFramebuffers(1, &fbo);
    for (auto v : value) check(std::isfinite(v), "finite channels");
    return value;
}
int main() {
    auto display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    check(eglInitialize(display, nullptr, nullptr), "display");
    EGLConfig cfg;
    EGLint count;
    const EGLint attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    const EGLint opts[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    check(eglChooseConfig(display, attr, &cfg, 1, &count) && count, "config");
    auto ctx = eglCreateContext(display, cfg, EGL_NO_CONTEXT, opts);
    auto surface = eglCreatePbufferSurface(display, cfg, size);
    check(eglMakeCurrent(display, surface, surface, ctx), "current");
    printf("%s %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    {
        Stereo view(W, H, 16, 4);
        GLuint signal = texture({.15f, .2f, .1f, .8f}, true), depth = texture({.7f});
        GLuint normal = texture({.5f,.5f}), guide = texture({0,0,1,.35f}), motion = texture({});
        float matrices[96] = {};
        for (int i = 0; i < 6; ++i) for (int j = 0; j < 4; ++j) matrices[16*i + 5*j] = 1.f;
        matrices[16 + 8] = .15f;
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D_ARRAY, guide);
        for (int i = 0; i < 3; ++i) {
            bool reset = i != 1;
            auto gi = view.indirect(signal, depth, normal, motion, reset, 1, .5f, 16, true);
            check(gi, "GI and AO");
            auto spec = view.reflections(signal, depth, guide, motion, matrices, reset, 1, .5f);
            check(spec, "DNSR");
            GLint active, bound;
            glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
            glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &bound);
            check(active == GL_TEXTURE3 && bound == guide, "GL state");
            for (int eye = 0; eye < 2; ++eye) {
                float base = .15f + eye * .5f;
                Pixel p = read(gi, eye), s = read(spec, eye, 1);
                float age = read(view.textures[Surface], eye)[3];
                printf("frame %d eye %d GI %.3f AO %.3f age %.1f spec %.3f\n", i, eye, p[0], p[3], age, s[0]);
                check(p[0] > base && p[0] < base + .39f && p[3] > .101f && p[3] < .801f, "impulse");
                check(age == (reset ? 1 : 2) && std::abs(s[0] - base) < .035f, "stereo histories");
            }
        }
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display, surface);
    eglDestroyContext(display, ctx);
    eglTerminate(display);
    puts("PASS");
}
