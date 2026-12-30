# OpenXR in NGEGL

NGEGL provides Java and JNI bindings, session management, controller input
and projection layers. The OpenXR runtime owns the swapchains and decides
when to present each frame. See the [binding license](LICENSE).

| Target | Graphics binding | Submission |
| --- | --- | --- |
| Linux and Windows x64 | [Vulkan bridge](../doc/EGL_NGE_openxr.md) | Transfer the two GLES views to an acquired Vulkan image |
| Quest | Native GLES 3.1 | Render into the runtime's GLES swapchain |

## Builds

From the renderer root, run `python3 builder/build.py quest` for Android or
`python3 builder/build.py pcvr` for PCVR on Linux or Windows x64. The [builder guide](../builder/README.md)
lists the host dependencies and the bindings-only command.

Run the following commands from `xr/` with a full JDK and Android SDK.
The [portable contracts](nge-xr-api/README.md) are included for standalone builds.
See [Maven bundles](../builder/README.md#maven-bundles) for dependencies and platform classifiers.
To build against an explicit
source checkout, provide the directory containing the contract and adapter
modules. Use `:nge-xr-api:test` only with the standalone contract project.

```sh
bash gradlew -PincludeXr=true -PngeEngineDir=/absolute/path/to/checkout \
  :openxr:test :android-native:assembleDebug
```

The generated JNI dispatch requires an OpenXR 1.1 loader. Android uses
Khronos Prefab and the NDK. To build the Linux JNI library, install Vulkan
headers and the OpenXR SDK with its CMake package. Run these steps from
this directory with JAVA_HOME set to the full JDK.

```sh
bash gradlew -PincludeXr=true -PngeEngineDir=/absolute/path/to/checkout :openxr:jar
cmake -S android-native/src/native -B build/native
cmake --build build/native
```

Add the resulting library directory to java.library.path. The system loader
must be able to locate the active OpenXR runtime. The loader, runtime and
renderer are separate libraries. NGEGL's EGL and GLES libraries are built with GN.

## PCVR Vulkan projection

PCVR uses the Vulkan bridge by default. Compile NGEGL with the
following GN arguments. OpenXR support is optional for ordinary window builds.
The runtime and renderer must use the same system Vulkan loader. Do not ship
a private Vulkan loader next to the PCVR binaries.

```gn
angle_enable_vulkan = true
angle_enable_nge_openxr = true
angle_shared_libvulkan = true
angle_use_custom_libvulkan = false
# Optional. Point this at the FidelityFX SDK headers used by the desktop renderer.
angle_nge_fsr31_include_dir = "//ffx/include"
```

Create a fresh graphics context for the selected device. Restart the
session and create a new context to change devices. Keep `libEGL.so`, `libGLESv2.so`,
`libopenxrjni.so` and optionally `libffx_backend_vk_x64.so` together in the
renderer directory on Linux. An OpenXR runtime must be active.

On Windows x64, use an x64 Developer PowerShell with a full JDK and the Vulkan SDK.
Point `CMAKE_PREFIX_PATH` at an installed OpenXR 1.1 SDK if CMake cannot find it.
From the renderer root, run `python builder/build.py pcvr` after the desktop sync.
The output contains `libEGL.dll`, `libGLESv2.dll` and `openxrjni.dll`. The build
also stages `openxr_loader.dll` when the SDK exports a shared loader target.
Keep this directory on `PATH` for dependent DLLs. For per-eye FSR, pass the
[Vulkan effects options](../doc/EGL_NGE_compositor.md#building-the-vulkan-effects).

From `xr/`, use the matching adapter sources to stage the Java bindings and
exercise twelve headset submissions with Quality, Fast and Quality again.

```sh
bash gradlew -PincludeXr=true -PngeEngineDir=/absolute/path/to/checkout \
  -PrendererDir=/absolute/path/to/renderer :pcvr:stageBindings :pcvr:stereoSmoke
```

### Initialization and shutdown

1. Create an OpenXR instance with `XR_KHR_vulkan_enable2` and get the HMD
   system. Before initializing a **new** EGL display call
   `OpenXrVulkan.prepare(instance, systemId, eglGetProcAddress)` with the
   address from the exact EGL library that will create the context.
2. On the same thread initialize the display and make its Vulkan-backed
   context current. The runtime participates in Vulkan instance creation,
   selects the physical device and creates the device. Call
   `bridge.createSession()` to bind the actual device and queue. Always
   close the bridge, including after a failed initialization.
3. Choose a color format offered by the runtime with `OpenXrVulkan.selectColor`.
   Allocate a single-sampled two-layer GL array in that format and call
   `OpenXrProjection.vulkan` with the texture name and vertical flip policy.
   Each rendered frame is transferred to the acquired image on the session
   queue before release. The Vulkan images stay owned by the runtime.
4. Use `projection.driver(...)` for pacing, poses and submission. End an
   aborted frame with `endFrame(false)`. Close the driver before the projection,
   then free the application texture, bridge, session and graphics context.
   A failed projection transfer releases the acquired image and ends the
   frame with zero layers. Recreate a failed session.

Quality uses the optional FSR 3.1 compositor functions. Each eye has a
separate history. Both use the same reusable 2D scratch targets in sequence.
The application supplies per-eye depth, motion, jitter, near/far and vertical FOV
and computes frame time from predicted display times. The final transfer
uses the Vulkan queue selected during initialization. There is no desktop
window swap or desktop frame generation. Fast, Off and missing FSR use spatial
presentation. A failed eye discards both reconstructed images.

Vulkan currently submits stereo color only. Runtime depth and motion layers,
SpaceWarp and additional GL composition surfaces require the GLES binding.
The presence of local FSR depth and motion textures does not change this.

## Quest

The application supplies the Activity, manifest and APK. Use the platform
EGL display and request `XR_KHR_opengl_es_enable` at instance creation.
The Android JNI library does not build the PCVR Vulkan bridge. NGEGL
submits the projection and supported composition layers with `xrEndFrame`.
The headset runtime handles presentation, layer filtering and SpaceWarp
when enabled and supported. Request the FB profile extensions before creating
the instance. On devices exposing `GL_QCOM_texture_foveated`, create a capable
projection with level 2 and initial state off. Between frames, call
`projection.setAdaptiveVrs(true)` to try dynamic foveation and then fixed
medium. Pass `false` to disable it. Rejected swapchains use ordinary stereo.

Android uses the platform GLES 3.1 context. `QuestEffects` compiles the renderer's
compute kernels for two-layer arrays on demand. One native handle owns the
histories for a single stereo view. Release it before tearing down EGL.
Configure Android CMake with `-DNGE_QUEST_SMOKE=ON` to build the optional
`quest-effects-smoke` pbuffer test. Run the executable on the matching ABI
with adb. It checks filtering, per-eye history, reset and GL state restoration.
It can run without an OpenXR runtime.
