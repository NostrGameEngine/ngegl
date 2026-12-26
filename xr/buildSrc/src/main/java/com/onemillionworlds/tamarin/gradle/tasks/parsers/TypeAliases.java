package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * Registry for C typedef aliases of the form {@code typedef ExistingType NewName;}.
 *
 * The OpenXR headers contain aliases such as {@code typedef XrUuid XrUuidEXT;}
 * or {@code typedef XrSpacesLocateInfo XrSpacesLocateInfoKHR;} (1.1 promotions).
 * They are layout-identical to the canonical type, so the binding canonicalizes
 * them: Java code only ever sees the canonical type name.
 *
 * Static because the parsers it serves (StructParser, FunctionParser) are called
 * with fixed signatures that are pinned by unit tests; the generator runs
 * single-threaded and clears the registry at the start of each run.
 */
public class TypeAliases {

    private static final Map<String, String> ALIASES = new LinkedHashMap<>();

    public static void register(String alias, String canonical) {
        ALIASES.put(alias, canonical);
    }

    public static boolean isAlias(String name) {
        return ALIASES.containsKey(name);
    }

    /**
     * Resolves an alias to its canonical type name, following chains.
     * Returns the input unchanged if it is not an alias.
     */
    public static String resolve(String type) {
        String resolved = type;
        // chains are not expected, but resolve them anyway rather than silently stopping halfway
        for (int i = 0; i < ALIASES.size() + 1; i++) {
            String next = ALIASES.get(resolved);
            if (next == null || next.equals(resolved)) {
                break;
            }
            resolved = next;
        }
        return resolved;
    }

    public static void clear() {
        ALIASES.clear();
    }
}
