// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBGLESV2_EFFECTS_REFLECTIONKERNELS_H_
#define LIBGLESV2_EFFECTS_REFLECTIONKERNELS_H_
#include <string>

namespace
{
#include "libGLESv2/effects/FidelityFX.inc"

constexpr char kCallbacks[] = R"GLSL(
precision highp float;
precision highp int;
precision highp sampler2D;
layout(local_size_x=8, local_size_y=8) in;
uniform mat4 invProjection, invView, previousVP;
uniform ivec2 extent;
uniform bool resetHistory;
layout(binding=0) uniform sampler2D signal;
layout(binding=1) uniform sampler2D depth;
layout(binding=2) uniform sampler2D normalRoughness;
layout(binding=3) uniform sampler2D velocity;
layout(binding=4) uniform sampler2D ray;
layout(binding=5) uniform sampler2D history;
layout(binding=6) uniform sampler2D oldSurface;
layout(binding=7) uniform sampler2D oldDepth;
layout(binding=8) uniform sampler2D oldCount;
layout(binding=9) uniform sampler2D average;
#ifdef RESOLVE
layout(binding=10) uniform sampler2D coverage;
#else
layout(binding=10) uniform sampler2D variance;
#endif
layout(binding=11) uniform sampler2D sampleCount;
layout(binding=12) uniform sampler2D reprojected;
layout(binding=13) uniform sampler2D inputColor;

#define FFX_MATRIX_MULTIPLY(a,b) ((a)*(b))
#define InvProjection() invProjection
#define InvView() invView
#define PrevViewProjection() previousVP
#define RoughnessThreshold() 1.01
ivec2 pixel(ivec2 p) { return clamp(p, ivec2(0), extent-1); }
bool valid(ivec2 p) { return all(equal(pixel(p),p)); }
ivec2 guide(ivec2 p, ivec2 size) {
    return min(ivec2((vec2(pixel(p))+0.5)*vec2(size)/vec2(extent)), size-1);
}
vec4 surface(ivec2 p) {
    return texelFetch(normalRoughness, guide(p, textureSize(normalRoughness,0)), 0);
}
vec3 dnsrLoadWorldSpaceNormal(ivec2 p) {
    vec3 n=surface(p).xyz;
    return dot(n,n)>1e-8 ? normalize(n) : vec3(0,0,1);
}
float dnsrLoadRoughness(ivec2 p) { return clamp(surface(p).w,0.0,1.0); }
float dnsrLoadDepth(ivec2 p) { return texelFetch(depth,guide(p,textureSize(depth,0)),0).r; }
vec3 dnsrLoadRadiance(ivec2 p) { return texelFetch(signal,pixel(p),0).rgb; }
vec3 dnsrSampleAverageRadiance(vec2 uv) { return textureLod(average,uv,0.0).rgb; }
#ifdef REPROJECT
layout(rgba16f,binding=0) writeonly uniform highp image2D projectedOut;
layout(rgba16f,binding=1) writeonly uniform highp image2D avgOut;
layout(r32f,binding=2) writeonly uniform highp image2D varianceOut;
layout(r32f,binding=3) writeonly uniform highp image2D samplesOut;
vec3 dnsrLoadRadianceHistory(ivec2 p) { return texelFetch(history,pixel(p),0).rgb; }
vec3 dnsrLoadWorldSpaceNormalHistory(ivec2 p) { return texelFetch(oldSurface,pixel(p),0).xyz; }
float dnsrLoadDepthHistory(ivec2 p) { return texelFetch(oldDepth,pixel(p),0).r; }
vec2 dnsrLoadMotionVector(ivec2 p) { return texelFetch(velocity,guide(p,textureSize(velocity,0)),0).xy; }
float dnsrLoadRayLength(ivec2 p) { return max(0.0,texelFetch(ray,pixel(p),0).z); }
vec3 dnsrSampleWorldSpaceNormalHistory(vec2 uv) { return textureLod(oldSurface,uv,0.0).xyz; }
float dnsrSampleRoughnessHistory(vec2 uv) { return textureLod(oldSurface,uv,0.0).w; }
float dnsrSampleDepthHistory(vec2 uv) { return textureLod(oldDepth,uv,0.0).r; }
vec3 dnsrSampleRadianceHistory(vec2 uv) { return textureLod(history,uv,0.0).rgb; }
float dnsrSampleVarianceHistory(vec2 uv) { return textureLod(history,uv,0.0).a; }
float dnsrSampleNumSamplesHistory(vec2 uv) { return textureLod(oldCount,uv,0.0).r; }
bool sameHit(ivec2 p,vec2 uv) {
    bool wasHit = textureLod(oldCount,uv,0.0).r > 0.0;
    return wasHit && texelFetch(signal,pixel(p),0).a > 0.0;
}
void dnsrStoreNumSamples(ivec2 p,float v) {
    if(valid(p)) imageStore(samplesOut,p,vec4(texelFetch(signal,p,0).a > 0.0 ? v : 0.0));
}
void dnsrStoreVariance(ivec2 p,float v) { if(valid(p)) imageStore(varianceOut,p,vec4(v)); }
void dnsrStoreAverageRadiance(ivec2 p,vec3 c) { imageStore(avgOut,p,vec4(c,0)); }
void dnsrStoreRadianceReprojected(ivec2 p,vec3 c) { if(valid(p)) imageStore(projectedOut,p,vec4(c,0)); }
#elif defined(PREFILTER)
uniform float spatialWeight;
layout(rgba16f,binding=0) writeonly uniform highp image2D filteredOut;
layout(r32f,binding=1) writeonly uniform highp image2D coverageOut;
float resolvedCoverage;
vec3 FFX_DENOISER_LoadWorldSpaceNormal(ivec2 p) { return dnsrLoadWorldSpaceNormal(p); }
float FFX_DENOISER_LoadDepth(ivec2 p,int mip) { return dnsrLoadDepth(p); }
vec3 LoadRadiance(ivec3 p) { return dnsrLoadRadiance(p.xy); }
float LoadVariance(ivec3 p) { return texelFetch(variance,pixel(p.xy),0).r; }
void dnsrStorePrefilteredReflections(ivec2 p,vec3 c,float v) {
    if(!valid(p)) return;
    imageStore(filteredOut,p,vec4(c,v));
    imageStore(coverageOut,p,vec4(resolvedCoverage));
}
#else
uniform float strength;
uniform bool merged;
layout(rgba16f,binding=0) writeonly uniform highp image2D colorOut;
layout(rgba16f,binding=1) writeonly uniform highp image2D historyOut;
layout(rgba16f,binding=2) writeonly uniform highp image2D surfaceOut;
layout(r32f,binding=3) writeonly uniform highp image2D depthOut;
float dnsrLoadVariance(ivec2 p) { return texelFetch(signal,pixel(p),0).a; }
float dnsrLoadNumSamples(ivec2 p) { return texelFetch(sampleCount,pixel(p),0).r; }
vec3 dnsrLoadRadianceReprojected(ivec2 p) { return texelFetch(reprojected,pixel(p),0).rgb; }
void dnsrStoreTemporalAccumulation(ivec2 p,vec3 c,float v) {
    if(!valid(p)) return;
    vec4 raw=texelFetch(inputColor,p,0);
    // With no prior sample, do not dilute sharp reflections with the tile average.
    if (resetHistory) {
        float rate = float(extent.y) / float(textureSize(depth,0).y);
        float lobe = smoothstep(0.01,0.12,dnsrLoadRoughness(p));
        c = mix(dnsrLoadRadiance(p),c,lobe * (1.0 - rate));
    }
    if(any(isnan(c))||any(isinf(c))) c=raw.rgb;
    float opacity = texelFetch(coverage,p,0).r;
    if (merged) {
        // A miss still carries valid probe radiance. Keep the receiver's
        // coverage and fade the correction continuously at SSR boundaries.
        opacity = raw.a;
        c = opacity > 0.0 ? mix(raw.rgb,c,clamp(opacity,0.0,1.0)) : raw.rgb;
    } else if (opacity <= 0.0) {
        c = vec3(0.0);
    }
    vec4 filtered = vec4(c,opacity);
    imageStore(colorOut,p,strength < 1.0 ? mix(raw,filtered,strength) : filtered);
    imageStore(historyOut,p,vec4(c,v));
    imageStore(surfaceOut,p,vec4(dnsrLoadWorldSpaceNormal(p),dnsrLoadRoughness(p)));
    imageStore(depthOut,p,vec4(dnsrLoadDepth(p)));
}
#endif
)GLSL";

std::string ReflectionKernel(size_t index)
{
    const char *passes[]  = {"REPROJECT", "PREFILTER", "RESOLVE"};
    const char *kernels[] = {kReproject, kPrefilter, kResolveTemporal};
    const char *calls[]   = {"dnsrReproject(p,g,extent,0.7,32);", "dnsrPrefilter(p,g,extent);",
                             "dnsrResolveTemporal(p,g,extent,1.0/vec2(extent),0.7);"};
    return std::string("#version 310 es\n#define ") + passes[index] + "\n" + kCallbacks +
           kernels[index] +
           "\nvoid main(){ivec2 p=ivec2(gl_GlobalInvocationID.xy);"
           "ivec2 g=ivec2(gl_LocalInvocationID.xy);" +
           calls[index] + "}\n";
}
}  // namespace
#endif
