// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#include "common.h"
struct SoftwareBvhNode { float4 lo; float4 hi; };
struct SoftwareBvhLevelParams { uint nodeBase; uint firstNode; uint nodeCount; uint baseInvocation; };
kernel void softwareBvhLevel(device SoftwareBvhNode *nodes [[buffer(0)]],
                             constant SoftwareBvhLevelParams &params [[buffer(1)]],
                             uint invocation [[thread_position_in_grid]])
{
    uint i = params.baseInvocation + invocation;
    if (i >= params.nodeCount) return;
    uint node = params.firstNode + i;
    uint left = params.nodeBase + 2u * node + 1u;
    uint right = left + 1u;
    float4 leftLo = nodes[left].lo;
    float4 rightLo = nodes[right].lo;
    float status = min(0.0f, min(leftLo.w, rightLo.w));
    nodes[params.nodeBase + node].lo = float4(min(leftLo.xyz, rightLo.xyz), status);
    nodes[params.nodeBase + node].hi = float4(max(nodes[left].hi.xyz, nodes[right].hi.xyz), 0.0f);
}

struct SoftwareBvhGeometryParams
{
    uint nodeBase, leafCount, primitiveCount, geometryType;
    uint geometryOpaque, geometryOffsetWords, geometryStrideWords, vertexCount;
    uint indexOffsetBytes, indexType, baseInvocation, padding;
};
static uint softwareBvhVertexIndex(device const uint *indices,
                                   constant SoftwareBvhGeometryParams &p, uint element)
{
    if (p.indexType == 0u) return element;
    uint offset = p.indexOffsetBytes + element * (p.indexType == 1u ? 2u : 4u);
    uint word = indices[offset >> 2u];
    return p.indexType == 1u ? (word >> ((offset & 2u) * 8u)) & 0xffffu : word;
}
static float3 softwareBvhLoadVertex(device const uint *geometry,
                                    constant SoftwareBvhGeometryParams &p, uint index)
{
    uint offset = p.geometryOffsetWords + index * p.geometryStrideWords;
    return float3(as_type<float>(geometry[offset]), as_type<float>(geometry[offset + 1u]),
                  as_type<float>(geometry[offset + 2u]));
}
kernel void softwareBvhLeaves(device SoftwareBvhNode *nodes [[buffer(0)]],
                              device const uint *geometry [[buffer(1)]],
                              device const uint *indices [[buffer(2)]],
                              constant SoftwareBvhGeometryParams &p [[buffer(3)]],
                              uint invocation [[thread_position_in_grid]])
{
    uint i = p.baseInvocation + invocation;
    if (i >= p.leafCount) return;
    float3 lo = float3(as_type<float>(0x7f7fffffu)), hi = -lo;
    float tag = 0.0f;
    if (i < p.primitiveCount)
    {
        if (p.geometryType == 1u)
        {
            uint offset = p.geometryOffsetWords + i * p.geometryStrideWords;
            lo = float3(as_type<float>(geometry[offset]), as_type<float>(geometry[offset + 1u]),
                        as_type<float>(geometry[offset + 2u]));
            hi = float3(as_type<float>(geometry[offset + 3u]), as_type<float>(geometry[offset + 4u]),
                        as_type<float>(geometry[offset + 5u]));
            tag = p.geometryOpaque != 0u ? 3.0f : 1.0f;
        }
        else
        {
            uint3 v = uint3(softwareBvhVertexIndex(indices,p,3u*i),
                            softwareBvhVertexIndex(indices,p,3u*i+1u),
                            softwareBvhVertexIndex(indices,p,3u*i+2u));
            if (all(v < uint3(p.vertexCount)))
            {
                float3 a=softwareBvhLoadVertex(geometry,p,v.x), b=softwareBvhLoadVertex(geometry,p,v.y),
                       c=softwareBvhLoadVertex(geometry,p,v.z);
                lo=min(a,min(b,c)); hi=max(a,max(b,c));
                tag=p.geometryOpaque != 0u ? 2.0f : 0.0f;
            }
            else tag = -1.0f;
        }
    }
    uint destination = p.nodeBase + p.leafCount - 1u + i;
    nodes[destination].lo = float4(lo,tag);
    nodes[destination].hi = float4(hi,0.0f);
}

// Draft for integrating Metal TLAS construction; do not enable the extension.
struct SoftwareBvhInstance
{
    float4 row0, row1, row2;
    uint4 metadata, blas0, blas1;
};
struct SoftwareBvhInstancesParams
{
    uint leafCount, instanceCount, bottomNodeCount, recordOffsetWords;
    uint baseInvocation, padding0, padding1, padding2;
};
static void softwareBvhAccumulateCorner(SoftwareBvhInstance instance, float3 corner,
                                         thread float3 &lo, thread float3 &hi)
{
    float4 point=float4(corner,1.0f), absolutePoint=abs(point);
    float3 value=float3(dot(instance.row0,point),dot(instance.row1,point),dot(instance.row2,point));
    float3 magnitude=float3(dot(abs(instance.row0),absolutePoint),dot(abs(instance.row1),absolutePoint),
                            dot(abs(instance.row2),absolutePoint));
    float3 error=magnitude*0.0000019073486328125f+float3(1.17549435e-38f);
    if (any(isnan(value)) || any(isinf(value)) || any(isnan(error)) || any(isinf(error)))
    {
        float infinity=as_type<float>(0x7f800000u);lo=float3(-infinity);hi=float3(infinity);return;
    }
    lo=min(lo,value-error);hi=max(hi,value+error);
}
kernel void softwareBvhInstances(device const SoftwareBvhNode *bottom [[buffer(0)]],
                                 device const SoftwareBvhInstance *inputs [[buffer(1)]],
                                 device uint4 *world [[buffer(2)]],
                                 constant SoftwareBvhInstancesParams &p [[buffer(3)]],
                                 uint invocation [[thread_position_in_grid]])
{
    uint i=p.baseInvocation+invocation;if(i>=p.leafCount)return;
    float3 lo=float3(as_type<float>(0x7f7fffffu)),hi=-lo;
    bool failed=false;
    if(i<p.instanceCount)
    {
        SoftwareBvhInstance instance=inputs[i];
        float3 a=abs(instance.row0.xyz),b=abs(instance.row1.xyz),c=abs(instance.row2.xyz);
        float3 scale=float3(max(a.x,max(a.y,a.z)),max(b.x,max(b.y,b.z)),max(c.x,max(c.y,c.z)));
        bool invalid=any(scale==float3(0)) || any(isnan(scale)) || any(isinf(scale));
        float3 r0=invalid?float3(0):instance.row0.xyz/scale.x;
        float3 r1=invalid?float3(0):instance.row1.xyz/scale.y;
        float3 r2=invalid?float3(0):instance.row2.xyz/scale.z;
        // Matrix rows form r0/r1/r2. Columns of its inverse are their cofactors.
        float3 col0=cross(r1,r2),col1=cross(r2,r0),col2=cross(r0,r1);
        float det=dot(r0,col0);
        failed=invalid || det==0 || isnan(det) || isinf(det) || instance.metadata.w>=p.bottomNodeCount;
        float3x3 inv=float3x3(0.0f);
        if(!failed) inv=float3x3((col0/det)/scale.x,(col1/det)/scale.y,(col2/det)/scale.z);
        float3 translation=-(inv*float3(instance.row0.w,instance.row1.w,instance.row2.w));
        float4 inverse0=float4(inv[0].x,inv[1].x,inv[2].x,translation.x);
        float4 inverse1=float4(inv[0].y,inv[1].y,inv[2].y,translation.y);
        float4 inverse2=float4(inv[0].z,inv[1].z,inv[2].z,translation.z);
        failed=failed||any(isnan(inverse0))||any(isinf(inverse0))||any(isnan(inverse1))||
               any(isinf(inverse1))||any(isnan(inverse2))||any(isinf(inverse2));
        if(instance.metadata.w<p.bottomNodeCount)
        {
            SoftwareBvhNode source=bottom[instance.metadata.w];failed=failed||source.lo.w<0;
            if(all(source.lo.xyz<=source.hi.xyz))
                for(uint corner=0;corner<8;++corner)
                {
                    float3 v=float3((corner&1u)?source.hi.x:source.lo.x,(corner&2u)?source.hi.y:source.lo.y,
                                    (corner&4u)?source.hi.z:source.lo.z);
                    softwareBvhAccumulateCorner(instance,v,lo,hi);
                }
        }
        instance.blas1.z=failed?1u:0u;
        uint offset=p.recordOffsetWords+i*9u;
        world[offset]=as_type<uint4>(instance.row0);world[offset+1]=as_type<uint4>(instance.row1);
        world[offset+2]=as_type<uint4>(instance.row2);world[offset+3]=as_type<uint4>(inverse0);
        world[offset+4]=as_type<uint4>(inverse1);world[offset+5]=as_type<uint4>(inverse2);
        world[offset+6]=instance.metadata;world[offset+7]=instance.blas0;world[offset+8]=instance.blas1;
    }
    uint nodeWord=(p.leafCount-1u+i)*2u;
    world[nodeWord]=as_type<uint4>(float4(lo,failed?-1.0f:0.0f));
    world[nodeWord+1]=as_type<uint4>(float4(hi,0.0f));
}
