# GL_NGE_adaptive_shading_rate

Generate a map of shading rates from a previous frame's color and motion.
Use it to shade groups of pixels together in regions with little variation.
The compute operation requires a supported, unprotected Vulkan GLES 3.1+
context outside WebGL. It is independent of
[GL_EXT_fragment_shading_rate_attachment](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_fragment_shading_rate.txt).
Check both strings before applying a generated map to a draw. A custom map only
needs the attachment extension.

The [FidelityFX Variable Shading classifier](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v1.1.4/sdk/include/FidelityFX/gpu/vrs/ffx_variable_shading.h)
is adapted to a Vulkan compute kernel. It uses workgroup reductions, the four
base rates and optional surface guides. Regenerate its embedded SPIR-V with
`python3 scripts/compile_nge_vrs.py` using glslangValidator and spirv-val.

## Frame sequence

1. Check both extensions and query the tile size supported by the attachment.
2. Allocate the rate map described [below](#generation). Start at full rate
   until the previous frame provides valid color and motion.
3. Generate the next map, [attach it](#attachment) for the desired draws,
   then restore the combiner state and detach it. On a camera cut, skip
   the stale map and use full rate again.

See [AdaptiveShadingRateTest.cpp](../src/tests/nge/AdaptiveShadingRateTest.cpp)
for a runnable example.

## Generation

```c
void glGenerateAdaptiveShadingRateNGE(GLuint previousColor, GLuint motion,
    GLuint outputRate, GLsizei tileWidth, GLsizei tileHeight);
void glGenerateAdaptiveShadingRateGuidedNGE(GLuint previousColor, GLuint motion,
    GLuint outputRate, GLsizei tileWidth, GLsizei tileHeight, GLuint depth,
    GLuint normals, GLuint materials, GLbitfield flags);
```

All inputs are single-sample, level-zero 2D textures with the same width and
height. Use linear RGBA8, RGBA16F or RGBA32F color. Motion is current UV minus
previous UV in RG. Motion and normals also allow RG16F or RG32F. Pass zero for
all optional guides or supply both depth (D16, D24, D32F or D24S8) and normal
(octahedral RG). Optional material records carry an exact ID in B. The guided
variant keeps discontinuities at full rate. Use GL_SHADING_RATE_MOTION_ZW_BIT_NGE
to read motion from BA in a four-channel texture and
GL_SHADING_RATE_MOTION_PACKED_BIT_NGE to decode the normalized [-2, 2] range.

Use a separate immutable, single-level R8UI destination. Each dimension is
ceil(input dimension / tile size). Generation supports square tiles of 8, 16
or 32 pixels. Invalid tile parameters, guide combinations and extents raise
GL_INVALID_VALUE. Unsupported storage, aliases and missing images raise
GL_INVALID_OPERATION. The result remains on the GPU. Rate codes 0, 1, 4 and 5
represent 1x1, 1x2, 2x1 and 2x2 fragments.

## Attachment

Query GL_MAX_FRAGMENT_SHADING_RATE_ATTACHMENT_TEXEL_WIDTH_EXT and the
corresponding height. This backend reports a fixed square extent, a maximum of
one layer and no default framebuffer support. Use a user framebuffer and a
2D map or layer zero of a 2D array covering the framebuffer. The implementation
transfers the selected mip to an internal Vulkan rate attachment on the GPU
before the render pass. This works with immutable textures created without a
Vulkan shading rate usage flag. The combiner settings are GL context state.

```c
glFramebufferShadingRateEXT(GL_DRAW_FRAMEBUFFER, GL_SHADING_RATE_ATTACHMENT_EXT,
                            outputRate, 0, 1, tileWidth, tileHeight);
glShadingRateCombinerOpsEXT(GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT,
                            GL_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_EXT);
// Draw lighting here.
glShadingRateCombinerOpsEXT(GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT,
                            GL_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_EXT);
glFramebufferShadingRateEXT(GL_DRAW_FRAMEBUFFER, GL_SHADING_RATE_ATTACHMENT_EXT,
                            0, 0, 1, tileWidth, tileHeight);
```

## Standalone check

```sh
OUT="$PWD/out/vk"
c++ -std=c++17 -Iinclude src/tests/nge/AdaptiveShadingRateTest.cpp \
    -L"$OUT" -lGLESv2 -lEGL -Wl,-rpath,"$OUT" -o "$OUT/rate_test"
"$OUT/rate_test"
```

The test prints attachment availability and the device tile size. It checks
all three compute tile sizes, odd extents, a material edge and invalid sizes.
A separate color target keeps checker draws from modifying the next input.
Every run exercises a full-rate draw. On capable devices, `NGE_VRS_DRAW_OK`
confirms that the material edge kept 1x1 shading, a new uniform map on the
same attachment produced 2x2 fragments and KEEP restored 1x1 shading.
`NGE_ADAPTIVE_SHADING_RATE_OK` alone does not confirm hardware VRS.
