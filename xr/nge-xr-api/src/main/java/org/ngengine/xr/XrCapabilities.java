package org.ngengine.xr;

import java.util.Collections;
import java.util.EnumSet;
import java.util.HashSet;
import java.util.Objects;
import java.util.Set;

/**
 * Session capabilities: runtime support and granted/enabled features are distinct.
 */
public final class XrCapabilities {
    public enum Backend {
        OPENXR, WEBXR, SIMULATED
    }

    private final Backend backend;
    private final String runtimeName;
    private final String systemName;
    private final Set<XrFeature> supported;
    private final Set<XrFeature> enabled;
    private final Set<String> extensions;
    private final Set<String> enabledExtensions;

    public XrCapabilities(Backend backend, String runtimeName, String systemName,
            Set<XrFeature> supported, Set<XrFeature> enabled, Set<String> extensions) {
        this(backend, runtimeName, systemName, supported, enabled, extensions, Collections.emptySet());
    }

    public XrCapabilities(Backend backend, String runtimeName, String systemName,
            Set<XrFeature> supported, Set<XrFeature> enabled, Set<String> extensions,
            Set<String> enabledExtensions) {
        this.backend = Objects.requireNonNull(backend);
        this.runtimeName = Objects.requireNonNull(runtimeName);
        this.systemName = Objects.requireNonNull(systemName);
        EnumSet<XrFeature> support = EnumSet.noneOf(XrFeature.class);
        support.addAll(supported);
        EnumSet<XrFeature> active = EnumSet.noneOf(XrFeature.class);
        active.addAll(enabled);
        if (!support.containsAll(active)) {
            throw new IllegalArgumentException("Enabled XR features must be supported");
        }
        this.supported = Collections.unmodifiableSet(support);
        this.enabled = Collections.unmodifiableSet(active);
        this.extensions = Collections.unmodifiableSet(new HashSet<>(extensions));
        if (!extensions.containsAll(enabledExtensions)) {
            throw new IllegalArgumentException("Enabled extensions must be supported");
        }
        this.enabledExtensions = Collections.unmodifiableSet(new HashSet<>(enabledExtensions));
    }

    public Backend getBackend() {
        return backend;
    }

    public String getRuntimeName() {
        return runtimeName;
    }

    public String getSystemName() {
        return systemName;
    }

    public boolean supports(XrFeature feature) {
        return supported.contains(feature);
    }

    public boolean isEnabled(XrFeature feature) {
        return enabled.contains(feature);
    }

    public boolean hasExtension(String extension) {
        return extensions.contains(extension);
    }

    public Set<String> getExtensions() {
        return extensions;
    }

    public boolean isExtensionEnabled(String extension) {
        return enabledExtensions.contains(extension);
    }

    public XrCapabilities withFeatureEnabled(XrFeature feature, boolean value) {
        if (isEnabled(feature) == value) {
            return this;
        }
        EnumSet<XrFeature> active = EnumSet.noneOf(XrFeature.class);
        active.addAll(enabled);
        if (value) {
            active.add(feature);
        } else {
            active.remove(feature);
        }
        return new XrCapabilities(backend, runtimeName, systemName, supported, active, extensions,
                enabledExtensions);
    }
}
