// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Initial software ray-query traversal. The generated shader supplies
// tree.nodes[], default BLAS layout uniforms and readTriangleVertexForBlas().
// A leaf's lo.w encodes geometry type and opacity as exact integers: 0 nonopaque
// triangle, 1 nonopaque AABB, 2 opaque triangle, 3 opaque AABB. This is not
// yet a complete GL_NGE_ray_query implementation: full instance metadata,
// robust intersection arithmetic and backend resource lowering are still required.

// A backend supplies these resource operations to select the acceleration
// structure belonging to a query. The defaults preserve the single-scene
// reference harness until the compiler provides its own bindings.
#ifndef SW_RAY_LOAD_NODE
#define SW_RAY_LOAD_NODE(scene, index) tree.nodes[index]
#endif
#ifndef SW_RAY_LOAD_VERTEX
#define SW_RAY_LOAD_VERTEX(scene, element, vertexOffset, vertexStride, indexOffset, indexType) \
    readTriangleVertexForBlas(element, vertexOffset, vertexStride, indexOffset, indexType)
#endif

struct SwRayQuery
{
    uint scene;
    vec3 origin;
    vec3 direction;
    float tMin;
    float committedT;
    uint flags;
    uint instanceFlags;
    uint nodeBase;
    uint leafBase;
    uint primitiveCount;
    uint vertexOffsetWords;
    uint vertexStrideWords;
    uint indexOffsetBytes;
    uint indexType;
    uint committedPrimitive;
    uint candidatePrimitive;
    uint committedType;
    vec2 committedBarycentrics;
    vec2 candidateBarycentrics;
    float candidateT;
    int currentNode;
    int previousNode;
    bool committedFrontFace;
    bool candidateFrontFace;
    bool candidateValid;
    bool candidateAABB;
    bool candidateOpaque;
    bool committedValid;
    bool geometryOpaque;
    bool terminated;
};

void swRayQueryInitializeRange(out SwRayQuery q, vec3 origin, vec3 direction,
                               float tMin, float tMax, uint flags, bool geometryOpaque,
                               uint scene, uint nodeBase, uint leafBaseValue,
                               uint primitiveCountValue, uint vertexOffsetValue,
                               uint vertexStrideValue, uint indexOffsetValue, uint indexTypeValue)
{
    q.scene = scene;
    q.origin = origin;
    q.direction = direction;
    q.tMin = tMin;
    q.committedT = tMax;
    q.flags = flags;
    q.instanceFlags = 0u;
    q.nodeBase = nodeBase;
    q.leafBase = leafBaseValue;
    q.primitiveCount = primitiveCountValue;
    q.vertexOffsetWords = vertexOffsetValue;
    q.vertexStrideWords = vertexStrideValue;
    q.indexOffsetBytes = indexOffsetValue;
    q.indexType = indexTypeValue;
    q.committedPrimitive = 0u;
    q.candidatePrimitive = 0u;
    q.committedType = 0u;
    q.committedBarycentrics = vec2(0);
    q.candidateBarycentrics = vec2(0);
    q.candidateT = tMax;
    q.currentNode = primitiveCountValue == 0u ? -1 : 0;
    q.previousNode = -1;
    q.committedFrontFace = false;
    q.candidateFrontFace = false;
    q.candidateValid = false;
    q.candidateAABB = false;
    q.candidateOpaque = false;
    q.committedValid = false;
    q.geometryOpaque = geometryOpaque;
    q.terminated = false;
}

#ifndef SW_RAY_NO_SINGLE_BLAS_WRAPPER
// The standalone reference harness supplies these values as uniforms.  World
// traversal passes its instance record directly and does not require them.
void swRayQueryInitialize(out SwRayQuery q, vec3 origin, vec3 direction,
                          float tMin, float tMax, uint flags, bool geometryOpaque)
{
    swRayQueryInitializeRange(q, origin, direction, tMin, tMax, flags, geometryOpaque,
                              0u, 0u, leafBase, primitiveCount, vertexOffsetWords,
                              vertexStrideWords, indexOffsetBytes, indexType);
}
#endif

float swRayQuerySlabDistance(float bound, float origin, float direction)
{
    float difference = bound - origin;
    if (isinf(difference) && abs(direction) >= 1.0)
    {
        // A finite difference outside the float range can yield a finite
        // ray parameter. Halve both sides before subtracting and dividing.
        float halfDifference = bound * 0.5 - origin * 0.5;
        return halfDifference / (direction * 0.5);
    }
    return difference / direction;
}

bool swRayQueryBox(vec3 origin, vec3 direction, float loT, float hiT, vec3 lo, vec3 hi)
{
    if (any(greaterThan(lo, hi))) return false;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (direction[axis] == 0.0)
        {
            if (origin[axis] < lo[axis] || origin[axis] > hi[axis]) return false;
        }
        else
        {
            float a = swRayQuerySlabDistance(lo[axis], origin[axis], direction[axis]);
            float b = swRayQuerySlabDistance(hi[axis], origin[axis], direction[axis]);
            loT = max(loT, min(a, b));
            hiT = min(hiT, max(a, b));
            if (loT > hiT) return false;
        }
    }
    return true;
}

void swRayQueryCommit(inout SwRayQuery q)
{
    if (!q.candidateValid || q.candidateAABB) return;
    q.committedT = q.candidateT;
    q.committedPrimitive = q.candidatePrimitive;
    q.committedBarycentrics = q.candidateBarycentrics;
    q.committedFrontFace = q.candidateFrontFace;
    q.committedType = 1u;
    q.committedValid = true;
    q.candidateValid = false;
    if ((q.flags & 4u) != 0u) q.terminated = true;
}

void swRayQueryGenerateIntersection(inout SwRayQuery q, float hitT)
{
    if (!q.candidateValid || !q.candidateAABB || q.terminated ||
        !(hitT >= q.tMin && hitT <= q.committedT)) return;
    q.committedT = hitT;
    q.committedPrimitive = q.candidatePrimitive;
    q.committedType = 2u;
    q.committedValid = true;
    if ((q.flags & 4u) != 0u) q.terminated = true;
}

void swRayQueryTerminate(inout SwRayQuery q)
{
    q.candidateValid = false;
    q.terminated = true;
}

// Exact sign of a product of two finite IEEE-754 floats. The normalized
// 64-bit pair is stored as two uints, so no 64-bit shader arithmetic or
// extensions are required. Zero is represented by exponent -1024.
void swRayQueryExactProduct(float a, float b, out int exponent, out uvec2 significand,
                            out bool negative)
{
    uint x = floatBitsToUint(a), y = floatBitsToUint(b);
    negative = ((x ^ y) & 0x80000000u) != 0u;
    uint ex = (x >> 23u) & 255u, ey = (y >> 23u) & 255u;
    uint mx = (x & 0x7fffffu) | (ex != 0u ? 0x800000u : 0u);
    uint my = (y & 0x7fffffu) | (ey != 0u ? 0x800000u : 0u);
    uint hi, lo;
    umulExtended(mx, my, hi, lo);
    if ((hi | lo) == 0u)
    {
        exponent = -1024;
        significand = uvec2(0u);
        negative = false;
        return;
    }
    int highest = hi != 0u ? 32 + findMSB(hi) : findMSB(lo);
    exponent = int(max(ex, 1u)) + int(max(ey, 1u)) + highest;
    int shift = 63 - highest;
    if (shift >= 32)
        significand = uvec2(lo << uint(shift - 32), 0u);
    else
        significand = uvec2((hi << uint(shift)) | (lo >> uint(32 - shift)), lo << uint(shift));
}

int swRayQueryExactEdgeSign(float a, float b, float c, float d)
{
    int expA, expB; uvec2 sigA, sigB; bool negA, negB;
    swRayQueryExactProduct(a, b, expA, sigA, negA);
    swRayQueryExactProduct(c, d, expB, sigB, negB);
    if (expA == -1024 && expB == -1024) return 0;
    if (expA == -1024) return negB ? 1 : -1;
    if (expB == -1024) return negA ? -1 : 1;
    if (negA != negB) return negA ? -1 : 1;
    int comparison = expA != expB ? (expA > expB ? 1 : -1) :
                     sigA.x != sigB.x ? (sigA.x > sigB.x ? 1 : -1) :
                     sigA.y != sigB.y ? (sigA.y > sigB.y ? 1 : -1) : 0;
    return negA ? -comparison : comparison;
}

float swRayQueryEdge(float a, float b, float c, float d)
{
    float productA = a * b, productB = c * d;
    float edge = productA - productB;
    // Fast path is safely away from zero. Close to an edge, compare the
    // products exactly, avoiding backend-dependent fused multiply-add signs.
    if (abs(edge) > (abs(productA) + abs(productB)) * 0.00000095367431640625)
        return edge;
    int exactSign = swRayQueryExactEdgeSign(a, b, c, d);
    if (exactSign == 0) return 0.0;
    if ((edge > 0.0 && exactSign > 0) || (edge < 0.0 && exactSign < 0)) return edge;
    return float(exactSign) * max(abs(edge), 1.17549435e-38);
}

// Project along the dominant ray direction and normalize each projected axis
// before evaluating edge functions. Independent scaling preserves their sign
// while avoiding avoidable underflow for tiny, representable triangles.
// This is still an initial implementation: a complete floating-point error
// contract and cross-device tests are required before exposing the fallback.
bool swRayQueryTriangleIntersection(SwRayQuery q, vec3 a, vec3 b, vec3 c,
                                    out float hitT, out vec2 barycentrics,
                                    out bool frontFace)
{
    vec3 absoluteDirection = abs(q.direction);
    int kz = absoluteDirection.x >= absoluteDirection.y && absoluteDirection.x >= absoluteDirection.z
                 ? 0 : (absoluteDirection.y >= absoluteDirection.z ? 1 : 2);
    if (q.direction[kz] == 0.0) return false;
    int kx = (kz + 1) % 3;
    int ky = (kx + 1) % 3;
    if (q.direction[kz] < 0.0) { int temp = kx; kx = ky; ky = temp; }
    vec3 pa = a - q.origin, pb = b - q.origin, pc = c - q.origin;
    vec2 shear = vec2(q.direction[kx], q.direction[ky]) / q.direction[kz];
    vec2 aa = vec2(pa[kx], pa[ky]) - shear * pa[kz];
    vec2 bb = vec2(pb[kx], pb[ky]) - shear * pb[kz];
    vec2 cc = vec2(pc[kx], pc[ky]) - shear * pc[kz];
    vec2 scale = max(abs(aa), max(abs(bb), abs(cc)));
    if (any(equal(scale, vec2(0.0))) || any(isnan(scale)) || any(isinf(scale))) return false;
    // Power-of-two scaling avoids the extra rounding from arbitrary per-face
    // divisors, which can turn a shared edge into a crack. A complete
    // watertightness contract still requires cross-device verification.
    ivec2 exponent;
    frexp(scale, exponent);
    aa = ldexp(aa, -exponent);
    bb = ldexp(bb, -exponent);
    cc = ldexp(cc, -exponent);
    float u = swRayQueryEdge(cc.x, bb.y, cc.y, bb.x);
    float v = swRayQueryEdge(aa.x, cc.y, aa.y, cc.x);
    float w = swRayQueryEdge(bb.x, aa.y, bb.y, aa.x);
    if ((min(u, min(v, w)) < 0.0 && max(u, max(v, w)) > 0.0)) return false;
    float determinant = u + v + w;
    if (determinant == 0.0 || isnan(determinant)) return false;
    frontFace = (determinant > 0.0) != ((q.instanceFlags & 2u) != 0u);
    bool culled = (q.instanceFlags & 1u) == 0u &&
                  ((frontFace && (q.flags & 32u) != 0u) ||
                   (!frontFace && (q.flags & 16u) != 0u));
    if (culled) return false;
    vec3 weights = vec3(u, v, w) / determinant;
    hitT = dot(weights, vec3(pa[kz], pb[kz], pc[kz])) / q.direction[kz];
    barycentrics = weights.yz;
    return hitT >= q.tMin && hitT <= q.committedT;
}

bool swRayQueryProceed(inout SwRayQuery q)
{
    q.candidateValid = false;
    if (q.terminated) return false;
    while (q.currentNode >= 0)
    {
        int current = q.currentNode;
        int parent = current == 0 ? -1 : (current - 1) / 2;
        int next = parent;
        if (q.previousNode == parent)
        {
            Node node = SW_RAY_LOAD_NODE(q.scene, q.nodeBase + uint(current));
            if (swRayQueryBox(q.origin, q.direction, q.tMin, q.committedT, node.lo.xyz, node.hi.xyz))
            {
                if (uint(current) < q.leafBase)
                {
                    next = 2 * current + 1;
                }
                else
                {
                    uint primitive = uint(current) - q.leafBase;
                    bool aabb = node.lo.w == 1.0 || node.lo.w == 3.0;
                    bool geometryOpaque = q.geometryOpaque || node.lo.w >= 2.0;
                    if ((q.instanceFlags & 4u) != 0u) geometryOpaque = true;
                    if ((q.instanceFlags & 8u) != 0u) geometryOpaque = false;
                    bool opaque = (q.flags & 1u) != 0u ||
                                  ((q.flags & 2u) == 0u && geometryOpaque);
                    bool skipped = (aabb && (q.flags & 512u) != 0u) ||
                                   (!aabb && (q.flags & 256u) != 0u) ||
                                   (opaque && (q.flags & 64u) != 0u) ||
                                   (!opaque && (q.flags & 128u) != 0u);
                    if (primitive < q.primitiveCount && !skipped && aabb)
                    {
                        q.candidatePrimitive = primitive;
                        q.candidateAABB = true;
                        q.candidateOpaque = opaque;
                        q.candidateValid = true;
                        q.previousNode = current;
                        q.currentNode = next;
                        return true;
                    }
                    if (primitive < q.primitiveCount && !skipped && !aabb)
                    {
                        vec3 a = SW_RAY_LOAD_VERTEX(q.scene, 3u * primitive, q.vertexOffsetWords,
                            q.vertexStrideWords, q.indexOffsetBytes, q.indexType);
                        vec3 b = SW_RAY_LOAD_VERTEX(q.scene, 3u * primitive + 1u, q.vertexOffsetWords,
                            q.vertexStrideWords, q.indexOffsetBytes, q.indexType);
                        vec3 c = SW_RAY_LOAD_VERTEX(q.scene, 3u * primitive + 2u, q.vertexOffsetWords,
                            q.vertexStrideWords, q.indexOffsetBytes, q.indexType);
                        float distance;
                        vec2 barycentrics;
                        bool frontFace;
                        if (swRayQueryTriangleIntersection(q, a, b, c, distance, barycentrics, frontFace))
                        {
                            q.candidateT = distance;
                            q.candidatePrimitive = primitive;
                            q.candidateAABB = false;
                            q.candidateOpaque = opaque;
                            q.candidateBarycentrics = barycentrics;
                            q.candidateFrontFace = frontFace;
                            q.candidateValid = true;
                            q.previousNode = current;
                            q.currentNode = next;
                            if (!opaque) return true;
                            swRayQueryCommit(q);
                            if (q.terminated) return false;
                            continue;
                        }
                    }
                }
            }
        }
        else if (uint(current) < q.leafBase && q.previousNode == 2 * current + 1)
        {
            next = 2 * current + 2;
        }
        q.previousNode = current;
        q.currentNode = next;
    }
    return false;
}
