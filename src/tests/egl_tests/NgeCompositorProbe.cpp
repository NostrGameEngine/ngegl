//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

// Standalone probe, linked against the ANGLE EGL and GLES libraries.

#include "../../libGLESv2/composer/AdaptiveResolution.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

#if defined(NGE_COMPOSITOR_X11)
#    include <X11/Xlib.h>
#    include <X11/Xutil.h>
#endif

namespace
{

void Check(bool ok, const char *expression)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s failed (EGL 0x%x, GL 0x%x)\n", expression, eglGetError(),
                     glGetError());
        std::exit(1);
    }
}
#define CHECK(Expression) Check((Expression), #Expression)

template <typename Function>
Function Load(const char *name)
{
    auto proc = reinterpret_cast<Function>(eglGetProcAddress(name));
    Check(proc != nullptr, name);
    return proc;
}

void Paint(GLuint framebuffer,
           const EGLCompositorLayerImageNGE &image,
           GLfloat r,
           GLfloat g,
           GLfloat b,
           GLfloat a,
           GLfloat z)
{
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           static_cast<GLuint>(image.colorTexture), 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                           static_cast<GLuint>(image.depthTexture), 0);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(r, g, b, a);
    glClearDepthf(z);
    glClear(GL_COLOR_BUFFER_BIT | (image.depthTexture ? GL_DEPTH_BUFFER_BIT : 0));
}

void Pixel(int x, int y, int r, int g, int b)
{
    GLubyte pixel[4] = {};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    CHECK(glGetError() == GL_NO_ERROR);
    if (std::abs(static_cast<int>(pixel[0]) - r) > 2 ||
        std::abs(static_cast<int>(pixel[1]) - g) > 2 ||
        std::abs(static_cast<int>(pixel[2]) - b) > 2)
    {
        std::fprintf(stderr, "Pixel (%d, %d) was (%u, %u, %u), expected (%d, %d, %d)\n", x, y,
                     pixel[0], pixel[1], pixel[2], r, g, b);
        std::exit(1);
    }
}

void ClearMotion(const EGLCompositorLayerImageNGE &image)
{
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D,
                           static_cast<GLuint>(image.motionTexture), 0);
    const GLenum outputs[]   = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    const GLfloat noMotion[] = {0, 0, 0, 0};
    glDrawBuffers(2, outputs);
    glClearBufferfv(GL_COLOR, 1, noMotion);
    glDrawBuffers(1, outputs);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
}

// Render a stationary vertical and horizontal edge with known subpixel sample positions.
// Integrating each edge profile measures its position continuously in output pixels.
void TestTemporalStability(EGLDisplay display, EGLCompositorNGE composer, GLuint framebuffer, int inputSize)
{
    auto begin = Load<PFNEGLBEGINCOMPOSITORFRAMENGEPROC>("eglBeginCompositorFrameNGE");
    auto acquire = Load<PFNEGLACQUIRECOMPOSITORLAYERNGEPROC>("eglAcquireCompositorLayerNGE");
    auto release = Load<PFNEGLRELEASECOMPOSITORLAYERNGEPROC>("eglReleaseCompositorLayerNGE");
    auto end = Load<PFNEGLENDCOMPOSITORFRAMENGEPROC>("eglEndCompositorFrameNGE");
    auto query = Load<PFNEGLQUERYCOMPOSITORNGEPROC>("eglQueryCompositorNGE");
    constexpr int size = 256;
    const float phases[] = {-.375f, .375f, -.125f, .125f};
    std::vector<GLubyte> input(inputSize * inputSize * 4), output(size * size * 4);
    EGLCompositorTemporalNGE temporal{0, 0, 1, 1, 1, 16.67f, .1f, 1000, 1, 0};
    EGLCompositorLayerNGE layer{};
    layer.layer = 1;
    layer.width = layer.height = 1;
    layer.filter = EGL_COMPOSITOR_FILTER_QUALITY_NGE;
    layer.blend = EGL_COMPOSITOR_BLEND_OPAQUE_NGE;
    layer.temporal = &temporal;

    for (bool resetEachFrame : {true, false})
    {
        float low[2] = {1000, 1000}, high[2] = {-1000, -1000};
        for (int i = 0; i < 24; ++i)
        {
            float xOffset = phases[i % 4], yOffset = phases[(i + i / 2) % 4];
            for (int y = 0; y < inputSize; ++y)
            {
                for (int x = 0; x < inputSize; ++x)
                {
                    int pixel = 4 * (y * inputSize + x);
                    auto edge = [inputSize](float position) {
                        return static_cast<GLubyte>(255 * std::clamp(.5f + .2f * (position - inputSize * .5f), 0.f, 1.f));
                    };
                    input[pixel] = edge(x + .5f + xOffset);
                    input[pixel + 1] = edge(y + .5f + yOffset);
                    input[pixel + 3] = 255;
                }
            }

            CHECK(begin(display, composer));
            EGLCompositorLayerImageNGE scene{};
            CHECK(acquire(display, composer, layer.layer, inputSize, inputSize,
                          EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE, &scene));
            Paint(framebuffer, scene, 0, 0, 0, 1, .8f);
            ClearMotion(scene);
            glBindTexture(GL_TEXTURE_2D, scene.colorTexture);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, inputSize, inputSize, GL_RGBA, GL_UNSIGNED_BYTE, input.data());
            temporal.jitterX = xOffset;
            temporal.jitterY = -yOffset;  // Public ABI uses top-left sample coordinates.
            temporal.flags = resetEachFrame || i == 0 ? EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE : 0;
            CHECK(release(display, composer, layer.layer));
            CHECK(end(display, composer, &layer, 1));
            EGLint used = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used) && used == 1);
            if (i < 12) continue;
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, output.data());
            for (int axis = 0; axis < 2; ++axis)
            {
                auto sample = [&](int pos) {
                    int pixel = axis == 0 ? size / 2 * size + pos : pos * size + size / 2;
                    return output[4 * pixel + axis];
                };
                CHECK(sample(105) < 10 && sample(150) > 245);
                float sum = 0;
                for (int j = 106; j < 150; ++j) sum += sample(j) / 255.f;
                low[axis] = std::min(low[axis], sum);
                high[axis] = std::max(high[axis], sum);
            }
        }
        std::printf("NGE_STATIONARY_EDGE input=%d reset=%d excursionPixels=%.3f %.3f\n", inputSize,
                    resetEachFrame, high[0] - low[0], high[1] - low[1]);
        CHECK(high[0] - low[0] < .5f && high[1] - low[1] < .5f);
    }
}

void FloatPixel(float r, float g, float b, GLint x = 16, GLint y = 16)
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLfloat pixel[4] = {};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    CHECK(glGetError() == GL_NO_ERROR);
    if (!(std::abs(pixel[0] - r) <= 0.04f && std::abs(pixel[1] - g) <= 0.04f &&
          std::abs(pixel[2] - b) <= 0.04f))
    {
        std::fprintf(stderr, "HDR pixel was (%g, %g, %g), expected (%g, %g, %g)\n", pixel[0],
                     pixel[1], pixel[2], r, g, b);
        std::exit(1);
    }
}

void TestHdr(bool metal)
{
    const EGLint metalAttribs[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE,
                                  EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE, EGL_NONE};
    const EGLint vulkanAttribs[] = {
        EGL_PLATFORM_ANGLE_TYPE_ANGLE,
        EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE,
#if defined(__linux__)
        EGL_PLATFORM_ANGLE_NATIVE_PLATFORM_TYPE_ANGLE,
        EGL_PLATFORM_SURFACELESS_MESA,
#endif
        EGL_NONE,
    };
    auto platform = Load<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
    EGLDisplay display = platform(EGL_PLATFORM_ANGLE_ANGLE, nullptr,
                                  metal ? metalAttribs : vulkanAttribs);
    CHECK(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr));
    if (!std::strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_EXT_gl_colorspace_scrgb_linear"))
    {
        CHECK(!std::getenv("NGE_REQUIRE_HDR"));
        CHECK(eglTerminate(display));
        return;
    }

    const EGLint configAttribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                   EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                                   EGL_COLOR_COMPONENT_TYPE_EXT, EGL_COLOR_COMPONENT_TYPE_FLOAT_EXT,
                                   EGL_RED_SIZE, 16, EGL_GREEN_SIZE, 16, EGL_BLUE_SIZE, 16,
                                   EGL_ALPHA_SIZE, 16, EGL_DEPTH_SIZE, 24, EGL_SAMPLES, 0, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint configCount = 0;
    CHECK(eglChooseConfig(display, configAttribs, &config, 1, &configCount) && configCount == 1);
    const EGLint surfaceAttribs[] = {EGL_WIDTH, 256, EGL_HEIGHT, 256, EGL_GL_COLORSPACE,
                                    EGL_GL_COLORSPACE_SCRGB_LINEAR_EXT, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surfaceAttribs);
    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext owner = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs);
    CHECK(surface != EGL_NO_SURFACE && owner != EGL_NO_CONTEXT);
    CHECK(eglMakeCurrent(display, surface, surface, owner));

    auto create  = Load<PFNEGLCREATECOMPOSITORNGEPROC>("eglCreateCompositorNGE");
    auto destroy = Load<PFNEGLDESTROYCOMPOSITORNGEPROC>("eglDestroyCompositorNGE");
    auto begin   = Load<PFNEGLBEGINCOMPOSITORFRAMENGEPROC>("eglBeginCompositorFrameNGE");
    auto acquire = Load<PFNEGLACQUIRECOMPOSITORLAYERNGEPROC>("eglAcquireCompositorLayerNGE");
    auto release = Load<PFNEGLRELEASECOMPOSITORLAYERNGEPROC>("eglReleaseCompositorLayerNGE");
    auto end     = Load<PFNEGLENDCOMPOSITORFRAMENGEPROC>("eglEndCompositorFrameNGE");
    auto query   = Load<PFNEGLQUERYCOMPOSITORNGEPROC>("eglQueryCompositorNGE");
    auto setHdr  = Load<PFNEGLSETCOMPOSITORHDROUTPUTNGEPROC>("eglSetCompositorHdrOutputNGE");
    EGLCompositorNGE composer = create(display, surface, config);
    CHECK(composer);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    EGLCompositorLayerImageNGE scene{}, ui{};
    const EGLint colorDepth = EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE |
                              EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE;
    EGLCompositorLayerNGE layers[3]{};
    layers[0].layer = 1;
    layers[0].width = layers[0].height = 1;
    layers[0].flags = EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE;
    layers[1].layer = 2;
    layers[1].width = layers[1].height = 1;
    layers[1].blend = EGL_COMPOSITOR_BLEND_STRAIGHT_NGE;
    layers[1].flags = EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE;
    for (const EGLCompositorHdrOutputNGE output : {EGLCompositorHdrOutputNGE{3, 1.5f}, {1, .75f}})
    {
        CHECK(setHdr(display, composer, &output));
        CHECK(begin(display, composer));
        CHECK(!setHdr(display, composer, &output) && eglGetError() == EGL_BAD_ACCESS);
        CHECK(acquire(display, composer, 1, 128, 128, colorDepth, &scene));
        CHECK(acquire(display, composer, 2, 256, 256, colorDepth, &ui));
        Paint(framebuffer, scene, 0, 0, 0, 1, .4f);
        const GLfloat bright[] = {4, .25f, -.5f, 1};
        glClearBufferfv(GL_COLOR, 0, bright);
        Paint(framebuffer, ui, 1, .5f, 0, .5f, .2f);
        CHECK(release(display, composer, 1) && release(display, composer, 2));
        layers[0].filter = EGL_COMPOSITOR_FILTER_FAST_NGE;
        layers[0].colorRange = layers[1].colorRange = output.headroom;
        CHECK(end(display, composer, layers, 2));
        FloatPixel(std::min(2.5f, output.headroom) * output.referenceWhite,
                   .375f * output.referenceWhite, 0);
    }

    EGLint temporalSupported = 0;
    EGLint frameGenerationSupported = 0;
    CHECK(query(display, composer, EGL_COMPOSITOR_TEMPORAL_SUPPORTED_NGE, &temporalSupported));
    CHECK(query(display, composer, EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE,
                &frameGenerationSupported));
    CHECK(temporalSupported || !std::getenv("NGE_REQUIRE_TEMPORAL"));
    CHECK(frameGenerationSupported || !std::getenv("NGE_REQUIRE_FRAME_GENERATION"));
    if (temporalSupported)
    {
        const EGLCompositorHdrOutputNGE output = {3, 1};
        CHECK(setHdr(display, composer, &output));
        EGLCompositorTemporalNGE temporal{
            0, 0, 1, 1, 1, 16.67f, .1f, 1000, 1, EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE,
        };
        layers[0].filter = EGL_COMPOSITOR_FILTER_QUALITY_NGE;
        layers[0].colorRange = output.headroom;
        layers[0].flags = frameGenerationSupported ? EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE : 0;
        layers[0].temporal = &temporal;
        for (int i = 0; i < 5; ++i)
        {
            if (i == 4)
            {
                const EGLCompositorHdrOutputNGE limited = {1.5f, .8f};
                CHECK(setHdr(display, composer, &limited));
            }
            CHECK(begin(display, composer));
            CHECK(acquire(display, composer, 1, 128, 128,
                          colorDepth | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE, &scene));
            Paint(framebuffer, scene, 0, 0, 0, 1, .9f);
            const GLfloat bright[] = {2, .5f, .25f, 1};
            glClearBufferfv(GL_COLOR, 0, bright);
            ClearMotion(scene);
            CHECK(release(display, composer, 1));
            // Exercise a native HUD over the resolved scene, then switch back to
            // the general path with a scaled HUD before presenting the scene alone.
            const bool overlay = i >= 1 && i <= 3;
            if (overlay)
            {
                const EGLint size = i == 3 ? 128 : 256;
                layers[1].flags   = 0;
                layers[1].filter  = EGL_COMPOSITOR_FILTER_UI_NORMAL_NGE;
                layers[1].blend   = i == 2 ? EGL_COMPOSITOR_BLEND_PREMULTIPLIED_NGE
                                           : EGL_COMPOSITOR_BLEND_STRAIGHT_NGE;
                CHECK(acquire(display, composer, 2, size, size, colorDepth, &ui));
                const float scale = i == 2 ? .5f : 1.f;
                Paint(framebuffer, ui, .5f * scale, .25f * scale, scale, .5f, .2f);
                CHECK(release(display, composer, 2));
            }
            if (i == 2)
            {
                EGLCompositorLayerImageNGE foreground{};
                layers[2]       = layers[1];
                layers[2].layer = 3;
                layers[2].blend = EGL_COMPOSITOR_BLEND_STRAIGHT_NGE;
                CHECK(acquire(display, composer, 3, 256, 256, colorDepth, &foreground));
                Paint(framebuffer, foreground, 0, 0, 0, 0, .1f);
                // Only cover the bottom-left corner to catch flipped coordinates.
                glEnable(GL_SCISSOR_TEST);
                glScissor(0, 0, 64, 64);
                const GLfloat highlight[] = {.25f, .625f, .375f, .5f};
                glClearBufferfv(GL_COLOR, 0, highlight);
                glDisable(GL_SCISSOR_TEST);
                CHECK(release(display, composer, 3));
            }
            const EGLint layerCount = i == 2 ? 3 : (overlay ? 2 : 1);
            CHECK(end(display, composer, layers, layerCount));
            EGLint used = 0;
            EGLint generated = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used));
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
            CHECK(used == 1 && generated == (i > 0 ? frameGenerationSupported : 0));
            if (i == 2)
            {
                FloatPixel(.75f, .5f, .5f);
                FloatPixel(1.25f, .375f, .625f, 16, 240);
            }
            else if (overlay)
            {
                FloatPixel(1.25f, .375f, .625f);
            }
            else if (i == 4)
            {
                FloatPixel(1.2f, .4f, .2f);
            }
            else
            {
                FloatPixel(2, .5f, .25f);
            }
            temporal.flags = 0;
        }
        std::puts(frameGenerationSupported ? "NGE_COMPOSITOR_HDR_TEMPORAL_AND_GENERATION_PASS"
                                          : "NGE_COMPOSITOR_HDR_TEMPORAL_PASS");
    }
    CHECK(destroy(display, composer));
    glDeleteFramebuffers(1, &framebuffer);
    CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    CHECK(eglDestroyContext(display, owner));
    CHECK(eglDestroySurface(display, surface));
    CHECK(eglTerminate(display));
    std::puts("NGE_COMPOSITOR_HDR_PASS");
}

#if defined(NGE_COMPOSITOR_X11)
void TestX11Window()
{
    Display *xDisplay = XOpenDisplay(nullptr);
    CHECK(xDisplay);
    const EGLint platformAttribs[] = {
        EGL_PLATFORM_ANGLE_TYPE_ANGLE,
        EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE,
        EGL_PLATFORM_ANGLE_NATIVE_PLATFORM_TYPE_ANGLE,
        EGL_PLATFORM_X11_EXT,
        EGL_NONE,
    };
    auto getPlatformDisplay = Load<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
    EGLDisplay display = getPlatformDisplay(EGL_PLATFORM_ANGLE_ANGLE, xDisplay, platformAttribs);
    CHECK(display != EGL_NO_DISPLAY);
    CHECK(eglInitialize(display, nullptr, nullptr));
    const EGLint configAttribs[] = {
        EGL_SURFACE_TYPE,
        EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE,
        EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE,
        8,
        EGL_GREEN_SIZE,
        8,
        EGL_BLUE_SIZE,
        8,
        EGL_NONE,
    };
    EGLConfig config   = nullptr;
    EGLint configCount = 0;
    CHECK(eglChooseConfig(display, configAttribs, &config, 1, &configCount) && configCount == 1);

    Window window =
        XCreateSimpleWindow(xDisplay, DefaultRootWindow(xDisplay), 0, 0, 32, 32, 0, 0, 0);
    XSetWindowAttributes attributes{};
    attributes.override_redirect = True;
    XChangeWindowAttributes(xDisplay, window, CWOverrideRedirect, &attributes);
    XMapWindow(xDisplay, window);
    XSync(xDisplay, False);
    EGLSurface surface = eglCreateWindowSurface(display, config, window, nullptr);
    CHECK(surface != EGL_NO_SURFACE);

    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext owner = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs);
    CHECK(owner != EGL_NO_CONTEXT);
    CHECK(eglMakeCurrent(display, surface, surface, owner));
    auto create  = Load<PFNEGLCREATECOMPOSITORNGEPROC>("eglCreateCompositorNGE");
    auto destroy = Load<PFNEGLDESTROYCOMPOSITORNGEPROC>("eglDestroyCompositorNGE");
    auto begin   = Load<PFNEGLBEGINCOMPOSITORFRAMENGEPROC>("eglBeginCompositorFrameNGE");
    auto acquire = Load<PFNEGLACQUIRECOMPOSITORLAYERNGEPROC>("eglAcquireCompositorLayerNGE");
    auto release = Load<PFNEGLRELEASECOMPOSITORLAYERNGEPROC>("eglReleaseCompositorLayerNGE");
    auto end     = Load<PFNEGLENDCOMPOSITORFRAMENGEPROC>("eglEndCompositorFrameNGE");

    EGLCompositorNGE composer = create(display, surface, config);
    CHECK(composer);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    const EGLCompositorLayerNGE layer{
        1,
        0,
        0,
        1,
        1,
        EGL_COMPOSITOR_FILTER_FAST_NGE,
        EGL_COMPOSITOR_BLEND_OPAQUE_NGE,
        EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE,
        1,
    };
    for (int frame = 0; frame < 3; ++frame)
    {
        if (frame == 2)
        {
            XResizeWindow(xDisplay, window, 48, 40);
            XSync(xDisplay, False);
        }
        CHECK(begin(display, composer));
        EGLCompositorLayerImageNGE image{};
        const int dimension = frame == 2 ? 0 : 16;
        CHECK(acquire(display, composer, 1, dimension, dimension, 0, &image));
        if (frame == 2)
        {
            CHECK(image.width == 48 && image.height == 40);
        }
        Paint(framebuffer, image, frame == 0 ? 1 : 0, frame == 1 ? 1 : 0, frame == 2 ? 1 : 0, 1, 1);
        CHECK(release(display, composer, 1));
        CHECK(end(display, composer, &layer, 1));
        CHECK(eglWaitClient());

        bool presented = false;
        for (int retry = 0; retry < 100 && !presented; ++retry)
        {
            const int x    = frame == 2 ? 47 : 16;
            const int y    = frame == 2 ? 39 : 16;
            XImage *pixels = XGetImage(xDisplay, window, x, y, 1, 1, AllPlanes, ZPixmap);
            CHECK(pixels);
            const unsigned long colorMask =
                pixels->red_mask | pixels->green_mask | pixels->blue_mask;
            const unsigned long expected = frame == 0   ? pixels->red_mask
                                           : frame == 1 ? pixels->green_mask
                                                        : pixels->blue_mask;
            presented = colorMask != 0 && (XGetPixel(pixels, 0, 0) & colorMask) == expected;
            XDestroyImage(pixels);
            if (!presented)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        CHECK(presented);
    }

    auto query                 = Load<PFNEGLQUERYCOMPOSITORNGEPROC>("eglQueryCompositorNGE");
    EGLint generationSupported = 0;
    CHECK(query(display, composer, EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE,
                &generationSupported));
    if (generationSupported)
    {
        XResizeWindow(xDisplay, window, 256, 192);
        XSync(xDisplay, False);
        CHECK(eglSwapInterval(display, 1));
        EGLCompositorTemporalNGE temporal{0, 0, 1, 1, 1, 16.67f, 0.1f, 1000, 1, 0};
        EGLCompositorLayerNGE generatedLayer = layer;
        generatedLayer.filter                = EGL_COMPOSITOR_FILTER_QUALITY_NGE;
        generatedLayer.flags                 = EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE;
        generatedLayer.temporal              = &temporal;
        for (EGLint frame = 0; frame < 3; ++frame)
        {
            CHECK(begin(display, composer));
            EGLCompositorLayerImageNGE image{};
            CHECK(acquire(display, composer, 1, 128, 96,
                          EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE,
                          &image));
            Paint(framebuffer, image, 1, 0, 0, 1, .9f);
            ClearMotion(image);
            CHECK(release(display, composer, 1));
            CHECK(end(display, composer, &generatedLayer, 1));
            EGLint temporalLayers = 0;
            EGLint generated      = 0;
            CHECK(
                query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &temporalLayers));
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
            CHECK(temporalLayers == 1 && generated == (frame > 0));
        }
        CHECK(eglWaitClient());
        std::puts("NGE_COMPOSITOR_X11_FRAME_GENERATION_PASS");
    }

    CHECK(destroy(display, composer));
    glDeleteFramebuffers(1, &framebuffer);
    CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    CHECK(eglDestroyContext(display, owner));
    CHECK(eglDestroySurface(display, surface));
    CHECK(eglTerminate(display));
    XDestroyWindow(xDisplay, window);
    XCloseDisplay(xDisplay);
    std::puts("NGE_COMPOSITOR_X11_PASS");
}
#endif

}  // namespace

// Fixed GPU costs and VSync pacing model a scene that reaches 60 Hz at 40% without
// interpolation. Exercise an affordable interpolator, an expensive one and missed swaps.
static void TestFrameGenerationScale()
{
    for (double interpolation : {.005, .017})
    {
        egl::composer::AdaptiveResolution controller;
        float scale = 1;
        double time = 0;
        auto sample = [&](int swaps, double cost) {
            const double seconds = std::max(swaps / 60.0, .006 + .0625 * scale * scale + cost);
            scale = controller.update(1000, 800, 1000, 60, seconds, swaps);
            time += seconds;
        };
        while (time < 30) sample(1, 0);
        CHECK(std::abs(scale - .40f) < .001f);
        // Briefly generating a frame must not trigger exploration.
        for (int i = 0; i < 4; ++i) sample(2, 0);
        while (time < 32) sample(1, 0);
        CHECK(std::abs(scale - .40f) < .001f);
        while (time < 39) sample(2, interpolation);
        if (interpolation == .005) CHECK(scale >= .54f);
        // A missed generated frame should not be treated as switching FG off and on.
        sample(1, interpolation);
        while (time < 58) sample(2, interpolation);
        const float enabledScale = scale;
        CHECK(std::abs(scale - (interpolation == .005 ? .55f : .40f)) < .001f);
        while (time < 75) sample(1, 0);
        CHECK(std::abs(scale - .40f) < .001f);
        std::printf("NGE_CADENCE_PASS modeledInterpolationMs=%.0f off=40%% on=%.0f%% offAgain=%.0f%%\n",
                    1000 * interpolation, enabledScale * 100, scale * 100);
    }
}

// Exercise different alignments of a camera turn against the controller's measurement windows.
static void TestSettledScale()
{
    for (int swaps : {1, 2})
    {
        for (double offset : {0., .5, 1.})
        {
            egl::composer::AdaptiveResolution controller;
            float scale = 1;
            auto run = [&](double duration, int fps) {
                int changes = 0;
                const double interval = static_cast<double>(swaps) / fps;
                for (double time = 0; time < duration; time += interval)
                {
                    float next = controller.update(1000, 800, 1000, 60, interval, swaps);
                    if (next != scale) ++changes;
                    scale = next;
                }
                return changes;
            };
            CHECK(run(24 + offset, 60) == 0);
            for (int turn = 0; turn < 4; ++turn)
            {
                CHECK(run(2.4, 32) == 0);
                CHECK(run(5, 60) == 0);
            }
            CHECK(run(20, 57) == 0);
            CHECK(run(4, 48) == 0);
            CHECK(run(3, 48) == 1 && scale < 1);
            // At VSync we cannot tell whether there is headroom for a larger buffer.
            CHECK(run(180, 60) == 0);
            CHECK(run(2, 120) == 0);
            CHECK(run(15, 60) == 0);
            CHECK(run(60, 120) >= 1 && scale == 1);
            // Missing one refresh every third frame is a sustained deficit (45 FPS average).
            for (int i = 0; i < 360; ++i)
                scale = controller.update(1000, 800, 1000, 60, swaps * (i % 3 == 0 ? 2. : 1.) / 60, swaps);
            CHECK(scale < 1);
        }
    }
    std::puts("NGE_SETTLED_SCALE_PASS");
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const bool metal = std::strcmp(argv[1], "metal") == 0;
    CHECK(metal || std::strcmp(argv[1], "vulkan") == 0);
    const EGLint platformAttribs[] = {
        EGL_PLATFORM_ANGLE_TYPE_ANGLE,
        metal ? EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE : EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE,
        EGL_NONE,
    };
    auto getPlatformDisplay = Load<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
    EGLDisplay display = getPlatformDisplay(EGL_PLATFORM_ANGLE_ANGLE, nullptr, platformAttribs);
    CHECK(display != EGL_NO_DISPLAY);
    CHECK(eglInitialize(display, nullptr, nullptr));
    CHECK(std::strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_NGE_compositor"));

    const EGLint configAttribs[] = {EGL_SURFACE_TYPE,
                                    EGL_PBUFFER_BIT,
                                    EGL_RENDERABLE_TYPE,
                                    EGL_OPENGL_ES3_BIT,
                                    EGL_RED_SIZE,
                                    8,
                                    EGL_GREEN_SIZE,
                                    8,
                                    EGL_BLUE_SIZE,
                                    8,
                                    EGL_ALPHA_SIZE,
                                    8,
                                    EGL_DEPTH_SIZE,
                                    24,
                                    EGL_NONE};
    EGLConfig config             = nullptr;
    EGLint configCount           = 0;
    CHECK(eglChooseConfig(display, configAttribs, &config, 1, &configCount) && configCount == 1);
    const EGLint surfaceAttribs[] = {EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE};
    EGLSurface surface            = eglCreatePbufferSurface(display, config, surfaceAttribs);
    CHECK(surface != EGL_NO_SURFACE);
    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext owner = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs);
    CHECK(owner != EGL_NO_CONTEXT);
    CHECK(eglMakeCurrent(display, surface, surface, owner));
    std::printf("Renderer: %s\n", glGetString(GL_RENDERER));

    auto create       = Load<PFNEGLCREATECOMPOSITORNGEPROC>("eglCreateCompositorNGE");
    auto destroy      = Load<PFNEGLDESTROYCOMPOSITORNGEPROC>("eglDestroyCompositorNGE");
    auto begin        = Load<PFNEGLBEGINCOMPOSITORFRAMENGEPROC>("eglBeginCompositorFrameNGE");
    auto acquire      = Load<PFNEGLACQUIRECOMPOSITORLAYERNGEPROC>("eglAcquireCompositorLayerNGE");
    auto release      = Load<PFNEGLRELEASECOMPOSITORLAYERNGEPROC>("eglReleaseCompositorLayerNGE");
    auto end          = Load<PFNEGLENDCOMPOSITORFRAMENGEPROC>("eglEndCompositorFrameNGE");
    auto cancel       = Load<PFNEGLCANCELCOMPOSITORFRAMENGEPROC>("eglCancelCompositorFrameNGE");
    auto destroyLayer = Load<PFNEGLDESTROYCOMPOSITORLAYERNGEPROC>("eglDestroyCompositorLayerNGE");

    EGLCompositorNGE composer = create(display, surface, config);
    CHECK(composer != 0);
    auto targetFps = Load<PFNEGLSETCOMPOSITORTARGETFPSNGEPROC>("eglSetCompositorTargetFpsNGE");
    CHECK(!targetFps(display, composer, 0) && eglGetError() == EGL_BAD_PARAMETER);
    CHECK(targetFps(display, composer, 60));
    TestFrameGenerationScale();
    TestSettledScale();
    egl::composer::AdaptiveResolution controller;
    float ratio = 1;
    for (int i = 0; i < 50; ++i) CHECK(controller.update(400, 240, 800, 60, .04, 1) == 1);
    for (int i = 0; i < 160; ++i) ratio = controller.update(400, 240, 800, 60, .04, 1);
    CHECK(ratio < 1 && ratio >= .6f);
    for (int i = 0; i < 4500; ++i) ratio = controller.update(400, 240, 800, 60, .02, 2);
    CHECK(ratio == 1);

    // One slow upload at steady cadence, or two swaps per engine tick, must not resize the scene.
    for (int i = 0; i < 1800; ++i)
        CHECK(controller.update(800, 480, 800, 60, i % 200 == 0 ? .4 : 1.0 / 30, 2) == 1);
    // Model a GPU with 6 ms of fixed work and 30 ms of full-resolution pixel work.
    // Include a resize hitch. Once within the target band, the acquired size must stay sticky.
    int changes = 0;
    float scale = 1;
    double settlingSeconds = 0;
    for (int i = 0; i < 1800; ++i)
    {
        const double render = .006 + .030 * scale * scale;
        const double elapsed = std::max(1.0 / 60, render) + (i == 500 ? .5 : 0);
        const float next = controller.update(800, 480, 800, 60, elapsed, 1);
        if (next != scale)
        {
            ++changes;
            settlingSeconds = 0;
        }
        else
            settlingSeconds += elapsed;
        scale = next;
    }
    CHECK(changes >= 1 && changes <= 4 && settlingSeconds > 15);
    CHECK(.006 + .030 * scale * scale <= 1.06 / 60);
    CHECK(controller.update(400, 240, 800, 60, .5, 1) == 1);
    for (int i = 0; i < 90; ++i)
        CHECK(controller.update(400, 240, 800, 60, .05, 0) == 1);
    for (int i = 0; i < 900; ++i)
        ratio = controller.update(128, 128, 256, 60, .040, 1, 86.f / 128);
    CHECK(std::lround(128 * ratio) == 86);
    // A manually requested size smaller than the effect supports remains the ceiling.
    for (int i = 0; i < 100; ++i)
        CHECK(controller.update(76, 76, 256, 60, .040, 1, 86.f / 76) == 1);
    std::printf("NGE_ADAPTIVE_PASS changes=%d steadyScale=%.0f%% stableSeconds=%.1f\n",
                changes, scale * 100, settlingSeconds);

    auto setHdr = Load<PFNEGLSETCOMPOSITORHDROUTPUTNGEPROC>("eglSetCompositorHdrOutputNGE");
    const EGLCompositorHdrOutputNGE hdrOutput{2, 1};
    CHECK(!setHdr(display, composer, &hdrOutput) && eglGetError() == EGL_BAD_MATCH);
    CHECK(create(display, surface, config) == 0 && eglGetError() == EGL_BAD_ACCESS);
    CHECK(begin(display, composer));
    CHECK(!begin(display, composer) && eglGetError() == EGL_BAD_ACCESS);

    EGLCompositorLayerImageNGE scene{}, ui{};
    CHECK(!targetFps(display, composer, 90) && eglGetError() == EGL_BAD_ACCESS);
    CHECK(acquire(display, composer, 1, 16, 16, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE | EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE, &scene));
    CHECK(scene.width == 16 && scene.height == 16 && scene.colorTexture && scene.depthTexture);
    CHECK(!acquire(display, composer, 1, 16, 16, 0, &ui) && eglGetError() == EGL_BAD_ACCESS);
    CHECK(acquire(display, composer, 2, 8, 8, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE, &ui));
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    Paint(framebuffer, scene, 1, 0, 0, 1, 0.3f);
    CHECK(release(display, composer, 1));
    Paint(framebuffer, ui, 0, 1, 0, 0.5f, 0.7f);
    EGLCompositorLayerNGE layers[] = {
        {1, 0, 0, 1, 1, EGL_COMPOSITOR_FILTER_FAST_NGE, EGL_COMPOSITOR_BLEND_OPAQUE_NGE,
         EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE, 1},
        {2, 0.25f, 0.25f, 0.5f, 0.5f, EGL_COMPOSITOR_FILTER_UI_QUALITY_NGE,
         EGL_COMPOSITOR_BLEND_STRAIGHT_NGE, EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE, 1},
    };
    CHECK(!end(display, composer, layers, 2) && eglGetError() == EGL_BAD_ACCESS);
    CHECK(release(display, composer, 2));
    const EGLCompositorLayerNGE duplicates[] = {layers[0], layers[0]};
    CHECK(!end(display, composer, duplicates, 2) && eglGetError() == EGL_BAD_PARAMETER);
    glActiveTexture(GL_TEXTURE3);
    glEnable(GL_SCISSOR_TEST);
    CHECK(end(display, composer, layers, 2));

    GLint value = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
    CHECK(static_cast<GLuint>(value) == framebuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
    CHECK(value == GL_TEXTURE3 && glIsEnabled(GL_SCISSOR_TEST));
    CHECK(eglGetCurrentContext() == owner);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    Pixel(0, 0, 255, 0, 0);
    Pixel(16, 16, 255, 0, 0);  // Green panel was behind the scene.

    // Resize the scene, reuse the UI allocation and submit without the depth test.
    CHECK(begin(display, composer));
    EGLCompositorLayerImageNGE reusedUi{};
    CHECK(acquire(display, composer, 1, 24, 24, 0, &scene));
    CHECK(scene.width == 24 && scene.height == 24 && scene.depthTexture == 0);
    CHECK(acquire(display, composer, 2, 8, 8, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE, &reusedUi));
    CHECK(reusedUi.colorTexture == ui.colorTexture && reusedUi.depthTexture == ui.depthTexture);
    Paint(framebuffer, scene, 1, 0, 0, 1, 1);
    CHECK(release(display, composer, 1));
    Paint(framebuffer, reusedUi, 0, 1, 0, 0.5f, 0.7f);
    CHECK(release(display, composer, 2));
    layers[0].flags = EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE;
    layers[1].flags = 0;
    CHECK(end(display, composer, layers, 2));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    Pixel(0, 0, 255, 0, 0);
    Pixel(16, 16, 127, 128, 0);

    // A nonuniform diagonal edge must exercise the SGSR1 reconstruction kernel.
    constexpr EGLint filters[] = {EGL_COMPOSITOR_FILTER_LINEAR_NGE, EGL_COMPOSITOR_FILTER_FAST_NGE,
                                  EGL_COMPOSITOR_FILTER_UI_NORMAL_NGE, EGL_COMPOSITOR_FILTER_UI_QUALITY_NGE};
    GLubyte scaled[4][32 * 32 * 4] = {};
    for (int pass = 0; pass < 4; ++pass)
    {
        CHECK(begin(display, composer));
        CHECK(acquire(display, composer, 1, 16, 16, 0, &scene));
        Paint(framebuffer, scene, .1f, .1f, .1f, 1, 1);
        glEnable(GL_SCISSOR_TEST);
        glClearColor(.9f, .9f, .9f, 1);
        for (int row = 0; row < scene.height; ++row)
        {
            glScissor(row / 2, row, scene.width - row / 2, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
        CHECK(release(display, composer, 1));
        layers[0].filter = filters[pass];
        CHECK(end(display, composer, layers, 1));
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, scaled[pass]);
        CHECK(glGetError() == GL_NO_ERROR);
    }
    CHECK(std::memcmp(scaled[0], scaled[1], sizeof(scaled[0])) != 0);
    CHECK(std::memcmp(scaled[0], scaled[2], sizeof(scaled[0])) != 0);
    CHECK(std::memcmp(scaled[0], scaled[3], sizeof(scaled[0])) != 0);
    CHECK(std::memcmp(scaled[2], scaled[3], sizeof(scaled[0])) != 0);
    layers[0].filter = EGL_COMPOSITOR_FILTER_FAST_NGE;

    CHECK(begin(display, composer));
    CHECK(acquire(display, composer, 1, 16, 16, 0, &scene));
    Paint(framebuffer, scene, 1, 0, 0, 1, 1);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 8, 16);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    CHECK(release(display, composer, 1));
    layers[0].sourceX      = 0.5f;
    layers[0].sourceWidth  = 0.5f;
    layers[0].sourceHeight = 1;
    CHECK(end(display, composer, layers, 1));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    Pixel(0, 16, 255, 0, 0);
    Pixel(31, 16, 255, 0, 0);
    layers[0].sourceX = layers[0].sourceWidth = layers[0].sourceHeight = 0;

    // A slow sequence shrinks only the opt-in scene. Disabling restores its requested size.
    CHECK(targetFps(display, composer, 120));
    layers[0].filter = EGL_COMPOSITOR_FILTER_LINEAR_NGE;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    do
    {
        CHECK(begin(display, composer));
        CHECK(acquire(display, composer, 1, 24, 16, EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE, &scene));
        CHECK(acquire(display, composer, 2, 8, 8, 0, &ui));
        CHECK(ui.width == 8 && ui.height == 8);
        Paint(framebuffer, scene, .5f, 0, 0, 1, 1);
        CHECK(release(display, composer, 1));
        CHECK(release(display, composer, 2));
        CHECK(end(display, composer, layers, 1));
        std::this_thread::sleep_for(std::chrono::milliseconds(24));
    } while (scene.width == 24 && std::chrono::steady_clock::now() < deadline);
    CHECK(scene.width < 24 && scene.height < 16);
    CHECK(begin(display, composer));
    CHECK(acquire(display, composer, 1, 24, 16, 0, &scene));
    CHECK(scene.width == 24 && scene.height == 16);
    CHECK(cancel(display, composer));
    std::puts("NGE_COMPOSITOR_ADAPTIVE_LAYER_PASS");

    CHECK(destroy(display, composer));
    EGLSurface canvas                     = surface;
    const EGLint temporalSurfaceAttribs[] = {EGL_WIDTH, 256, EGL_HEIGHT, 256, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, temporalSurfaceAttribs);
    CHECK(surface != EGL_NO_SURFACE && eglMakeCurrent(display, surface, surface, owner));
    CHECK(eglDestroySurface(display, canvas));
    composer = create(display, surface, config);
    CHECK(composer);

    auto query                      = Load<PFNEGLQUERYCOMPOSITORNGEPROC>("eglQueryCompositorNGE");
    EGLint temporalSupported        = 0;
    EGLint frameGenerationSupported = 0;
    CHECK(query(display, composer, EGL_COMPOSITOR_TEMPORAL_SUPPORTED_NGE, &temporalSupported));
    CHECK(query(display, composer, EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE,
                &frameGenerationSupported));
    if (std::getenv("NGE_REQUIRE_TEMPORAL"))
    {
        CHECK(temporalSupported);
    }
    if (std::getenv("NGE_REQUIRE_FRAME_GENERATION"))
    {
        CHECK(frameGenerationSupported);
    }
    if (temporalSupported)
    {
        EGLCompositorTemporalNGE temporal{
            0, 0, 1, 1, 1, 16.67f, 0.1f, 1000, 1, EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE,
        };
        layers[0].filter   = EGL_COMPOSITOR_FILTER_QUALITY_NGE;
        layers[0].temporal = &temporal;
        layers[0].flags    = frameGenerationSupported ? EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE : 0;
        int previousDimension = 0;
        for (int dimension : {128, 128, 256, 256, 192, 192, 128, 128})
        {
            CHECK(begin(display, composer));
            const EGLint inputs =
                EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE;
            CHECK(acquire(display, composer, 1, dimension, dimension, inputs, &scene));
            Paint(framebuffer, scene, .5f, .25f, .75f, 1, .9f);
            ClearMotion(scene);
            CHECK(release(display, composer, 1));
            CHECK(end(display, composer, layers, 1));
            EGLint layersUsed = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &layersUsed));
            CHECK(layersUsed == 1);
            EGLint generated = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
            CHECK(generated ==
                  (frameGenerationSupported && previousDimension == dimension ? 1 : 0));
            EGLint swaps = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_PRESENTED_FRAMES_NGE, &swaps));
            CHECK(swaps == 1 + generated);
            previousDimension = dimension;
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            Pixel(16, 16, 128, 64, 191);
            temporal.flags = 0;
        }
        // Drop the temporal inputs long enough for the compositor to retire its effects, then
        // reacquire them. While the descriptor stays constant the GL images must stay identical.
        EGLuint64KHR heldColor = 0;
        for (int i = 0; i < 18; ++i)
        {
            const bool quality = i >= 16;
            layers[0].filter = quality ? EGL_COMPOSITOR_FILTER_QUALITY_NGE : EGL_COMPOSITOR_FILTER_FAST_NGE;
            layers[0].temporal = quality ? &temporal : nullptr;
            layers[0].flags = quality && frameGenerationSupported ? EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE : 0;
            CHECK(begin(display, composer));
            CHECK(acquire(display, composer, 1, 128, 128, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE |
                          (quality ? EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE : 0), &scene));
            if (i > 0 && i < 16) CHECK(heldColor == scene.colorTexture);
            heldColor = scene.colorTexture;
            Paint(framebuffer, scene, .5f, .25f, .75f, 1, .9f);
            if (quality) ClearMotion(scene);
            CHECK(release(display, composer, 1));
            CHECK(end(display, composer, layers, 1));
            EGLint used = 0, generated = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used));
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
            CHECK(used == (quality ? 1 : 0));
            CHECK(generated == (i == 17 && frameGenerationSupported ? 1 : 0));
        }
        if (frameGenerationSupported)
        {
            // Keep interpolation active while alternating the owner of the opaque scene image.
            // At identical geometry each pair should present its current color and keep a valid
            // previous scene for the next interpolated frame.
            layers[0].temporal = &temporal;
            layers[0].flags = EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE;
            for (int i = 0; i < 6; ++i)
            {
                const bool quality = i / 2 != 1;
                layers[0].filter = quality ? EGL_COMPOSITOR_FILTER_QUALITY_NGE : EGL_COMPOSITOR_FILTER_FAST_NGE;
                temporal.flags = i % 2 == 0 ? EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE : 0;
                CHECK(begin(display, composer));
                CHECK(acquire(display, composer, 1, 128, 128, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE |
                              EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE, &scene));
                Paint(framebuffer, scene, i / 2 == 1 ? 0 : 1, i / 2 == 2 ? 1 : 0, i / 2 == 1 ? 1 : 0, .25f, .9f);
                ClearMotion(scene);
                CHECK(release(display, composer, 1));
                CHECK(end(display, composer, layers, 1));
                EGLint generated = 0;
                CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
                CHECK(generated == i % 2);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                Pixel(16, 16, i / 2 == 1 ? 0 : 255, i / 2 == 2 ? 255 : 0, i / 2 == 1 ? 255 : 0);
            }
            // Frame generation operates independently of temporal upscaling. Each resize
            // needs one real frame to seed history, including a return from supersampling.
            layers[0].filter = EGL_COMPOSITOR_FILTER_LINEAR_NGE;
            temporal.flags = 0;
            for (int dimension : {256, 512, 256, 384, 256})
            {
                for (int i = 0; i < 3; ++i)
                {
                    CHECK(begin(display, composer));
                    const EGLint inputs = EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE |
                                          EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE |
                                          EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE;
                    CHECK(acquire(display, composer, 1, dimension, dimension, inputs, &scene));
                    Paint(framebuffer, scene, .5f, .25f, .75f, 1, .9f);
                    ClearMotion(scene);
                    CHECK(release(display, composer, 1));
                    CHECK(end(display, composer, layers, 1));
                    EGLint generated = 0, swaps = 0, used = 0;
                    CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
                    CHECK(query(display, composer, EGL_COMPOSITOR_LAST_PRESENTED_FRAMES_NGE, &swaps));
                    CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used));
                    std::printf("NGE_FG_LINEAR input=%d output=256 generated=%d swaps=%d\n",
                                dimension, generated, swaps);
                    CHECK(used == 0 && generated == (i > 0) && swaps == 1 + generated);
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    Pixel(16, 16, 128, 64, 191);
                }
            }
        }
        if (const char *limit = std::getenv("NGE_TEST_MAX_TEMPORAL_UPSCALE"))
        {
            // Pass the limit reported by the tested device for this 256x256 output.
            const int floor = static_cast<int>(std::ceil(256 / std::stod(limit)));
            CHECK(floor > 1 && floor + 12 <= 256);
            layers[0].flags = 0;
            const int inputs = EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE;
            for (int i = 0; i < 110; ++i)
            {
                const bool manual = i == 109;
                const int request = manual ? floor - 1 : floor + 12;
                CHECK(begin(display, composer));
                CHECK(acquire(display, composer, 1, request, request,
                              inputs | (manual ? 0 : EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE), &scene));
                CHECK(scene.width == scene.height && scene.width <= request);
                CHECK(manual ? scene.width == request : scene.width >= floor);
                if (i == 0) CHECK(scene.width == request);
                if (i == 108) CHECK(scene.width == floor);
                Paint(framebuffer, scene, .5f, .25f, .75f, 1, .9f);
                ClearMotion(scene);
                CHECK(release(display, composer, 1));
                std::this_thread::sleep_for(std::chrono::milliseconds(38));
                CHECK(end(display, composer, layers, 1));
                EGLint used = 0;
                CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used));
                CHECK(used == (manual ? 0 : 1));
            }
            std::printf("NGE_ADAPTIVE_QUALITY_PASS cap=%d minimum=%d explicit=%d\n",
                        floor + 12, floor, floor - 1);
        }
        auto setSharpness = Load<PFNEGLSETCOMPOSITORTEMPORALSHARPNESSNGEPROC>("eglSetCompositorTemporalSharpnessNGE");
        EGLint adjustable = 0;
        CHECK(query(display, composer, EGL_COMPOSITOR_TEMPORAL_SHARPNESS_SUPPORTED_NGE, &adjustable));
        CHECK(!setSharpness(display, composer, 1001) && eglGetError() == EGL_BAD_PARAMETER);
        if (adjustable) CHECK(setSharpness(display, composer, 0));
        else CHECK(!setSharpness(display, composer, 0) && eglGetError() == EGL_BAD_MATCH);
        TestTemporalStability(display, composer, framebuffer, 128);
        if (adjustable) CHECK(setSharpness(display, composer, 1000));
        TestTemporalStability(display, composer, framebuffer, 256);
        std::puts("NGE_COMPOSITOR_TEMPORAL_PASS");
        if (frameGenerationSupported)
        {
            std::puts("NGE_COMPOSITOR_FRAME_GENERATION_PASS");
        }
    }

    CHECK(begin(display, composer));
    CHECK(acquire(display, composer, 3, 32, 32, EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE, &scene));
    CHECK(cancel(display, composer));
    CHECK(destroyLayer(display, composer, 3));
    CHECK(destroy(display, composer));
    CHECK(!begin(display, composer) && eglGetError() == EGL_BAD_PARAMETER);
    glDeleteFramebuffers(1, &framebuffer);
    CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    CHECK(eglDestroyContext(display, owner));
    CHECK(eglDestroySurface(display, surface));
    CHECK(eglTerminate(display));
    std::puts("NGE_COMPOSITOR_PASS");
    TestHdr(metal);
#if defined(NGE_COMPOSITOR_X11)
    if (!metal)
    {
        TestX11Window();
    }
#endif
}
