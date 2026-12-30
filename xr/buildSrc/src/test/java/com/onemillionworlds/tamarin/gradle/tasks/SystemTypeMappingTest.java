package com.onemillionworlds.tamarin.gradle.tasks;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

import com.onemillionworlds.tamarin.gradle.tasks.generators.CWrapperFunctionGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.WrapperFunctionGenerator;
import org.junit.jupiter.api.Test;

/**
 * Type mappings for non-OpenXR system types: POSIX {@code struct timespec}
 * (XR_KHR_convert_timespec_time) and opaque Vulkan types
 * (XR_KHR_vulkan_enable / XR_KHR_vulkan_enable2). These never appear in xr.xml
 * as known structs/handles/enums, so they get explicit thin mappings.
 */
class SystemTypeMappingTest {

    private static FunctionDefinition.FunctionParameter param(String type, String name, boolean isPointer) {
        return new FunctionDefinition.FunctionParameter(type, name, isPointer, false, false, false, false,
                false, false, false, false, false);
    }

    @Test
    void timespecPointerMapsToTimespecStruct() {
        FunctionDefinition.FunctionParameter p = param("struct timespec", "timespecTime", true);
        assertEquals("Timespec", p.getHighLevelJavaType(false));
        assertEquals("long", p.getLowLevelJavaType());
    }

    @Test
    void vulkanHandlePointerMapsToLongBufferView() {
        FunctionDefinition.FunctionParameter p = param("VkPhysicalDevice", "vkPhysicalDevice", true);
        assertEquals("LongBufferView", p.getHighLevelJavaType(false));
        assertEquals("long", p.getLowLevelJavaType());
        assertTrue(p.isVulkanHandleType());
    }

    @Test
    void vulkanResultPointerMapsToIntBufferView() {
        FunctionDefinition.FunctionParameter p = param("VkResult", "vulkanResult", true);
        assertEquals("IntBufferView", p.getHighLevelJavaType(false));
        assertEquals("long", p.getLowLevelJavaType());
        assertTrue(p.isVulkanIntType());
    }

    @Test
    void vulkanHandleByValueMapsToLong() {
        FunctionDefinition.FunctionParameter p = param("VkInstance", "vkInstance", false);
        assertEquals("long", p.getHighLevelJavaType(false));
        assertEquals("long", p.getLowLevelJavaType());
        assertTrue(p.isVulkanHandleType());
    }

    @Test
    void vulkanStructPointerMapsToLongBufferView() {
        // const VkInstanceCreateInfo* : opaque struct, only ever passed as a pointer
        FunctionDefinition.FunctionParameter p = param("VkInstanceCreateInfo", "vulkanCreateInfo", true);
        assertEquals("LongBufferView", p.getHighLevelJavaType(false));
        assertTrue(p.isVulkanHandleType());
    }

    @Test
    void wrapperUsesTimespecAndVulkanTypes() {
        FunctionDefinition f = new FunctionDefinition("xrConvertTimespecTimeToTimeKHR", "XrResult");
        f.addParameter(new FunctionDefinition.FunctionParameter("XrInstance", "instance", false, false, false,
                false, false, false, true, false, false, false));
        f.addParameter(param("struct timespec", "timespecTime", true));

        String java = WrapperFunctionGenerator.generateWrapperFunction(f);
        assertTrue(java.contains("Timespec timespecTime"), java);
        assertTrue(java.contains("nxrConvertTimespecTimeToTimeKHR(long instance, long timespecTime)"), java);

        FunctionDefinition g = new FunctionDefinition("xrGetVulkanGraphicsDeviceKHR", "XrResult");
        g.addParameter(new FunctionDefinition.FunctionParameter("XrInstance", "instance", false, false, false,
                false, false, false, true, false, false, false));
        g.addParameter(param("VkInstance", "vkInstance", false));
        String java2 = WrapperFunctionGenerator.generateWrapperFunction(g);
        assertTrue(java2.contains("long vkInstance"), java2);

        String c = CWrapperFunctionGenerator.generateCWrapperFunction(g);
        assertTrue(c.contains("Signature: (JJ)I"), c);
        assertTrue(c.contains("jlong vkInstance"), c);
        assertTrue(c.contains("VkInstance vkInstanceHandle = (VkInstance)(intptr_t)vkInstance;"), c);
    }

    @Test
    void structFieldVulkanMappings() {
        StructField image = new StructField("VkImage", "image", null, false, false, false, false, false,
                false, false, false, false, false, false);
        assertEquals("long", image.getJavaType());
        assertEquals("POINTER_SIZE", image.getMemorySize());
        assertEquals("memGetAddress", image.getMemoryAccessMethod());
        assertEquals("memPutAddress", image.getMemorySetMethod());

        StructField filter = new StructField("VkFilter", "minFilter", null, false, false, false, false, false,
                false, false, false, false, false, false);
        assertEquals("int", filter.getJavaType());
        assertEquals("4", filter.getMemorySize());
        assertEquals("memGetInt", filter.getMemoryAccessMethod());
        assertEquals("memPutInt", filter.getMemorySetMethod());
    }
}
