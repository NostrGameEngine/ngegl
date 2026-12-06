//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

// Standalone probe, linked against the ANGLE EGL and GLES libraries.

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#if defined(NGE_COMPOSITOR_X11)
#    include <X11/Xlib.h>
#    include <X11/Xutil.h>
#    include <chrono>
#    include <thread>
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

void FloatPixel(float r, float g, float b)
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLfloat pixel[4] = {};
    glReadPixels(16, 16, 1, 1, GL_RGBA, GL_FLOAT, pixel);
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
    EGLCompositorLayerNGE layers[2]{};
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
        for (int i = 0; i < 2; ++i)
        {
            CHECK(begin(display, composer));
            CHECK(acquire(display, composer, 1, 128, 128,
                          colorDepth | EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE, &scene));
            Paint(framebuffer, scene, 0, 0, 0, 1, .9f);
            const GLfloat bright[] = {2, .5f, .25f, 1};
            glClearBufferfv(GL_COLOR, 0, bright);
            ClearMotion(scene);
            CHECK(release(display, composer, 1));
            CHECK(end(display, composer, layers, 1));
            EGLint used = 0;
            EGLint generated = 0;
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE, &used));
            CHECK(query(display, composer, EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE, &generated));
            CHECK(used == 1 && generated == (i > 0 ? frameGenerationSupported : 0));
            FloatPixel(2, .5f, .25f);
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
    auto setHdr = Load<PFNEGLSETCOMPOSITORHDROUTPUTNGEPROC>("eglSetCompositorHdrOutputNGE");
    const EGLCompositorHdrOutputNGE hdrOutput{2, 1};
    CHECK(!setHdr(display, composer, &hdrOutput) && eglGetError() == EGL_BAD_MATCH);
    CHECK(create(display, surface, config) == 0 && eglGetError() == EGL_BAD_ACCESS);
    CHECK(begin(display, composer));
    CHECK(!begin(display, composer) && eglGetError() == EGL_BAD_ACCESS);

    EGLCompositorLayerImageNGE scene{}, ui{};
    CHECK(acquire(display, composer, 1, 16, 16, EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE, &scene));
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
        {2, 0.25f, 0.25f, 0.5f, 0.5f, EGL_COMPOSITOR_FILTER_LINEAR_NGE,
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
    GLubyte scaled[2][32 * 32 * 4] = {};
    for (int pass = 0; pass < 2; ++pass)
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
        layers[0].filter =
            pass == 0 ? EGL_COMPOSITOR_FILTER_LINEAR_NGE : EGL_COMPOSITOR_FILTER_FAST_NGE;
        CHECK(end(display, composer, layers, 1));
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, scaled[pass]);
        CHECK(glGetError() == GL_NO_ERROR);
    }
    CHECK(std::memcmp(scaled[0], scaled[1], sizeof(scaled[0])) != 0);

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
        for (int dimension : {128, 128, 256, 256})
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
            previousDimension = dimension;
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            Pixel(16, 16, 128, 64, 191);
            temporal.flags = 0;
        }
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
