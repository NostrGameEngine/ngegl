# EGL_NGE_openxr

Use the Vulkan device selected by OpenXR to render GLES stereo views on
Linux and Windows x64. OpenXR controls timing, swapchain ownership and final
presentation. A window compositor is unnecessary for the headset.

Build with `angle_enable_nge_openxr=true` and a shared system Vulkan loader.
See the [build and session guide](../xr/README.md#pcvr-vulkan-projection)
and [eglext_nge_openxr.h](../include/EGL/eglext_nge_openxr.h).

## Negotiate the device before initializing EGL

1. Enable `XR_KHR_vulkan_enable2`, select the HMD system and query
   `xrGetVulkanGraphicsRequirements2KHR`.
2. Resolve `eglPrepareOpenXRNGE`, `eglBindOpenXRNGE` and `eglPresentOpenXRNGE`
   through the same `eglGetProcAddress` as the application. Require all three.
3. Fill `EGLXrBootstrapNGE` with a non-null user pointer and callbacks to
   `xrCreateVulkanInstanceKHR`, `xrGetVulkanGraphicsDevice2KHR` and
   `xrCreateVulkanDeviceKHR`. Call `eglPrepareOpenXRNGE(&bootstrap)`.
4. Initialize a fresh Vulkan-backed EGL display on that thread and make
   the GLES context current. Call `eglBindOpenXRNGE(&binding)`. If setup
   fails before binding, cancel with `eglPrepareOpenXRNGE(NULL)`.
5. Copy the returned instance, physical device, device, queue family and
   queue index into `XrGraphicsBindingVulkan2KHR` for `xrCreateSession`.
   Use the same context and queue for presentation.

## Submit a projection

Between `xrBeginFrame` and `xrEndFrame`, acquire a swapchain image and wait
for it. Render both eyes into a single-sample GLES array matching the Vulkan
image format, dimensions and layer count. With the projection function loaded
as `present`, transfer the image before releasing it.

```c
EGLXrProjectionNGE view = {0};
view.binding = binding;
view.texture = stereoTexture;
view.image = acquiredImage;
view.format = format;
view.width = width;
view.height = height;
view.layers = 2;
view.flipY = VK_FALSE;
EGLBoolean transferred = present(&view);
```

Release the image even if the transfer fails. Submit the projection layer
only after a successful transfer. End a failed frame with zero layers.
The runtime owns the Vulkan images. The application owns the GLES texture.

## Optional per-eye FSR

Resolve `eglCreateOpenXRFsrNGE`, `eglScaleOpenXRFsrNGE` and
`eglDestroyOpenXRFsrNGE` together. A null handle means temporal scaling is
unavailable. Use one handle per context with separate histories for eyes
0 and 1. Each `EGLXrFsrFrameNGE` takes ordinary 2D color, depth and motion
textures plus a distinct output texture. Supply jitter in render pixels
(+Y up), frame time in milliseconds, vertical FOV in radians and sharpness
in [0, 1]. Reset on discontinuities. Keep a spatial path for both eyes if
either dispatch fails. Destroy the handle before releasing the context.

See [OpenXrVulkan.cpp](../xr/android-native/src/native/src/OpenXrVulkan.cpp)
for the callback setup and swapchain transfer. For native GLES on Android,
use the [Quest path](../xr/README.md#quest).
