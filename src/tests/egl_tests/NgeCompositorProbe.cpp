//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

// Standalone probe, linked against the ANGLE EGL and GLES libraries.

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
#if defined(NGE_COMPOSITOR_X11)
    if (!metal)
    {
        TestX11Window();
    }
#endif
}
