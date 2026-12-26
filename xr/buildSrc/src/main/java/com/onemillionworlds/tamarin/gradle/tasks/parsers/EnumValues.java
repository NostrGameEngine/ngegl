package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Optional;

/**
 * Registry mapping enum value names (e.g. XR_EYE_POSITION_COUNT_FB) to their
 * literal values (e.g. "2").
 *
 * Most array sizes in the headers are #defines, but a few are enum values.
 * Struct array dimensions referencing an enum value are resolved to the
 * literal at parse time so the generated code stays plain Java.
 *
 * Static for the same reason as {@link TypeAliases}: the parser signatures
 * are pinned by unit tests and generation is single-threaded.
 */
public class EnumValues {

    private static final Map<String, String> VALUES = new LinkedHashMap<>();

    public static void register(String name, String literalValue) {
        VALUES.put(name, literalValue);
    }

    public static Optional<String> resolveToLiteral(String name) {
        return Optional.ofNullable(VALUES.get(name));
    }

    public static void clear() {
        VALUES.clear();
    }
}
