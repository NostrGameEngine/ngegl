package com.onemillionworlds.tamarin.openxrbindings;

import static org.junit.jupiter.api.Assertions.assertDoesNotThrow;
import static org.junit.jupiter.api.Assertions.assertThrows;

import java.util.Map;
import org.junit.jupiter.api.Test;

class StructSetterValidationObjectTest {

    @Test
    public void testStructSetterValidationObject() {
        Map<String, Integer> fieldBitMasks = StructSetterValidationObject.createBitFieldMasks("Alpha", "Beta",
                "Gamma");

        StructSetterValidationObject validator = new StructSetterValidationObject("TestStruct",
                fieldBitMasks);

        assertDoesNotThrow(validator::checkValidStateForUse);
        validator.setNeedsToValidateAllMethodsCalled();

        assertThrows(IllegalStateException.class, validator::checkValidStateForUse);

        validator.setFieldCalled("Alpha");
        assertThrows(IllegalStateException.class, validator::checkValidStateForUse);

        validator.setFieldCalled("Beta");
        assertThrows(IllegalStateException.class, validator::checkValidStateForUse);

        validator.setFieldCalled("Gamma");

        assertDoesNotThrow(validator::checkValidStateForUse);

        // calling the method twice is fine
        validator.setFieldCalled("Gamma");
        assertDoesNotThrow(validator::checkValidStateForUse);
    }

}
