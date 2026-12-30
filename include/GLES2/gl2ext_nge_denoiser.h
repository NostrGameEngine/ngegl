// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef INCLUDE_GLES2_GL2EXT_NGE_DENOISER_H_
#define INCLUDE_GLES2_GL2EXT_NGE_DENOISER_H_
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#ifdef __cplusplus
extern "C" {
#endif

// Optional entry points for GL_NGE_denoiser. Strength is the filtered fraction
// in [0,1]. Legacy entry points keep their original layout and full strength.
typedef struct GLDiffuseSettingsNGE {
    GLDiffuseInputsNGE inputs;
    GLfloat strength;
} GLDiffuseSettingsNGE;
typedef struct GLReflectionSettingsNGE {
    GLReflectionInputsNGE inputs;
    GLfloat strength;
} GLReflectionSettingsNGE;
typedef GLboolean (GL_APIENTRYP PFNGLDENOISEDIFFUSEWITHSTRENGTHNGEPROC)(const GLDiffuseSettingsNGE *settings);
typedef GLboolean (GL_APIENTRYP PFNGLDENOISEREFLECTIONSWITHSTRENGTHNGEPROC)(GLuint handle, const GLReflectionSettingsNGE *settings);

// Smoothing controls spatial neighbor weights before temporal accumulation.
// 0 keeps the center, 0.5 is standard and 1 doubles the neighbor weights.
// Merged RGB includes the probe. Alpha measures traced coverage, not opacity.
typedef struct GLMergedReflectionFilterNGE {
    GLReflectionInputsNGE inputs;
    GLfloat strength;
    GLfloat smoothing;
} GLMergedReflectionFilterNGE;
typedef struct GLDiffuseFilterNGE {
    GLDiffuseInputsNGE inputs;
    GLfloat strength;
    GLfloat smoothing;
} GLDiffuseFilterNGE;
// One frame selects spatial filtering only. The history cap includes this frame.
typedef struct GLDiffuseHistoryNGE {
    GLDiffuseFilterNGE filter;
    GLint frames;
    GLboolean stochastic;
} GLDiffuseHistoryNGE;
typedef GLboolean (GL_APIENTRYP PFNGLDENOISEDIFFUSEWITHSMOOTHINGNGEPROC)(const GLDiffuseFilterNGE *settings);
typedef GLboolean (GL_APIENTRYP PFNGLDENOISEDIFFUSEWITHHISTORYNGEPROC)(const GLDiffuseHistoryNGE *settings);
typedef GLboolean (GL_APIENTRYP PFNGLDENOISEMERGEDREFLECTIONSNGEPROC)(GLuint handle, const GLMergedReflectionFilterNGE *settings);
#ifdef GL_GLEXT_PROTOTYPES
GL_NGE_APICALL GLboolean GL_APIENTRY glDenoiseDiffuseWithSmoothingNGE(const GLDiffuseFilterNGE *settings);
GL_NGE_APICALL GLboolean GL_APIENTRY glDenoiseDiffuseWithHistoryNGE(const GLDiffuseHistoryNGE *settings);
GL_NGE_APICALL GLboolean GL_APIENTRY glDenoiseMergedReflectionsNGE(GLuint handle, const GLMergedReflectionFilterNGE *settings);
GL_NGE_APICALL GLboolean GL_APIENTRY glDenoiseDiffuseWithStrengthNGE(const GLDiffuseSettingsNGE *settings);
GL_NGE_APICALL GLboolean GL_APIENTRY glDenoiseReflectionsWithStrengthNGE(GLuint handle, const GLReflectionSettingsNGE *settings);
#endif
#ifdef __cplusplus
}
#endif
#endif
