// Generated with scripts/generate_nge_dnsr.py. Adapted for GL clip space and ESSL 310.
// This file is part of the FidelityFX SDK.
//
// Copyright (C) 2024 Advanced Micro Devices, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

constexpr char kReproject[] = R"DNSR(
bool dnsrIsGlossyReflection(float roughness) {
    return roughness < RoughnessThreshold();
}
bool dnsrIsMirrorReflection(float roughness) {
    return roughness < 0.0001;
}
vec3 ProjectPosition(vec3 origin, mat4 mat) {
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(origin, 1));
    projected.xyz /= projected.w;
    projected.xy = 0.5 * projected.xy + 0.5;
    projected.z = projected.z * 0.5 + 0.5;
    return projected.xyz;
}
vec3 FFX_DNSR_InvProjectPosition(vec3 coord, mat4 mat) {
    coord.z = coord.z * 2.0 - 1.0;
    coord.xy = 2.0 * coord.xy - 1.0;
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(coord, 1));
    projected.xyz /= projected.w;
    return projected.xyz;
}
float dnsrGetLinearDepth(vec2 uv, float depth) {
    vec3 view_space_pos = FFX_DNSR_InvProjectPosition(vec3(uv, depth), InvProjection());
    return abs(view_space_pos.z);
}
vec3 dnsrScreenSpaceToViewSpace(vec3 screen_uv_coord) {
    return FFX_DNSR_InvProjectPosition(screen_uv_coord, InvProjection());
}
vec3 dnsrWorldSpaceToScreenSpacePrevious(vec3 world_space_pos) {
    return ProjectPosition(world_space_pos, PrevViewProjection());
}
vec3 dnsrViewSpaceToWorldSpace(vec4 view_space_coord) {
    return FFX_MATRIX_MULTIPLY(InvView(), view_space_coord).xyz;
}
ivec2 dnsrRoundUp8(ivec2 value) {
    ivec2 round_down = value & ~7;
    return (value + 7) & ~7;
}
float dnsrLuminance(vec3 color)
{
    return max(float(dot(color, vec3(0.299f, 0.587f, 0.114f))), float(0.001));
}
float dnsrComputeTemporalVariance(vec3 history_radiance, vec3 radiance) {
    float history_luminance = dnsrLuminance(history_radiance);
    float luminance = dnsrLuminance(radiance);
    float diff = abs(history_luminance - luminance) / max(max(history_luminance, luminance), float(0.5f));
    return diff * diff;
}
uint dnsrPackFloat16(vec2 v)
{
    return packHalf2x16(v);
}
vec2 dnsrUnpackFloat16(uint a)
{
    return unpackHalf2x16(a);
}
uvec2 dnsrPackFloat16_4(vec4 v) { return uvec2(dnsrPackFloat16(v.xy), dnsrPackFloat16(v.zw)); }
vec4 dnsrUnpackFloat16_4(uvec2 a) { return vec4(dnsrUnpackFloat16(a.x), dnsrUnpackFloat16(a.y)); }
vec3 dnsrClipAABB(vec3 aabb_min, vec3 aabb_max, vec3 prev_sample) {
    vec3 aabb_center = 0.5 * (aabb_max + aabb_min);
    vec3 extent_clip = 0.5 * (aabb_max - aabb_min) + 0.001;
    vec3 color_vector = prev_sample - aabb_center;
    vec3 color_vector_clip = color_vector / extent_clip;
    color_vector_clip = abs(color_vector_clip);
    float max_abs_unit = float(max(max(color_vector_clip.x, color_vector_clip.y), color_vector_clip.z));
    if (max_abs_unit > 1.0) {
        return vec3(aabb_center + color_vector / max_abs_unit);
    } else {
        return vec3(prev_sample);
    }
}
float dnsrLocalNeighborhoodKernelWeight(float i) {
    float radius = 4.0 + 1.0;
    return exp(-3.0 * (i * i) / (radius * radius));
}

shared uint g_ffx_dnsr_shared_0[16][16];
shared uint g_ffx_dnsr_shared_1[16][16];
struct dnsrNeighborhoodSample {
    vec3 radiance;
};
dnsrNeighborhoodSample dnsrLoadFromGroupSharedMemory(ivec2 idx) {
    uvec2 packed_radiance = uvec2(g_ffx_dnsr_shared_0[idx.y][idx.x], g_ffx_dnsr_shared_1[idx.y][idx.x]);
    vec4 unpacked_radiance = dnsrUnpackFloat16_4(packed_radiance);
    dnsrNeighborhoodSample neighborSample;
    neighborSample.radiance = unpacked_radiance.xyz;
    return neighborSample;
}
void dnsrStoreInGroupSharedMemory(ivec2 group_thread_id, vec3 radiance) {
    g_ffx_dnsr_shared_0[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance.xy);
    g_ffx_dnsr_shared_1[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance.zz);
}
void dnsrStoreInGroupSharedMemory(ivec2 group_thread_id, vec4 radiance_variance) {
    g_ffx_dnsr_shared_0[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance_variance.xy);
    g_ffx_dnsr_shared_1[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance_variance.zw);
}
void dnsrInitializeGroupSharedMemory(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size) {
    ivec2 offset[4] = ivec2[4](ivec2(0, 0), ivec2(8, 0), ivec2(0, 8), ivec2(8, 8));
    vec3 radiance[4];
    dispatch_thread_id -= 4;
    for (int i = 0; i < 4; ++i) {
        radiance[i] = dnsrLoadRadiance(dispatch_thread_id + offset[i]);
    }
    for (int j = 0; j < 4; ++j) {
        dnsrStoreInGroupSharedMemory(group_thread_id + offset[j], radiance[j]);
    }
}
vec4 dnsrLoadFromGroupSharedMemoryRaw(ivec2 idx) {
    uvec2 packed_radiance = uvec2(g_ffx_dnsr_shared_0[idx.y][idx.x], g_ffx_dnsr_shared_1[idx.y][idx.x]);
    return dnsrUnpackFloat16_4(packed_radiance);
}
float dnsrGetLuminanceWeight(vec3 val) {
    float luma = dnsrLuminance(val.xyz);
    float weight = float(max(exp(-luma * 0.3), 1.0e-2));
    return weight;
}
vec2 dnsrGetSurfaceReprojection(ivec2 dispatch_thread_id, vec2 uv, vec2 motion_vector) {
    vec2 history_uv = uv + motion_vector;
    return history_uv;
}
vec2 dnsrGetHitPositionReprojection(ivec2 dispatch_thread_id, vec2 uv, float reflected_ray_length) {
    float z = dnsrLoadDepth(dispatch_thread_id);
    vec3 view_space_ray = dnsrScreenSpaceToViewSpace(vec3(uv, z));
    float surface_depth = length(view_space_ray);
    float ray_length = surface_depth + reflected_ray_length;
    view_space_ray /= surface_depth;
    view_space_ray *= ray_length;
    vec3 world_hit_position =
        dnsrViewSpaceToWorldSpace(vec4(view_space_ray, 1));
    vec3 prev_hit_position = dnsrWorldSpaceToScreenSpacePrevious(world_hit_position);
    vec2 history_uv = prev_hit_position.xy;
    return history_uv;
}
float dnsrGetDisocclusionFactor(vec3 normal, vec3 history_normal, float linear_depth, float history_linear_depth) {
    float factor = float(1.0f
                        * exp(-abs(1.0f - max(float(0.0f), dot(normal, history_normal))) * 1.4)
                        * exp(-abs(history_linear_depth - linear_depth) / linear_depth * 1.0));
    return factor;
}
struct dnsrMoments {
    vec3 mean;
    vec3 variance;
};
dnsrMoments dnsrEstimateLocalNeighborhoodInGroup(ivec2 group_thread_id) {
    dnsrMoments estimate;
    estimate.mean = vec3(0.0f, 0.0f, 0.0f);
    estimate.variance = vec3(0.0f, 0.0f, 0.0f);
    float accumulated_weight = float(0.0f);
    for (int j = -4; j <= 4; ++j) {
        for (int i = -4; i <= 4; ++i) {
            ivec2 new_idx = group_thread_id + ivec2(i, j);
            vec3 radiance = dnsrLoadFromGroupSharedMemory(new_idx).radiance;
            float weight = dnsrLocalNeighborhoodKernelWeight(float(i)) * dnsrLocalNeighborhoodKernelWeight(float(j));
            accumulated_weight += weight;
            estimate.mean += radiance * weight;
            estimate.variance += radiance * radiance * weight;
        }
    }
    estimate.mean /= accumulated_weight;
    estimate.variance /= accumulated_weight;
    estimate.variance = abs(estimate.variance - estimate.mean * estimate.mean);
    return estimate;
}
float dot2(vec3 a) { return dot(a, a); }
void dnsrPickReprojection(ivec2 dispatch_thread_id,
                                           ivec2 group_thread_id,
                                           ivec2 screen_size,
                                           float roughness,
                                           float ray_length,
                                           out float disocclusion_factor,
                                           out vec2 reprojection_uv,
                                           out vec3 reprojection) {
    reprojection_uv = vec2(-1.0);
    reprojection = vec3(0.0);
    dnsrMoments local_neighborhood = dnsrEstimateLocalNeighborhoodInGroup(group_thread_id);
    vec2 uv = (vec2(dispatch_thread_id) + vec2(0.5)) / vec2(screen_size);
    vec3 normal = dnsrLoadWorldSpaceNormal(dispatch_thread_id);
    vec3 history_normal;
    float history_linear_depth;
    {
        vec2 motion_vector = dnsrLoadMotionVector(dispatch_thread_id);
        vec2 surface_reprojection_uv = dnsrGetSurfaceReprojection(dispatch_thread_id, uv, motion_vector);
        vec2 hit_reprojection_uv = dnsrGetHitPositionReprojection(dispatch_thread_id, uv, ray_length);
        vec3 surface_normal = dnsrSampleWorldSpaceNormalHistory(surface_reprojection_uv);
        vec3 hit_normal = dnsrSampleWorldSpaceNormalHistory(hit_reprojection_uv);
        vec3 surface_history = dnsrSampleRadianceHistory(surface_reprojection_uv);
        vec3 hit_history = dnsrSampleRadianceHistory(hit_reprojection_uv);
        float hit_normal_similarity = dot(normalize(vec3(hit_normal)), normalize(vec3(normal)));
        float surface_normal_similarity = dot(normalize(vec3(surface_normal)), normalize(vec3(normal)));
        float hit_roughness = dnsrSampleRoughnessHistory(hit_reprojection_uv);
        float surface_roughness = dnsrSampleRoughnessHistory(surface_reprojection_uv);
        if (hit_normal_similarity > 0.9999
            && hit_normal_similarity + 1.0e-3 > surface_normal_similarity
            && abs(hit_roughness - roughness) < abs(surface_roughness - roughness) + 1.0e-3
        ) {
            history_normal = hit_normal;
            float hit_history_depth = dnsrSampleDepthHistory(hit_reprojection_uv);
            float hit_history_linear_depth = dnsrGetLinearDepth(hit_reprojection_uv, hit_history_depth);
            history_linear_depth = hit_history_linear_depth;
            reprojection_uv = hit_reprojection_uv;
            reprojection = hit_history;
        } else {
            if (dot2(surface_history - local_neighborhood.mean) <
                1.5 * length(local_neighborhood.variance)) {
                history_normal = surface_normal;
                float surface_history_depth = dnsrSampleDepthHistory(surface_reprojection_uv);
                float surface_history_linear_depth = dnsrGetLinearDepth(surface_reprojection_uv, surface_history_depth);
                history_linear_depth = surface_history_linear_depth;
                reprojection_uv = surface_reprojection_uv;
                reprojection = surface_history;
            } else {
                disocclusion_factor = float(0.0f);
                return;
            }
        }
    }
    float depth = dnsrLoadDepth(dispatch_thread_id);
    float linear_depth = dnsrGetLinearDepth(uv, depth);
    disocclusion_factor = dnsrGetDisocclusionFactor(normal, history_normal, linear_depth, history_linear_depth);
    if (disocclusion_factor > 0.9)
        return;
    if (disocclusion_factor < 0.9) {
        vec2 closest_uv = reprojection_uv;
        vec2 dudv = 1.0 / vec2(screen_size);
        int search_radius = 1;
        for (int y = -search_radius; y <= search_radius; y++) {
            for (int x = -search_radius; x <= search_radius; x++) {
                vec2 uv = reprojection_uv + vec2(x, y) * dudv;
                vec3 history_normal = dnsrSampleWorldSpaceNormalHistory(uv);
                float history_depth = dnsrSampleDepthHistory(uv);
                float history_linear_depth = dnsrGetLinearDepth(uv, history_depth);
                float weight = dnsrGetDisocclusionFactor(normal, history_normal, linear_depth, history_linear_depth);
                if (weight > disocclusion_factor) {
                    disocclusion_factor = weight;
                    closest_uv = uv;
                    reprojection_uv = closest_uv;
                }
            }
        }
        reprojection = dnsrSampleRadianceHistory(reprojection_uv);
    }
    if (disocclusion_factor < 0.9) {
        float uvx = fract(float(screen_size.x) * reprojection_uv.x + 0.5);
        float uvy = fract(float(screen_size.y) * reprojection_uv.y + 0.5);
        ivec2 reproject_texel_coords = ivec2(vec2(screen_size) * reprojection_uv - 0.5);
        vec3 reprojection00 = dnsrLoadRadianceHistory(reproject_texel_coords + ivec2(0, 0));
        vec3 reprojection10 = dnsrLoadRadianceHistory(reproject_texel_coords + ivec2(1, 0));
        vec3 reprojection01 = dnsrLoadRadianceHistory(reproject_texel_coords + ivec2(0, 1));
        vec3 reprojection11 = dnsrLoadRadianceHistory(reproject_texel_coords + ivec2(1, 1));
        vec3 normal00 = dnsrLoadWorldSpaceNormalHistory(reproject_texel_coords + ivec2(0, 0));
        vec3 normal10 = dnsrLoadWorldSpaceNormalHistory(reproject_texel_coords + ivec2(1, 0));
        vec3 normal01 = dnsrLoadWorldSpaceNormalHistory(reproject_texel_coords + ivec2(0, 1));
        vec3 normal11 = dnsrLoadWorldSpaceNormalHistory(reproject_texel_coords + ivec2(1, 1));
        float depth00 = dnsrGetLinearDepth(reprojection_uv, dnsrLoadDepthHistory(reproject_texel_coords + ivec2(0, 0)));
        float depth10 = dnsrGetLinearDepth(reprojection_uv, dnsrLoadDepthHistory(reproject_texel_coords + ivec2(1, 0)));
        float depth01 = dnsrGetLinearDepth(reprojection_uv, dnsrLoadDepthHistory(reproject_texel_coords + ivec2(0, 1)));
        float depth11 = dnsrGetLinearDepth(reprojection_uv, dnsrLoadDepthHistory(reproject_texel_coords + ivec2(1, 1)));
        vec4 w = vec4(1.0f, 1.0f, 1.0f, 1.0f);
        w.x = dnsrGetDisocclusionFactor(normal, normal00, linear_depth, depth00) > 0.9 / 2.0f ? float(1.0f) : float(0.0f);
        w.y = dnsrGetDisocclusionFactor(normal, normal10, linear_depth, depth10) > 0.9 / 2.0f ? float(1.0f) : float(0.0f);
        w.z = dnsrGetDisocclusionFactor(normal, normal01, linear_depth, depth01) > 0.9 / 2.0f ? float(1.0f) : float(0.0f);
        w.w = dnsrGetDisocclusionFactor(normal, normal11, linear_depth, depth11) > 0.9 / 2.0f ? float(1.0f) : float(0.0f);
        w.x = float(w.x * (1.0 - uvx) * (1.0 - uvy));
        w.y = float(w.y * (uvx) * (1.0 - uvy));
        w.z = float(w.z * (1.0 - uvx) * (uvy));
        w.w = float(w.w * (uvx) * (uvy));
        float ws = max(w.x + w.y + w.z + w.w, float(1.0e-3));
        w /= ws;
        vec3 history_normal;
        float history_linear_depth;
        reprojection = reprojection00 * w.x + reprojection10 * w.y + reprojection01 * w.z + reprojection11 * w.w;
        history_linear_depth = depth00 * w.x + depth10 * w.y + depth01 * w.z + depth11 * w.w;
        history_normal = normal00 * w.x + normal10 * w.y + normal01 * w.z + normal11 * w.w;
        disocclusion_factor = dnsrGetDisocclusionFactor(normal, history_normal, linear_depth, history_linear_depth);
    }
    disocclusion_factor = disocclusion_factor < 0.9 ? float(0.0f) : disocclusion_factor;
}
void dnsrReproject(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size, float temporal_stability_factor, int max_samples) {
    dnsrInitializeGroupSharedMemory(dispatch_thread_id, group_thread_id, ivec2(screen_size));
    barrier();
    group_thread_id += 4;
    float variance = float(1.0f);
    float num_samples = float(0.0f);
    float roughness = dnsrLoadRoughness(dispatch_thread_id);
    vec3 normal = dnsrLoadWorldSpaceNormal(dispatch_thread_id);
    vec3 radiance = dnsrLoadRadiance(dispatch_thread_id);
    float ray_length = dnsrLoadRayLength(dispatch_thread_id);
    if (resetHistory) {
        dnsrStoreRadianceReprojected(dispatch_thread_id, vec3(0));
        dnsrStoreVariance(dispatch_thread_id, 1.0);
        dnsrStoreNumSamples(dispatch_thread_id, 1.0);
    } else {
        float disocclusion_factor;
        vec2 reprojection_uv;
        vec3 reprojection;
        dnsrPickReprojection( dispatch_thread_id,
                                                       group_thread_id,
                                                       screen_size,
                                                       roughness,
                                                       ray_length,
                                                        disocclusion_factor,
                                                        reprojection_uv,
                                                        reprojection);
        if (disocclusion_factor >= 0.9 && (reprojection_uv.x > 0.0f) && (reprojection_uv.y > 0.0f) && (reprojection_uv.x < 1.0f) && (reprojection_uv.y< 1.0f)) {
            if (!sameHit(dispatch_thread_id, reprojection_uv))
                disocclusion_factor = 0.0;
            float prev_variance = dnsrSampleVarianceHistory(reprojection_uv);
            num_samples = dnsrSampleNumSamplesHistory(reprojection_uv) * disocclusion_factor;
            float s_max_samples = float(max(8.0f, float(max_samples) * (1.0 - exp(-roughness * 100.0))));
            num_samples = min(s_max_samples, num_samples + float(1.0f));
            float new_variance = dnsrComputeTemporalVariance(radiance.xyz, reprojection.xyz);
            if (disocclusion_factor < 0.9) {
                dnsrStoreRadianceReprojected(dispatch_thread_id, vec3(0.0f, 0.0f, 0.0f));
                dnsrStoreVariance(dispatch_thread_id, float(1.0f));
                dnsrStoreNumSamples(dispatch_thread_id, float(1.0f));
            } else {
                float variance_mix = mix(new_variance, prev_variance, float(1.0f / num_samples));
                dnsrStoreRadianceReprojected(dispatch_thread_id, reprojection);
                dnsrStoreVariance(dispatch_thread_id, variance_mix);
                dnsrStoreNumSamples(dispatch_thread_id, num_samples);
                radiance = mix(radiance, reprojection, float(0.3f));
            }
        } else {
            dnsrStoreRadianceReprojected(dispatch_thread_id, vec3(0.0f, 0.0f, 0.0f));
            dnsrStoreVariance(dispatch_thread_id, float(1.0f));
            dnsrStoreNumSamples(dispatch_thread_id, float(1.0f));
        }
    }
    float weight = dnsrGetLuminanceWeight(radiance.xyz);
    radiance.xyz *= weight;
    if ( (dispatch_thread_id.x >= screen_size.x) || (dispatch_thread_id.y >= screen_size.y) || any(isinf(radiance)) || any(isnan(radiance)) || (weight > float(1.0e3))) {
        radiance = vec3(0.0f, 0.0f, 0.0f);
        weight = float(0.0f);
    }
    barrier();
    group_thread_id -= 4;
    dnsrStoreInGroupSharedMemory(group_thread_id, vec4(radiance.xyz, weight));
    barrier();
    for (int i = 2; i <= 8; i = i * 2) {
        int ox = group_thread_id.x * i;
        int oy = group_thread_id.y * i;
        int ix = group_thread_id.x * i + i / 2;
        int iy = group_thread_id.y * i + i / 2;
        if (ix < 8 && iy < 8) {
            vec4 rad_weight00 = dnsrLoadFromGroupSharedMemoryRaw(ivec2(ox, oy));
            vec4 rad_weight10 = dnsrLoadFromGroupSharedMemoryRaw(ivec2(ox, iy));
            vec4 rad_weight01 = dnsrLoadFromGroupSharedMemoryRaw(ivec2(ix, oy));
            vec4 rad_weight11 = dnsrLoadFromGroupSharedMemoryRaw(ivec2(ix, iy));
            vec4 sum = rad_weight00 + rad_weight01 + rad_weight10 + rad_weight11;
            dnsrStoreInGroupSharedMemory(ivec2(ox, oy), sum);
        }
        barrier();
    }
    if ((group_thread_id.x == 0) && (group_thread_id.y == 0)) {
        vec4 sum = dnsrLoadFromGroupSharedMemoryRaw(ivec2(0, 0));
        float weight_acc = max(sum.w, float(1.0e-3));
        vec3 radiance_avg = sum.xyz / weight_acc;
        dnsrStoreAverageRadiance(dispatch_thread_id.xy / 8, vec3(radiance_avg));
    }
}
)DNSR";
constexpr char kPrefilter[] = R"DNSR(
bool dnsrIsGlossyReflection(float roughness) {
    return roughness < RoughnessThreshold();
}
bool dnsrIsMirrorReflection(float roughness) {
    return roughness < 0.0001;
}
vec3 ProjectPosition(vec3 origin, mat4 mat) {
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(origin, 1));
    projected.xyz /= projected.w;
    projected.xy = 0.5 * projected.xy + 0.5;
    projected.z = projected.z * 0.5 + 0.5;
    return projected.xyz;
}
vec3 FFX_DNSR_InvProjectPosition(vec3 coord, mat4 mat) {
    coord.z = coord.z * 2.0 - 1.0;
    coord.xy = 2.0 * coord.xy - 1.0;
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(coord, 1));
    projected.xyz /= projected.w;
    return projected.xyz;
}
float dnsrGetLinearDepth(vec2 uv, float depth) {
    vec3 view_space_pos = FFX_DNSR_InvProjectPosition(vec3(uv, depth), InvProjection());
    return abs(view_space_pos.z);
}
vec3 dnsrScreenSpaceToViewSpace(vec3 screen_uv_coord) {
    return FFX_DNSR_InvProjectPosition(screen_uv_coord, InvProjection());
}
vec3 dnsrWorldSpaceToScreenSpacePrevious(vec3 world_space_pos) {
    return ProjectPosition(world_space_pos, PrevViewProjection());
}
vec3 dnsrViewSpaceToWorldSpace(vec4 view_space_coord) {
    return FFX_MATRIX_MULTIPLY(InvView(), view_space_coord).xyz;
}
ivec2 dnsrRoundUp8(ivec2 value) {
    ivec2 round_down = value & ~7;
    return (value + 7) & ~7;
}
float dnsrLuminance(vec3 color)
{
    return max(float(dot(color, vec3(0.299f, 0.587f, 0.114f))), float(0.001));
}
float dnsrComputeTemporalVariance(vec3 history_radiance, vec3 radiance) {
    float history_luminance = dnsrLuminance(history_radiance);
    float luminance = dnsrLuminance(radiance);
    float diff = abs(history_luminance - luminance) / max(max(history_luminance, luminance), float(0.5f));
    return diff * diff;
}
uint dnsrPackFloat16(vec2 v)
{
    return packHalf2x16(v);
}
vec2 dnsrUnpackFloat16(uint a)
{
    return unpackHalf2x16(a);
}
uvec2 dnsrPackFloat16_4(vec4 v) { return uvec2(dnsrPackFloat16(v.xy), dnsrPackFloat16(v.zw)); }
vec4 dnsrUnpackFloat16_4(uvec2 a) { return vec4(dnsrUnpackFloat16(a.x), dnsrUnpackFloat16(a.y)); }
vec3 dnsrClipAABB(vec3 aabb_min, vec3 aabb_max, vec3 prev_sample) {
    vec3 aabb_center = 0.5 * (aabb_max + aabb_min);
    vec3 extent_clip = 0.5 * (aabb_max - aabb_min) + 0.001;
    vec3 color_vector = prev_sample - aabb_center;
    vec3 color_vector_clip = color_vector / extent_clip;
    color_vector_clip = abs(color_vector_clip);
    float max_abs_unit = float(max(max(color_vector_clip.x, color_vector_clip.y), color_vector_clip.z));
    if (max_abs_unit > 1.0) {
        return vec3(aabb_center + color_vector / max_abs_unit);
    } else {
        return vec3(prev_sample);
    }
}

shared uint g_ffx_dnsr_shared_0[20][20];
shared uint g_ffx_dnsr_shared_1[20][20];
shared uint g_ffx_dnsr_shared_2[20][20];
shared uint g_ffx_dnsr_shared_3[20][20];
shared float g_ffx_dnsr_shared_depth[20][20];
struct dnsrNeighborhoodSample {
    vec3 radiance;
    float coverage;
    float variance;
    vec3 normal;
    float depth;
};
dnsrNeighborhoodSample dnsrLoadFromGroupSharedMemory(ivec2 idx) {
    uvec2 packed_radiance = uvec2(g_ffx_dnsr_shared_0[idx.y][idx.x], g_ffx_dnsr_shared_1[idx.y][idx.x]);
    vec4 unpacked_radiance = dnsrUnpackFloat16_4(packed_radiance);
    uvec2 packed_normal_variance = uvec2(g_ffx_dnsr_shared_2[idx.y][idx.x], g_ffx_dnsr_shared_3[idx.y][idx.x]);
    vec4 unpacked_normal_variance = dnsrUnpackFloat16_4(packed_normal_variance);
    dnsrNeighborhoodSample neighborSample;
    neighborSample.radiance = unpacked_radiance.xyz;
    neighborSample.coverage = unpacked_radiance.w;
    neighborSample.normal = unpacked_normal_variance.xyz;
    neighborSample.variance = unpacked_normal_variance.w;
    neighborSample.depth = g_ffx_dnsr_shared_depth[idx.y][idx.x];
    return neighborSample;
}
void dnsrStoreInGroupSharedMemory(ivec2 group_thread_id, vec3 radiance, float variance, vec3 normal, float depth, float coverage) {
    g_ffx_dnsr_shared_0[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance.xy);
    g_ffx_dnsr_shared_1[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(vec2(radiance.z, coverage));
    g_ffx_dnsr_shared_2[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(normal.xy);
    g_ffx_dnsr_shared_3[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(vec2(normal.z, variance));
    g_ffx_dnsr_shared_depth[group_thread_id.y][group_thread_id.x] = depth;
}
void dnsrLoadNeighborhood(
    ivec2 pixel_coordinate,
    out vec3 radiance,
    out float variance,
    out vec3 normal,
    out float depth,
    ivec2 screen_size) {
    radiance = LoadRadiance(ivec3(pixel_coordinate, 0));
    variance = LoadVariance(ivec3(pixel_coordinate, 0));
    normal = FFX_DENOISER_LoadWorldSpaceNormal(pixel_coordinate);
    vec2 uv = (vec2(pixel_coordinate.xy) + vec2(0.5)) / vec2(screen_size.xy);
    depth = dnsrGetLinearDepth(uv, FFX_DENOISER_LoadDepth(pixel_coordinate, 0));
}
void dnsrInitializeGroupSharedMemory(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size) {
    for (int i = group_thread_id.y * 8 + group_thread_id.x; i < 400; i += 64) {
        ivec2 dst = ivec2(i % 20, i / 20);
        ivec2 src = dispatch_thread_id - group_thread_id + dst - 6;
        vec3 radiance, normal;
        float variance, depth;
        dnsrLoadNeighborhood(src, radiance, variance, normal, depth, screen_size);
        dnsrStoreInGroupSharedMemory(dst, radiance, variance, normal, depth, texelFetch(signal, pixel(src), 0).a);
    }
}
float dnsrGetEdgeStoppingNormalWeight(vec3 normal_p, vec3 normal_q) {
    return float(pow(max(dot(normal_p, normal_q), float(0.0f)), 512.0));
}
float dnsrGetEdgeStoppingDepthWeight(float center_depth, float neighbor_depth) {
    return float(exp(-abs(center_depth - neighbor_depth) * center_depth * 4.0));
}
float dnsrGetRadianceWeight(vec3 center_radiance, vec3 neighbor_radiance, float variance) {
    return float(max(exp(-(0.6 + variance * 0.1)
                    * length(center_radiance - neighbor_radiance.xyz))
            , 1.0e-2));
}

float localSlope(ivec2 p, ivec2 d, float centerDepth) {
    float a = centerDepth - g_ffx_dnsr_shared_depth[p.y - d.y][p.x - d.x];
    float b = g_ffx_dnsr_shared_depth[p.y + d.y][p.x + d.x] - centerDepth;
    return abs(a) < abs(b) ? a : b;
}
void dnsrResolve(float radius, ivec2 group_thread_id, vec3 avg_radiance, dnsrNeighborhoodSample center,
                                  out vec3 resolved_radiance, out float resolved_variance) {
    float accumulated_weight = dnsrGetRadianceWeight(avg_radiance, center.radiance.xyz, center.variance);
    accumulated_weight = mix(accumulated_weight, 1.0, radius - 1.0);
    float coverage = center.coverage * accumulated_weight;
    vec3 accumulated_radiance = center.radiance.xyz * accumulated_weight;
    float accumulated_variance = center.variance * accumulated_weight * accumulated_weight;
    vec2 slope = vec2(localSlope(group_thread_id, ivec2(1,0), center.depth),
                      localSlope(group_thread_id, ivec2(0,1), center.depth));
    int sample_count = 15;
    ivec2 sample_offsets[15] = ivec2[15](ivec2(0, 1), ivec2(-2, 1), ivec2(2, -3), ivec2(-3, 0), ivec2(1, 2), ivec2(-1, -2), ivec2(3, 0), ivec2(-3, 3),
                                   ivec2(0, -3), ivec2(-1, -1), ivec2(2, 1), ivec2(-2, -2), ivec2(1, 0), ivec2(0, 2), ivec2(3, -1));
    float variance_weight = float(max(0.1,
                                     1.0 - exp(-(center.variance * 4.4))
                                    ));
    for (int i = 0; i < sample_count; ++i) {
        ivec2 new_idx = group_thread_id + ivec2(round(vec2(sample_offsets[i]) * radius));
        dnsrNeighborhoodSample neighbor = dnsrLoadFromGroupSharedMemory(new_idx);
        float weight = float(1.0f);
        weight *= dnsrGetEdgeStoppingNormalWeight(center.normal, neighbor.normal);
        weight *= dnsrGetEdgeStoppingDepthWeight(center.depth, neighbor.depth - dot(slope, vec2(new_idx - group_thread_id)));
        weight *= mix(dnsrGetRadianceWeight(avg_radiance, neighbor.radiance.xyz, center.variance), 1.0, radius - 1.0);
        weight *= variance_weight * spatialWeight;
        coverage += neighbor.coverage * weight;
        accumulated_weight += weight;
        accumulated_radiance += weight * neighbor.radiance.xyz;
        accumulated_variance += weight * weight * neighbor.variance;
    }
    resolvedCoverage = coverage / accumulated_weight;
    accumulated_radiance /= accumulated_weight;
    accumulated_variance /= (accumulated_weight * accumulated_weight);
    resolved_radiance = accumulated_radiance;
    resolved_variance = accumulated_variance;
}
void dnsrPrefilter(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size) {
    float center_roughness = dnsrLoadRoughness(dispatch_thread_id);
    dnsrInitializeGroupSharedMemory(dispatch_thread_id, group_thread_id, ivec2(screen_size));
    barrier();
    group_thread_id += 6;
    dnsrNeighborhoodSample center = dnsrLoadFromGroupSharedMemory(group_thread_id);
    resolvedCoverage = center.coverage;
    vec3 resolved_radiance = center.radiance;
    float resolved_variance = center.variance;
    bool needs_denoiser = center.variance > 0.0 && dnsrIsGlossyReflection(center_roughness) && !dnsrIsMirrorReflection(center_roughness);
    if (needs_denoiser) {
        vec2 uv8 = (vec2(dispatch_thread_id.xy) + vec2(0.5)) / vec2(dnsrRoundUp8(screen_size));
        vec3 avg_radiance = dnsrSampleAverageRadiance(uv8);
        dnsrResolve(
            1.0 + smoothstep(0.025, 0.18, center_roughness) *
                  float(screen_size.y) / float(textureSize(depth, 0).y), group_thread_id, avg_radiance, center, resolved_radiance, resolved_variance);
    }
    dnsrStorePrefilteredReflections(dispatch_thread_id, resolved_radiance, resolved_variance);
}
)DNSR";
constexpr char kResolveTemporal[] = R"DNSR(
bool dnsrIsGlossyReflection(float roughness) {
    return roughness < RoughnessThreshold();
}
bool dnsrIsMirrorReflection(float roughness) {
    return roughness < 0.0001;
}
vec3 ProjectPosition(vec3 origin, mat4 mat) {
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(origin, 1));
    projected.xyz /= projected.w;
    projected.xy = 0.5 * projected.xy + 0.5;
    projected.z = projected.z * 0.5 + 0.5;
    return projected.xyz;
}
vec3 FFX_DNSR_InvProjectPosition(vec3 coord, mat4 mat) {
    coord.z = coord.z * 2.0 - 1.0;
    coord.xy = 2.0 * coord.xy - 1.0;
    vec4 projected = FFX_MATRIX_MULTIPLY(mat, vec4(coord, 1));
    projected.xyz /= projected.w;
    return projected.xyz;
}
float dnsrGetLinearDepth(vec2 uv, float depth) {
    vec3 view_space_pos = FFX_DNSR_InvProjectPosition(vec3(uv, depth), InvProjection());
    return abs(view_space_pos.z);
}
vec3 dnsrScreenSpaceToViewSpace(vec3 screen_uv_coord) {
    return FFX_DNSR_InvProjectPosition(screen_uv_coord, InvProjection());
}
vec3 dnsrWorldSpaceToScreenSpacePrevious(vec3 world_space_pos) {
    return ProjectPosition(world_space_pos, PrevViewProjection());
}
vec3 dnsrViewSpaceToWorldSpace(vec4 view_space_coord) {
    return FFX_MATRIX_MULTIPLY(InvView(), view_space_coord).xyz;
}
ivec2 dnsrRoundUp8(ivec2 value) {
    ivec2 round_down = value & ~7;
    return (value + 7) & ~7;
}
float dnsrLuminance(vec3 color)
{
    return max(float(dot(color, vec3(0.299f, 0.587f, 0.114f))), float(0.001));
}
float dnsrComputeTemporalVariance(vec3 history_radiance, vec3 radiance) {
    float history_luminance = dnsrLuminance(history_radiance);
    float luminance = dnsrLuminance(radiance);
    float diff = abs(history_luminance - luminance) / max(max(history_luminance, luminance), float(0.5f));
    return diff * diff;
}
uint dnsrPackFloat16(vec2 v)
{
    return packHalf2x16(v);
}
vec2 dnsrUnpackFloat16(uint a)
{
    return unpackHalf2x16(a);
}
uvec2 dnsrPackFloat16_4(vec4 v) { return uvec2(dnsrPackFloat16(v.xy), dnsrPackFloat16(v.zw)); }
vec4 dnsrUnpackFloat16_4(uvec2 a) { return vec4(dnsrUnpackFloat16(a.x), dnsrUnpackFloat16(a.y)); }
vec3 dnsrClipAABB(vec3 aabb_min, vec3 aabb_max, vec3 prev_sample) {
    vec3 aabb_center = 0.5 * (aabb_max + aabb_min);
    vec3 extent_clip = 0.5 * (aabb_max - aabb_min) + 0.001;
    vec3 color_vector = prev_sample - aabb_center;
    vec3 color_vector_clip = color_vector / extent_clip;
    color_vector_clip = abs(color_vector_clip);
    float max_abs_unit = float(max(max(color_vector_clip.x, color_vector_clip.y), color_vector_clip.z));
    if (max_abs_unit > 1.0) {
        return vec3(aabb_center + color_vector / max_abs_unit);
    } else {
        return vec3(prev_sample);
    }
}
float dnsrLocalNeighborhoodKernelWeight(float i) {
    float radius = 4.0 + 1.0;
    return exp(-3.0 * (i * i) / (radius * radius));
}

shared uint g_ffx_dnsr_shared_0[16][16];
shared uint g_ffx_dnsr_shared_1[16][16];
struct dnsrNeighborhoodSample {
    vec3 radiance;
};
dnsrNeighborhoodSample dnsrLoadFromGroupSharedMemory(ivec2 idx) {
    uvec2 packed_radiance = uvec2(g_ffx_dnsr_shared_0[idx.y][idx.x], g_ffx_dnsr_shared_1[idx.y][idx.x]);
    vec3 unpacked_radiance = dnsrUnpackFloat16_4(packed_radiance).xyz;
    dnsrNeighborhoodSample neighborSample;
    neighborSample.radiance = unpacked_radiance;
    return neighborSample;
}
struct dnsrMoments {
    vec3 mean;
    vec3 variance;
};
dnsrMoments dnsrEstimateLocalNeighborhoodInGroup(ivec2 group_thread_id) {
    dnsrMoments estimate;
    estimate.mean = vec3(0.0f, 0.0f, 0.0f);
    estimate.variance = vec3(0.0f, 0.0f, 0.0f);
    float accumulated_weight = float(0.0f);
    for (int j = -4; j <= 4; ++j) {
        for (int i = -4; i <= 4; ++i) {
            ivec2 new_idx = group_thread_id + ivec2(i, j);
            vec3 radiance = dnsrLoadFromGroupSharedMemory(new_idx).radiance;
            float weight = dnsrLocalNeighborhoodKernelWeight(float(i)) * dnsrLocalNeighborhoodKernelWeight(float(j));
            accumulated_weight += weight;
            estimate.mean += radiance * weight;
            estimate.variance += radiance * radiance * weight;
        }
    }
    estimate.mean /= accumulated_weight;
    estimate.variance /= accumulated_weight;
    estimate.variance = abs(estimate.variance - estimate.mean * estimate.mean);
    return estimate;
}
void dnsrStoreInGroupSharedMemory(ivec2 group_thread_id, vec3 radiance) {
    g_ffx_dnsr_shared_0[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance.xy);
    g_ffx_dnsr_shared_1[group_thread_id.y][group_thread_id.x] = dnsrPackFloat16(radiance.zz);
}
void dnsrLoadNeighborhood(ivec2 pixel_coordinate, out vec3 radiance) { radiance = dnsrLoadRadiance(pixel_coordinate); }
void dnsrInitializeGroupSharedMemory(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size) {
    ivec2 offset[4] = ivec2[4](ivec2(0, 0), ivec2(8, 0), ivec2(0, 8), ivec2(8, 8));
    vec3 radiance[4];
    dispatch_thread_id -= 4;
    for (int i = 0; i < 4; ++i) {
        dnsrLoadNeighborhood(dispatch_thread_id + offset[i], radiance[i]);
    }
    for (int j = 0; j < 4; ++j) {
        dnsrStoreInGroupSharedMemory(group_thread_id + offset[j], radiance[j]);
    }
}
void dnsrResolveTemporal(ivec2 dispatch_thread_id, ivec2 group_thread_id, ivec2 screen_size, vec2 inv_screen_size, float history_clip_weight) {
    dnsrInitializeGroupSharedMemory(dispatch_thread_id, group_thread_id, ivec2(screen_size));
    barrier();
    group_thread_id += 4;
    vec3 radiance = dnsrLoadFromGroupSharedMemory(group_thread_id).radiance;
    float radianceSum = radiance.x + radiance.y + radiance.z;
    if (radianceSum < 0.0001)
    {
        dnsrStoreTemporalAccumulation(dispatch_thread_id, vec3(0.0f, 0.0f, 0.0f), float(0.0f));
        return;
    }
    dnsrNeighborhoodSample center = dnsrLoadFromGroupSharedMemory(group_thread_id);
    vec3 new_signal = center.radiance;
    float roughness = dnsrLoadRoughness(dispatch_thread_id);
    float new_variance = dnsrLoadVariance(dispatch_thread_id);
    if (dnsrIsGlossyReflection(roughness)) {
        float num_samples = dnsrLoadNumSamples(dispatch_thread_id);
        vec2 uv8 = (vec2(dispatch_thread_id.xy) + vec2(0.5)) / vec2(dnsrRoundUp8(screen_size));
        vec3 avg_radiance = dnsrSampleAverageRadiance(uv8);
        vec3 old_signal = dnsrLoadRadianceReprojected(dispatch_thread_id);
        dnsrMoments local_neighborhood = dnsrEstimateLocalNeighborhoodInGroup(group_thread_id);
        vec3 color_std = vec3((sqrt(local_neighborhood.variance.xyz) + length(local_neighborhood.mean.xyz - avg_radiance)) * history_clip_weight * 1.4f);
                             local_neighborhood.mean.xyz = mix(local_neighborhood.mean.xyz, avg_radiance, vec3(0.2f, 0.2f, 0.2f));
        vec3 radiance_min = local_neighborhood.mean.xyz - color_std;
        vec3 radiance_max = local_neighborhood.mean.xyz + color_std;
        vec3 clipped_old_signal = dnsrClipAABB(radiance_min, radiance_max, old_signal.xyz);
        float accumulation_speed = float(1.0f) / max(num_samples, float(1.0f));
        float weight = (float(1.0f) - accumulation_speed);
        new_signal.xyz = mix(new_signal.xyz, avg_radiance, float(1.0f) / max(num_samples + float(1.0f), float(1.0f)));
        {
            vec3 radiance_min = avg_radiance.xyz - color_std * vec3(1.0f, 1.0f, 1.0f);
            vec3 radiance_max = avg_radiance.xyz + color_std * vec3(1.0f, 1.0f, 1.0f);
            new_signal.xyz = dnsrClipAABB(radiance_min, radiance_max, new_signal.xyz);
        }
        new_signal = mix(new_signal, clipped_old_signal, weight);
        new_variance = mix(dnsrComputeTemporalVariance(new_signal.xyz, clipped_old_signal.xyz), new_variance, weight);
        if (any(isinf(new_signal)) || any(isnan(new_signal)) || isinf(new_variance) || isnan(new_variance)) {
            new_signal = vec3(0.0f, 0.0f, 0.0f);
            new_variance = float(0.0f);
        }
    }
    dnsrStoreTemporalAccumulation(dispatch_thread_id, new_signal, new_variance);
}
)DNSR";
