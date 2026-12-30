package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import static com.onemillionworlds.tamarin.gradle.tasks.generators.CommonData.XR_STRUCTURE_TYPE_ENUM_VALUES;
import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

import com.onemillionworlds.tamarin.gradle.tasks.StructDefinition;
import com.onemillionworlds.tamarin.gradle.tasks.StructField;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.StringReader;
import java.util.Collections;
import java.util.List;
import org.junit.jupiter.api.Test;

class StructParserTest {

    // Static constants for known types
    private static final List<String> KNOWN_ENUM_TYPES = Collections.singletonList("XrStructureType");
    private static final List<String> KNOWN_ATOMS = Collections.emptyList();
    private static final List<String> KNOWN_TYPEDEF_INTS = Collections.emptyList();
    private static final List<String> KNOWN_TYPEDEF_LONGS = Collections.emptyList();
    private static final List<String> KNOWN_HANDLES = Collections.emptyList();
    private static final List<String> KNOWN_FLAGS = Collections.emptyList();
    private static final List<String> KNOWN_STRUCTS = Collections.emptyList();

    @Test
    void parseStruct() throws IOException {
        String structString = """
                typedef struct XrVector2f {
                    float    x;
                    float    y;
                } XrVector2f;
                """;

        BufferedReader reader = new BufferedReader(new StringReader(structString));

        StructDefinition expectedStruct = new StructDefinition("XrVector2f", false);
        expectedStruct.addField(new StructField("float", "x", null, false, false, false, false, false, false,
                false, false, false, false, false));
        expectedStruct.addField(new StructField("float", "y", null, false, false, false, false, false, false,
                false, false, false, false, false));

        StructDefinition actualStruct = StructParser.parseStruct(reader, reader.readLine(), KNOWN_ENUM_TYPES,
                KNOWN_ATOMS, KNOWN_TYPEDEF_INTS, KNOWN_TYPEDEF_LONGS, KNOWN_HANDLES, KNOWN_FLAGS,
                KNOWN_STRUCTS, XR_STRUCTURE_TYPE_ENUM_VALUES);

        assertEquals(expectedStruct, actualStruct);
    }

    @Test
    void passStruct_mayAlias() throws IOException {
        String structString = """
                typedef struct XR_MAY_ALIAS XrSwapchainImageBaseHeader {
                    XrStructureType       type;
                    void* XR_MAY_ALIAS    next;
                } XrSwapchainImageBaseHeader;
                """;

        BufferedReader reader = new BufferedReader(new StringReader(structString));

        StructDefinition expectedStruct = new StructDefinition("XrSwapchainImageBaseHeader", false);
        expectedStruct.addField(new StructField("XrStructureType", "type", null, false, false, true, false,
                false, false, false, false, false, false, false));
        expectedStruct.addField(new StructField("void", "next", null, true, false, false, false, false, false,
                false, false, false, false, false));

        StructDefinition actualStruct = StructParser.parseStruct(reader, reader.readLine(), KNOWN_ENUM_TYPES,
                KNOWN_ATOMS, KNOWN_TYPEDEF_INTS, KNOWN_TYPEDEF_LONGS, KNOWN_HANDLES, KNOWN_FLAGS,
                KNOWN_STRUCTS, XR_STRUCTURE_TYPE_ENUM_VALUES);

        assertEquals(expectedStruct, actualStruct);
    }

    @Test
    void passStruct_canBeItsOwnDefault() throws IOException {
        String structString = """
                typedef struct XrEventDataBuffer {
                    XrStructureType             type;
                    const void* XR_MAY_ALIAS    next;
                    uint8_t                     varying[4000];
                } XrEventDataBuffer;
                """;
        BufferedReader reader = new BufferedReader(new StringReader(structString));

        StructDefinition expectedStruct = new StructDefinition("XrEventDataBuffer", true);
        expectedStruct.addField(new StructField("XrStructureType", "type", null, false, false, true, false,
                false, false, false, false, false, false, false));
        expectedStruct.addField(new StructField("void", "next", null, true, true, false, false, false, false,
                false, false, false, false, false));
        expectedStruct.addField(new StructField("uint8_t", "varying", "4000", false, false, false, false,
                false, false, false, false, false, false, false));

        StructDefinition actualStruct = StructParser.parseStruct(reader, reader.readLine(), KNOWN_ENUM_TYPES,
                KNOWN_ATOMS, KNOWN_TYPEDEF_INTS, KNOWN_TYPEDEF_LONGS, KNOWN_HANDLES, KNOWN_FLAGS,
                KNOWN_STRUCTS, XR_STRUCTURE_TYPE_ENUM_VALUES);

        assertEquals(expectedStruct, actualStruct);
    }

    @Test
    void createXrStructureTypeEnumValueForStruct() {
        assertEquals("XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR",
                StructParser.createXrStructureTypeEnumValueForStruct("XrSwapchainImageOpenGLKHR"));
        assertEquals("XR_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT",
                StructParser.createXrStructureTypeEnumValueForStruct("XrDebugUtilsMessengerCreateInfoEXT"));
        assertEquals("XR_TYPE_INPUT_SOURCE_LOCALIZED_NAME_GET_INFO",
                StructParser.createXrStructureTypeEnumValueForStruct("XrInputSourceLocalizedNameGetInfo"));
        assertEquals("XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR",
                StructParser.createXrStructureTypeEnumValueForStruct("XrCompositionLayerCylinderKHR"));
        assertEquals("XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR",
                StructParser.createXrStructureTypeEnumValueForStruct("XrGraphicsBindingOpenGLWin32KHR"));
        assertEquals("XR_TYPE_VISIBILITY_MASK_KHR",
                StructParser.createXrStructureTypeEnumValueForStruct("XrVisibilityMaskKHR"));
    }

    @Test
    void uint8FieldByValueMapsToByte() throws IOException {
        StructDefinition struct = parseSingleFieldStruct("uint8_t version;");
        StructField field = struct.getFields().get(0);
        assertEquals("byte", field.getJavaType());
        assertEquals("memGetByte", field.getMemoryAccessMethod());
        assertEquals("memPutByte", field.getMemorySetMethod());
        assertEquals("1", field.getMemorySize());
    }

    @Test
    void uint16FieldByValueMapsToShort() throws IOException {
        StructDefinition struct = parseSingleFieldStruct("uint16_t count;");
        StructField field = struct.getFields().get(0);
        assertEquals("short", field.getJavaType());
        assertEquals("memGetShort", field.getMemoryAccessMethod());
        assertEquals("memPutShort", field.getMemorySetMethod());
        assertEquals("2", field.getMemorySize());
    }

    @Test
    void doubleFieldByValueMapsToDouble() throws IOException {
        StructDefinition struct = parseSingleFieldStruct("double latitude;");
        StructField field = struct.getFields().get(0);
        assertEquals("double", field.getJavaType());
        assertEquals("memGetDouble", field.getMemoryAccessMethod());
        assertEquals("memPutDouble", field.getMemorySetMethod());
        assertEquals("8", field.getMemorySize());
    }

    @Test
    void arrayDimensionReferencingEnumValueResolvesToLiteral() throws IOException {
        EnumValues.clear();
        try {
            EnumValues.register("XR_EYE_POSITION_COUNT_FB", "2");
            StructDefinition struct = parseSingleFieldStruct("XrEyeGazeFB gaze[XR_EYE_POSITION_COUNT_FB];",
                    Collections.singletonList("XrEyeGazeFB"));
            StructField field = struct.getFields().get(0);
            assertEquals("2", field.getArraySizeConstant());
        } finally {
            EnumValues.clear();
        }
    }

    private static StructDefinition parseSingleFieldStruct(String fieldLine) throws IOException {
        return parseSingleFieldStruct(fieldLine, KNOWN_STRUCTS);
    }

    @Test
    void doublePointerStructFieldIsOpaqueAddress() throws IOException {
        // Real case: XrCameraPropertiesBD.properties is XrCameraPropertyBaseHeaderBD**
        // (an array of struct pointers). Thin mapping: a single 8-byte address,
        // never a struct buffer.
        StructDefinition struct = parseSingleFieldStruct("XrCameraPropertyBaseHeaderBD** properties;",
                Collections.singletonList("XrCameraPropertyBaseHeaderBD"));
        StructField field = struct.getFields().get(0);
        assertTrue(field.isDoublePointer());
        assertEquals("long", field.getJavaType());
        assertEquals("POINTER_SIZE", field.getMemorySize());
    }

    @Test
    void multidimensionalArrayFlattensToProduct() throws IOException {
        // Real case: XrSphericalHarmonicsANDROID.coefficients is float[9][3].
        // The layout flattens row-major, so the size constant is the product.
        StructDefinition struct = parseSingleFieldStruct("float coefficients[9][3];");
        StructField field = struct.getFields().get(0);
        assertEquals("9*3", field.getArraySizeConstant());
        assertEquals("ByteBufferView", field.getJavaType());
    }

    @Test
    void opaque64TypedefFieldMapsToLong() throws IOException {
        // XrVersion is uint64_t: must stay a 64-bit long, never truncated to int.
        String structString = "typedef struct XrTestStruct {\n    XrVersion version;\n} XrTestStruct;";
        BufferedReader reader = new BufferedReader(new StringReader(structString));
        StructDefinition struct = StructParser.parseStruct(reader, reader.readLine(), KNOWN_ENUM_TYPES,
                KNOWN_ATOMS, KNOWN_TYPEDEF_INTS, Collections.singletonList("XrVersion"), KNOWN_HANDLES,
                KNOWN_FLAGS, KNOWN_STRUCTS, XR_STRUCTURE_TYPE_ENUM_VALUES);
        StructField field = struct.getFields().get(0);
        assertEquals("long", field.getJavaType());
        assertEquals("8", field.getMemorySize());
    }

    @Test
    void structureTypeEnumValueKeepsDigitAttached() {
        // Digits must not become word boundaries: VULKAN2 stays one token.
        assertEquals("XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR",
                StructParser.createXrStructureTypeEnumValueForStruct("XrGraphicsBindingVulkan2KHR"));
    }

    private static StructDefinition parseSingleFieldStruct(String fieldLine, List<String> knownStructs)
            throws IOException {
        String structString = "typedef struct XrTestStruct {\n    " + fieldLine + "\n} XrTestStruct;";
        BufferedReader reader = new BufferedReader(new StringReader(structString));
        return StructParser.parseStruct(reader, reader.readLine(), KNOWN_ENUM_TYPES, KNOWN_ATOMS,
                KNOWN_TYPEDEF_INTS, KNOWN_TYPEDEF_LONGS, KNOWN_HANDLES, KNOWN_FLAGS, knownStructs,
                XR_STRUCTURE_TYPE_ENUM_VALUES);
    }

}
