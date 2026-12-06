//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#ifndef INCLUDE_EGL_EGLEXT_NGE_
#define INCLUDE_EGL_EGLEXT_NGE_

#ifndef EGL_NGE_compositor
#define EGL_NGE_compositor 1

typedef EGLuint64KHR EGLCompositorNGE;

// These values are local to the fields of the NGE composition structs.
#define EGL_COMPOSITOR_FILTER_LINEAR_NGE 0
#define EGL_COMPOSITOR_FILTER_FAST_NGE 1
#define EGL_COMPOSITOR_FILTER_QUALITY_NGE 2

#define EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE 0x1
#define EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE 0x2

#define EGL_COMPOSITOR_BLEND_OPAQUE_NGE 0
#define EGL_COMPOSITOR_BLEND_PREMULTIPLIED_NGE 1
#define EGL_COMPOSITOR_BLEND_STRAIGHT_NGE 2

#define EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE 0x1
#define EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE 0x2
#define EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE 0x4

typedef struct EGLCompositorLayerImageNGE
{
    // Borrowed GLES texture names in the caller's share group.
    EGLuint64KHR colorTexture;
    EGLuint64KHR depthTexture;
    EGLint width;
    EGLint height;
} EGLCompositorLayerImageNGE;

typedef struct EGLCompositorLayerNGE
{
    EGLuint64KHR layer;
    // Bottom-left destination rectangle, normalized to the presentation surface.
    float x;
    float y;
    float width;
    float height;
    EGLint filter;
    EGLint blend;
    EGLint flags;
    // Linear color value represented by white for the spatial filter. Zero selects 1.
    float colorRange;
} EGLCompositorLayerNGE;

typedef EGLCompositorNGE(EGLAPIENTRYP PFNEGLCREATECOMPOSITORNGEPROC)(EGLDisplay dpy,
                                                                  EGLSurface surface,
                                                                  EGLConfig config);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLDESTROYCOMPOSITORNGEPROC)(EGLDisplay dpy,
                                                              EGLCompositorNGE composer);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLBEGINCOMPOSITORFRAMENGEPROC)(EGLDisplay dpy,
                                                                 EGLCompositorNGE composer);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLACQUIRECOMPOSITORLAYERNGEPROC)(
    EGLDisplay dpy,
    EGLCompositorNGE composer,
    EGLuint64KHR layer,
    EGLint width,
    EGLint height,
    EGLint storageFlags,
    EGLCompositorLayerImageNGE *image);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLRELEASECOMPOSITORLAYERNGEPROC)(EGLDisplay dpy,
                                                                   EGLCompositorNGE composer,
                                                                   EGLuint64KHR layer);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLDESTROYCOMPOSITORLAYERNGEPROC)(EGLDisplay dpy,
                                                                   EGLCompositorNGE composer,
                                                                   EGLuint64KHR layer);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLENDCOMPOSITORFRAMENGEPROC)(
    EGLDisplay dpy,
    EGLCompositorNGE composer,
    const EGLCompositorLayerNGE *layers,
    EGLint layerCount);
typedef EGLBoolean(EGLAPIENTRYP PFNEGLCANCELCOMPOSITORFRAMENGEPROC)(EGLDisplay dpy,
                                                                  EGLCompositorNGE composer);

#endif  // EGL_NGE_compositor
#endif  // INCLUDE_EGL_EGLEXT_NGE_
