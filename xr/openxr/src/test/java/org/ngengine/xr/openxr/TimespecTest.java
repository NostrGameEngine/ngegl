package org.ngengine.xr.openxr;

import static org.junit.jupiter.api.Assertions.assertEquals;

import com.onemillionworlds.tamarin.openxrbindings.Timespec;
import org.junit.jupiter.api.Test;

class TimespecTest {
    @Test
    void matchesThe64BitNativeLayout() {
        // Linux x86_64 and Android arm64 use two consecutive 64-bit fields.
        assertEquals(16, Timespec.SIZEOF);
        assertEquals(0, Timespec.TV_SEC);
        assertEquals(8, Timespec.TV_NSEC);
    }
}
