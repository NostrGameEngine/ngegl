//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#ifndef LIBGLESV2_COMPOSER_COMPOSER_H_
#define LIBGLESV2_COMPOSER_COMPOSER_H_

#include <EGL/egl.h>

namespace egl
{

__eglMustCastToProperFunctionPointerType GetNGECompositorProcAddress(const char *name);
void ForgetNGECompositors(EGLDisplay display);

}  // namespace egl
#endif  // LIBGLESV2_COMPOSER_COMPOSER_H_
