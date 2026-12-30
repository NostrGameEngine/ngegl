# EGL_NGE_compositor

The NGEGL compositor provides renderable layers on an EGL surface. It uses the same GLES code on the
Metal and Vulkan backends and composites in a private shared context. A successful call to
`eglEndCompositorFrameNGE` presents the surface. Skip `eglSwapBuffers` for that frame.

For a simple window, use one opaque layer sized to the surface. Add a
separate UI layer at display resolution when scaling the scene. The
[compositor probe](../src/tests/egl_tests/NgeCompositorProbe.cpp) shows
the complete acquire, render, release and submit sequence.

## Entry points

Check the EGL display extension string for `EGL_NGE_compositor` and resolve the entry points with
`eglGetProcAddress`. The C types are declared in [eglext_nge.h](../include/EGL/eglext_nge.h), included by `EGL/eglext.h`.
Bind a GLES 3 context with the chosen EGL surface as both read and draw target. Use that context
for each call on the compositor.

1. Pass the surface and its config to `eglCreateCompositorNGE`. A handle of zero indicates failure.
2. Start a frame with `eglBeginCompositorFrameNGE`.
3. Acquire each layer by a caller-assigned nonzero key, a pixel width and height, and storage
   flags. Pass zero for both dimensions to match the EGL surface. Color defaults to RGBA8. Request
   RGBA16F or a sampleable depth attachment with the storage flags. A zero depth texture means the
   layer has color only.
4. Bind the acquired textures to the application's FBO and render with the acquired pixel size as
   its viewport. Release the layer with `eglReleaseCompositorLayerNGE`. The names are borrowed. GLES
   texture storage remains owned by the compositor. A resize may replace the names.
5. Supply the released layers from back to front to `eglEndCompositorFrameNGE`. Rectangles use
   bottom-left normalized coordinates. The optional source rectangle crops the acquired image.
   Leave a layer out to hide it for the frame.
   The call restores the application's current context and GL state. Producer and consumer work
   is ordered with shared GLES fences.
6. Use `eglCancelCompositorFrameNGE` to discard an open frame, including its acquisitions.
   Destroy unused layers between frames. Destroy the compositor while its owner context and surface
   are current, before destroying either of those EGL objects.

Each layer can request opaque, premultiplied-alpha, or straight-alpha composition. Depth-aware
layers supply their own depth texture and request read and write independently. Depth values
are conventional window depths in a shared projection so 0 is near and 1 is far. Source color
and the destination EGL surface must use compatible color conventions.

## HDR output

Create a floating-point EGL surface with `EGL_GL_COLORSPACE_SCRGB_LINEAR_EXT` and use its
config to create the compositor. Call `eglSetCompositorHdrOutputNGE` with the owner current
before beginning a frame. Headroom is the peak brightness relative to diffuse white and
must be at least one. Reference white is the positive linear output value of diffuse white.
Update both values when the display changes. A client can use headroom one when a scRGB
surface moves to an SDR display.

Acquire scene and UI colors with `EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE` and submit
relative linear sRGB colors with 1.0 at diffuse white. Set `colorRange` to the headroom for
spatial filtering. The compositor blends in FP16, clamps the composed RGB to the requested
headroom and scales by reference white at presentation. The same resolve applies to
interpolated frames. The host supplies its scene tone mapping.

## Filters

Linear uses bilinear sampling. Fast uses the spatial SGSR1 shader when the image needs to grow.
Fast applies a spatial antialiasing filter unless the input declares it already has AA. It
runs before SGSR1 for a smaller source and at source resolution for a 1:1 layer. Supply the
scene first and native-resolution UI later in the submission to keep text sharp. Quality uses
MetalFX Temporal on macOS and FidelityFX Super Resolution 3.1 on Vulkan when the effect and
per-frame inputs are available. Quality uses the spatial filter as its fallback. A 1:1 Quality
layer can use temporal antialiasing at native resolution. Larger source layers are downsampled.

## Temporal inputs and frame generation

Acquire the scene with `EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE` and
`EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE`. The motion flag selects float depth and an RG16F motion
texture. Supply the pre-exposure, actual frame interval, perspective camera planes and vertical
field of view, and pixel jitter through `EGLCompositorTemporalNGE`. Motion describes the displacement
from the current sample to its previous position in the top-left coordinate system. The motion
scales convert the components stored in the texture into render pixels. Set the reset-history bit
on a camera cut. Include these inputs on the initial frame so that the effects can initialize history.

Jitter specifies where a pixel sampled the scene relative to its center, in render pixels
(+X right, +Y down). Motion is the displacement from current to previous in those display axes.
NGEGL converts both to native texture coordinates for temporal reconstruction and interpolation.

FSR 3.1 supports adjusting its final RCAS sharpening independently of scene resolution and
temporal AA. Query `EGL_COMPOSITOR_TEMPORAL_SHARPNESS_SUPPORTED_NGE`, then use
`eglSetCompositorTemporalSharpnessNGE` between frames (0 disables RCAS, 1000 is maximum,
250 is the default). MetalFX manages its own filtering.

On Vulkan, Quality uses FSR at 1:1 and below display resolution unless the optional
NVIDIA backend described below is selected. For FSR, the actual input
extent goes into `renderSize` on each dispatch. The requested size capped at the output
extent sets the context capacity. FSR computes
its own exposure and shading changes. The compositor has no application-supplied reactive
or transparency masks, so moving translucent effects can be harder to reconstruct.

Query `EGL_COMPOSITOR_TEMPORAL_SUPPORTED_NGE` and `EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE`
with `eglQueryCompositorNGE`. Availability depends on the active native device and the installed
effect. The `LAST_TEMPORAL_LAYERS` and `LAST_GENERATED_FRAMES` queries report work performed for the
latest composition. `LAST_PRESENTED_FRAMES` counts successful swaps for the last submission,
including interpolated frames. With a sync interval of one, the
two successive swaps for an interpolated pair can occupy two display refresh intervals.

Set `EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE` on the first, opaque, full-surface scene to request
one interpolated frame. Submit UI separately so it is composed over both images. Generation uses
MetalFX Frame Interpolation on macOS 26+ or the FSR 3.1 optical flow and frame interpolation effects
on Vulkan. It skips the first frame, discontinuities, unsupported layer layouts and undersized
targets. Use a swap interval of one for sequential presentation on a window surface. Host-side
swap calls must be suppressed for a frame submitted to the compositor.

## Building the Vulkan effects

On Linux x64, build the optional FidelityFX module using CMake, Ninja, a Vulkan SDK and a host C++ compiler.
The build script pins the SDK revision and applies the Vulkan memory and swapchain fixes required
for this integration. The SDK's `sdk/LICENSE.txt` applies to the resulting library.

```sh
python3 scripts/build_nge_fsr31.py out/dependencies/fidelityfx out/fidelityfx-vk
```

On Windows x64, use an x64 Developer PowerShell for Visual Studio 2022 with
CMake 3.23 or later and the Vulkan SDK 1.3.250 or later. Run the usual
[desktop sync](../builder/README.md#native-desktop) first. Use a separate checkout
for the [Windows SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v1.1.4/sdk).
The script builds one DLL containing the Vulkan backend, upscaler, optical flow,
frame interpolation and downsampler. It checks the exports with `dumpbin`.

```powershell
python scripts/build_nge_fsr31.py out/dependencies/ffx-win out/ffx-win
python builder/build.py desktop --fsr out/dependencies/ffx-win --fsr-library out/ffx-win/ffx_backend_vk_x64.dll
```

Replace `desktop` with `pcvr` for [OpenXR](../xr/README.md#pcvr-vulkan-projection).
PCVR uses the upscaler per eye and leaves presentation timing to the XR runtime.

For a manual build, set `angle_nge_fsr31_include_dir` to the SDK's absolute `sdk/include`
path in the ANGLE GN args before compiling the renderer. Place the matching backend
library alongside `libGLESv2`.

| Target | Backend library | Build path |
| --- | --- | --- |
| Linux x64 | `libffx_backend_vk_x64.so` | Use the script above and the [builder's FSR options](../builder/README.md#native-desktop). |
| Windows x64 | `ffx_backend_vk_x64.dll` | Use the Windows commands above with the matching SDK headers. |

Standard desktop packages work without the optional module. Adding a DLL alone
cannot enable FSR in a renderer built without the SDK headers.

The desktop profiles default to Vulkan on Windows and Linux and Metal on macOS.
`ANGLE_DEFAULT_PLATFORM` selects another backend if the build includes it.

See [NgeCompositorProbe.cpp](../src/tests/egl_tests/NgeCompositorProbe.cpp) for a pbuffer example. Set `NGE_REQUIRE_TEMPORAL=1`
and `NGE_REQUIRE_FRAME_GENERATION=1` to require both paths during validation.
Set `NGE_REQUIRE_HDR=1` to require the floating-point scRGB pixel checks.

## Adaptive scene resolution

Pass `EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE` at acquisition to let the compositor
reduce that layer below its requested dimensions. Read the actual width and height from
the returned image before setting the viewport or allocating dependent targets. Clear the
flag to restore the requested size on the next acquisition. Set the target presentation
rate between frames with `eglSetCompositorTargetFpsNGE` (default 60). The requested size is the starting size and ceiling. The
controller measures successful presentations, including generated frames, in 1.5-second windows
and discards the slowest interval. A window counts as overloaded when its average exceeds the
frame budget by 6% and at least a quarter of the presentations are slow. A new size needs two consecutive
overloaded windows before a reduction. Once it has stayed within budget for four consecutive
windows, it needs four overloaded windows to change. A reduction can cover 5 to 20 percentage
points, bounded by the floor. Each resize has a settling interval. Two ineffective reductions
also trigger a 30-second cooldown.

A normal increase is five percentage points and requires six consecutive windows with enough
headroom for the larger image. A layer holding its target at VSync keeps its size. After a
sustained switch from one to two successful presentations per submitted frame, the controller
discards the old timing window. If the measured output cadence meets the target, it tests a
higher scale in bounded steps. The measured cost at each new size determines whether it can be
kept. For Quality layers, the controller also respects the maximum upscale factor
reported by MetalFX when the requested size permits it. An explicit size below the supported
range uses spatial filtering. Frame generation and adaptive sizing can be enabled independently.

Leave auto scaling off for native-size UI layers. For magnified UI, Normal sharpens the bilinear interpolation weights and Quality uses
clamped bicubic filtering, including alpha. Native-size HUDs retain their original pixels.

## Optional NVIDIA reconstruction

Keep the Vulkan FSR module installed for fallback and frame interpolation. To add NGX, obtain
[NVIDIA DLSS SDK v310.9.16](https://github.com/NVIDIA/DLSS/releases/tag/v310.9.16) with its
release binaries for Linux or Windows x64 (Git LFS) and review its license.
Build beside the matching NGEGL desktop libraries.

```sh
python3 scripts/build_nge_dlss.py /path/to/DLSS out/builder/desktop-linux-x64-fsr
```

In the same x64 Developer PowerShell used for FSR, run

```powershell
python scripts/build_nge_dlss.py C:/SDK/DLSS out/builder/desktop-windows-x64-fsr
```

Keep `libnge_dlss.dll`, `nvngx_dlss.dll`, `nvngx_dlssd.dll` and
`NVIDIA-DLSS-LICENSE.txt` in the output directory. NGX uses `%LOCALAPPDATA%/ngegl/ngx`
for its Windows cache.

Only opaque Quality layers on NVIDIA Vulkan devices attempt NGX. The renderer uses DLAA
at native resolution and DLSS Super Resolution below native, with model M or L for Ultra
Performance. Dynamic input size must stay within the range returned by NGX. Unavailable
drivers, unsupported dimensions and failed dispatches use FSR for that frame. NGX ignores
the FSR sharpness parameter. Off, Fast, overlay filtering and FSR frame generation are independent.

The module requires Vulkan 1.2, buffer device address and the device extensions
listed in `NgeDlss.h`. Check this list for both SR and Ray Reconstruction when updating
the pinned SDK. ANGLE requests the extensions during device creation. The compositor
checks the enabled list without calling NGX's pre-device discovery API at presentation.

Set `EGL_COMPOSITOR_FORCE_FSR_BIT_NGE` on temporal submissions to bypass NGX.
Query `EGL_COMPOSITOR_VULKAN_UPSCALER_NGE`
after presentation for the active temporal backend (0 idle, 1 FSR, 2 DLSS, 3 DLAA,
4 Ray Reconstruction). Mask the low byte before decoding the backend. Bit 8 advertises
support for the four ray guides. Bit 9 indicates FSR is active during a bounded wait
before retrying NGX after a platform error. Forcing FSR cancels pending retries.

For startup diagnostics, `NGE_NGX_TRACE=1` logs discovery, initialization, feature creation
and first evaluation. `NGE_DISABLE_NGX=1` skips NGX discovery for the entire process without
changing saved preferences. To isolate Vulkan and NGX initialization from the application, run
the probe with the installed module. It needs no window and does not render a frame.
Exit codes are 0 for successful initialization, 1 for unavailable and 2 for a setup error.

```sh
c++ -std=c++17 -Isrc -Ithird_party/vulkan-headers/src/include src/tests/nge/DlssProbe.cpp \
  -l:libvulkan.so.1 -ldl -o out/nge-dlss-probe
NGE_NGX_TRACE=1 out/nge-dlss-probe out/builder/desktop-linux-x64-fsr/libnge_dlss.so
```

On Windows x64, use the Vulkan SDK import library.

```powershell
cl /std:c++17 /EHsc /Isrc /I"$env:VULKAN_SDK/Include" src/tests/nge/DlssProbe.cpp "$env:VULKAN_SDK/Lib/vulkan-1.lib" /Foout/DlssProbe.obj /Feout/nge-dlss-probe.exe
$env:NGE_NGX_TRACE = '1'
./out/nge-dlss-probe.exe ./out/builder/desktop-windows-x64-fsr/libnge_dlss.dll
```

With a fixed resolution, a client with ray-traced reflections can pass the base member of
`EGLCompositorRayGuidesNGE` and set `EGL_COMPOSITOR_RAY_GUIDES_BIT_NGE`. All four texture
names must remain valid until presentation finishes. They contain linear diffuse albedo,
view-dependent specular albedo, signed world normals with linear roughness in alpha, and
specular hit distance in scene units. Use 65504 for a miss. Supply unjittered world-to-view
and view-to-clip matrices in row-vector convention for the actual texture orientation.
In this mode Ray Reconstruction replaces the separate reflection denoiser and temporal
upscaler. Its preset is DLAA at 1:1, or a Super Resolution preset below 1:1. The four
guides always match the input scene dimensions, even if reflections were traced at
half or quarter resolution. Dynamic resolution uses the ordinary upscaler instead. No DLSS frame generation module is built or loaded.

The following dispatch test uses stubbed SDK calls. Missing extensions and forced evaluation
errors exercise fallback. Run the game on an RTX GPU to check feature creation and image quality.

```sh
sdk=/path/to/DLSS
c++ -std=c++17 -Isrc -Ithird_party/vulkan-headers/src/include -I"$sdk/include" \
  src/tests/nge/DlssDispatchTest.cpp "$sdk/lib/Linux_x86_64/libnvsdk_ngx.a" \
  -pthread -ldl -o out/dlss-dispatch-test
out/dlss-dispatch-test
```
