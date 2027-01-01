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
Local SDK builds only enter the Maven bundle when you add `--bundle-fsr`.

## Android Vulkan

On a Linux x64 build host with depot_tools, use a dedicated checkout. For an
existing `.gclient`, include `android` in `target_os` before syncing.

```sh
python3 builder/build.py sync --android
python3 builder/build.py android --version 0.0.0-SNAPSHOT
```

Add `implementation 'org.ngengine:ngegl-android:0.0.0-SNAPSHOT'` to an Android
application targeting ARM64 and API 29 or later. This AAR supplies
`libGLESv2_angle.so` and `libEGL_angle.so`. Load the bundled libraries from
native code and resolve EGL and GLES entry points from them. Adding the AAR
alone leaves system EGL calls unchanged. Vulkan uses the Android system loader.

For Meta Quest use `xr-android` instead. It uses the device GLES driver and
the OpenXR runtime without the Vulkan AAR.

## OpenXR

The [OpenXR module](../xr/README.md) contains the Java bindings, JNI sources,
Android GLES implementation and Vulkan bridge. Use a full JDK with a Java 21
toolchain and an Android SDK. Set `ANDROID_HOME` and install the NDK for
Android builds. Use `--offline` with a populated Gradle cache.
The bindings and native bridge build directly from this repository.

| Command after `python3 builder/build.py` | Output |
| --- | --- |
| `xr-test` | OpenXR binding tests |
| `quest` | OpenXR API JAR under `xr/openxr/build/libs` and arm64 AAR under `xr/android-native/build/outputs/aar` |
| `quest --release` | Release AAR and the API JAR |
| `bindings` | OpenXR JAR under `xr/openxr/build/libs` |
| `pcxr` | Vulkan renderer, OpenXR JAR and `libopenxrjni.so` on Linux or `openxrjni.dll` on Windows x64 |
| `ios-device` or `ios-simulator` | Metal frameworks for arm64, built on macOS with Xcode |

Quest uses the Android GLES stack directly. It needs neither desktop GN nor
a Vulkan loader. The application owns the Activity and APK. The PCXR native build
requires the desktop sync, CMake, OpenXR 1.1 development files and Vulkan
headers. PCXR uses the system Vulkan loader and a separate output directory.
If an older PCXR build contains a private `libvulkan.so.1` or `vulkan-1.dll`, move that build
directory aside before rebuilding. A private loader can override the one used
by the OpenXR runtime.
Use the same FSR options as on desktop to enable per-eye FSR.

## Maven bundles

[GitHub Actions](../.github/workflows/renderer.yml) checks the builder and XR on pull
requests. Pushes to `master` and manual runs also build the native matrix. Download
`ngegl-maven-VERSION` and extract it to a local directory. Its root contains `org/`,
POMs, Maven metadata, checksums and runtime files. No registry credentials are needed
to use an extracted repository.

| Maven module | Contents |
| --- | --- |
| `org.ngengine:ngegl-natives` | EGL and GLES for Windows, Linux and macOS, each x64 and arm64 |
| `org.ngengine:ngegl-dlss-linux`, `org.ngengine:ngegl-dlss-windows` | NVIDIA plug-in, runtime libraries and license for each x64 desktop platform |
| `org.ngengine:ngegl-pcxr-natives` | OpenXR-enabled EGL, GLES and JNI for Windows and Linux x64 |
| `org.ngengine:ngegl-android` | Vulkan EGL and GLES AAR for Android ARM64 |
| `org.ngengine:ngegl-ios` | iOS 18 Metal GLES 3.1 XCFrameworks for arm64 devices and simulators |
| `org.ngengine.xr:xr-openxr` | Java 11 bindings and Vulkan bridge |
| `org.ngengine.xr:xr-android` | Quest arm64 AAR, depends on `xr-openxr` and the Khronos Android loader |

Use the desktop dependency for all platforms. In the default build its POM
pulls in both DLSS modules at runtime. Keep all three JARs on the classpath.

```groovy
repositories {
    maven { url = uri('/absolute/path/to/extracted/repository') }
    mavenCentral()
}
dependencies {
    runtimeOnly 'org.ngengine:ngegl-natives:0.1.0-SNAPSHOT'
}
```

For a single platform, replace the dependency with a self-contained classifier.
For example, `runtimeOnly 'org.ngengine:ngegl-natives:0.1.0-SNAPSHOT:natives-linux@jar'`
includes the Linux x64 runtime and skips the multi-platform POM dependencies.
The classifiers are `natives-linux`, `natives-windows` and `natives-macos` with
`-arm64` appended for ARM64. Choose one native module per application. The PCXR
module uses the system Vulkan loader. Its libraries have the same paths as
desktop EGL and GLES. Load the JNI library from the same directory.

For Quest, add `implementation 'org.ngengine.xr:xr-android:0.0.0-SNAPSHOT'`
and use the system GLES stack. External dependencies are resolved from the
POMs. Applications still provide their OpenXR runtime.

The OpenXR JAR contains the generated Java API, memory bindings and Vulkan
bridge. Applications supply their frame loop, input policy and window or
activity integration. The sources JAR includes the small JNI memory implementation
and a host logging stub under `native/` for tests without a headset.

The default CI profile `fsr-dlss` bundles FidelityFX and NVIDIA DLSS for Windows
and Linux x64 desktop builds. PCXR on those platforms uses FidelityFX only.
Manual runs can select `fsr` to omit DLSS or `base` to omit both SDKs.
Check the SDK terms and redistribution rights before distributing these
bundles. Keep the included licenses with the binaries.
See [Vulkan effects](../doc/EGL_NGE_compositor.md#building-the-vulkan-effects).

## Local packaging

`desktop` and `pcxr` stage runtimes in separate directories. To include FidelityFX
in a Maven bundle, add `--bundle-fsr` alongside `--fsr` and `--fsr-library`.
For desktop DLSS also pass `--dlss-sdk /path/to/DLSS`.

```sh
export VERSION=0.0.0-SNAPSHOT
python3 builder/build.py package "$VERSION"
python3 builder/build.py package --pcxr "$VERSION"
# On macOS after running both ios-device and ios-simulator
python3 builder/ios.py "$VERSION"
```

Run only the commands for the desired modules. `--require-all` checks all
classifiers for a native module. When collecting build outputs from several
machines, `--input` selects the directory of staged classifiers.

```sh
ARTIFACT_ID=ngegl-natives bash xr/gradlew -p builder/publish publishAllPublicationsToBundleRepository
bash xr/gradlew -p xr -Pversion="$VERSION" publishAllPublicationsToBundleRepository
```

Repeat the first command with `ngegl-pcxr-natives`, `ngegl-android` or `ngegl-ios` for those modules.
Native artifacts go to `out/builder/maven` and XR artifacts to `xr/build/maven`.
CI merges these repositories and checks the contents with `builder/verify_maven.py`.
Pushes to `master` publish verified snapshots. Release builds publish to Maven
Central and to the NGE registry when configured. Release candidates use staging.

Run `python3 builder/test_build.py` for local routing and packaging checks.
