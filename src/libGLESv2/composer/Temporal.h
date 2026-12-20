//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#ifndef LIBGLESV2_COMPOSER_TEMPORAL_H_
#define LIBGLESV2_COMPOSER_TEMPORAL_H_

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <memory>

namespace gl
{
class Context;
}

namespace egl::composer
{

struct TemporalImages
{
    GLuint color;
    GLuint depth;
    GLuint motion;
    GLuint output;
    // Resolution ceiling before adaptive scaling, clamped to the destination.
    GLuint maxRenderWidth;
    GLuint maxRenderHeight;
    const EGLCompositorRayGuidesNGE *guides = nullptr;
};

class TemporalScaler
{
  public:
    virtual ~TemporalScaler()      = default;
    virtual int vulkanUpscaler() const { return 0; }
    virtual bool scale(gl::Context *context,
                       const TemporalImages &images,
                       const EGLCompositorTemporalNGE &frame,
                       float sharpness,
                       bool reset) = 0;
    virtual bool interpolate(gl::Context *context,
                             const TemporalImages &images,
                             GLuint previousColor,
                             const EGLCompositorTemporalNGE &frame,
                             bool reset)
    {
        return false;
    }
};

#if defined(ANGLE_ENABLE_NGE_METALFX)
bool BindMetalFxOutput(const gl::Context *context,
                       EGLDisplay display,
                       EGLint width,
                       EGLint height,
                       bool hdr);
bool SupportsMetalFx(const gl::Context *context);
float GetMetalFxMaximumUpscale(const gl::Context *context);
bool SupportsMetalFxInterpolation(const gl::Context *context);
std::unique_ptr<TemporalScaler> CreateMetalFxScaler(const gl::Context *context);
#endif

#if defined(ANGLE_ENABLE_NGE_FSR31)
bool SupportsFsr31(const gl::Context *context);
bool SupportsFsr31Interpolation(const gl::Context *context);
std::unique_ptr<TemporalScaler> CreateFsr31Scaler(const gl::Context *context);
#endif

}  // namespace egl::composer

#endif  // LIBGLESV2_COMPOSER_TEMPORAL_H_
