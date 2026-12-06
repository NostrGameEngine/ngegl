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
    // blas1: index byte offset, index type, build status, has inverse exponents.
    uvec4 blas1;
    ivec3 inverseExponents[3];
};

/* SW_WORLD_RESOURCES */

#ifndef SW_WORLD_LOAD_WORD
#define SW_WORLD_LOAD_WORD(scene, index) swWorld.words[index]
#endif
#ifndef SW_WORLD_LEAF_BASE
#define SW_WORLD_LEAF_BASE(scene) tlasLeafBase
#endif
#ifndef SW_WORLD_INSTANCE_COUNT
#define SW_WORLD_INSTANCE_COUNT(scene) tlasInstanceCount
#endif
#ifndef SW_WORLD_RECORD_OFFSET
#define SW_WORLD_RECORD_OFFSET(scene) tlasRecordOffset
#endif

Node swWorldLoadNode(uint scene, uint index)
{
    Node node;
    node.lo = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, index * 2u));
    node.hi = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, index * 2u + 1u));
    return node;
}

SwInstanceRecord swWorldLoadInstance(uint scene, uint index)
{
    uint offset = SW_WORLD_RECORD_OFFSET(scene) + index * 9u;
    SwInstanceRecord record;
    record.objectToWorld0 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset));
    record.objectToWorld1 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset + 1u));
    record.objectToWorld2 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset + 2u));
    record.worldToObject0 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset + 3u));
    record.worldToObject1 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset + 4u));
    record.worldToObject2 = uintBitsToFloat(SW_WORLD_LOAD_WORD(scene, offset + 5u));
    record.metadata = SW_WORLD_LOAD_WORD(scene, offset + 6u);
    record.blas0 = SW_WORLD_LOAD_WORD(scene, offset + 7u);
    record.blas1 = SW_WORLD_LOAD_WORD(scene, offset + 8u);
    for (uint row = 0u; row < 3u; ++row)
        record.inverseExponents[row] = ivec3(0);
    if (record.blas1.w != 0u)
    {
        uint exponentOffset = SW_WORLD_RECORD_OFFSET(scene) +
                              SW_WORLD_INSTANCE_COUNT(scene) * 9u + index * 3u;
        for (uint row = 0u; row < 3u; ++row)
            record.inverseExponents[row] = ivec3(SW_WORLD_LOAD_WORD(scene, exponentOffset + row).xyz);
    }
    return record;
}

// Compatibility wrapper for the single-scene reference harness.
SwInstanceRecord swWorldLoadInstance(uint index) { return swWorldLoadInstance(0u, index); }

struct SwWideFloat
{
    float fraction;
    int exponent;
};

SwWideFloat swWideFromFloat(float value)
{
    uint bits = floatBitsToUint(value);
    uint mantissa = bits & 0x7fffffu;
    int exponent = int((bits >> 23u) & 255u);
    if (exponent == 0)
    {
        if (mantissa == 0u)
            return SwWideFloat(value, -1000);
        int shift = 23 - findMSB(mantissa);
        mantissa = (mantissa << uint(shift)) & 0x7fffffu;
        exponent = 1 - shift;
    }
    float fraction = uintBitsToFloat((bits & 0x80000000u) | 0x3f000000u | mantissa);
    return SwWideFloat(fraction, exponent - 126);
}

float swWideAlign(SwWideFloat value, int exponent)
{
    int shift = value.exponent - exponent;
    return shift < -126 ? 0.0 : ldexp(value.fraction, shift);
}

SwWideFloat swWideAdd(SwWideFloat a, SwWideFloat b)
{
    int exponent = max(a.exponent, b.exponent);
    SwWideFloat sum = swWideFromFloat(swWideAlign(a, exponent) + swWideAlign(b, exponent));
    if (sum.fraction != 0.0)
        sum.exponent += exponent;
    return sum;
}

float swWideToFloat(SwWideFloat value)
{
    if (value.fraction == 0.0)
        return value.fraction;
    uint bits = floatBitsToUint(value.fraction);
    uint sign = bits & 0x80000000u;
    if (value.exponent > 128)
        return uintBitsToFloat(sign | 0x7f800000u);
    if (value.exponent >= -125)
        return uintBitsToFloat(sign | (uint(value.exponent + 126) << 23u) | (bits & 0x7fffffu));
    if (value.exponent < -149)
        return uintBitsToFloat(sign);
    uint mantissa = uint(roundEven(ldexp(abs(value.fraction), value.exponent + 149)));
    return uintBitsToFloat(sign | mantissa);
}

float swFloatWithBinaryExponent(float value, int exponent)
{
    if (exponent == 0 || isinf(value))
        return value;
    SwWideFloat wide = swWideFromFloat(value);
    wide.exponent += exponent;
    return swWideToFloat(wide);
}

SwWideFloat swWorldWideDot(vec3 row, vec3 vector, ivec3 exponentCorrection)
{
    SwWideFloat terms[3];
    for (int i = 0; i < 3; ++i)
    {
        SwWideFloat a = swWideFromFloat(row[i]);
        SwWideFloat b = swWideFromFloat(vector[i]);
        terms[i] = swWideFromFloat(a.fraction * b.fraction);
        if (terms[i].fraction != 0.0)
            terms[i].exponent += a.exponent + b.exponent + exponentCorrection[i];
    }
    // Add the largest terms first. Combining a small term with one large
    // product before a cancellation would lose the small term.
    int least = terms[0].exponent <= terms[1].exponent ? 0 : 1;
    if (terms[2].exponent < terms[least].exponent)
        least = 2;
    return swWideAdd(swWideAdd(terms[(least + 1) % 3], terms[(least + 2) % 3]), terms[least]);
}

vec3 swWorldLinearTransform(SwInstanceRecord instance, vec3 vector)
{
    return vec3(dot(instance.worldToObject0.xyz, vector),
                dot(instance.worldToObject1.xyz, vector),
                dot(instance.worldToObject2.xyz, vector));
}

vec3 swWorldTransformDirection(SwInstanceRecord instance, vec3 direction, out int parameterScale)
{
    parameterScale = 0;
    vec3 transformed = swWorldLinearTransform(instance, direction);
    uvec3 magnitude = floatBitsToUint(transformed) & uvec3(0x7fffffffu);
    uint largestMagnitude = max(magnitude.x, max(magnitude.y, magnitude.z));
    if (instance.blas1.w == 0u && largestMagnitude >= 0x00800000u &&
        largestMagnitude < 0x7f800000u)
        return transformed;

    SwWideFloat x = swWorldWideDot(instance.worldToObject0.xyz, direction,
                                  instance.inverseExponents[0]);
    SwWideFloat y = swWorldWideDot(instance.worldToObject1.xyz, direction,
                                  instance.inverseExponents[1]);
    SwWideFloat z = swWorldWideDot(instance.worldToObject2.xyz, direction,
                                  instance.inverseExponents[2]);
    int largest = max(x.exponent, max(y.exponent, z.exponent));
    if (largest > 128 || (largest < -125 && largest > -1000))
    {
        // Keep the child direction finite with a change of ray parameter.
        // Traversal and its candidate interval scale by the inverse factor.
        parameterScale = largest;
        x.exponent -= largest;
        y.exponent -= largest;
        z.exponent -= largest;
    }
    return vec3(swWideToFloat(x), swWideToFloat(y), swWideToFloat(z));
}

vec3 swWorldTransformOrigin(SwInstanceRecord instance, vec3 origin)
{
    // Subtract the forward translation before applying the inverse linear
    // transform. A homogeneous dot can overflow before cancelling it.
    vec3 translation = vec3(instance.objectToWorld0.w, instance.objectToWorld1.w,
                            instance.objectToWorld2.w);
    vec3 relative = origin - translation;
    vec3 transformed = swWorldLinearTransform(instance, relative);
    if (instance.blas1.w == 0u && !any(isinf(transformed)) && !any(isnan(transformed)))
        return transformed;

    // Scale only the differences that overflow. Their exponents are
    // restored in the wide dot products, independently of the other axes.
    ivec3 correction = ivec3(0);
    for (int i = 0; i < 3; ++i)
    {
        if (isinf(relative[i]))
        {
            relative[i] = origin[i] * 0.5 - translation[i] * 0.5;
            correction[i] = 1;
        }
    }
    return vec3(swWideToFloat(swWorldWideDot(instance.worldToObject0.xyz, relative,
                                            instance.inverseExponents[0] + correction)),
                swWideToFloat(swWorldWideDot(instance.worldToObject1.xyz, relative,
                                            instance.inverseExponents[1] + correction)),
                swWideToFloat(swWorldWideDot(instance.worldToObject2.xyz, relative,
                                            instance.inverseExponents[2] + correction)));
}

struct SwWorldRayQuery
{
    uint scene;
    SwRayQuery child;
    vec3 origin;
    vec3 direction;
    float tMin;
    float committedT;
    int childParameterScale;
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

void swWorldRayQueryInitializeScene(out SwWorldRayQuery q, vec3 origin, vec3 direction,
                                    float tMin, float tMax, uint flags, uint mask, uint scene)
{
    q.scene = scene;
    q.origin = origin;
    q.direction = direction;
    q.tMin = tMin;
    q.committedT = tMax;
    q.childParameterScale = 0;
    q.flags = flags;
    q.mask = mask & 255u;
    q.activeInstance = 0u;
    q.committedInstance = 0u;
    q.committedCustomIndex = 0u;
    q.committedPrimitive = 0u;
    q.committedType = 0u;
    q.committedBarycentrics = vec2(0);
    q.currentNode = SW_WORLD_INSTANCE_COUNT(scene) == 0u || q.mask == 0u ? -1 : 0;
    // The GPU builder propagates any invalid descendant to the TLAS root.
    // Never traverse a failed candidate, even before the host consumes status.
    if (q.currentNode == 0 && swWorldLoadNode(scene, 0u).lo.w < 0.0)
        q.currentNode = -1;
    q.previousNode = -1;
    q.committedFrontFace = false;
    q.childActive = false;
    q.committedValid = false;
    q.terminated = false;
}

// Match rayQueryInitializeEXT argument order so lowering can preserve argument
// evaluation and bind the acceleration structure as its internal scene ID.
void swWorldRayQueryInitializeEXT(inout SwWorldRayQuery q, uint scene, uint flags, uint mask,
                                  vec3 origin, float tMin, vec3 direction, float tMax)
{
    swWorldRayQueryInitializeScene(q, origin, direction, tMin, tMax, flags, mask, scene);
}

void swWorldRayQueryInitialize(out SwWorldRayQuery q, vec3 origin, vec3 direction,
                               float tMin, float tMax, uint flags, uint mask)
{
    swWorldRayQueryInitializeScene(q, origin, direction, tMin, tMax, flags, mask, 0u);
}

void swWorldRayQueryMerge(inout SwWorldRayQuery q)
{
    if (!q.child.committedValid) return;
    float worldT = swFloatWithBinaryExponent(q.child.committedT, -q.childParameterScale);
    // Ray distances are nonnegative. Compare their encodings to preserve
    // the order of subnormal hits on devices that flush float operations.
    if ((floatBitsToUint(worldT) & 0x7fffffffu) >
        (floatBitsToUint(q.committedT) & 0x7fffffffu)) return;
    q.committedT = worldT;
    q.committedInstance = q.activeInstance;
    q.committedCustomIndex = swWorldLoadInstance(q.scene, q.activeInstance).metadata.y;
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
    swRayQueryGenerateIntersection(q.child, swFloatWithBinaryExponent(hitT, q.childParameterScale));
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
            Node node = swWorldLoadNode(q.scene, uint(current));
            if (swRayQueryBox(q.origin, q.direction, q.tMin, q.committedT, node.lo.xyz, node.hi.xyz))
            {
                if (uint(current) < SW_WORLD_LEAF_BASE(q.scene))
                {
                    next = 2 * current + 1;
                }
                else
                {
                    uint index = uint(current) - SW_WORLD_LEAF_BASE(q.scene);
                    if (index < SW_WORLD_INSTANCE_COUNT(q.scene))
                    {
                        SwInstanceRecord record = swWorldLoadInstance(q.scene, index);
                        if ((q.mask & record.metadata.x & 255u) != 0u)
                        {
                            vec3 localOrigin = swWorldTransformOrigin(record, q.origin);
                            vec3 localDirection = swWorldTransformDirection(record, q.direction,
                                                                           q.childParameterScale);
                            swRayQueryInitializeRange(
                                q.child, localOrigin, localDirection,
                                swFloatWithBinaryExponent(q.tMin, q.childParameterScale),
                                swFloatWithBinaryExponent(q.committedT, q.childParameterScale),
                                q.flags, false, q.scene, record.metadata.w, record.blas0.x,
                                record.blas0.y, record.blas0.z, record.blas0.w, record.blas1.x,
                                record.blas1.y);
                            q.child.instanceFlags = record.metadata.z;
                            q.activeInstance = index;
                            q.childActive = true;
                        }
                    }
                }
            }
        }
        else if (uint(current) < SW_WORLD_LEAF_BASE(q.scene) && q.previousNode == 2 * current + 1)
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
    return committed ? q.committedT :
        swFloatWithBinaryExponent(q.child.candidateT, -q.childParameterScale);
}
int swWorldGetIntersectionInstanceId(SwWorldRayQuery q, bool committed)
{
    return int(committed ? q.committedInstance : q.activeInstance);
}
int swWorldGetIntersectionCustomIndex(SwWorldRayQuery q, bool committed)
{
    return int(committed ? q.committedCustomIndex : swWorldLoadInstance(q.scene, q.activeInstance).metadata.y);
}
int swWorldGetIntersectionGeometryIndex(SwWorldRayQuery q, bool committed) { return 0; }
uint swWorldGetIntersectionSbtRecordOffset(SwWorldRayQuery q, bool committed) { return 0u; }
int swWorldGetIntersectionPrimitiveIndex(SwWorldRayQuery q, bool committed)
{
    return int(committed ? q.committedPrimitive : q.child.candidatePrimitive);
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
    SwInstanceRecord instance = swWorldLoadInstance(q.scene, uint(swWorldGetIntersectionInstanceId(q, committed)));
    return swWorldRowsToMatrix(instance.objectToWorld0, instance.objectToWorld1,
                               instance.objectToWorld2);
}
mat4x3 swWorldGetWorldToObject(SwWorldRayQuery q, bool committed)
{
    SwInstanceRecord instance = swWorldLoadInstance(q.scene, uint(swWorldGetIntersectionInstanceId(q, committed)));
    if (instance.blas1.w != 0u)
    {
        for (int col = 0; col < 3; ++col)
        {
            instance.worldToObject0[col] = swFloatWithBinaryExponent(
                instance.worldToObject0[col], instance.inverseExponents[0][col]);
            instance.worldToObject1[col] = swFloatWithBinaryExponent(
                instance.worldToObject1[col], instance.inverseExponents[1][col]);
            instance.worldToObject2[col] = swFloatWithBinaryExponent(
                instance.worldToObject2[col], instance.inverseExponents[2][col]);
        }
    }
    return swWorldRowsToMatrix(instance.worldToObject0, instance.worldToObject1,
                               instance.worldToObject2);
}
vec3 swWorldGetObjectRayOrigin(SwWorldRayQuery q, bool committed)
{
    SwInstanceRecord instance = swWorldLoadInstance(q.scene, uint(swWorldGetIntersectionInstanceId(q, committed)));
    return swWorldTransformOrigin(instance, q.origin);
}
vec3 swWorldGetObjectRayDirection(SwWorldRayQuery q, bool committed)
{
    SwInstanceRecord instance = swWorldLoadInstance(q.scene, uint(swWorldGetIntersectionInstanceId(q, committed)));
    int exponent;
    vec3 local = swWorldTransformDirection(instance, q.direction, exponent);
    return vec3(swFloatWithBinaryExponent(local.x, exponent),
                swFloatWithBinaryExponent(local.y, exponent),
                swFloatWithBinaryExponent(local.z, exponent));
}
