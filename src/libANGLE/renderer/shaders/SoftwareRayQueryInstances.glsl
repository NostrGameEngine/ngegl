// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Initial TLAS traversal for BLAS ranges in shared GPU buffers. The caller
// provides the TLAS buffer, instance records and BLAS traversal implementation.
// Production buffer allocation, generation lifetime and resource lowering are
// not yet implemented. This file alone must never enable GL_NGE_ray_query.

struct SwInstanceRecord
{
    vec4 objectToWorld0;
    vec4 objectToWorld1;
    vec4 objectToWorld2;
    vec4 worldToObject0;
    vec4 worldToObject1;
    vec4 worldToObject2;
    // metadata: mask, custom index, instance flags, BLAS node base.
    uvec4 metadata;
    // blas0: leaf base, primitive count, vertex offset in words, vertex stride in words.
    uvec4 blas0;
    // blas1: index byte offset, index type, reserved, reserved.
    uvec4 blas1;
};

/* SW_WORLD_RESOURCES */

Node swWorldLoadNode(uint index)
{
    Node node;
    node.lo = uintBitsToFloat(swWorld.words[index * 2u]);
    node.hi = uintBitsToFloat(swWorld.words[index * 2u + 1u]);
    return node;
}

SwInstanceRecord swWorldLoadInstance(uint index)
{
    uint offset = tlasRecordOffset + index * 9u;
    SwInstanceRecord record;
    record.objectToWorld0 = uintBitsToFloat(swWorld.words[offset]);
    record.objectToWorld1 = uintBitsToFloat(swWorld.words[offset + 1u]);
    record.objectToWorld2 = uintBitsToFloat(swWorld.words[offset + 2u]);
    record.worldToObject0 = uintBitsToFloat(swWorld.words[offset + 3u]);
    record.worldToObject1 = uintBitsToFloat(swWorld.words[offset + 4u]);
    record.worldToObject2 = uintBitsToFloat(swWorld.words[offset + 5u]);
    record.metadata = swWorld.words[offset + 6u];
    record.blas0 = swWorld.words[offset + 7u];
    record.blas1 = swWorld.words[offset + 8u];
    return record;
}

struct SwWorldRayQuery
{
    SwRayQuery child;
    vec3 origin;
    vec3 direction;
    float tMin;
    float committedT;
    uint flags;
    uint mask;
    uint activeInstance;
    uint committedInstance;
    uint committedCustomIndex;
    uint committedPrimitive;
    uint committedType;
    vec2 committedBarycentrics;
    int currentNode;
    int previousNode;
    bool committedFrontFace;
    bool childActive;
    bool committedValid;
    bool terminated;
};

void swWorldRayQueryInitialize(out SwWorldRayQuery q, vec3 origin, vec3 direction,
                               float tMin, float tMax, uint flags, uint mask)
{
    q.origin = origin;
    q.direction = direction;
    q.tMin = tMin;
    q.committedT = tMax;
    q.flags = flags;
    q.mask = mask & 255u;
    q.activeInstance = 0u;
    q.committedInstance = 0u;
    q.committedCustomIndex = 0u;
    q.committedPrimitive = 0u;
    q.committedType = 0u;
    q.committedBarycentrics = vec2(0);
    q.currentNode = tlasInstanceCount == 0u || q.mask == 0u ? -1 : 0;
    // The GPU builder propagates any invalid descendant to the TLAS root.
    // Never traverse a failed candidate, even before the host consumes status.
    if (q.currentNode == 0 && swWorldLoadNode(0u).lo.w < 0.0)
        q.currentNode = -1;
    q.previousNode = -1;
    q.committedFrontFace = false;
    q.childActive = false;
    q.committedValid = false;
    q.terminated = false;
}

bool swWorldRayQueryBox(SwWorldRayQuery q, vec3 lo, vec3 hi)
{
    if (any(greaterThan(lo, hi))) return false;
    float low = q.tMin;
    float high = q.committedT;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (q.direction[axis] == 0.0)
        {
            if (q.origin[axis] < lo[axis] || q.origin[axis] > hi[axis]) return false;
        }
        else
        {
            float a = (lo[axis] - q.origin[axis]) / q.direction[axis];
            float b = (hi[axis] - q.origin[axis]) / q.direction[axis];
            low = max(low, min(a, b));
            high = min(high, max(a, b));
            if (low > high) return false;
        }
    }
    return true;
}

void swWorldRayQueryMerge(inout SwWorldRayQuery q)
{
    if (!q.child.committedValid || q.child.committedT > q.committedT) return;
    q.committedT = q.child.committedT;
    q.committedInstance = q.activeInstance;
    q.committedCustomIndex = swWorldLoadInstance(q.activeInstance).metadata.y;
    q.committedPrimitive = q.child.committedPrimitive;
    q.committedType = q.child.committedType;
    q.committedBarycentrics = q.child.committedBarycentrics;
    q.committedFrontFace = q.child.committedFrontFace;
    q.committedValid = true;
}

void swWorldRayQueryConfirm(inout SwWorldRayQuery q)
{
    if (!q.childActive || q.terminated) return;
    swRayQueryCommit(q.child);
    swWorldRayQueryMerge(q);
    if (q.child.terminated) q.terminated = true;
}

void swWorldRayQueryGenerate(inout SwWorldRayQuery q, float hitT)
{
    if (!q.childActive || q.terminated) return;
    swRayQueryGenerateIntersection(q.child, hitT);
    swWorldRayQueryMerge(q);
    if (q.child.terminated) q.terminated = true;
}

void swWorldRayQueryTerminate(inout SwWorldRayQuery q)
{
    if (q.childActive) swRayQueryTerminate(q.child);
    q.terminated = true;
}

bool swWorldRayQueryProceed(inout SwWorldRayQuery q)
{
    if (q.terminated) return false;
    while (true)
    {
        if (q.childActive)
        {
            bool candidate = swRayQueryProceed(q.child);
            swWorldRayQueryMerge(q);
            if (q.child.terminated)
            {
                q.terminated = true;
                return false;
            }
            if (candidate) return true;
            q.childActive = false;
        }
        if (q.currentNode < 0) return false;
        int current = q.currentNode;
        int parent = current == 0 ? -1 : (current - 1) / 2;
        int next = parent;
        if (q.previousNode == parent)
        {
            Node node = swWorldLoadNode(uint(current));
            if (swWorldRayQueryBox(q, node.lo.xyz, node.hi.xyz))
            {
                if (uint(current) < tlasLeafBase)
                {
                    next = 2 * current + 1;
                }
                else
                {
                    uint index = uint(current) - tlasLeafBase;
                    if (index < tlasInstanceCount)
                    {
                        SwInstanceRecord record = swWorldLoadInstance(index);
                        if ((q.mask & record.metadata.x & 255u) != 0u)
                        {
                            vec4 point = vec4(q.origin, 1.0);
                            vec4 vector = vec4(q.direction, 0.0);
                            vec3 localOrigin = vec3(dot(record.worldToObject0, point),
                                                    dot(record.worldToObject1, point),
                                                    dot(record.worldToObject2, point));
                            vec3 localDirection = vec3(dot(record.worldToObject0, vector),
                                                       dot(record.worldToObject1, vector),
                                                       dot(record.worldToObject2, vector));
                            swRayQueryInitialize(q.child, localOrigin, localDirection, q.tMin,
                                                 q.committedT, q.flags, false);
                            q.child.instanceFlags = record.metadata.z;
                            q.child.nodeBase = record.metadata.w;
                            q.child.leafBase = record.blas0.x;
                            q.child.primitiveCount = record.blas0.y;
                            q.child.vertexOffsetWords = record.blas0.z;
                            q.child.vertexStrideWords = record.blas0.w;
                            q.child.indexOffsetBytes = record.blas1.x;
                            q.child.indexType = record.blas1.y;
                            q.child.currentNode = record.blas0.y == 0u ? -1 : 0;
                            q.activeInstance = index;
                            q.childActive = true;
                        }
                    }
                }
            }
        }
        else if (uint(current) < tlasLeafBase && q.previousNode == 2 * current + 1)
        {
            next = 2 * current + 2;
        }
        q.previousNode = current;
        q.currentNode = next;
    }
}

// Accessors used by software lowering. As in EXT_ray_query, callers must only
// inspect a candidate or committed hit for which the requested data is defined.
// A BLAS currently contains one geometry and NGE's instance API has no SBT
// offset parameter; both corresponding values are therefore zero.
uint swWorldGetIntersectionType(SwWorldRayQuery q, bool committed)
{
    return committed ? (q.committedValid ? q.committedType : 0u)
                     : (q.child.candidateAABB ? 1u : 0u);
}
float swWorldGetRayTMin(SwWorldRayQuery q) { return q.tMin; }
uint swWorldGetRayFlags(SwWorldRayQuery q) { return q.flags; }
vec3 swWorldGetWorldRayOrigin(SwWorldRayQuery q) { return q.origin; }
vec3 swWorldGetWorldRayDirection(SwWorldRayQuery q) { return q.direction; }
float swWorldGetIntersectionT(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedT : q.child.candidateT;
}
uint swWorldGetIntersectionInstanceId(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedInstance : q.activeInstance;
}
uint swWorldGetIntersectionCustomIndex(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedCustomIndex : swWorldLoadInstance(q.activeInstance).metadata.y;
}
uint swWorldGetIntersectionGeometryIndex(SwWorldRayQuery q, bool committed) { return 0u; }
uint swWorldGetIntersectionSbtRecordOffset(SwWorldRayQuery q, bool committed) { return 0u; }
uint swWorldGetIntersectionPrimitiveIndex(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedPrimitive : q.child.candidatePrimitive;
}
vec2 swWorldGetIntersectionBarycentrics(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedBarycentrics : q.child.candidateBarycentrics;
}
bool swWorldGetIntersectionFrontFace(SwWorldRayQuery q, bool committed)
{
    return committed ? q.committedFrontFace : q.child.candidateFrontFace;
}
bool swWorldGetCandidateAabbOpaque(SwWorldRayQuery q) { return q.child.candidateOpaque; }

mat4x3 swWorldRowsToMatrix(vec4 row0, vec4 row1, vec4 row2)
{
    return mat4x3(vec3(row0.x, row1.x, row2.x), vec3(row0.y, row1.y, row2.y),
                  vec3(row0.z, row1.z, row2.z), vec3(row0.w, row1.w, row2.w));
}
mat4x3 swWorldGetObjectToWorld(SwWorldRayQuery q, bool committed)
{
    SwInstanceRecord instance = swWorldLoadInstance(swWorldGetIntersectionInstanceId(q, committed));
    return swWorldRowsToMatrix(instance.objectToWorld0, instance.objectToWorld1,
                               instance.objectToWorld2);
}
mat4x3 swWorldGetWorldToObject(SwWorldRayQuery q, bool committed)
{
    SwInstanceRecord instance = swWorldLoadInstance(swWorldGetIntersectionInstanceId(q, committed));
    return swWorldRowsToMatrix(instance.worldToObject0, instance.worldToObject1,
                               instance.worldToObject2);
}
vec3 swWorldGetObjectRayOrigin(SwWorldRayQuery q, bool committed)
{
    return swWorldGetWorldToObject(q, committed) * vec4(q.origin, 1.0);
}
vec3 swWorldGetObjectRayDirection(SwWorldRayQuery q, bool committed)
{
    return swWorldGetWorldToObject(q, committed) * vec4(q.direction, 0.0);
}
