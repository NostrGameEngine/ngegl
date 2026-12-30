# GL_NGE_ray_query

Trace rays in a GLES shader against a scene of instanced geometry. The same
shader API works with hardware traversal or the renderer's software path.

Check `GL_NGE_ray_query` on the current context. Resolve the [host functions](../include/GLES2/gl2ext_angle.h)
with `eglGetProcAddress` and query `GL_MAX_ACCELERATION_STRUCTURE_BINDINGS`.
If the extension is absent, use a shader variant without ray queries.

## Build and bind a scene

This example uses one triangle with three tightly packed XYZ vertices in the buffer `vertices`. A bottom-level structure stores the
geometry. A top-level structure places instances in the scene.

```c
GLuint objects[2];
glGenAccelerationStructures(2, objects);
glBuildTriangleAccelerationStructure(objects[0], vertices, 0, 3 * sizeof(GLfloat),
                                     3, 0, 0, GL_NONE, 0, 0);
const GLfloat identity[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
glSetAccelerationStructureInstance(objects[1], 0, objects[0], identity, 7, 255, 0);
glBuildTopLevelAccelerationStructure(objects[1], 1, 0);
glBindAccelerationStructure(0, objects[1]);
```

The instance transform is a row-major 3×4 matrix. The example uses custom
index 7 and mask 255. Reuse the geometry across instances. When a transform
changes, update its instance and rebuild the top level.

## Trace in GLSL ES

```glsl
#version 310 es
#extension GL_NGE_ray_query : require
precision highp float;
precision highp int;
layout(binding = 0) uniform accelerationStructureEXT scene;

bool hitTriangle(vec3 origin, vec3 direction) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, scene, 0u, 255u, origin, 0.001, direction, 32.0);
    while (rayQueryProceedEXT(query)) {
        rayQueryConfirmIntersectionEXT(query);
    }
    return rayQueryGetIntersectionTypeEXT(query, true)
        == gl_RayQueryCommittedIntersectionTriangleEXT;
}
```

This loop assumes triangle geometry. For a committed hit, read the custom
index with `rayQueryGetIntersectionInstanceCustomIndexEXT(query, true)` and
the ray parameter with `rayQueryGetIntersectionTEXT(query, true)`.
After the final draw or dispatch, unbind with `glBindAccelerationStructure(0, 0)`
and release both objects with `glDeleteAccelerationStructures(2, objects)`.

See [SoftwareBvhUpdateTest.cpp](../src/tests/nge/SoftwareBvhUpdateTest.cpp)
for a complete Vulkan compute example with shared instances and moving geometry.
