# GL_NGE_mesh_shader

Run task and mesh stages from a GLES 3.1 application.
It prefers compatible native mesh pipelines on Vulkan and Metal. The portable
path uses GLES 3.1 compute, storage buffers and indirect rasterization. Both
paths use an ordinary ESSL 3.10 fragment shader.

The extension provides its own program API and a portable subset of mesh
shading. It makes no claim of GL_EXT_mesh_shader conformance. It has no
dependency on a particular meshlet format, scene graph, compositor or material.

## Draw a mesh

1. Check support and build a program from the [shader sources](#shader-interface).
   The task stage is optional. Check the returned handle and compilation log.
2. Bind the input buffers, set uniforms on the borrowed stage programs and
   call `glDrawMeshTasksNGE`. Use the [backend queries](#native-selection)
   to check which path handled the draw.
3. Reuse the program for subsequent frames and delete it on the owning context.

## Availability and lifetime

Check the current context's extension string before using the entry points.
A non-null result from `eglGetProcAddress` alone is insufficient. The extension
is gated on a non-WebGL, unprotected ES 3.1+ context, at least four SSBO binding
points, four compute storage blocks, two vertex storage blocks, a storage
block size of at least 1 MiB and a usable compute dispatch limit. The regular
per-stage resource limits still apply to every generated program.

See [gl2ext_angle.h](../include/GLES2/gl2ext_angle.h) for declarations and function pointer types.

```c
GLuint glCreateMeshProgramNGE(const GLchar *taskSource, const GLchar *meshSource,
                              const GLchar *fragmentSource, GLuint maxMeshGroupsPerTask,
                              GLsizei logSize, GLchar *log);
void glDeleteMeshProgramNGE(GLuint pipeline);
GLuint glGetMeshProgramStageNGE(GLuint pipeline, GLenum stage);
void glGetMeshProgramivNGE(GLuint pipeline, GLenum pname, GLint *value);
void glDrawMeshTasksNGE(GLuint pipeline, GLuint x, GLuint y, GLuint z);
void glDrawMeshTasksIndirectNGE(GLuint pipeline, GLintptr offset, GLuint maxGroups);
```

All sources are null-terminated. Pass a null task source and a bound of one for
direct mesh dispatch. With a task stage the bound is the maximum product of its
three child dimensions, from 1 through 1024. Use the tightest known bound.
Creation returns zero on failure. Supply a writable log to receive diagnostics
or pass zero and a null pointer to skip them. Invalid API arguments set GL
errors. Shader compilation failures are reported through the log.

A pipeline belongs to the creating context. Cache it across frames and delete
it with `glDeleteMeshProgramNGE`. Query the borrowed program name for
`GL_TASK_SHADER_NGE`, `GL_MESH_SHADER_NGE` or `GL_FRAGMENT_SHADER` to obtain
uniform locations and use `glProgramUniform*` on the corresponding stage.
An absent task stage returns zero. Uniforms have independent storage per
stage. Leave the borrowed programs linked and owned by the pipeline.
The fragment stage shares its program with an internal vertex shader.

| Query | Meaning |
| --- | --- |
| `GL_MESH_BACKEND_NGE` | Preferred direct path for this linked program |
| `GL_MESH_LAST_DRAW_BACKEND_NGE` | Path selected for the last submitted nonempty draw, initially `GL_NONE` |
| `GL_MESH_BATCH_SIZE_NGE` | Maximum parent groups per batch for this pipeline |
| `GL_MESH_FIRST_RESERVED_BINDING_NGE` | First of the four reserved upper SSBO slots |
| `GL_MESH_SCRATCH_BYTES_NGE` | Sum of current GL buffer capacities in bytes |
| `GL_MESH_SCRATCH_ALLOCATIONS_NGE` | Cumulative workspace allocations and growths |

The last three queries are context-wide and accept pipeline zero. They exclude
backend caches, driver allocations and application resources.

## Native selection

Use automatic selection by default. To compare with the portable implementation,
start a fresh process with `ANGLE_FEATURE_OVERRIDES_ENABLED=useComputeMeshShader`.
Combine independent features with a colon, for example
`useComputeMeshShader:useComputeRayQuery`. Apply these overrides before the
first display is initialized. A program query returns `GL_MESH_BACKEND_NATIVE_NGE`
or `GL_MESH_BACKEND_COMPUTE_NGE`. Check the last draw to distinguish an actual
dispatch from eligibility. Neither query waits for GPU completion.

```c
GLint selected = GL_NONE;
glDrawMeshTasksNGE(pipeline, groupCount, 1, 1);
glGetMeshProgramivNGE(pipeline, GL_MESH_LAST_DRAW_BACKEND_NGE, &selected);
```

Vulkan uses `VK_EXT_mesh_shader`. Metal uses a Metal 3 mesh pipeline with
an optional object function for the task stage. Both support points, lines,
triangles, per-vertex and per-primitive outputs, task payloads and shared
read-only streams. Use consecutive locations starting at zero for multiple
outputs. Use the same GL buffer bindings for both paths.

For native task and mesh input streams, use an explicit binding, one unsized
array and no block instance name, for example
`layout(std430,binding=0) readonly buffer Positions { vec4 position[]; };`.
Native variants also accept individual float, int, uint and bool uniforms,
numeric vectors, square float matrices and sampler2D inputs, including
`GL_NGE_hierarchical_depth` queries. Use the borrowed stage programs to
update uniforms just as for compute. A task and its children can read the
same buffer.

For bounded indirect draws the renderer validates the command on the GPU
before native dispatch. Use a tight bound so it fits the device limits even
when the distribution of work across axes is unknown at submission time.
There is no CPU readback of arguments.

The portable variant stays linked. It handles other resources such as
uniform blocks, uniform arrays, writable storage and user shared memory,
as well as incompatible state, additional extensions and grids outside
native limits. Native eligibility also depends on device limits for local
storage, workgroup and output size. Check the last draw for the actual path.

## Direct output on Vulkan

A triangle mesh stage may opt in with `#pragma nge_direct_mesh_outputs(on)`.
It must call `SetMeshOutputsEXT` uniformly before any output writes, stay
within its declared vertex and primitive counts, write only valid triangle
indices and never read an output. The native Vulkan translator can then
write straight to the mesh outputs and skip the shared copies and final
workgroup barrier. Point size, primitive culling and depth remapping retain
the staged implementation. The pragma does not change compute or Metal.

## Shader interface

Start each task and mesh source with `#version 310 es` and
`#extension GL_NGE_mesh_shader : require`. This directive belongs to the
compound program API. Supply the fragment source as regular ESSL.
The prefix `ngeMesh` is reserved for the lowering pass. Macros and conditional
compilation are handled before interface translation.

Example mesh stage emitting a triangle without a vertex array or a task stage

```glsl
#version 310 es
#extension GL_NGE_mesh_shader : require
layout(local_size_x=4) in;
layout(triangles, max_vertices=3, max_primitives=1) out;
out vec3 tint[];

void main()
{
    SetMeshOutputsEXT(3u, 1u);
    uint i = gl_LocalInvocationIndex;
    if (i < 3u) {
        vec2 xy = vec2(i == 1u ? 1.0 : -1.0, i == 2u ? 1.0 : -1.0);
        gl_MeshVerticesEXT[i].gl_Position = vec4(xy, 0.0, 1.0);
        tint[i] = vec3(1.0, 0.0, 0.0);
    }
    if (i == 0u)
        gl_PrimitiveTriangleIndicesEXT[0] = uvec3(0, 1, 2);
}
```

The fragment shader can consume `in highp vec3 tint;`. Call
`glDrawMeshTasksNGE(pipeline, 1, 1, 1)` to draw one group.

- Use one compute local-size declaration. Group IDs, group counts and global
  invocation IDs retain their logical 3D meaning across internal batches.
  Without a task stage the mesh grid is the draw grid. With a task stage each
  parent supplies a separate child grid.
- Declare points, lines or triangles and both output bounds. Bounds are
  decimal constants in 1 through 256 after preprocessing. The implementation
  also needs enough compute shared memory for the declared output arrays.
- Call `SetMeshOutputsEXT(vertices, primitives)` once in uniform control flow.
  The arguments must agree across the group. Write clip-space positions, any
  point sizes, and the zero-based local indices in
  `gl_PrimitivePointIndicesEXT`, `gl_PrimitiveLineIndicesEXT` or
  `gl_PrimitiveTriangleIndicesEXT`. Initialize every live output and stay
  within the declared arrays. Zero counts or counts above the declared
  bounds discard the group. Invalid indices are clamped to the last vertex.
- Each varying uses its own unsized output array of float, int, uint or a
  corresponding vector. Matching by name and explicit locations are supported.
  Use flat interpolation for integers. `perprimitiveEXT out uint id[];`
  becomes `flat in highp uint id;` on the fragment side. Up to 32 declarations
  are accepted subject to the backend's varying and shared memory limits.
- Set `gl_MeshPrimitivesEXT[i].gl_CullPrimitiveEXT` to suppress coverage.
  Compute compacts live primitives. Native triangle draws use degenerate
  indices for culled triangles. The default is false. Order is preserved inside a mesh group.
  Groups reserve output space atomically and can arrive in any order. Prefer
  this path for opaque geometry or order-independent work.
- In an optional task stage, finish main with one uniform call to
  `EmitMeshTasksEXT(x,y,z)`. Zero or over-budget grids emit no children.
  To pass data, use an identical named struct declaration in both stages,
  followed by `taskPayloadSharedEXT Payload payload;`. Each field is a single
  scalar or vector of the types above or a fixed array of up to 1024 of them.
  The padded payload limit is 16 KiB per parent. Children receive their own
  shared copy. Synchronize any shared computations inside your own stage.
- Input data comes from normal shader resources. Keep application SSBOs below
  the first reserved binding. An input may be a Hi-Z pyramid when the
  hierarchical depth extension is available. The application owns the depth
  generation, history and visibility policy.

## Dispatch and storage

Write `gl_MeshVerticesEXT[i].gl_Position` in the same clip coordinates as
`gl_Position` in a vertex shader. On Vulkan, the native path applies depth
conversion in the viewport when depth clip control is available and in the
mesh shader otherwise. Applying a second conversion in application code
breaks depth comparisons against conventional draws and Hi-Z.

A direct grid has at most 2^24 groups. A zero dimension skips work. For an
indirect draw, bind an unmapped GL_DRAW_INDIRECT_BUFFER containing three packed
unsigned 32-bit dimensions at a four-byte aligned byte offset. The entire
buffer must fit in a storage block. Specify a tight upper bound on the product
of the dimensions in `maxGroups`, up to 2^24. The GPU rejects zero and
out-of-bound grids without a CPU readback. An overestimate may submit empty
batches. For GPU-written commands and input SSBOs issue
`glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT)`
before the call. Keep the arguments immutable throughout the draw.

The command initializer resets the cursors and validates the grid on the GPU.
The optional task dispatch compacts child records and publishes the live count.
On Vulkan the compute fallback dispatches a bounded grid. Groups check the
GPU-produced count before reading a child record, unpacking a grid or invoking
user code. This avoids fetching indirect compute arguments from the same
buffer that the next stage uses for allocation. Inactive groups still incur
launch overhead. Metal uses an indirect dispatch for the compacted children.
The mesh compute stage exports live geometry. Indexed indirect draws
allow shared vertices to benefit from the hardware vertex cache. Per-primitive
outputs instead use a vertex puller and indirect array draw. Internal barriers
order compute writes, indirect commands, indices and raster reads. The
extension restores the current program, VAO, both indirect bindings and
modified SSBO bindings and ranges. Active, unpaused transform feedback is
unsupported.

The compute path batches grids using the worst-case output size, device
dispatch limit and an 8 MiB target. A single parent exceeding the target
can still run in a batch of one if its children fit a dispatch and each
buffer fits both the device storage-block limit and `INT_MAX / 4` bytes.
Otherwise creation fails. Four buffer slots grow on demand and are reused
across programs in the context. Retained capacity can exceed the batch
target. Deleting the last
pipeline frees the buffers, internal VAO and command initializer. Context
destruction also releases remaining programs and buffers in a share group.

## Standalone regression

Build libEGL and libGLESv2 together. From the repository root, for a Vulkan
build with its runtime dependencies on the library search path, run

```sh
out="$PWD/out/vk"
c++ -std=c++17 -O2 -Iinclude -DNGE_PLATFORM=EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE \
    src/tests/nge/MeshShaderTest.cpp -L"$out" -Wl,-rpath,"$out" -lEGL -lGLESv2 \
    -o "$out/mesh-test"
"$out/mesh-test"
```

For Metal use the Metal output directory and
`EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE`. Enable the Metal API and shader
validation layers with `MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1`.
The test prints `NGE_MESH_SHADER_OK` after pixel, depth, state, rejection,
resource reuse and destruction checks. The depth test checks `gl_FragCoord.z`
with a non-default depth range. To exercise the shader conversion on a
Vulkan device that supports depth clip control, repeat the test with
`ANGLE_FEATURE_OVERRIDES_DISABLED=supportsDepthClipControl:supportsDepthClipNegativeOneToOneDynamicState`.
The elapsed time includes CPU submission and
GPU completion of a synthetic workload. It is not a game benchmark.


Set `NGE_EXPECT_NATIVE=1` or `NGE_EXPECT_COMPUTE=1` to assert the direct
triangle and SSBO grid paths. Add `NGE_EXPECT_ALL_NATIVE=1` on devices
that should also run the task, indirect, uniform, topology, Hi-Z and payload
cases natively. The test compares every pixel of a 32 by 32
grid across direct, bounded indirect and direct dispatches. For timing, set
`NGE_MESH_BENCHMARK=1` without validation layers. Discard the first batch,
then compare the median time per draw across fresh processes. This measures
submission and completion for 1,024 independent two-triangle groups.
