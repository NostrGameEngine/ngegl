# Image effects

These two extensions share a [standalone test](../src/tests/nge/ImageEffectsTest.cpp).
Check them independently on the current GLES context.

- [GL_NGE_hierarchical_depth](GL_NGE_hierarchical_depth.md) builds a depth pyramid and tests visibility.
- [GL_NGE_denoiser](GL_NGE_denoiser.md) filters reflections and diffuse lighting.

## Standalone regression test

After building libEGL and libGLESv2, set OUT to the appropriate build directory.
For Metal, use EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE instead of the Vulkan value.

```sh
OUT="$PWD/out/vk"
c++ -std=c++17 -DNGE_PLATFORM=EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE -Iinclude \
    src/tests/nge/ImageEffectsTest.cpp -L"$OUT" -lGLESv2 -lEGL \
    -Wl,-rpath,"$OUT" -o "$OUT/image_effects_test"
"$OUT/image_effects_test"
```

The test checks D16, D24, D32F, odd sizes, both depth directions, multiple
pyramids, vertex/fragment/compute queries, state restoration, error handling,
HDR history, reset, deletion, probe preservation, per-signal mix and smoothing,
and extension gating on an exact ES 3.0 context.
