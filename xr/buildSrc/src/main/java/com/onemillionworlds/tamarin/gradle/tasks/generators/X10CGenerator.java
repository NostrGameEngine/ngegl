package com.onemillionworlds.tamarin.gradle.tasks.generators;

import com.onemillionworlds.tamarin.gradle.tasks.FunctionDefinition;
import com.onemillionworlds.tamarin.gradle.tasks.ParseOpenXr;
import java.io.BufferedWriter;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Set;
import org.gradle.api.logging.Logger;

/**
 * Generator for JNI C implementation file for OpenXR functions.
 */
public class X10CGenerator extends FileGenerator {
    private final List<FunctionDefinition> functions;
    /**
     * Names of all commands required by any extension in the OpenXR registry.
     * A function in this set is an extension function and must be resolved at
     * runtime via xrGetInstanceProcAddr; anything else is core and can be
     * linked directly against the loader.
     */
    private final Set<String> extensionCommands;

    public X10CGenerator(Logger logger, List<FunctionDefinition> functions, Set<String> extensionCommands) {
        super(logger);
        this.functions = functions;
        this.extensionCommands = extensionCommands;
    }

    /**
     * Checks if a function is an extension function by looking it up in the
     * registry-derived command set. Exact by construction: no naming heuristic,
     * so odd cases like xrGetAudioOutputDeviceGuidOculus (ends in "Oculus",
     * not "OCULUS") classify correctly.
     *
     * @param functionName The name of the function to check
     * @param extensionCommands command names required by extensions in xr.xml
     * @return true if the function is an extension function, false otherwise
     */
    public static boolean isExtensionFunction(String functionName, Set<String> extensionCommands) {
        return extensionCommands.contains(functionName);
    }

    private boolean isExtensionFunction(String functionName) {
        return isExtensionFunction(functionName, extensionCommands);
    }

    @Override
    public void generate(File outputDir) throws IOException {
        File outputFile = new File(outputDir, "com_onemillionworlds_tamarin_openxrbindings_XR10.c");

        // Separate functions into core and extension functions
        List<FunctionDefinition> coreFunctions = new ArrayList<>();
        List<FunctionDefinition> extensionFunctions = new ArrayList<>();

        for (FunctionDefinition function : functions) {
            if (isExtensionFunction(function.getName())) {
                extensionFunctions.add(function);
            } else {
                coreFunctions.add(function);
            }
        }

        try (BufferedWriter writer = createWriter(outputFile)) {
            // Write file header
            writer.write("/*\n");
            writer.write(" * OpenXR C JNI bindings for Android\n");
            writer.write(" * This file is auto-generated. DO NOT EDIT.\n");
            writer.write(" */\n\n");

            // Include necessary headers
            writer.write("#include <jni.h>\n");
            writer.write("#include <string.h>\n");
            writer.write("#include <stdlib.h>\n");
            writer.write("#include <stdint.h> // intptr_t for address reinterpretation\n");
            writer.write("#include <android/log.h>\n\n");

            // Define XR_EXTENSION_PROTOTYPES to enable extension function prototypes
            for (String def : ParseOpenXr.STANDARD_DEFS) {
                writer.write("#define " + def + "\n");
            }
            writer.write("\n");

            if (ParseOpenXr.STANDARD_DEFS.contains("XR_USE_TIMESPEC")) {
                writer.write("#include <time.h> // struct timespec for XR_KHR_convert_timespec_time\n\n");
            }

            if (ParseOpenXr.STANDARD_DEFS.contains("XR_USE_GRAPHICS_API_VULKAN")) {
                // Opaque Vulkan types. The binding only ever passes these as pointers/handles
                // and never dereferences them, so forward declarations suffice: no vulkan.h needed
                // (the OpenXR headers reference Vk types without declaring them).
                writer.write("typedef struct VkInstance_T* VkInstance;\n");
                writer.write("typedef struct VkPhysicalDevice_T* VkPhysicalDevice;\n");
                writer.write("typedef struct VkDevice_T* VkDevice;\n");
                writer.write("typedef struct VkImage_T* VkImage;\n");
                writer.write("typedef struct VkInstanceCreateInfo_T VkInstanceCreateInfo;\n");
                writer.write("typedef struct VkDeviceCreateInfo_T VkDeviceCreateInfo;\n");
                writer.write("typedef struct VkAllocationCallbacks_T VkAllocationCallbacks;\n");
                writer.write("typedef int VkResult;\n");
                writer.write("typedef unsigned int VkFormat;\n");
                writer.write("typedef unsigned int VkFilter;\n");
                writer.write("typedef unsigned int VkSamplerMipmapMode;\n");
                writer.write("typedef unsigned int VkSamplerAddressMode;\n");
                writer.write("typedef unsigned int VkComponentSwizzle;\n");
                writer.write("typedef unsigned int VkImageCreateFlags;\n");
                writer.write("typedef unsigned int VkImageUsageFlags;\n");
                writer.write("typedef void* (*PFN_vkGetInstanceProcAddr)(void*, const char*);\n\n");
            }

            if (ParseOpenXr.STANDARD_DEFS.contains("XR_USE_GRAPHICS_API_D3D11")
                    || ParseOpenXr.STANDARD_DEFS.contains("XR_USE_GRAPHICS_API_D3D12")) {
                // Windows D3D types. On non-Windows the binding only passes these as opaque
                // pointers/handles and never dereferences them, so minimal shims suffice.
                writer.write("#ifndef _WIN32\n");
                writer.write("typedef struct { unsigned int LowPart; int HighPart; } LUID;\n");
                writer.write("typedef int D3D_FEATURE_LEVEL;\n");
                writer.write("typedef struct ID3D11Device_T ID3D11Device;\n");
                writer.write("typedef struct ID3D11Texture2D_T ID3D11Texture2D;\n");
                writer.write("typedef struct ID3D12Device_T ID3D12Device;\n");
                writer.write("typedef struct ID3D12CommandQueue_T ID3D12CommandQueue;\n");
                writer.write("typedef struct ID3D12Resource_T ID3D12Resource;\n");
                writer.write("#endif\n\n");
            }

            // Include manual EGL handle definitions needed by some platform structs
            writer.write("#include \"../../../../native/include/tamarinManualDefines.h\"\n\n");

            // Include OpenXR headers
            writer.write("#include \"../../../../native/include/openxr/openxr.h\"\n");
            writer.write("#include \"../../../../native/include/openxr/openxr_platform.h\"\n");
            // Define logging macros
            writer.write("#define TAG \"XR10\"\n");
            writer.write("#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)\n");
            writer.write("#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)\n\n");

            // Declare function pointers for extension functions
            if (!extensionFunctions.isEmpty()) {
                writer.write("// Function pointers for extension functions\n");
                for (FunctionDefinition function : extensionFunctions) {
                    String functionName = function.getName();
                    writer.write("PFN_" + functionName + " " + functionName + "Func = NULL;\n");
                }
                writer.write("\n");

                // Add initialization function for extension functions
                writer.write("// Initialize extension function pointers\n");
                writer.write("static void initializeExtensionFunctions(XrInstance instance) {\n");
                writer.write("    if (instance == XR_NULL_HANDLE) {\n");
                writer.write("        LOGE(\"Cannot initialize extension functions with null instance\");\n");
                writer.write("        return;\n");
                writer.write("    }\n\n");

                writer.write("    int unavailableExtensionCount = 0;\n");
                for (FunctionDefinition function : extensionFunctions) {
                    String functionName = function.getName();
                    writer.write("    xrGetInstanceProcAddr(instance, \"" + functionName
                            + "\", (PFN_xrVoidFunction*)&" + functionName + "Func);\n");
                    writer.write("    if (" + functionName + "Func == NULL) {\n");
                    writer.write("        unavailableExtensionCount++;\n");
                    writer.write("    }\n");
                }
                writer.write(
                        "    LOGI(\"XR10 extension init: %d functions resolved, %d not available on this runtime\",\n");
                writer.write("         " + extensionFunctions.size()
                        + " - unavailableExtensionCount, unavailableExtensionCount);\n");

                writer.write("}\n\n");

                // Add a special wrapper for xrCreateInstance that initializes extension functions
                writer.write("/*\n");
                writer.write(" * Class:     com_onemillionworlds_tamarin_openxrbindings_XR10\n");
                writer.write(" * Method:    nxrCreateInstance\n");
                writer.write(" * Signature: (JJ)I\n");
                writer.write(" */\n");
                writer.write(
                        "JNIEXPORT jint JNICALL Java_com_onemillionworlds_tamarin_openxrbindings_XR10_nxrCreateInstance\n");
                writer.write("  (JNIEnv *env, jclass cls, jlong createInfo, jlong instance) {\n\n");
                writer.write("    // Convert JNI parameters to OpenXR parameters\n");
                writer.write(
                        "    XrInstanceCreateInfo *createInfoPtr = (XrInstanceCreateInfo *)(intptr_t)createInfo;\n");
                writer.write("    XrInstance *instancePtr = (XrInstance *)(intptr_t)instance;\n\n");
                writer.write("    // Call the OpenXR function\n");
                writer.write("    XrResult result = xrCreateInstance(createInfoPtr, instancePtr);\n\n");
                writer.write("    // Initialize extension functions if instance creation was successful\n");
                writer.write("    if (result == XR_SUCCESS && instancePtr != NULL) {\n");
                writer.write("        initializeExtensionFunctions(*instancePtr);\n");
                writer.write("    }\n\n");
                writer.write("    // Return the result as a jint\n");
                writer.write("    return (jint)result;\n");
                writer.write("}\n\n");
            }

            // Generate wrapper functions for core OpenXR functions (except xrCreateInstance which is handled
            // specially)
            for (FunctionDefinition function : coreFunctions) {
                if (!function.getName().equals("xrCreateInstance")) {
                    writer.write(CWrapperFunctionGenerator.generateCWrapperFunction(function));
                    writer.write("\n");
                }
            }

            // Generate wrapper functions for extension OpenXR functions
            for (FunctionDefinition function : extensionFunctions) {
                writer.write(CWrapperFunctionGenerator.generateCWrapperFunction(function, true));
                writer.write("\n");
            }
        }

        logGeneration("com_onemillionworlds_tamarin_openxrbindings_XR10.c");
    }

}
