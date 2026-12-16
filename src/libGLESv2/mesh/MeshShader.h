// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBGLESV2_MESHSHADER_H_
#define LIBGLESV2_MESHSHADER_H_
#include <export.h>
#include "angle_gl.h"
extern "C" {
ANGLE_EXPORT GLuint GL_APIENTRY glCreateMeshProgramNGE(const GLchar *taskSource,
                                                       const GLchar *meshSource,
                                                       const GLchar *fragmentSource,
                                                       GLuint maxMeshGroupsPerTask,
                                                       GLsizei logSize,
                                                       GLchar *log);
ANGLE_EXPORT void GL_APIENTRY glDeleteMeshProgramNGE(GLuint pipeline);
ANGLE_EXPORT GLuint GL_APIENTRY glGetMeshProgramStageNGE(GLuint pipeline, GLenum stage);
ANGLE_EXPORT void GL_APIENTRY glGetMeshProgramivNGE(GLuint pipeline, GLenum pname, GLint *value);
ANGLE_EXPORT void GL_APIENTRY glDrawMeshTasksNGE(GLuint pipeline, GLuint x, GLuint y, GLuint z);
ANGLE_EXPORT void GL_APIENTRY glDrawMeshTasksIndirectNGE(GLuint pipeline,
                                                         GLintptr offset,
                                                         GLuint maxGroups);
}
#endif
