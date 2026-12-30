# Building NGEGL

Run the commands below from the renderer root with Python 3.9 or newer.
The builder compiles this checkout and writes output to `out/builder/`.
Desktop libraries can be built independently of the [OpenXR modules](../xr/README.md).

## Native desktop

Install the host toolchain described in [ANGLE's setup instructions](../doc/DevSetup.md)
and put Chromium depot_tools on PATH. Use a fresh clone for the initial sync.
Existing gclient configurations are preserved. Sync updates dependencies declared
in DEPS. Skip it on an already provisioned checkout.

```sh
python3 builder/build.py sync
python3 builder/build.py desktop -j 4
python3 builder/build.py package 0.0.0-SNAPSHOT
```

* Linux uses Vulkan with X11 and Wayland. Install the system Wayland development headers.
* macOS uses Metal with GLES 3.1 by default. Use `--metal gles30` for the older profile.
* Windows uses the system Vulkan loader by default. D3D11 is also available.
  Set `DEPOT_TOOLS_WIN_TOOLCHAIN=0` before syncing.
  Use `./builder/setup-windows-sdk.ps1 -AngleDir "$PWD"` if the pinned Windows SDK is missing.
* Use `--arch x64` or `--arch arm64` to select the target CPU. Use `--generate-only`
  to validate the GN build graph without compiling or staging anything.

Load `libEGL` and `libGLESv2` from the same output directory. Classifier
JARs store them under `native/angle/<system>/<cpu>`. On Linux and Windows x64, pass `--fsr` with
the SDK checkout and `--fsr-library` with the matching Vulkan backend (`.so` or `.dll`).
See [FSR builds](../doc/EGL_NGE_compositor.md#building-the-vulkan-effects) and
[optional NVIDIA reconstruction](../doc/EGL_NGE_compositor.md#optional-nvidia-reconstruction).
These SDK-specific builds stay outside the generic Maven bundles.

## OpenXR

The [OpenXR module](../xr/README.md) contains the Java bindings, JNI sources,
Android GLES implementation and Vulkan bridge. Use a full JDK with a Java 21
toolchain and an Android SDK. Set `ANDROID_HOME` and install the NDK for
Android builds. The Java bindings need the `nge-xr-api` contracts. Pass
`--engine /path/to/checkout` for an explicit source build, including the
`nge-xr` and `jme3-lwjgl3` modules for PCVR. Use `--offline` with a populated
Gradle cache.

| Command after `python3 builder/build.py` | Output |
| --- | --- |
| `xr-test` | Host binding and portable contract tests with the default checkout |
| `quest` | OpenXR API JAR under `xr/openxr/build/libs` and arm64 AAR under `xr/android-native/build/outputs/aar` |
| `quest --release` | Release AAR and the API JAR |
| `bindings` | PCVR JARs under `xr/pcvr/build/bindings` |
| `pcvr` | Vulkan renderer, PCVR JARs and `libopenxrjni.so` on Linux or `openxrjni.dll` on Windows x64 |
| `ios-device` or `ios-simulator` | Metal frameworks for arm64, built on macOS with Xcode |

Quest uses the Android GLES stack directly. It needs neither desktop GN nor
a Vulkan loader. The application owns the Activity and APK. The PCVR native build
requires the desktop sync, CMake, OpenXR 1.1 development files and Vulkan
headers. PCVR uses the system Vulkan loader and a separate output directory.
If an older PCVR build contains a private `libvulkan.so.1` or `vulkan-1.dll`, move that build
directory aside before rebuilding. A private loader can override the one used
by the OpenXR runtime.
Use the same FSR options as on desktop to enable per-eye FSR.

## Bundles and publishing

`desktop` stages a single classifier at a time in `out/builder/artifacts`.
`package VERSION` verifies the per-library hashes and renderer revision and
writes classifier JARs plus a combined JAR to `out/builder/dist/VERSION`.
Use `--input` for collected classifier directories and `--require-all` to
require all six desktop targets. The [workflow](../.github/workflows/renderer.yml)
checks the builder on pull requests and pushes to master. Run it manually to
build all six bundles without publishing. To check the local publication metadata
after packaging, run

```sh
VERSION=0.0.0-SNAPSHOT bash xr/gradlew -p builder/publish generatePomFileForRendererNativesPublication
```

The Gradle publication defaults to `org.ngengine:ngegl-natives`. Pass the
same value in `package --artifact` and `ARTIFACT_ID` to override the artifact ID.
The available destinations are staging (`-PreleaseCandidate=true` with a
final version), the project registry, GitHub Packages and Sonatype.
Publication is a separate explicit Gradle operation. Review the POM and the
release contents before publishing.

Run `python3 builder/test_build.py` for the local routing and packaging checks.
