package com.onemillionworlds.tamarin.gradle.tasks;

import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;

import com.onemillionworlds.tamarin.gradle.tasks.generators.X10CGenerator;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import javax.xml.parsers.DocumentBuilder;
import javax.xml.parsers.DocumentBuilderFactory;
import org.junit.jupiter.api.Test;
import org.w3c.dom.Document;

/**
 * Regression tests for core-vs-extension function classification.
 *
 * History: the old generator skipped every function ending in META because its
 * hardcoded extension-suffix list did not contain META (nor ANDROID, ULTRALEAP,
 * ...). Worse, any such function that had slipped through would have been
 * misclassified as core and linked directly instead of being resolved via
 * xrGetInstanceProcAddr. The suffix heuristic also got
 * xrGetAudioOutputDeviceGuidOculus wrong (ends in "Oculus", not "OCULUS").
 *
 * Classification is now an exact registry lookup: a function is an extension
 * function iff it is required by some extension in xr.xml.
 */
class ExtensionClassificationTest {

    private static Document loadRegistry() throws Exception {
        Path xrXml = Paths.get("..", "android-native", "src", "openxrSpec", "xr.xml");
        assertTrue(Files.exists(xrXml), "xr.xml not found at " + xrXml.toAbsolutePath());
        DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
        DocumentBuilder builder = factory.newDocumentBuilder();
        return builder.parse(xrXml.toFile());
    }

    @Test
    void extensionCommandsContainExpectedEntries() throws Exception {
        Set<String> commands = ParseOpenXr.extractExtensionCommands(loadRegistry());
        assertFalse(commands.isEmpty());
        // META functions: the exact regression, must be present and classified as extension
        assertTrue(commands.contains("xrCreateVirtualKeyboardMETA"));
        assertTrue(commands.contains("xrCreateEnvironmentDepthProviderMETA"));
        assertTrue(commands.contains("xrCreatePassthroughFB"));
        assertTrue(commands.contains("xrCreateVulkanInstanceKHR"));
        assertTrue(commands.contains("xrApplyForceFeedbackCurlMNDX"));
        // the mixed-case trap: ends in "Oculus", not "OCULUS"
        assertTrue(commands.contains("xrGetAudioOutputDeviceGuidOculus"));
        assertTrue(commands.contains("xrGetAudioInputDeviceGuidOculus"));
    }

    @Test
    void metaFunctionsAreClassifiedAsExtension() throws Exception {
        Set<String> commands = ParseOpenXr.extractExtensionCommands(loadRegistry());
        assertTrue(X10CGenerator.isExtensionFunction("xrCreateVirtualKeyboardMETA", commands));
        assertTrue(X10CGenerator.isExtensionFunction("xrCreateEnvironmentDepthProviderMETA", commands));
        assertTrue(X10CGenerator.isExtensionFunction("xrCreatePassthroughFB", commands));
        assertTrue(X10CGenerator.isExtensionFunction("xrCreateVulkanInstanceKHR", commands));
        assertTrue(X10CGenerator.isExtensionFunction("xrApplyForceFeedbackCurlMNDX", commands));
        assertTrue(X10CGenerator.isExtensionFunction("xrGetAudioOutputDeviceGuidOculus", commands));
    }

    @Test
    void coreFunctionsAreClassifiedAsCore() throws Exception {
        Set<String> commands = ParseOpenXr.extractExtensionCommands(loadRegistry());
        assertFalse(X10CGenerator.isExtensionFunction("xrCreateInstance", commands));
        assertFalse(X10CGenerator.isExtensionFunction("xrGetInstanceProcAddr", commands));
        assertFalse(X10CGenerator.isExtensionFunction("xrEnumerateInstanceExtensionProperties", commands));
        assertFalse(X10CGenerator.isExtensionFunction("xrCreateSession", commands));
        assertFalse(X10CGenerator.isExtensionFunction("xrLocateViews", commands));
    }

    @Test
    void extensionAndCoreCommandSetsAreDisjoint() throws Exception {
        Document registry = loadRegistry();
        Set<String> extension = ParseOpenXr.extractExtensionCommands(registry);
        Set<String> core = ParseOpenXr.extractCoreCommands(registry);
        Set<String> overlap = new HashSet<>(extension);
        overlap.retainAll(core);
        assertTrue(overlap.isEmpty(), "Commands in both core and extensions: " + overlap);
        assertFalse(core.isEmpty(), "no core commands found");
    }

    @Test
    void everyHeaderFunctionIsCoveredByTheRegistry() throws Exception {
        // The shipped C headers and xr.xml must stay in sync: every function the
        // header declares must be known to the registry (as core or extension),
        // otherwise classification silently degrades.
        Document registry = loadRegistry();
        Set<String> known = new HashSet<>(ParseOpenXr.extractExtensionCommands(registry));
        known.addAll(ParseOpenXr.extractCoreCommands(registry));

        Pattern declaration = Pattern.compile("XRAPI_ATTR\\s+\\w[\\w\\s*]*?XRAPI_CALL\\s+(xr\\w+)\\s*\\(");
        Set<String> uncovered = new TreeSet<>();
        int declared = 0;
        for (String header : new String[] { "openxr.h", "openxr_platform.h" }) {
            Path path = Paths.get("..", "android-native", "src", "native", "include", "openxr", header);
            assertTrue(Files.exists(path), "header not found: " + path);
            Matcher m = declaration.matcher(Files.readString(path));
            while (m.find()) {
                declared++;
                if (!known.contains(m.group(1))) {
                    uncovered.add(m.group(1));
                }
            }
        }
        assertTrue(declared > 500, "suspiciously few declarations parsed: " + declared);
        assertTrue(uncovered.isEmpty(), "Header functions unknown to the registry: " + uncovered);
    }
}
