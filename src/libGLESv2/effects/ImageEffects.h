// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBGLESV2_EFFECTS_IMAGEEFFECTS_H_
#define LIBGLESV2_EFFECTS_IMAGEEFFECTS_H_
#include <export.h>
#include "angle_gl.h"
#include <GLES2/gl2ext_nge_denoiser.h>

extern "C" {
ANGLE_EXPORT void GL_APIENTRY glGenerateAdaptiveShadingRateNGE(GLuint previousColor, GLuint motion, GLuint outputRate, GLsizei tileWidth, GLsizei tileHeight);
ANGLE_EXPORT void GL_APIENTRY glGenerateAdaptiveShadingRateGuidedNGE(GLuint previousColor, GLuint motion, GLuint outputRate, GLsizei tileWidth, GLsizei tileHeight, GLuint depth, GLuint normals, GLuint materials, GLbitfield flags);
ANGLE_EXPORT void GL_APIENTRY glGenerateHiZNGE(GLuint source, GLuint destination, GLenum reduction);
ANGLE_EXPORT GLuint GL_APIENTRY glCreateDenoiserNGE(void);
ANGLE_EXPORT void GL_APIENTRY glDeleteDenoiserNGE(GLuint handle);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseDiffuseWithSmoothingNGE(const GLDiffuseFilterNGE *settings);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseDiffuseWithHistoryNGE(const GLDiffuseHistoryNGE *settings);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseMergedReflectionsNGE(GLuint handle, const GLMergedReflectionFilterNGE *settings);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseDiffuseWithStrengthNGE(const GLDiffuseSettingsNGE *settings);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseReflectionsWithStrengthNGE(GLuint handle,
                                                                      const GLReflectionSettingsNGE *settings);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseDiffuseNGE(const GLDiffuseInputsNGE *inputs);
ANGLE_EXPORT GLboolean GL_APIENTRY glDenoiseReflectionsNGE(GLuint handle,
                                                           const GLReflectionInputsNGE *inputs);
}
#endif
