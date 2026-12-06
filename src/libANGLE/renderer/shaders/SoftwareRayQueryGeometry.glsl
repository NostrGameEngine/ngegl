// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Read the immutable geometry and index snapshots of one software BLAS. The
// caller supplies word-level buffer access for the selected scene. The build
// path validates buffer ranges and marks a generation invalid if a GPU-provided
// index exceeds the input vertex count before traversal is allowed.

uint swRayReadVertexIndex(uint scene, uint element, uint indexOffsetBytes, uint indexType)
{
    if (indexType == 0u)
        return element;

    uint byteOffset = indexOffsetBytes + element * (indexType == 1u ? 2u : 4u);
    uint word = SW_RAY_LOAD_INDEX_WORD(scene, byteOffset >> 2u);
    return indexType == 1u ? (word >> ((byteOffset & 2u) * 8u)) & 0xffffu : word;
}

vec3 swRayReadVertex(uint scene, uint element, uint vertexOffsetWords, uint vertexStrideWords,
                     uint indexOffsetBytes, uint indexType)
{
    uint vertex = swRayReadVertexIndex(scene, element, indexOffsetBytes, indexType);
    uint offset = vertexOffsetWords + vertex * vertexStrideWords;
    return uintBitsToFloat(uvec3(SW_RAY_LOAD_GEOMETRY_WORD(scene, offset),
                                  SW_RAY_LOAD_GEOMETRY_WORD(scene, offset + 1u),
                                  SW_RAY_LOAD_GEOMETRY_WORD(scene, offset + 2u)));
}
