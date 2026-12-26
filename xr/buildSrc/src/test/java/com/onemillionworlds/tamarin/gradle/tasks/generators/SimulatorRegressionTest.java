package com.onemillionworlds.tamarin.gradle.tasks.generators;

import com.onemillionworlds.tamarin.gradle.tasks.FunctionDefinition;
import com.onemillionworlds.tamarin.gradle.tasks.ParseOpenXr;
import org.gradle.api.logging.Logger;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

import java.io.File;
import java.lang.reflect.Proxy;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.List;
import java.util.Set;

import static org.junit.jupiter.api.Assertions.*;

/**
 * Regression tests driven by the local Monado simulator runs (2026-09-24).
 *
 * <ul>
 *   <li>Without {@code XR_USE_PLATFORM_EGL} in the platform defines, the
 *       {@code XrGraphicsBindingEGLMNDX} struct was silently not generated and
 *       no EGL session could be created.</li>
 *   <li>Without {@code #include <stdint.h>} the hand-written MemoryUtil JNI
 *       did not compile on desktop Linux ({@code intptr_t} undeclared).</li>
 *   <li>Instance creation used to log one {@code LOGI("Extension function ...
 *       not available")} line per missing extension function (hundreds of
 *       lines); it now logs a single summary line.</li>
 * </ul>
 */
class SimulatorRegressionTest {

    /** Throwaway no-op Gradle logger for generator tests (test tooling only). */
    private static Logger quietLogger() {
        return (Logger) Proxy.newProxyInstance(SimulatorRegressionTest.class.getClassLoader(),
                new Class<?>[]{Logger.class},
                (proxy, method, args) -> {
                    if (method.getReturnType() == boolean.class) {
                        return false;
                    }
                    return null;
                });
    }

    @Test
    void standardDefsIncludeEglPlatform() {
        assertTrue(ParseOpenXr.STANDARD_DEFS.contains("XR_USE_PLATFORM_EGL"),
                "XR_USE_PLATFORM_EGL must be in STANDARD_DEFS or XrGraphicsBindingEGLMNDX is not generated");
    }

    @Test
    void xr10CExtensionInitLogsSingleSummary(@TempDir Path tmp) throws Exception {
        FunctionDefinition core = new FunctionDefinition("xrCreateInstance", "XrResult");
        FunctionDefinition ext1 = new FunctionDefinition("xrFakeExtensionOneEXT", "XrResult");
        FunctionDefinition ext2 = new FunctionDefinition("xrFakeExtensionTwoEXT", "XrResult");

        X10CGenerator generator = new X10CGenerator(quietLogger(),
                List.of(core, ext1, ext2),
                Set.of("xrFakeExtensionOneEXT", "xrFakeExtensionTwoEXT"));
        generator.generate(tmp.toFile());

        String c = Files.readString(
                tmp.resolve("com_onemillionworlds_tamarin_openxrbindings_XR10.c"));

        assertTrue(c.contains("unavailableExtensionCount"),
                "extension init should count unavailable functions");
        assertTrue(c.contains("XR10 extension init:"),
                "extension init should log a single summary line");
        assertFalse(c.contains("not available\\\""),
                "extension init must not log one line per missing function");
    }

    @Test
    void memoryUtilCIncludesStdintH() throws Exception {
        Path memoryUtilC = Paths.get("..", "android-native", "src", "native", "src",
                "com_onemillionworlds_tamarin_openxrbindings_memory_MemoryUtil.c");
        assertTrue(Files.exists(memoryUtilC),
                "MemoryUtil.c not found at " + memoryUtilC.toAbsolutePath());
        assertTrue(Files.readString(memoryUtilC).contains("#include <stdint.h>"),
                "MemoryUtil.c must include <stdint.h> for intptr_t (desktop Linux build)");
    }

    @Test
    void timespecAbiConstants() {
        // Verified 2026-09-24 against a real C program on Linux x86_64:
        // sizeof(struct timespec)=16, align=8, tv_sec@0 (8 bytes), tv_nsec@8 (8 bytes).
        // Same layout on Android arm64 (time_t is 64-bit there too).
        assertEquals(16, com.onemillionworlds.tamarin.openxrbindings.Timespec.SIZEOF);
        assertEquals(0, com.onemillionworlds.tamarin.openxrbindings.Timespec.TV_SEC);
        assertEquals(8, com.onemillionworlds.tamarin.openxrbindings.Timespec.TV_NSEC);
    }

    @Test
    void doublePointerMapsToPointerBufferView() {        // T** out-parameter (e.g. xrTriangleMeshGetVertexBufferFB): thin mapping,
        // no array pinning.
        FunctionDefinition.FunctionParameter param = new FunctionDefinition.FunctionParameter(
                "XrVector3f", "outVertexBuffer",
                true, false, false, false, false, false, false, false, true, true);

        assertEquals("PointerBufferView", param.getHighLevelJavaType(false));
        assertEquals("long", param.getLowLevelJavaType());
    }

    @Test
    void wrapperFunctionUnwrapsDoublePointerToAddress() {
        FunctionDefinition functionDefinition = new FunctionDefinition(
                "xrTriangleMeshGetVertexBufferFB", "XrResult");
        functionDefinition.addParameter(new FunctionDefinition.FunctionParameter(
                "XrTriangleMeshFB", "mesh",
                false, false, false, false, false, false, true, false, false, false));
        functionDefinition.addParameter(new FunctionDefinition.FunctionParameter(
                "XrVector3f", "outVertexBuffer",
                true, false, false, false, false, false, false, false, true, true));

        String generated = WrapperFunctionGenerator.generateWrapperFunction(functionDefinition);

        assertTrue(generated.contains("PointerBufferView outVertexBuffer"),
                "wrapper should take PointerBufferView, was:\n" + generated);
        assertTrue(generated.contains(
                        "long outVertexBufferAddress = outVertexBuffer == null ? MemoryUtil.NULL : outVertexBuffer.address();"),
                "wrapper should unwrap the PointerBufferView to its address, was:\n" + generated);
        assertTrue(generated.contains("nxrTriangleMeshGetVertexBufferFB("),
                "wrapper should call the native method");
        assertFalse(generated.contains("long[]"),
                "wrapper must not use long[] anymore, was:\n" + generated);
    }

    @Test
    void jobjectPointerParsedAsOutAddress() throws Exception {        // xr.xml / openxr_platform.h declare the surface out-param as
        // `<type>jobject</type>*`; jobject is itself a JNI pointer, so this is
        // double indirection and must map like T**.
        String header = """
                XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchainAndroidSurfaceKHR(
                    XrSession session,
                    const XrSwapchainCreateInfo* info,
                    XrSwapchain* swapchain,
                    jobject* surface);
                """;
        FunctionDefinition fd;
        try (java.io.BufferedReader reader = new java.io.BufferedReader(new java.io.StringReader(header))) {
            String triggeringLine = reader.readLine();
            fd = com.onemillionworlds.tamarin.gradle.tasks.parsers.FunctionParser.parseFunction(
                    reader, triggeringLine,
                    List.of(), List.of(), List.of(), List.of(),
                    List.of("XrSession", "XrSwapchain"), List.of(),
                    List.of("XrSwapchainCreateInfo"));
        }

        FunctionDefinition.FunctionParameter surface = fd.getParameters().stream()
                .filter(p -> p.getName().equals("surface"))
                .findFirst()
                .orElseThrow(() -> new AssertionError("surface param not parsed"));

        assertTrue(surface.isDoublePointer(), "jobject* must be treated as double indirection");
        assertEquals("PointerBufferView", surface.getHighLevelJavaType(false));
        assertEquals("long", surface.getLowLevelJavaType());
    }

    @Test
    void cWrapperFunctionTreatsDoublePointerAsAddress() {
        FunctionDefinition functionDefinition = new FunctionDefinition(
                "xrTriangleMeshGetVertexBufferFB", "XrResult");
        functionDefinition.addParameter(new FunctionDefinition.FunctionParameter(
                "XrTriangleMeshFB", "mesh",
                false, false, false, false, false, false, true, false, false, false));
        functionDefinition.addParameter(new FunctionDefinition.FunctionParameter(
                "XrVector3f", "outVertexBuffer",
                true, false, false, false, false, false, false, false, true, true));

        String generated = CWrapperFunctionGenerator.generateCWrapperFunction(functionDefinition);

        assertTrue(generated.contains("jlong outVertexBuffer"),
                "JNI should take jlong, was:\n" + generated);
        assertTrue(generated.contains("(XrVector3f **)(intptr_t)outVertexBuffer"),
                "JNI should reinterpret the address bits, was:\n" + generated);
        assertFalse(generated.contains("GetLongArrayElements"),
                "JNI must not pin a long[] anymore, was:\n" + generated);
        assertFalse(generated.contains("ReleaseLongArrayElements"),
                "JNI must not release a long[] anymore, was:\n" + generated);
    }

    /**
     * Coverage reconciliation against xr.xml (release-1.1.63), verified 2026-09-24.
     *
     * <ul>
     *   <li>xr.xml declares 546 API commands + 3 loader-negotiation commands in a
     *       separate block ({@code xrNegotiateLoaderRuntimeInterface},
     *       {@code xrNegotiateLoaderApiLayerInterface},
     *       {@code xrCreateApiLayerInstance}). Those three are the loader's
     *       API-layer interface, never called by applications: this reconciles
     *       the "56/59 core" count (56 app-facing core commands generated).</li>
     *   <li>Of the 546 API commands, exactly the 10 platform-specific ones below
     *       are not generated (Win32, D3D, Metal, WMR perception anchors, Oculus
     *       audio GUIDs, Magic Leap). Everything else must have a wrapper.</li>
     * </ul>
     */
    @Test
    void commandCoverageMatchesXrXml(@TempDir Path tmp) throws Exception {
        Path base = Paths.get("..", "android-native", "src");
        File javaOut = tmp.resolve("java").toFile();
        File cOut = tmp.resolve("c").toFile();
        assertTrue(javaOut.mkdirs() && cOut.mkdirs());

        ParseOpenXr.run(quietLogger(),
                List.of(base.resolve("native/include/openxr/openxr.h").toFile(),
                        base.resolve("native/include/openxr/openxr_platform.h").toFile()),
                base.resolve("openxrSpec/xr.xml").toFile(),
                javaOut, cOut);

        String xr10 = Files.readString(javaOut.toPath().resolve("XR10.java"));
        java.util.Set<String> generated = new java.util.HashSet<>();
        java.util.regex.Matcher m = java.util.regex.Pattern
                .compile("public static XrResult (\\w+)\\(").matcher(xr10);
        while (m.find()) {
            generated.add(m.group(1));
        }

        // All commands declared in xr.xml.
        javax.xml.parsers.DocumentBuilderFactory dbf =
                javax.xml.parsers.DocumentBuilderFactory.newInstance();
        org.w3c.dom.Document doc = dbf.newDocumentBuilder()
                .parse(base.resolve("openxrSpec/xr.xml").toFile());
        org.w3c.dom.NodeList blocks = doc.getElementsByTagName("commands");
        assertEquals(2, blocks.getLength(),
                "xr.xml must have the API block plus the loader-negotiation block");

        java.util.Set<String> apiCommands = commandNames(
                (org.w3c.dom.Element) blocks.item(1));
        java.util.Set<String> loaderCommands = commandNames(
                (org.w3c.dom.Element) blocks.item(0));
        assertEquals(Set.of("xrNegotiateLoaderRuntimeInterface",
                        "xrNegotiateLoaderApiLayerInterface",
                        "xrCreateApiLayerInstance"),
                loaderCommands);
        assertTrue(java.util.Collections.disjoint(apiCommands, loaderCommands));

        java.util.Set<String> expectedExcluded = Set.of(
                "xrConvertTimeToWin32PerformanceCounterKHR",
                "xrConvertWin32PerformanceCounterToTimeKHR",
                "xrGetD3D11GraphicsRequirementsKHR",
                "xrGetD3D12GraphicsRequirementsKHR",
                "xrGetMetalGraphicsRequirementsKHR",
                "xrCreateSpatialAnchorFromPerceptionAnchorMSFT",
                "xrTryGetPerceptionAnchorFromSpatialAnchorMSFT",
                "xrGetAudioInputDeviceGuidOculus",
                "xrGetAudioOutputDeviceGuidOculus",
                "xrCreateSpaceFromCoordinateFrameUIDML");

        java.util.Set<String> missing = new java.util.HashSet<>(apiCommands);
        missing.removeAll(generated);
        assertEquals(expectedExcluded, missing,
                "only the known platform-specific commands may be missing");

        java.util.Set<String> unexpected = new java.util.HashSet<>(generated);
        unexpected.removeAll(apiCommands);
        // Alias commands (<command name="X" alias="Y"/>) are declared in xr.xml
        // without a <proto>; the headers still carry real prototypes for them.
        unexpected.removeAll(commandAliases(
                (org.w3c.dom.Element) blocks.item(1)));
        assertTrue(unexpected.isEmpty(), "generated unknown commands: " + unexpected);
    }

    private static java.util.Set<String> commandAliases(org.w3c.dom.Element commandsBlock) {
        java.util.Set<String> names = new java.util.HashSet<>();
        org.w3c.dom.NodeList commands = commandsBlock.getElementsByTagName("command");
        for (int i = 0; i < commands.getLength(); i++) {
            org.w3c.dom.Element command = (org.w3c.dom.Element) commands.item(i);
            if (command.hasAttribute("alias")) {
                names.add(command.getAttribute("name"));
            }
        }
        return names;
    }

    private static java.util.Set<String> commandNames(org.w3c.dom.Element commandsBlock) {
        java.util.Set<String> names = new java.util.HashSet<>();
        org.w3c.dom.NodeList commands = commandsBlock.getElementsByTagName("command");
        for (int i = 0; i < commands.getLength(); i++) {
            org.w3c.dom.Element command = (org.w3c.dom.Element) commands.item(i);
            org.w3c.dom.NodeList protos = command.getElementsByTagName("proto");
            if (protos.getLength() == 0) {
                continue;
            }
            org.w3c.dom.Element proto = (org.w3c.dom.Element) protos.item(0);
            names.add(proto.getElementsByTagName("name").item(0).getTextContent().trim());
        }
        return names;
    }
}
