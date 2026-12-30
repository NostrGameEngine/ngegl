package com.onemillionworlds.tamarin.gradle.tasks.generators;

import static org.junit.jupiter.api.Assertions.assertTrue;

import com.onemillionworlds.tamarin.gradle.tasks.StructDefinition;
import com.onemillionworlds.tamarin.gradle.tasks.StructField;
import org.junit.jupiter.api.Test;

/**
 * Regression tests for the struct class generator.
 */
class StructGeneratorTest {

    @Test
    void positionFieldEnumGetterCallsSanitisedUnsafeMethod() {
        StructDefinition struct = new StructDefinition("XrCameraPropertyPositionBD", false);
        // XrStructureType type;
        struct.addField(new StructField("XrStructureType", "type", null, false, false, true, false, false,
                false, false, false, false, false, false));
        // const void* next;
        struct.addField(new StructField("void", "next", null, true, true, false, false, false, false, false,
                false, false, false, false));
        // XrCameraPositionBD position;  (enum, name clashes with Buffer.position())
        struct.addField(new StructField("XrCameraPositionBD", "position", null, false, false, true, false,
                false, false, false, false, false, false, false));

        String generated = StructGenerator.generateStruct(struct);

        // The safe getter must call the sanitised unsafe method nposition$, not nposition.
        assertTrue(generated.contains("XrCameraPropertyPositionBD.nposition$(addressUnsafe())"),
                "safe getter should call nposition$; got:\n" + generated);
        assertTrue(generated.contains("public static int nposition$(long struct)"),
                "unsafe getter should be named nposition$");
    }
}
