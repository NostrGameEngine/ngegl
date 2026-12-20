#!/usr/bin/env python3
"""Translate the FidelityFX SDK FP32 reflection kernels into ANGLE ESSL 310."""
import re
import subprocess
import sys
from pathlib import Path

vendor = Path(sys.argv[1])  # sdk/include/FidelityFX/gpu/denoiser
output = Path(__file__).resolve().parents[1] / 'src/libGLESv2/effects/FidelityFX.inc'
header = (vendor / 'ffx_denoiser_reflections_reproject.h').read_text().split('#ifndef')[0]
result = ['// Generated with scripts/generate_nge_dnsr.py. Adapted for GL clip space and ESSL 310.',
          '\n'.join(line.rstrip() for line in header.splitlines())]
types = dict(FfxInt32='int', FfxUInt32='int', FfxFloat32='float', FfxFloat32Mat4='mat4',
             FfxInt32x2='ivec2', FfxInt32x3='ivec3', FfxUInt32x2='ivec2', FfxBoolean='bool',
             FFX_GROUPSHARED='shared', FFX_PARAMETER_OUT='out', FFX_GROUP_MEMORY_BARRIER='barrier()',
             ffxLerp='mix', ffxPackHalf2x16='packHalf2x16', ffxFract='fract')
for dim in '234':
    types['FfxFloat32x' + dim] = 'vec' + dim
for kernel, name in [('reproject','Reproject'), ('prefilter','Prefilter'),
                     ('resolve_temporal','ResolveTemporal')]:
    path = vendor / ('ffx_denoiser_reflections_' + kernel + '.h')
    data = subprocess.check_output(['clang', '-E', '-P', '-DFFX_GLSL=1', '-DFFX_HALF=0',
                                    '-x', 'c', str(path)], text=True)
    # Dispatch dense tiles directly. Use signed pixel coordinates at image edges.
    data = data.split('void ' + name + '(')[0]
    data = re.sub(r'\bconst ', '', data)
    data = re.sub(r'\b(Ffx\w+|FFX_\w+|ffx\w+)\b', lambda m: types.get(m[0],m[0]), data)
    data = data.replace('projected.y = (1 - projected.y);','projected.z = projected.z * 0.5 + 0.5;')
    data = data.replace('coord.y = (1 - coord.y);','coord.z = coord.z * 2.0 - 1.0;')
    data = data.replace('coord.xy = 2 * coord.xy - 1;', 'coord.xy = 2.0 * coord.xy - 1.0;')
    data = data.replace('FFX_SELECT((round_down == value), value, value + 8)', '(value + 7) & ~7')
    data = re.sub(r'ivec2 (offset|sample_offsets)\[\d*\] = \{([^}]+)\};',
                  lambda m: 'ivec2 %s[%d] = ivec2[%d](%s);' % (m[1], m[2].count('ivec2'),
                              m[2].count('ivec2'), m[2]), data)
    # Packed shared memory must stay unsigned. Pixel arithmetic requires explicit casts.
    data = re.sub(r'\bint (g_ffx_dnsr_shared_[0-9]|FFX_DNSR_Reflections_PackFloat16\(|a\)\s*\{\s*return unpackHalf)', r'uint \1', data)
    data = re.sub(r'\bivec2 (packed_\w+|FFX_DNSR_Reflections_PackFloat16_4|a\) \{ return vec4)',r'uvec2 \1',data)
    data = data.replace('return ivec2(FFX_DNSR_Reflections_Pack','return uvec2(FFX_DNSR_Reflections_Pack')
    data = data.replace('= ivec2(g_ffx_dnsr_shared_', '= uvec2(g_ffx_dnsr_shared_')
    data = data.replace('    return 0;\n','').replace('    return vec2(0.0f, 0.0f);\n','')
    data = re.sub(r'\(0\.5f?\).xx','vec2(0.5)',data)
    data = data.replace('pixel_coordinate.xy + vec2','vec2(pixel_coordinate.xy) + vec2')
    data = data.replace('4 + 1.0;', '4.0 + 1.0;')
    data = data.replace('dispatch_thread_id.x + 0.5, dispatch_thread_id.y + 0.5)', 'dispatch_thread_id) + vec2(0.5)')
    data = data.replace('uv = vec2(dispatch_thread_id) + vec2(0.5) / screen_size;', 'uv = (vec2(dispatch_thread_id) + vec2(0.5)) / vec2(screen_size);')
    data = data.replace('screen_size * reprojection_uv', 'vec2(screen_size) * reprojection_uv')
    data = data.replace('max_samples * (1.0','float(max_samples) * (1.0')
    data = data.replace('/ FFX_DNSR_Reflections_RoundUp8(screen_size);', '/ vec2(FFX_DNSR_Reflections_RoundUp8(screen_size));')
    data = data.replace('if (FFX_DNSR_Reflections_IsGlossyReflection(roughness)) {\n        float disocclusion_factor;',
        '''if (resetHistory) {
        FFX_DNSR_Reflections_StoreRadianceReprojected(dispatch_thread_id, vec3(0));
        FFX_DNSR_Reflections_StoreVariance(dispatch_thread_id, 1.0);
        FFX_DNSR_Reflections_StoreNumSamples(dispatch_thread_id, 1.0);
    } else {
        float disocclusion_factor;''')
    data = data.replace('    group_thread_id -= 4;', '    barrier();\n    group_thread_id -= 4;')
    # NGE traces have explicit hit validity. Reject a previous miss on newly exposed surfaces.
    data = data.replace("if ( (reprojection_uv.x > 0.0f)",
                        "if (disocclusion_factor >= 0.9 && (reprojection_uv.x > 0.0f)")
    data = data.replace("float prev_variance = ", """if (!sameHit(dispatch_thread_id, reprojection_uv))
                disocclusion_factor = 0.0;
            float prev_variance = """)
    data = data.replace("out vec3 reprojection) {", """out vec3 reprojection) {
    reprojection_uv = vec2(-1.0);
    reprojection = vec3(0.0);""")
    # Dense deterministic traces need a broader footprint for rough receivers
    # at full rate. Retain the SDK's bilateral weights and sample count. Expand
    # only the prefilter halo from four to six texels (8000 bytes total).
    if kernel == 'prefilter':
        data = data.replace('[16][16]', '[20][20]')
        a = data.index('    ivec2 offset[4]')
        b = data.index('float FFX_DNSR_Reflections_GetEdgeStoppingNormalWeight', a)
        data = data[:a] + """    for (int i = group_thread_id.y * 8 + group_thread_id.x; i < 400; i += 64) {
        ivec2 dst = ivec2(i % 20, i / 20);
        ivec2 src = dispatch_thread_id - group_thread_id + dst - 6;
        vec3 radiance, normal;
        float variance, depth;
        FFX_DNSR_Reflections_LoadNeighborhood(src, radiance, variance, normal, depth, screen_size);
        FFX_DNSR_Reflections_StoreInGroupSharedMemory(dst, radiance, variance, normal, depth);
    }
}
""" + data[b:]
        data = data.replace('group_thread_id += 4;', 'group_thread_id += 6;')
        data = data.replace('Resolve(ivec2 group_thread_id,', 'Resolve(float radius, ivec2 group_thread_id,')
        data = data.replace('Resolve(group_thread_id,', """Resolve(
            1.0 + smoothstep(0.025, 0.18, center_roughness) *
                  float(screen_size.y) / float(textureSize(depth, 0).y), group_thread_id,""")
        data = data.replace('group_thread_id + sample_offsets[i];',
                            'group_thread_id + ivec2(round(vec2(sample_offsets[i]) * radius));')
        data = data.replace('weight *= variance_weight;', 'weight *= variance_weight * spatialWeight;')
        # Wide lobes should integrate real emitter edges, not classify them as
        # outliers. Only relax the photometric weight, never the geometry terms.
        data = data.replace('GetRadianceWeight(avg_radiance, center.radiance.xyz, center.variance);',
                            'GetRadianceWeight(avg_radiance, center.radiance.xyz, center.variance);\n    accumulated_weight = mix(accumulated_weight, 1.0, radius - 1.0);')
        data = data.replace('weight *= FFX_DNSR_Reflections_GetRadianceWeight(avg_radiance, neighbor.radiance.xyz, center.variance);',
                            'weight *= mix(FFX_DNSR_Reflections_GetRadianceWeight(avg_radiance, neighbor.radiance.xyz, center.variance), 1.0, radius - 1.0);')
        # Depth changes smoothly along a tilted receiver. Compare the neighbor
        # against the local plane instead of rejecting a valid sample at grazing
        # angles. The smaller one-sided slope avoids crossing silhouettes.
        data = data.replace('void FFX_DNSR_Reflections_Resolve(float radius,', """
float localSlope(ivec2 p, ivec2 d, float centerDepth) {
    float a = centerDepth - g_ffx_dnsr_shared_depth[p.y - d.y][p.x - d.x];
    float b = g_ffx_dnsr_shared_depth[p.y + d.y][p.x + d.x] - centerDepth;
    return abs(a) < abs(b) ? a : b;
}
void FFX_DNSR_Reflections_Resolve(float radius,""")
        data = data.replace('    int sample_count = 15;', """    vec2 slope = vec2(localSlope(group_thread_id, ivec2(1,0), center.depth),
                      localSlope(group_thread_id, ivec2(0,1), center.depth));
    int sample_count = 15;""")
        data = data.replace('GetEdgeStoppingDepthWeight(center.depth, neighbor.depth);',
                            'GetEdgeStoppingDepthWeight(center.depth, neighbor.depth - dot(slope, vec2(new_idx - group_thread_id)));')
        # NGE has premultiplied probe coverage. Filter it with the very same
        # material, normal, depth and radiance weights as the signal.
        data = data.replace('    vec3 radiance;\n    float variance;', '    vec3 radiance;\n    float coverage;\n    float variance;')
        data = data.replace('neighborSample.radiance = unpacked_radiance.xyz;', 'neighborSample.radiance = unpacked_radiance.xyz;\n    neighborSample.coverage = unpacked_radiance.w;')
        data = data.replace('vec3 normal, float depth) {', 'vec3 normal, float depth, float coverage) {')
        data = data.replace('PackFloat16(radiance.zz)', 'PackFloat16(vec2(radiance.z, coverage))')
        data = data.replace('dst, radiance, variance, normal, depth);', 'dst, radiance, variance, normal, depth, texelFetch(signal, pixel(src), 0).a);')
        data = data.replace('    vec3 accumulated_radiance =', '    float coverage = center.coverage * accumulated_weight;\n    vec3 accumulated_radiance =')
        data = data.replace('        accumulated_weight += weight;', '        coverage += neighbor.coverage * weight;\n        accumulated_weight += weight;')
        data = data.replace('    accumulated_radiance /= accumulated_weight;', '    resolvedCoverage = coverage / accumulated_weight;\n    accumulated_radiance /= accumulated_weight;')
        data = data.replace('    vec3 resolved_radiance = center.radiance;', '    resolvedCoverage = center.coverage;\n    vec3 resolved_radiance = center.radiance;')
    data = data.replace('FFX_DNSR_Reflections_', 'dnsr')
    result.append('constexpr char k' + name + '[] = R"DNSR(' + data.rstrip() + '\n)DNSR";')
output.write_text('\n'.join(result) + '\n')
