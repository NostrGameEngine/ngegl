// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// TextureViewCompatibility.h: EXT/OES texture-view compatibility rules.

#ifndef LIBANGLE_TEXTUREVIEWCOMPATIBILITY_H_
#define LIBANGLE_TEXTUREVIEWCOMPATIBILITY_H_

#include <cstdint>
#include "angle_gl.h"

namespace gl
{
// Table 8.X.2 of EXT_texture_view. Zero means the format is not in the
// table; such a format can only be viewed with its identical internal format.
// The caller must separately validate that the internal formats are supported.
constexpr uint32_t GetTextureViewFormatClass(GLenum format)
{
    switch (format)
    {
        // VIEW_CLASS_128_BITS
        case GL_RGBA32F:
        case GL_RGBA32UI:
        case GL_RGBA32I:
            return 1;
        // VIEW_CLASS_96_BITS
        case GL_RGB32F:
        case GL_RGB32UI:
        case GL_RGB32I:
            return 2;
        // VIEW_CLASS_64_BITS
        case GL_RGBA16F:
        case GL_RG32F:
        case GL_RGBA16UI:
        case GL_RG32UI:
        case GL_RGBA16I:
        case GL_RG32I:
            return 3;
        // VIEW_CLASS_48_BITS
        case GL_RGB16F:
        case GL_RGB16UI:
        case GL_RGB16I:
            return 4;
        // VIEW_CLASS_32_BITS
        case GL_RG16F:
        case GL_R11F_G11F_B10F:
        case GL_R32F:
        case GL_RGB10_A2UI:
        case GL_RGBA8UI:
        case GL_RG16UI:
        case GL_R32UI:
        case GL_RGBA8I:
        case GL_RG16I:
        case GL_R32I:
        case GL_RGB10_A2:
        case GL_RGBA8:
        case GL_RGBA8_SNORM:
        case GL_SRGB8_ALPHA8:
        case GL_RGB9_E5:
            return 5;
        // VIEW_CLASS_24_BITS
        case GL_RGB8:
        case GL_RGB8_SNORM:
        case GL_SRGB8:
        case GL_RGB8UI:
        case GL_RGB8I:
            return 6;
        // VIEW_CLASS_16_BITS
        case GL_R16F:
        case GL_RG8UI:
        case GL_R16UI:
        case GL_RG8I:
        case GL_R16I:
        case GL_RG8:
        case GL_RG8_SNORM:
            return 7;
        // VIEW_CLASS_8_BITS
        case GL_R8UI:
        case GL_R8I:
        case GL_R8:
        case GL_R8_SNORM:
            return 8;
        // VIEW_CLASS_RGTC1_RED
        case GL_COMPRESSED_RED_RGTC1_EXT:
        case GL_COMPRESSED_SIGNED_RED_RGTC1_EXT:
            return 9;
        // VIEW_CLASS_RGTC2_RG
        case GL_COMPRESSED_RED_GREEN_RGTC2_EXT:
        case GL_COMPRESSED_SIGNED_RED_GREEN_RGTC2_EXT:
            return 10;
        // VIEW_CLASS_BPTC_UNORM
        case GL_COMPRESSED_RGBA_BPTC_UNORM_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT:
            return 11;
        // VIEW_CLASS_BPTC_FLOAT
        case GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT_EXT:
        case GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT:
            return 12;
        // VIEW_CLASS_S3TC_DXT1_RGB
        case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
        case GL_COMPRESSED_SRGB_S3TC_DXT1_EXT:
            return 13;
        // VIEW_CLASS_S3TC_DXT1_RGBA
        case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT:
            return 14;
        // VIEW_CLASS_S3TC_DXT3_RGBA
        case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT:
            return 15;
        // VIEW_CLASS_S3TC_DXT5_RGBA
        case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT:
            return 16;
        // VIEW_CLASS_EAC_R11
        case GL_COMPRESSED_R11_EAC:
        case GL_COMPRESSED_SIGNED_R11_EAC:
            return 17;
        // VIEW_CLASS_EAC_RG11
        case GL_COMPRESSED_RG11_EAC:
        case GL_COMPRESSED_SIGNED_RG11_EAC:
            return 18;
        // VIEW_CLASS_ETC2_RGB
        case GL_COMPRESSED_RGB8_ETC2:
        case GL_COMPRESSED_SRGB8_ETC2:
            return 19;
        // VIEW_CLASS_ETC2_RGBA
        case GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2:
        case GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2:
            return 20;
        // VIEW_CLASS_ETC2_EAC_RGBA
        case GL_COMPRESSED_RGBA8_ETC2_EAC:
        case GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC:
            return 21;
        // VIEW_CLASS_ASTC_4x4_RGBA
        case GL_COMPRESSED_RGBA_ASTC_4x4_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR:
            return 22;
        // VIEW_CLASS_ASTC_5x4_RGBA
        case GL_COMPRESSED_RGBA_ASTC_5x4_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR:
            return 23;
        // VIEW_CLASS_ASTC_5x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_5x5_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR:
            return 24;
        // VIEW_CLASS_ASTC_6x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_6x5_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR:
            return 25;
        // VIEW_CLASS_ASTC_6x6_RGBA
        case GL_COMPRESSED_RGBA_ASTC_6x6_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR:
            return 26;
        // VIEW_CLASS_ASTC_8x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_8x5_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR:
            return 27;
        // VIEW_CLASS_ASTC_8x6_RGBA
        case GL_COMPRESSED_RGBA_ASTC_8x6_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR:
            return 28;
        // VIEW_CLASS_ASTC_8x8_RGBA
        case GL_COMPRESSED_RGBA_ASTC_8x8_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR:
            return 29;
        // VIEW_CLASS_ASTC_10x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_10x5_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR:
            return 30;
        // VIEW_CLASS_ASTC_10x6_RGBA
        case GL_COMPRESSED_RGBA_ASTC_10x6_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR:
            return 31;
        // VIEW_CLASS_ASTC_10x8_RGBA
        case GL_COMPRESSED_RGBA_ASTC_10x8_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR:
            return 32;
        // VIEW_CLASS_ASTC_10x10_RGBA
        case GL_COMPRESSED_RGBA_ASTC_10x10_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR:
            return 33;
        // VIEW_CLASS_ASTC_12x10_RGBA
        case GL_COMPRESSED_RGBA_ASTC_12x10_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR:
            return 34;
        // VIEW_CLASS_ASTC_12x12_RGBA
        case GL_COMPRESSED_RGBA_ASTC_12x12_KHR:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR:
            return 35;
        // VIEW_CLASS_ASTC_3x3x3_RGBA
        case GL_COMPRESSED_RGBA_ASTC_3x3x3_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_3x3x3_OES:
            return 36;
        // VIEW_CLASS_ASTC_4x3x3_RGBA
        case GL_COMPRESSED_RGBA_ASTC_4x3x3_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x3x3_OES:
            return 37;
        // VIEW_CLASS_ASTC_4x4x3_RGBA
        case GL_COMPRESSED_RGBA_ASTC_4x4x3_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4x3_OES:
            return 38;
        // VIEW_CLASS_ASTC_4x4x4_RGBA
        case GL_COMPRESSED_RGBA_ASTC_4x4x4_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4x4_OES:
            return 39;
        // VIEW_CLASS_ASTC_5x4x4_RGBA
        case GL_COMPRESSED_RGBA_ASTC_5x4x4_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4x4_OES:
            return 40;
        // VIEW_CLASS_ASTC_5x5x4_RGBA
        case GL_COMPRESSED_RGBA_ASTC_5x5x4_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5x4_OES:
            return 41;
        // VIEW_CLASS_ASTC_5x5x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_5x5x5_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5x5_OES:
            return 42;
        // VIEW_CLASS_ASTC_6x5x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_6x5x5_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5x5_OES:
            return 43;
        // VIEW_CLASS_ASTC_6x6x5_RGBA
        case GL_COMPRESSED_RGBA_ASTC_6x6x5_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6x5_OES:
            return 44;
        // VIEW_CLASS_ASTC_6x6x6_RGBA
        case GL_COMPRESSED_RGBA_ASTC_6x6x6_OES:
        case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6x6_OES:
            return 45;
        default:
            return 0;
    }
}

constexpr bool AreTextureViewFormatsCompatible(GLenum source, GLenum view)
{
    const uint32_t sourceClass = GetTextureViewFormatClass(source);
    return source == view || (sourceClass != 0 && sourceClass == GetTextureViewFormatClass(view));
}

// Table 8.X.1. Extension availability and dimensional constraints are checked
// separately; the multisample and cube-array tokens have EXT/OES aliases.
constexpr bool AreTextureViewTargetsCompatible(GLenum source, GLenum view)
{
    switch (source)
    {
        case GL_TEXTURE_2D:
            return view == GL_TEXTURE_2D || view == GL_TEXTURE_2D_ARRAY;
        case GL_TEXTURE_3D:
            return view == GL_TEXTURE_3D;
        case GL_TEXTURE_CUBE_MAP:
        case GL_TEXTURE_2D_ARRAY:
        case GL_TEXTURE_CUBE_MAP_ARRAY:
            return view == GL_TEXTURE_2D || view == GL_TEXTURE_2D_ARRAY ||
                   view == GL_TEXTURE_CUBE_MAP || view == GL_TEXTURE_CUBE_MAP_ARRAY;
        case GL_TEXTURE_2D_MULTISAMPLE:
        case GL_TEXTURE_2D_MULTISAMPLE_ARRAY:
            return view == GL_TEXTURE_2D_MULTISAMPLE || view == GL_TEXTURE_2D_MULTISAMPLE_ARRAY;
        default:
            return false;
    }
}
}  // namespace gl
#endif  // LIBANGLE_TEXTUREVIEWCOMPATIBILITY_H_
