package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;

import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.Test;

/**
 * The headers contain layout-identical typedef aliases such as
 * {@code typedef XrUuid XrUuidEXT;} or {@code typedef XrSpacesLocateInfo XrSpacesLocateInfoKHR;}
 * (1.1 promotions). The binding canonicalizes them so Java only ever sees one type.
 */
class TypeAliasesTest {

    @AfterEach
    void clearRegistry() {
        TypeAliases.clear();
    }

    @Test
    void aliasResolvesToCanonical() {
        TypeAliases.register("XrUuidEXT", "XrUuid");
        assertTrue(TypeAliases.isAlias("XrUuidEXT"));
        assertFalse(TypeAliases.isAlias("XrUuid"));
        assertEquals("XrUuid", TypeAliases.resolve("XrUuidEXT"));
    }

    @Test
    void nonAliasResolvesToItself() {
        assertEquals("XrSession", TypeAliases.resolve("XrSession"));
    }

    @Test
    void aliasChainResolvesFully() {
        TypeAliases.register("XrFooKHR", "XrFooEXT");
        TypeAliases.register("XrFooEXT", "XrFoo");
        assertEquals("XrFoo", TypeAliases.resolve("XrFooKHR"));
    }
}
