# GL_NGE_hierarchical_depth

Build a conservative depth pyramid once per view. Reuse it for visibility
queries and [reflection denoising](GL_NGE_denoiser.md).

Available on supported, unprotected GLES 3.1+ contexts on Vulkan and Metal
outside WebGL. Check the context extension list before loading the
[entry points](../include/GLES2/gl2ext_angle.h) with `eglGetProcAddress`.

## Build the pyramid

```c
// depth contains conventional window depth. Bind a new 2D texture as pyramid.
glBindTexture(GL_TEXTURE_2D, pyramid);
glTexStorage2D(GL_TEXTURE_2D, levels, GL_R32F, width, height);
glGenerateHiZNGE(depth, pyramid, GL_MAX);
```

Compute `levels` as `1 + floor(log2(max(width, height)))`. Allocate the
storage once and repeat only the last call after rendering each new depth buffer.

Generate after the current view writes depth. The source is a single-sample
2D D16, D24 or D32F depth texture. The destination is a different immutable
2D R32F texture of the same size, with a complete mip chain down to 1x1.
Set the destination base level to zero and leave the full chain accessible.
Views, packed depth/stencil, arrays and multisample textures are excluded.
Both textures belong to the caller. Reusing the allocation across frames is
encouraged. Each call overwrites every level. Sampling never triggers a build.

Use `GL_MAX` for standard near-zero depth and `GL_MIN` for reversed depth.
Level zero copies raw window depth. Each reduction covers the entire normalized
footprint, including overlapping texels for odd sizes (e.g. 5 to 2 covers
0 through 2 and 2 through 4). One compute dispatch runs per mip. No CPU readback
is involved. ANGLE orders framebuffer writes, generation and subsequent sampler
reads. The application still owns barriers for preceding incoherent shader writes.

The operation rejects an unknown reduction with `GL_INVALID_ENUM`, missing names
with `GL_INVALID_VALUE`, and unsupported or aliased storage with
`GL_INVALID_OPERATION`. No destination is allocated implicitly.

## Shader queries

Bind each complete pyramid as a regular texture with nearest magnification
and nearest-mipmap-nearest minification, identity swizzle and compare disabled.
Use an independent texture unit for each pyramid. The following example uses
ESSL 310 and the default OpenGL clip and depth ranges.

```glsl
#version 310 es
#extension GL_NGE_hierarchical_depth : require
precision highp float;
layout(binding=0) uniform highp sampler2D pyramid;

bool hidden(vec2 screenMin, vec2 screenMax, float nearestDepth) {
    return hiZQueryNGE(pyramid, screenMin, screenMax, nearestDepth, false);
}
bool boxHidden(vec3 minimum, vec3 maximum, mat4 mvp) {
    return hiZQueryNGE(pyramid, minimum, maximum, mvp, false);
}
bool sphereHidden(vec4 centerRadius, mat4 mvp) {
    return hiZQueryNGE(pyramid, centerRadius, mvp, false);
}
```

The last argument selects reversed depth and must agree with the reduction.
True means occluded. False means keep the candidate. Rectangles use normalized
UV and window depth. Supply conservative bounds and a depth no farther than
the nearest point. A sphere uses its enclosing box. Queries reject invalid
bounds and uncertain near-plane intersections, add a texel guard, and test at
most four texels at the chosen level using explicit fetches and a depth bias
of 0.00002. Use the same camera and viewport as the depth producer. A pyramid
from a previous view or frame cannot prove visibility in the new view.


[Build and run the standalone test](GL_NGE_image_effects.md#standalone-regression-test).
