package com.onemillionworlds.tamarin.gradle.tasks.generators;

import com.onemillionworlds.tamarin.gradle.tasks.FunctionDefinition;

/**
 * Generator for C wrapper functions for JNI implementation of OpenXR functions.
 * This class generates the C code that bridges between Java and the OpenXR library.
 */
@SuppressWarnings("StringConcatenationInsideStringBufferAppend")
public class CWrapperFunctionGenerator {

    /**
     * Generates a C wrapper function for a given OpenXR function.
     * The wrapper converts JNI parameters to OpenXR parameters, calls the OpenXR function,
     * and returns the result back to Java.
     *
     * @param function The function definition
     * @return The C wrapper function code
     */
    public static String generateCWrapperFunction(FunctionDefinition function) {
            return generateCWrapperFunction(function, false);
        }

        /**
         * Generates a C wrapper function for a given OpenXR function.
         * When useFunctionPointer is true, generates code that calls through an extension function pointer
         * (e.g., <name>Func) and includes a null-check; otherwise calls the function directly.
         */
        public static String generateCWrapperFunction(FunctionDefinition function, boolean useFunctionPointer) {
        try {
            StringBuilder functionString = new StringBuilder();
            String functionName = function.getName();
            
            // Generate JNI function signature
            functionString.append("/*\n");
            functionString.append(" * Class:     com_onemillionworlds_tamarin_openxrbindings_XR10\n");
            functionString.append(" * Method:    n" + functionName + "\n");
            functionString.append(" * Signature: (");
            
            // Generate JNI signature
            for (FunctionDefinition.FunctionParameter param : function.getParameters()) {
                if (param.isDoublePointer()) {
                    functionString.append("J"); // long (raw address of the caller's PointerBufferView)
                } else if (param.isPointer() || param.isStructByValue()) {
                    functionString.append("J"); // long
                } else if (param.getType().equals("uint32_t") || param.isTypeDefInt()) {
                    functionString.append("I"); // int
                } else if (param.isHandle()) {
                    functionString.append("J"); // long
                } else if (param.isEnumType()) {
                    functionString.append("I"); // int
                } else if (param.isTypeDefLong() || param.isFlag() || param.isAtom()
                        || param.getType().equals("uint64_t") || param.getType().equals("int64_t")) {
                    functionString.append("J"); // long
                } else if (param.getType().equals("float")) {
                    functionString.append("F"); // float
                } else if (param.getType().equals("double")) {
                    functionString.append("D"); // double
                } else if (param.isVulkanHandleType()) {
                    functionString.append("J"); // long (opaque Vulkan handle)
                } else if (param.isVulkanIntType()) {
                    functionString.append("I"); // int (Vulkan enum/flags)
                } else {
                    functionString.append("I"); // default to int
                }
            }
            functionString.append(")I\n"); // Return type is always int (XrResult)
            functionString.append(" */\n");
            
            // Generate function declaration
            functionString.append("JNIEXPORT jint JNICALL Java_com_onemillionworlds_tamarin_openxrbindings_XR10_n" + functionName + "\n");
            functionString.append("  (JNIEnv *env, jclass cls");
            
            // Generate parameter list
            for (int i = 0; i < function.getParameters().size(); i++) {
                FunctionDefinition.FunctionParameter param = function.getParameters().get(i);
                String paramName = param.getName();
                
                if (param.isDoublePointer()) {
                    functionString.append(", jlong " + paramName);
                } else if (param.isPointer() || param.isStructByValue()) {
                    functionString.append(", jlong " + paramName);
                } else if (param.getType().equals("uint32_t") || param.isTypeDefInt()) {
                    functionString.append(", jint " + paramName);
                } else if (param.isHandle()) {
                    functionString.append(", jlong " + paramName);
                } else if (param.isEnumType()) {
                    functionString.append(", jint " + paramName);
                } else if (param.isTypeDefLong() || param.isFlag() || param.isAtom()
                        || param.getType().equals("uint64_t") || param.getType().equals("int64_t")) {
                    functionString.append(", jlong " + paramName);
                } else if (param.getType().equals("float")) {
                    functionString.append(", jfloat " + paramName);
                } else if (param.getType().equals("double")) {
                    functionString.append(", jdouble " + paramName);
                } else if (param.isVulkanHandleType()) {
                    functionString.append(", jlong " + paramName);
                } else if (param.isVulkanIntType()) {
                    functionString.append(", jint " + paramName);
                } else {
                    functionString.append(", jint " + paramName); // Default to int
                }
            }
            functionString.append(") {\n\n");
            
            // Generate parameter conversion
            functionString.append("    // Convert JNI parameters to OpenXR parameters\n");
            for (FunctionDefinition.FunctionParameter param : function.getParameters()) {
                String paramName = param.getName();
                String paramType = param.getType();
                
                if (param.isDoublePointer()) {
                    // T** out-parameter: the address of the caller's PointerBufferView
                    // is already a T**; just reinterpret the bits. No pinning needed.
                    // jobject is itself a JNI pointer type (_jobject*), so it only
                    // needs one more star to reach the prototype's jobject*.
                    String stars = paramType.equals("jobject") ? " *" : " **";
                    functionString.append("    " + paramType + stars + paramName + "Ptr = (" + paramType + stars + ")(intptr_t)" + paramName + ";\n");
                } else if (param.isPointer()) {
                    functionString.append("    " + paramType + (paramType.endsWith("*") ? "" : " *") + 
                                         paramName + "Ptr = (" + paramType + (paramType.endsWith("*") ? "" : " *") + 
                                         ")(intptr_t)" + paramName + ";\n");
                } else if (param.isStructByValue()) {
                    // For structs passed by value, we need to dereference the pointer
                    functionString.append("    " + paramType + " *" + paramName + "Ptr = (" + 
                                         paramType + " *)(intptr_t)" + paramName + ";\n");
                } else if (param.getType().equals("uint32_t")) {
                    functionString.append("    uint32_t " + paramName + "Value = (uint32_t)" + paramName + ";\n");
                } else if (param.isHandle()) {
                    functionString.append("    " + paramType + " " + paramName + "Handle = (" + 
                                         paramType + ")(intptr_t)" + paramName + ";\n");
                } else if (param.isEnumType()) {
                    functionString.append("    " + paramType + " " + paramName + "Value = (" + 
                                         paramType + ")" + paramName + ";\n");
                } else if (param.isTypeDefLong() || param.isFlag() || param.isAtom()
                        || paramType.equals("uint64_t") || paramType.equals("int64_t")) {
                    functionString.append("    " + paramType + " " + paramName + "Value = (" + 
                                         paramType + ")" + paramName + ";\n");
                } else if (param.getType().equals("float")) {
                    functionString.append("    float " + paramName + "Value = (float)" + paramName + ";\n");
                } else if (param.getType().equals("double")) {
                    functionString.append("    double " + paramName + "Value = (double)" + paramName + ";\n");
                } else if (param.isTypeDefInt()) {
                    functionString.append("    " + paramType + " " + paramName + "Value = (" + 
                                         paramType + ")" + paramName + ";\n");
                } else if (param.isVulkanHandleType()) {
                    // Opaque Vulkan handle passed by value (e.g. VkInstance)
                    functionString.append("    " + paramType + " " + paramName + "Handle = (" +
                                         paramType + ")(intptr_t)" + paramName + ";\n");
                }
            }
            
            if (useFunctionPointer) {
                functionString.append("\n    // Check if the function pointer is available\n");
                functionString.append("    if (" + functionName + "Func == NULL) {\n");
                functionString.append("        LOGE(\"Extension function " + functionName + " not available\");\n");
                functionString.append("        return XR_ERROR_FUNCTION_UNSUPPORTED;\n");
                functionString.append("    }\n\n");
                functionString.append("    // Call the OpenXR function through the function pointer\n");
                functionString.append("    XrResult result = " + functionName + "Func(");
            } else {
                functionString.append("\n    // Call the OpenXR function\n");
                functionString.append("    XrResult result = " + functionName + "(");
            }
            
            // Generate arguments for OpenXR function call
            for (int i = 0; i < function.getParameters().size(); i++) {
                FunctionDefinition.FunctionParameter param = function.getParameters().get(i);
                String paramName = param.getName();
                
                if (param.isDoublePointer()) {
                    functionString.append(paramName + "Ptr");
                } else if (param.isPointer()) {
                    functionString.append(paramName + "Ptr");
                } else if (param.isStructByValue()) {
                    // For structs passed by value, we need to dereference the pointer
                    functionString.append("*" + paramName + "Ptr");
                } else if (param.getType().equals("uint32_t") || param.isTypeDefInt() || 
                          param.isEnumType() || param.isTypeDefLong() || param.isFlag() || param.isAtom() ||
                          param.getType().equals("uint64_t") || param.getType().equals("int64_t") ||
                          param.getType().equals("float") || param.getType().equals("double")) {
                    functionString.append(paramName + "Value");
                } else if (param.isHandle()) {
                    functionString.append(paramName + "Handle");
                } else if (param.isVulkanHandleType()) {
                    functionString.append(paramName + "Handle");
                } else {
                    functionString.append(paramName);
                }
                
                if (i < function.getParameters().size() - 1) {
                    functionString.append(", ");
                }

            }
            functionString.append(");\n\n");
            
            // Return the result
            functionString.append("    // Return the result as a jint\n");
            functionString.append("    return (jint)result;\n");
            functionString.append("}\n");
            
            return functionString.toString();
        } catch (Exception e) {
            throw new RuntimeException("Error generating C wrapper function for " + function.getName() + ": " + e.getMessage(), e);
        }
    }
}
