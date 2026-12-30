/*
 * Hand-written (NOT auto-generated) struct wrapper for the POSIX `struct timespec`.
 *
 * Used by the XR_KHR_convert_timespec_time functions. The C type is a system
 * type, not defined in the OpenXR headers, so the generator cannot produce it;
 * its layout (two native longs: tv_sec, tv_nsec) is stable across all of our
 * targets (64-bit Android, Linux, Windows).
 */
package com.onemillionworlds.tamarin.openxrbindings;

import static com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil.memAddress;
import static com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil.memGetLong;
import static com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil.memPutLong;
import static com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil.nmemAllocChecked;
import static com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil.nmemCallocChecked;

import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil;
import java.nio.ByteBuffer;

/**
 * struct timespec {
 *     long tv_sec;
 *     long tv_nsec;
 * }
 */
public class Timespec extends Struct<Timespec> {

    /**
     * The struct size in bytes.
     */
    public static final int SIZEOF = 16;

    /**
     * Offset of the {@code tv_sec} field.
     */
    public static final int TV_SEC = 0;
    /**
     * Offset of the {@code tv_nsec} field.
     */
    public static final int TV_NSEC = 8;

    protected Timespec(long address, ByteBuffer container) {
        super(address, container);
    }

    @Override
    protected Timespec create(long address, ByteBuffer container) {
        return new Timespec(address, container);
    }

    @Override
    void checkValidStateForUse() {
        // hand-written struct: no setter validation
    }

    @Override
    void setNeedsToValidateAllMethodsCalled() {
    }

    @Override
    void setNoLongerNeedsToValidateAllMethodsCalled() {
    }

    @Override
    public int sizeof() {
        return SIZEOF;
    }

    /**
     * Returns the value of the {@code tv_sec} field.
     */
    public long tv_sec() {
        return memGetLong(address() + TV_SEC);
    }

    /**
     * Returns the value of the {@code tv_nsec} field.
     */
    public long tv_nsec() {
        return memGetLong(address() + TV_NSEC);
    }

    /**
     * Sets the {@code tv_sec} field.
     */
    public Timespec tv_sec(long value) {
        memPutLong(address() + TV_SEC, value);
        return this;
    }

    /**
     * Sets the {@code tv_nsec} field.
     */
    public Timespec tv_nsec(long value) {
        memPutLong(address() + TV_NSEC, value);
        return this;
    }

    /**
     * Initializes this struct with the specified values.
     */
    public Timespec set(long tv_sec, long tv_nsec) {
        tv_sec(tv_sec);
        tv_nsec(tv_nsec);
        return this;
    }

    // -----------------------------------

    /**
     * Returns a new {@code Timespec} instance allocated with {@link MemoryUtil#nmemAlloc nmemAlloc}. The instance must be explicitly freed.
     */
    public static Timespec malloc() {
        return new Timespec(nmemAllocChecked(SIZEOF), null);
    }

    /**
     * Returns a new {@code Timespec} instance allocated with {@link MemoryUtil#nmemCalloc nmemCalloc}. The instance must be explicitly freed.
     */
    public static Timespec calloc() {
        return new Timespec(nmemCallocChecked(1, SIZEOF), null);
    }

    /**
     * Returns a new {@code Timespec} instance allocated with {@link BufferUtils}.
     */
    public static Timespec create() {
        ByteBuffer container = BufferUtils.createByteBuffer(SIZEOF);
        return new Timespec(memAddress(container), container);
    }

    /**
     * Returns a new {@code Timespec} instance for the specified memory address.
     */
    public static Timespec create(long address) {
        return new Timespec(address, null);
    }

    /**
     * Like {@link #create(long) create}, but returns {@code null} if {@code address} is {@code NULL}.
     */
    public static Timespec createSafe(long address) {
        return address == 0 ? null : new Timespec(address, null);
    }
}
