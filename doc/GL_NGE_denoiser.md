# GL_NGE_denoiser

Filter linear lighting signals before composing the scene. The reflection
path keeps history in a context-local handle. The diffuse path uses two
texture pairs supplied by the caller.

Available on supported, unprotected GLES 3.1+ contexts on Vulkan and Metal
outside WebGL. Check the context extension list before loading the
[entry points](../include/GLES2/gl2ext_angle.h) with `eglGetProcAddress`.

## Choose a signal

| Input | Call | State |
| --- | --- | --- |
| Traced reflections only | `glDenoiseReflectionsNGE` | One handle per view |
| Reflections blended with environment probes | `glDenoiseMergedReflectionsNGE` | Separate handle, coverage in alpha |
| Diffuse GI and visibility | `glDenoiseDiffuseWithHistoryNGE` | Swap signal and surface textures after success |

```c
// At startup, with the rendering context current
GLuint handle = glCreateDenoiserNGE();

// Per frame, fill inputs using the texture and matrix layout below.
GLboolean filtered = handle && glDenoiseReflectionsNGE(handle, &inputs);
GLuint color = filtered ? inputs.outputTexture : inputs.radiance;

// At shutdown, with the same context current
if (handle) {
    glDeleteDenoiserNGE(handle);
}
```

## Entry points

```c
GLuint glCreateDenoiserNGE(void);
GLboolean glDenoiseReflectionsNGE(GLuint handle, const GLReflectionInputsNGE *inputs);
void glDeleteDenoiserNGE(GLuint handle);
GLboolean glDenoiseDiffuseNGE(const GLDiffuseInputsNGE *inputs);
GLboolean glDenoiseReflectionsWithStrengthNGE(GLuint handle, const GLReflectionSettingsNGE *settings);
GLboolean glDenoiseDiffuseWithStrengthNGE(const GLDiffuseSettingsNGE *settings);
GLboolean glDenoiseMergedReflectionsNGE(GLuint handle, const GLMergedReflectionFilterNGE *settings);
GLboolean glDenoiseDiffuseWithSmoothingNGE(const GLDiffuseFilterNGE *settings);
GLboolean glDenoiseDiffuseWithHistoryNGE(const GLDiffuseHistoryNGE *settings);
```

## Strength, smoothing and history

The optional strength entry points in [gl2ext_nge_denoiser.h](../include/GLES2/gl2ext_nge_denoiser.h)
take the original inputs followed by a float in [0, 1]. Each call mixes the
input with the filtered result at the final write. Legacy calls use 1.
Out-of-range or NaN strengths fail with `GL_INVALID_VALUE`. Zero outputs
the raw signal but still dispatches. Skip the call to disable filtering and
reset the history when enabling it again.

The two filter structures append strength and smoothing floats to the original
inputs. Both range from 0 to 1. Smoothing scales spatial neighbor weights by
twice the setting before temporal accumulation. 0.5 keeps the standard kernel.
Zero leaves only the center in the spatial prefilter. Reprojection and
temporal clipping remain active.

Use `glDenoiseMergedReflectionsNGE` when the signal includes the probe.
Alpha is traced coverage. The filter keeps that coverage, passes probe-only
pixels through unchanged and scales the correction by coverage at transitions.
Legacy reflection dispatches expect premultiplied traced light only. Keep
separate histories for the two input types.

`glDenoiseDiffuseWithHistoryNGE` appends a frame cap (1–64 including the current
frame) and a stochastic visibility flag to the spatial settings. One frame
disables reprojection. Each bilinear history tap is validated against depth
and normal. Partial matches reduce accumulation. A matching receiver keeps
its frame budget across camera motion. Stochastic inputs retain their mean
visibility and bounced light across misses. A soft luminance limit on new
HDR samples uses reprojected light or the local spatial neighborhood and
leaves visibility untouched. Use `GL_FALSE` for deterministic screen-space
inputs with local history clipping. Older layouts remain valid.

## Diffuse inputs

Diffuse dispatches filter linear GI in RGB and visibility in alpha together.
Pass scene depth, packed normals and motion, the material guide and separate
pairs of previous and output images for the signal and surface. The caller
owns and swaps both RGBA16F pairs. Set reset when their contents are stale.

## Reflection inputs

Create one handle per temporal sequence on the owning context. Delete it on
that context. Creation returns zero if effect initialization fails. Dispatch
requires base-level-zero 2D textures with identity swizzle. Use linear color.
All dimensions match the trace extent except the depth hierarchy.

| Input field | Meaning |
| --- | --- |
| radiance | RGBA16F traced RGB premultiplied by coverage A, or merged RGB including probes for the merged entry point |
| depthHierarchy | Complete [R32F Hi-Z texture](GL_NGE_hierarchical_depth.md) at trace resolution or larger |
| normalRoughness | RGBA16F signed world-space unit normal and linear roughness (perceptual roughness squared) |
| motion | RG16F or RGBA16F XY in previous UV minus current UV |
| hitDistance | RGBA16F Z in world units, zero on a miss. May share the motion texture |
| outputTexture | Independent immutable RGBA16F result |
| reset | Nonzero on camera cuts or incompatible changes |
| inverseProjection, inverseView, previousViewProjection | Column-major 4x4 matrices using OpenGL clip conventions |

A new handle or a trace resize resets history. The caller must also reset after
a discontinuity such as a view change or a gap in the sequence. A false result
means the caller must discard the output. The denoiser reads mip zero of the
hierarchy. Coarser levels are available to other effects and culling.

## Implementation

Both backends use an ESSL port of AMD FidelityFX reflection reprojection,
prefilter and temporal resolve. The port uses dense 8x8 groups, GL coordinates,
clamped edge reads, hit validity, premultiplied coverage and a roughness-scaled
prefilter with local depth slope compensation. It requires at least 14 compute
texture units, four writable images and 8000 bytes of shared memory. The
diffuse path uses an independent NGE kernel, with depth and normal weighting,
motion reprojection and separate treatment of stochastic GI and visibility.

The generated kernels include AMD's license. To reproduce them with the fork's
FidelityFX checkout at `2c90b7f4b877b97e5779aa4d09d338c1e29cb75c`, run

```sh
python3 scripts/generate_nge_dnsr.py out/dependencies/ffx31-linux/sdk/include/FidelityFX/gpu/denoiser
```


[Build and run the standalone test](GL_NGE_image_effects.md#standalone-regression-test).
