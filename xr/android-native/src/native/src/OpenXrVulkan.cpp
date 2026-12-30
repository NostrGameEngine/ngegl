// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
#include <jni.h>
#include <EGL/eglext_nge_openxr.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr_platform.h>
#include <memory>
#include <new>

// The same thread initializes EGL, negotiates the XR device, renders and releases images.
// Resolve every procedure from the same EGL library used to initialize the PCXR display.
namespace {
struct Graphics {
    XrInstance instance;
    XrSystemId system;
    PFN_xrCreateVulkanInstanceKHR createInstance;
    PFN_xrGetVulkanGraphicsDevice2KHR select;
    PFN_xrCreateVulkanDeviceKHR createDevice;
    PFNEGLPREPAREOPENXRNGEPROC prepare;
    PFNEGLBINDOPENXRNGEPROC bind;
    PFNEGLPRESENTOPENXRNGEPROC present;
    XrGraphicsRequirementsVulkanKHR requirements;
    EGLXrProjectionNGE projection;
    std::unique_ptr<XrSwapchainImageVulkanKHR[]> images;
    uint32_t count;
    bool pending;
    PFNEGLCREATEOPENXRFSRNGEPROC createFsr;
    PFNEGLSCALEOPENXRFSRNGEPROC scaleFsr;
    PFNEGLDESTROYOPENXRFSRNGEPROC destroyFsr;
    void *fsr;
};

template<typename F>
bool resolve(XrInstance instance, const char *name, F &function) {
    PFN_xrVoidFunction address = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(instance, name, &address)) || !address) return false;
    function = reinterpret_cast<F>(address);
    return true;
}

VkResult createInstance(void *user, PFN_vkGetInstanceProcAddr get,
                        const VkInstanceCreateInfo *vk, VkInstance *instance) {
    auto &g = *static_cast<Graphics *>(user);
    if (!vk->pApplicationInfo) return VK_ERROR_INCOMPATIBLE_DRIVER;
    const uint32_t api = vk->pApplicationInfo->apiVersion;
    const XrVersion version = XR_MAKE_VERSION(VK_VERSION_MAJOR(api), VK_VERSION_MINOR(api), 0);
    if (version < g.requirements.minApiVersionSupported ||
        version > g.requirements.maxApiVersionSupported) return VK_ERROR_INCOMPATIBLE_DRIVER;
    XrVulkanInstanceCreateInfoKHR info = {};
    info.type = XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR;
    info.systemId = g.system;
    info.pfnGetInstanceProcAddr = get;
    info.vulkanCreateInfo = vk;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    return XR_SUCCEEDED(g.createInstance(g.instance, &info, instance, &result))
        ? result : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult selectDevice(void *user, VkInstance instance, VkPhysicalDevice *physical) {
    auto &g = *static_cast<Graphics *>(user);
    XrVulkanGraphicsDeviceGetInfoKHR info = {};
    info.type = XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR;
    info.systemId = g.system;
    info.vulkanInstance = instance;
    return XR_SUCCEEDED(g.select(g.instance, &info, physical)) && *physical
        ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult createDevice(void *user, PFN_vkGetInstanceProcAddr get, VkPhysicalDevice physical,
                      const VkDeviceCreateInfo *vk, VkDevice *device) {
    auto &g = *static_cast<Graphics *>(user);
    XrVulkanDeviceCreateInfoKHR info = {};
    info.type = XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR;
    info.systemId = g.system;
    info.pfnGetInstanceProcAddr = get;
    info.vulkanPhysicalDevice = physical;
    info.vulkanCreateInfo = vk;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    return XR_SUCCEEDED(g.createDevice(g.instance, &info, device, &result))
        ? result : VK_ERROR_INITIALIZATION_FAILED;
}
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nPrepare(JNIEnv *, jclass, jlong address,
                                                  jlong instance, jlong system) {
    auto get = reinterpret_cast<decltype(&eglGetProcAddress)>(address);
    if (!get || !instance || !system) return 0;
    std::unique_ptr<Graphics> g(new (std::nothrow) Graphics{});
    if (!g) return 0;
    g->instance = reinterpret_cast<XrInstance>(instance);
    g->system = system;
    g->prepare = reinterpret_cast<PFNEGLPREPAREOPENXRNGEPROC>(get("eglPrepareOpenXRNGE"));
    g->bind = reinterpret_cast<PFNEGLBINDOPENXRNGEPROC>(get("eglBindOpenXRNGE"));
    g->present = reinterpret_cast<PFNEGLPRESENTOPENXRNGEPROC>(get("eglPresentOpenXRNGE"));
    g->createFsr = reinterpret_cast<PFNEGLCREATEOPENXRFSRNGEPROC>(get("eglCreateOpenXRFsrNGE"));
    g->scaleFsr = reinterpret_cast<PFNEGLSCALEOPENXRFSRNGEPROC>(get("eglScaleOpenXRFsrNGE"));
    g->destroyFsr = reinterpret_cast<PFNEGLDESTROYOPENXRFSRNGEPROC>(get("eglDestroyOpenXRFsrNGE"));
    PFN_xrGetVulkanGraphicsRequirements2KHR requirements = nullptr;
    if (!g->prepare || !g->bind || !g->present ||
        !resolve(g->instance, "xrGetVulkanGraphicsRequirements2KHR", requirements) ||
        !resolve(g->instance, "xrCreateVulkanInstanceKHR", g->createInstance) ||
        !resolve(g->instance, "xrGetVulkanGraphicsDevice2KHR", g->select) ||
        !resolve(g->instance, "xrCreateVulkanDeviceKHR", g->createDevice)) return 0;
    g->requirements.type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR;
    if (XR_FAILED(requirements(g->instance, system, &g->requirements))) return 0;
    const EGLXrBootstrapNGE callbacks = {g.get(), createInstance, selectDevice, createDevice};
    if (!g->prepare(&callbacks)) return 0;
    g->pending = true;
    return reinterpret_cast<jlong>(g.release());
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nCreateSession(JNIEnv *, jclass, jlong handle) {
    auto &g = *reinterpret_cast<Graphics *>(handle);
    auto &binding = g.projection.binding;
    if (!g.pending || !g.bind(&binding)) return 0;
    g.pending = false;
    XrGraphicsBindingVulkan2KHR graphics = {};
    graphics.type = XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR;
    graphics.instance = binding.instance;
    graphics.physicalDevice = binding.physicalDevice;
    graphics.device = binding.device;
    graphics.queueFamilyIndex = binding.queueFamily;
    graphics.queueIndex = binding.queueIndex;
    XrSessionCreateInfo info = {};
    info.type = XR_TYPE_SESSION_CREATE_INFO;
    info.next = &graphics;
    info.systemId = g.system;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateSession(g.instance, &info, &session))) return 0;
    return reinterpret_cast<jlong>(session);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nAttach(JNIEnv *, jclass, jlong handle, jlong chain,
                                                 jint format, jint width, jint height, jint layers,
                                                 jint texture, jboolean flipY) {
    auto &g = *reinterpret_cast<Graphics *>(handle);
    const auto swapchain = reinterpret_cast<XrSwapchain>(chain);
    uint32_t count = 0;
    if (!g.projection.binding.device || !chain || !texture || width < 1 || height < 1 || layers < 1 ||
        XR_FAILED(xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr)) || !count) return 0;
    std::unique_ptr<XrSwapchainImageVulkanKHR[]> images(new (std::nothrow) XrSwapchainImageVulkanKHR[count]{});
    if (!images) return 0;
    for (uint32_t i = 0; i < count; ++i) images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR;
    uint32_t written = 0;
    if (XR_FAILED(xrEnumerateSwapchainImages(swapchain, count, &written,
            reinterpret_cast<XrSwapchainImageBaseHeader *>(images.get()))) || written != count) return 0;
    g.count = count;
    g.images = std::move(images);
    g.projection.format = static_cast<VkFormat>(format);
    g.projection.width = width;
    g.projection.height = height;
    g.projection.layers = layers;
    g.projection.texture = texture;
    g.projection.flipY = flipY;
    return static_cast<jint>(count);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nPresent(JNIEnv *, jclass, jlong handle, jint index) {
    auto &g = *reinterpret_cast<Graphics *>(handle);
    if (index < 0 || static_cast<uint32_t>(index) >= g.count) return JNI_FALSE;
    g.projection.image = g.images[index].image;
    return g.present(&g.projection) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nEnableFsr(JNIEnv *, jclass, jlong handle) {
    auto &g = *reinterpret_cast<Graphics *>(handle);
    if (!g.fsr && g.createFsr && g.scaleFsr && g.destroyFsr) g.fsr = g.createFsr();
    return g.fsr ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nScale(JNIEnv *, jclass, jlong handle, jint eye,
        jint color, jint depth, jint motion, jint output, jint width, jint height,
        jfloat jitterX, jfloat jitterY, jfloat ms, jfloat nearPlane, jfloat farPlane,
        jfloat fov, jfloat sharpness, jboolean reset) {
    auto &g = *reinterpret_cast<Graphics *>(handle);
    if (!g.fsr || !g.images || eye < 0 || eye >= 2 || g.projection.layers != 2) return JNI_FALSE;
    const EGLXrFsrFrameNGE frame{uint32_t(eye), uint32_t(color), uint32_t(depth), uint32_t(motion),
        uint32_t(output), uint32_t(width), uint32_t(height), g.projection.width, g.projection.height,
        jitterX, jitterY, ms, nearPlane, farPlane, fov, sharpness, EGLBoolean(reset)};
    return g.scaleFsr(g.fsr, &frame) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_org_ngengine_xr_openxr_OpenXrVulkan_nClose(JNIEnv *, jclass, jlong handle) {
    std::unique_ptr<Graphics> g(reinterpret_cast<Graphics *>(handle));
    if (g && g->fsr) g->destroyFsr(g->fsr);
    if (g && g->pending) g->prepare(nullptr);
}
