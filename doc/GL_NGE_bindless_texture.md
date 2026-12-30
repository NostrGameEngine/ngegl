# GL_NGE_bindless_texture

Index textures by slot in a GLES 3.1 shader. Each context owns
two tables of ordinary immutable texture objects. A fragment or compute invocation
can select a different texture from its neighbors using a 32-bit unsigned slot.
Textures may have different sizes, mip chains and color formats. The same object
can also be bound to a conventional texture unit in the same draw.

## Use a slot

1. Check support and query the [table capacities](#host-api).
2. Assign a slot, bind the texture and store the slot index in the material.
3. Pass the index to the [shader](#glsl-es). Clear a slot with texture zero
   before handing the index to another material.

## Availability

Check the exact extension name with `glGetStringi(GL_EXTENSIONS, i)` on the
current context before compiling the shader variant. Check [`GL_NGE_ray_query`](GL_NGE_ray_query.md)
independently when combining the two. Entry point addresses can be available
even when the current context cannot use the extension.

* Metal uses Tier 2 argument buffers on devices supporting the renderer's ES 3.1 path.
* Vulkan requires Vulkan 1.2 or newer, non-uniform indexing of sampled images,
  update-after-bind sampler and sampled image capacity for both tables alongside
  ordinary GL resources, and room for a fifth descriptor set.
* ES 3.0, WebGL, protected contexts and other backends omit the extension.
  An application can keep its existing material draws or use compatible array
  textures in a separate shader variant. ANGLE never silently resizes source
  images, builds atlases or splits draws to emulate the feature.

## Host API

The public declarations live in [gl2ext_angle.h](../include/GLES2/gl2ext_angle.h).
After checking support, query both capacities. The current shader layout reserves
1,024 2D slots and 128 cube slots. Each table starts at zero.

```cpp
auto bindSlot = reinterpret_cast<PFNGLBINDTEXTURESLOTNGEPROC>(
    eglGetProcAddress("glBindTextureSlotNGE"));
GLint max2D = 0, maxCube = 0;
glGetIntegerv(GL_MAX_TEXTURE_2D_SLOTS_NGE, &max2D);
glGetIntegerv(GL_MAX_TEXTURE_CUBE_SLOTS_NGE, &maxCube);

// Both textures already have immutable storage and uploaded texels.
bindSlot(GL_TEXTURE_2D, 7, albedo);
bindSlot(GL_TEXTURE_CUBE_MAP, 7, environment);
// Store 7u in the material record for each field.
```

`glBindTextureSlotNGE(target, slot, texture)` replaces the selected entry for
subsequent draws and dispatches. A texture name of zero clears the entry.
Deleting a texture clears its entries in the deleting context. Changes to texels
with `glTexSubImage2D` are visible through both paths without re-registering.
The application owns the slot allocator and must keep indices in material records
consistent when reusing slots. Slot numbers are local to the context and target.
They have no relationship to GL object names or 64-bit ARB/NV handles.

| Condition | GL error |
| --- | --- |
| Target other than `GL_TEXTURE_2D` or `GL_TEXTURE_CUBE_MAP` | `GL_INVALID_ENUM` |
| Slot at or above the limit for that target | `GL_INVALID_VALUE` |
| Nonzero name with no matching complete, immutable object of that target | `GL_INVALID_OPERATION` |
| Depth, stencil or integer format | `GL_INVALID_OPERATION` |

Use normalized or floating-point color textures created with `glTexStorage2D`.
Configure sampling on each texture. Separate sampler objects bound to conventional
texture units do not affect these tables. For portable results keep the default
min/max LOD clamps. Metal has a separate device budget for distinct argument
buffer sampler states. Reuse sampler settings across materials.

## GLSL ES

Require the extension in each fragment or compute shader that uses it. All four
overloads return a high-precision `vec4`. Coordinate type selects the table.

```glsl
vec4 textureLodNGE(uint slot, vec2 uv, float lod);
vec4 textureLodNGE(uint slot, vec3 direction, float lod);
vec4 textureGradNGE(uint slot, vec2 uv, vec2 dx, vec2 dy);
vec4 textureGradNGE(uint slot, vec3 direction, vec3 dx, vec3 dy);
```

An empty slot returns opaque black. Out-of-range indices return transparent
black, including `0xffffffffu`. The built-ins require explicit LOD or gradients.
Keep gradients local to the same primitive when shading across UV seams or
material boundaries. For example, a deferred shader can use stored or
reconstructed UV gradients. This minimal fragment shader uses an explicit LOD.

```glsl
#version 310 es
#extension GL_NGE_bindless_texture : require
precision highp float;
precision highp int;

layout(std430, binding = 0) readonly buffer Materials {
    uvec4 maps[]; // albedo, normal, packed ORM, environment cube
};
uniform highp usampler2D materialIds;
uniform highp sampler2D uvBuffer;
layout(location = 0) out vec4 color;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    uint id = texelFetch(materialIds, pixel, 0).r;
    if (id >= uint(maps.length())) {
        color = vec4(0.0);
        return;
    }
    vec2 uv = texelFetch(uvBuffer, pixel, 0).xy;
    color = textureLodNGE(maps[id].x, uv, 0.0);
}
```

For a ray hit, the application can use the instance custom index to look up
material or geometry data. For meshes with multiple materials, use the primitive
index and per-triangle mapping as well. Interpolate the triangle's UVs using
the barycentric coordinates before sampling. The renderer leaves the material
layout and the lighting model to the application.

## Resource use

Keep tables stable across draws. The backends cache the encoded table by
revision. Editing a binding or changing texture state can cause a new table to
be encoded on the next use. The renderer tracks the resources for a table even
when a shader only samples a subset. Remove unused entries. Keep writable
attachments and storage images out of a table being sampled, and observe the
usual GL memory barrier rules between passes.

## Standalone verification

Build `libEGL` and `libGLESv2` from this fork with the selected backend enabled.
Run [NgeBindlessTextureProbe.cpp](../src/tests/egl_tests/NgeBindlessTextureProbe.cpp)
from the repository root with `OUT` set to the build directory.

```sh
c++ -std=c++17 -Iinclude src/tests/egl_tests/NgeBindlessTextureProbe.cpp \
    -L"$OUT" -lEGL -lGLESv2 -o "$OUT/nge-probe"
# macOS
DYLD_LIBRARY_PATH="$OUT" MTL_DEBUG_LAYER=1 "$OUT/nge-probe" metal
# Linux with a display and Vulkan validation layers installed
LD_LIBRARY_PATH="$OUT" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation "$OUT/nge-probe" vulkan
```

The probe expects an ES 3.1 device with the extension. It checks an exact ES 3.0
context first, then validates shader gating, slot errors, per-pixel SSBO indices,
cube sampling, ordinary sampler coexistence, mutation and deletion, program binary
reload where supported, and 256 independent textures in both one draw and one
compute dispatch. With ray queries available, a triangle hit selects a different
texture from a miss. Look for `NGE_RAY_MATERIAL_PASS` for that case and
`NGE_BINDLESS_TEXTURE_PASS` for the overall result.
