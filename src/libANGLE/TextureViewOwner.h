// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_TEXTUREVIEWOWNER_H_
#define LIBANGLE_TEXTUREVIEWOWNER_H_

#include "libANGLE/ImageIndex.h"

namespace gl
{
// Translate an index in a view to the texture that owns its backend storage.
// Preserve an unselected array layer for uploads: their z offset carries the
// relative layer and is translated separately by TextureState::toOwnerDepth.
inline OwnerImageIndex GetTextureViewOwnerIndex(TextureType ownerType,
                                                TextureType viewType,
                                                GLuint ownerLevel,
                                                GLuint ownerLayer,
                                                GLuint viewLayers,
                                                const ImageIndex &index)
{
    const OwnerLevel level(ownerLevel + index.getLevelIndex());
    OwnerLayer layer = OwnerImageIndex::kEntireLayer;
    GLint count = index.getLayerCount();
    const bool ownerIsLayered = ownerType == TextureType::_2DArray ||
                                ownerType == TextureType::_2DMultisampleArray ||
                                ownerType == TextureType::CubeMap ||
                                ownerType == TextureType::CubeMapArray ||
                                ownerType == TextureType::_3D;
    const bool viewIsArray = viewType == TextureType::_2DArray ||
                             viewType == TextureType::_2DMultisampleArray ||
                             viewType == TextureType::CubeMapArray;
    if (index.hasLayer() && ownerIsLayered)
    {
        layer = OwnerLayer(ownerLayer + static_cast<GLuint>(index.getLayerIndex()));
    }
    else if (!index.hasLayer() && ownerIsLayered && !viewIsArray &&
             !(ownerType == TextureType::_3D && viewType == TextureType::_3D))
    {
        // A single-layer view needs an explicit owner layer. A whole cube is
        // represented as an entire level only if it spans the owner's cube.
        if (!(ownerType == TextureType::CubeMap && viewType == TextureType::CubeMap &&
              ownerLayer == 0 && viewLayers == 6))
        {
            layer = OwnerLayer(ownerLayer);
            count = static_cast<GLint>(viewLayers);
        }
    }
    if (ownerType == TextureType::CubeMap && viewIsArray && !index.hasLayer())
    {
        // The underlying Vulkan image is a 2D array. Preserve the unselected
        // layer marker and caller's layer count, so an upload's z offset is
        // translated once by toOwnerDepth rather than replaced by ownerLayer.
        ownerType = TextureType::_2DArray;
    }
    return OwnerImageIndex::MakeFromType(ownerType, level, layer, count);
}
}  // namespace gl
#endif  // LIBANGLE_TEXTUREVIEWOWNER_H_
