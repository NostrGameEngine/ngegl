package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import com.onemillionworlds.tamarin.gradle.tasks.EnumDefinition;
import org.junit.jupiter.api.Test;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.StringReader;
import java.util.Map;
import java.util.stream.Collectors;

import static org.junit.jupiter.api.Assertions.assertEquals;

/**
 * Enum values flow through to Java mostly verbatim; this pins that C literals
 * which are also valid Java literals (hex, decimal) survive unchanged, and that
 * alias values referencing earlier enumerants resolve to the literal.
 */
class EnumParserTest {

    @Test
    void hexEnumValuePassesThroughAsJavaLiteral() throws IOException {
        // Real pattern: XR_RESULT_MAX_ENUM = 0x7FFFFFFF. 0x7FFFFFFF is a valid
        // positive int literal in both C and Java, so it must not be rewritten.
        EnumDefinition def = parse("""
                typedef enum XrTestEnum {
                    XR_TEST_UNKNOWN = 0,
                    XR_TEST_MAX_ENUM = 0x7FFFFFFF
                } XrTestEnum;
                """);
        Map<String, String> values = byName(def);
        assertEquals("0", values.get("XR_TEST_UNKNOWN"));
        assertEquals("0x7FFFFFFF", values.get("XR_TEST_MAX_ENUM"));
    }

    @Test
    void aliasValueResolvesToEarlierLiteral() throws IOException {
        // Real pattern: XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR = XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR
        EnumDefinition def = parse("""
                typedef enum XrTestEnum {
                    XR_TEST_A = 1000001000,
                    XR_TEST_A_ALIAS = XR_TEST_A
                } XrTestEnum;
                """);
        Map<String, String> values = byName(def);
        assertEquals("1000001000", values.get("XR_TEST_A"));
        assertEquals("1000001000", values.get("XR_TEST_A_ALIAS"));
    }

    private static EnumDefinition parse(String enumString) throws IOException {
        BufferedReader reader = new BufferedReader(new StringReader(enumString));
        return EnumParser.parseEnum(reader, reader.readLine());
    }

    private static Map<String, String> byName(EnumDefinition def) {
        return def.getValues().stream()
                .collect(Collectors.toMap(EnumDefinition.EnumValue::getName, EnumDefinition.EnumValue::getValue));
    }
}
