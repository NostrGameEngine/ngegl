# NGEGL

NGEGL is a fork of [ANGLE](https://github.com/google/angle) that brings modern
rendering features to OpenGL ES 3.1 applications through EGL and GLES extensions.

The goal is OpenXR-style composition on every GLES 3.1 platform. Render a
lower-resolution scene and a sharp, display-resolution UI as independent
layers. On a desktop, NGEGL presents the layers to an EGL surface. In a
headset, the OpenXR runtime controls frame timing and presentation.

[Build NGEGL](builder/README.md) · [Set up OpenXR](xr/README.md) · [ANGLE documentation](doc/)

[Download CI builds](https://github.com/NostrGameEngine/ngegl/actions/workflows/renderer.yml)
or [use the Maven bundles](builder/README.md#maven-bundles).

## Native backends

| Target | Default backend | Details |
| --- | --- | --- |
| **Windows x64 and ARM64** | **Vulkan** | D3D11 is available for GLES 3.0 compatibility |
| Linux x64 and ARM64 | Vulkan | X11 and Wayland |
| macOS Intel and Apple silicon | Metal | GLES 3.1 by default, MetalFX on supported systems |
| iOS ARM64 | Metal | Device and simulator builds |
| Android ARM64 | Vulkan | App-local EGL and GLES libraries in `ngegl-android` |
| Meta Quest | Native OpenGL ES | OpenXR and JNI in `xr-android` |

OpenGL ES is the application API. The release profiles exclude the desktop OpenGL and WebGPU backends. On Windows, choose the backend when opening the EGL display. Pass
`EGL_PLATFORM_ANGLE_TYPE_ANGLE` with `EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE`
for GLES 3.1 or `EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE` for a GLES 3.0 compatibility
profile. The context version arrives later in `eglCreateContext`. An unqualified
display defaults to Vulkan and honors `ANGLE_DEFAULT_PLATFORM=d3d11` for compatibility.

## What NGEGL adds

For a window, create a GLES 3.1 context and make it current. Check the exact
extension names with `glGetStringi(GL_EXTENSIONS, i)` for GLES and
`eglQueryString(display, EGL_EXTENSIONS)` for EGL. Load supported functions
with `eglGetProcAddress`. For PCXR, [prepare Vulkan](doc/EGL_NGE_openxr.md)
**before** initializing EGL.

| Feature | Extension |
| --- | --- |
| Scene and UI layers, dynamic resolution, upscaling and frame generation | [`EGL_NGE_compositor`](doc/EGL_NGE_compositor.md) |
| Vulkan device selection and stereo swapchain transfer for PCXR | [`EGL_NGE_openxr`](doc/EGL_NGE_openxr.md) |
| [HDR presentation](doc/EGL_NGE_compositor.md#hdr-output) on compatible scRGB surfaces | `EGL_EXT_pixel_format_float`, `EGL_EXT_gl_colorspace_scrgb_linear` |
| Ray queries with hardware acceleration or a shader fallback | [`GL_NGE_ray_query`](doc/GL_NGE_ray_query.md) |
| Shader indexing of 2D and cube texture tables | [`GL_NGE_bindless_texture`](doc/GL_NGE_bindless_texture.md) |
| Task and mesh shaders with a compute fallback | [`GL_NGE_mesh_shader`](doc/GL_NGE_mesh_shader.md) |
| Hierarchical depth pyramids for visibility tests | [`GL_NGE_hierarchical_depth`](doc/GL_NGE_hierarchical_depth.md) |
| Denoising for reflections, global illumination and ambient occlusion | [`GL_NGE_denoiser`](doc/GL_NGE_denoiser.md) |
| Adaptive shading rate maps on Vulkan | [`GL_NGE_adaptive_shading_rate`](doc/GL_NGE_adaptive_shading_rate.md) to generate, `GL_EXT_fragment_shading_rate_attachment` to apply |
| Multiple views of the same texture storage | `GL_EXT_texture_view`, `GL_OES_texture_view` |

Use `eglQueryCompositorNGE` to check for temporal upscaling and frame generation.
The compositor can use MetalFX on macOS or [FSR 3.1 on Vulkan](doc/EGL_NGE_compositor.md#building-the-vulkan-effects)
on Linux and Windows x64. Both Vulkan builds can load the optional
[NVIDIA module](doc/EGL_NGE_compositor.md#optional-nvidia-reconstruction) for DLSS
Super Resolution, DLAA and Ray Reconstruction. FSR handles frame generation.
These Vulkan effects require a build with the matching SDK and runtime libraries.

## OpenXR

The [optional OpenXR modules](xr/README.md) provide Java and JNI bindings,
graphics interop and swapchain transfers. Applications own the frame loop and input. Desktop window builds can
use the compositor without installing an OpenXR runtime.

- **PCXR (Linux and Windows x64)** uses `XR_KHR_vulkan_enable2` and the
  [`EGL_NGE_openxr` bridge](doc/EGL_NGE_openxr.md) to share the
  runtime's Vulkan device and submit stereo views with optional per-eye FSR 3.1.
- **Standalone Quest** uses native GLES through `XR_KHR_opengl_es_enable`.
  The runtime can provide foveation (`XR_FB_foveation`), sharpening and
  super resolution (`XR_FB_composition_layer_settings`) and SpaceWarp
  (`XR_FB_space_warp`).
