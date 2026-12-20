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
#define EGL_COMPOSITOR_FILTER_UI_NORMAL_NGE 3
#define EGL_COMPOSITOR_FILTER_UI_QUALITY_NGE 4

#define EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE 0x1
#define EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE 0x2
#define EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE 0x4
#define EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE 0x8

#define EGL_COMPOSITOR_BLEND_OPAQUE_NGE 0
#define EGL_COMPOSITOR_BLEND_PREMULTIPLIED_NGE 1
#define EGL_COMPOSITOR_BLEND_STRAIGHT_NGE 2

#define EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE 0x1
#define EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE 0x2
#define EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE 0x4
#define EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE 0x8

#define EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE 0x1
#define EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE 0x2

#define EGL_COMPOSITOR_FORCE_FSR_BIT_NGE 0x4
#define EGL_COMPOSITOR_RAY_GUIDES_BIT_NGE 0x8

#define EGL_COMPOSITOR_TEMPORAL_SUPPORTED_NGE 1
#define EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE 2
#define EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE 3
#define EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE 4
#define EGL_COMPOSITOR_LAYER_SIZE_NGE 5
#define EGL_COMPOSITOR_LAST_PRESENTED_FRAMES_NGE 6
#define EGL_COMPOSITOR_TEMPORAL_SHARPNESS_SUPPORTED_NGE 7
// Low byte: 0 idle, 1 FSR, 2 DLSS, 3 DLAA, 4 Ray Reconstruction. Bit 8 requests guides.
#define EGL_COMPOSITOR_VULKAN_UPSCALER_NGE 8

typedef struct EGLCompositorLayerImageNGE
{
    // Borrowed GLES texture names in the caller's share group.
    EGLuint64KHR colorTexture;
    EGLuint64KHR depthTexture;
    EGLuint64KHR motionTexture;
    EGLint width;
    EGLint height;
} EGLCompositorLayerImageNGE;

typedef struct EGLCompositorTemporalNGE
{
    // Sample location minus pixel center in render pixels, +X right and +Y down.
    // Scaled motion points from current to previous, in the same display axes.
    float jitterX;
    float jitterY;
    float motionScaleX;
    float motionScaleY;
    float preExposure;
    float frameTimeMilliseconds;
    float nearPlane;
    float farPlane;
    float verticalFovRadians;
    EGLint flags;
} EGLCompositorTemporalNGE;

// Pass &base only with RAY_GUIDES_BIT. Old callers keep the original 40-byte record.
typedef struct EGLCompositorRayGuidesNGE
{
    EGLCompositorTemporalNGE base;
    EGLint textures[4];  // Diffuse, specular, world normal + roughness, hit distance
    float matrices[32];
} EGLCompositorRayGuidesNGE;

typedef struct EGLCompositorHdrOutputNGE
{
    float headroom;
    float referenceWhite;
} EGLCompositorHdrOutputNGE;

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
    const EGLCompositorTemporalNGE *temporal;
    // Bottom-left normalized source rectangle. A zero width and height selects the full image.
    float sourceX;
    float sourceY;
    float sourceWidth;
    float sourceHeight;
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

typedef EGLBoolean(EGLAPIENTRYP PFNEGLQUERYCOMPOSITORNGEPROC)(EGLDisplay dpy,
                                                            EGLCompositorNGE composer,
                                                            EGLint attribute,
                                                            EGLint *value);

typedef EGLBoolean(EGLAPIENTRYP PFNEGLSETCOMPOSITORHDROUTPUTNGEPROC)(
    EGLDisplay dpy,
    EGLCompositorNGE composer,
    const EGLCompositorHdrOutputNGE *output);

typedef EGLBoolean(EGLAPIENTRYP PFNEGLSETCOMPOSITORTARGETFPSNGEPROC)(
    EGLDisplay dpy, EGLCompositorNGE composer, EGLint targetFps);

typedef EGLBoolean(EGLAPIENTRYP PFNEGLSETCOMPOSITORTEMPORALSHARPNESSNGEPROC)(
    EGLDisplay dpy, EGLCompositorNGE composer, EGLint thousandths);

#endif  // EGL_NGE_compositor
#endif  // INCLUDE_EGL_EGLEXT_NGE_
