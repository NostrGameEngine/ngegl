// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_TEXTUREVIEWSTATE_H_
#define LIBANGLE_TEXTUREVIEWSTATE_H_

#include <algorithm>
#include <cstdint>
#include <limits>

namespace gl
{
// The offsets are relative to the storage, not to the immediate parent view.
// Counts describe the subresources visible through this particular texture.
struct TextureViewState
{
    uint32_t minLevel  = 0;
    uint32_t numLevels = 0;
    uint32_t minLayer  = 0;
    uint32_t numLayers = 0;

    static TextureViewState ForStorage(uint32_t levels, uint32_t layers)
    {
        return {0, levels, 0, layers};
    }

    bool makeView(uint32_t firstLevel,
                  uint32_t levelCount,
                  uint32_t firstLayer,
                  uint32_t layerCount,
                  TextureViewState *result) const
    {
        if (!result || firstLevel >= numLevels || firstLayer >= numLayers || levelCount == 0 ||
            layerCount == 0 || firstLevel > std::numeric_limits<uint32_t>::max() - minLevel ||
            firstLayer > std::numeric_limits<uint32_t>::max() - minLayer)
        {
            return false;
        }
        *result = {minLevel + firstLevel, std::min(levelCount, numLevels - firstLevel),
                   minLayer + firstLayer, std::min(layerCount, numLayers - firstLayer)};
        return true;
    }

    bool operator==(const TextureViewState &other) const
    {
        return minLevel == other.minLevel && numLevels == other.numLevels &&
               minLayer == other.minLayer && numLayers == other.numLayers;
    }
};
}  // namespace gl

#endif  // LIBANGLE_TEXTUREVIEWSTATE_H_
