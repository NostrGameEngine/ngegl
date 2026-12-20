// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBANGLE_IMAGEEFFECTSSTATE_H_
#define LIBANGLE_IMAGEEFFECTSSTATE_H_

#include <array>
#include <map>
#include "angle_gl.h"

namespace gl
{
// Per view, independent of other contexts in the same share group.
struct ReflectionHistoryNGE
{
    GLsizei width                   = 0;
    GLsizei height                  = 0;
    bool valid                      = false;
    std::array<GLuint, 12> textures = {};
};

struct ImageEffectsState
{
    GLuint nearest                 = 0;
    GLuint linear                  = 0;
    std::array<GLuint, 5> programs = {};
    std::map<GLuint, ReflectionHistoryNGE> histories;
    GLuint nextHandle = 1;
};
}  // namespace gl
#endif
