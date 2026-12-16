// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBGLESV2_MESHSHADERTRANSLATOR_H_
#define LIBGLESV2_MESHSHADERTRANSLATOR_H_
#include <string>
#include "libANGLE/MeshShaderState.h"

namespace nge
{
struct MeshSources
{
    std::string task, mesh, vertex;
    gl::NativeMeshSource native;
};

bool TranslateMesh(const char *task,
                   const char *mesh,
                   GLuint firstBinding,
                   gl::MeshProgramNGE *program,
                   MeshSources *out,
                   std::string *log);
std::string ResetShader(GLuint firstBinding);
}  // namespace nge
#endif
