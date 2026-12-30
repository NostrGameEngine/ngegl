// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Exercise the installed NGX module without starting a JVM, a window or a game.
#include "libANGLE/renderer/vulkan/NgeDlss.h"

#include <algorithm>
#include <cstdio>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: nge-dlss-probe <path to NGX module>\n");
        return 2;
    }
#ifdef _WIN32
    HMODULE lib = LoadLibraryW(argv[1]);
    auto entry = lib ? reinterpret_cast<decltype(&ngeDlssV1)>(GetProcAddress(lib, "ngeDlssV1"))
                     : nullptr;
    if (!entry)
    {
        fprintf(stderr, "NGE probe: cannot load NGX module or entry point (Win32 %lu)\n",
                GetLastError());
        return 2;
    }
#else
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    auto entry = lib ? reinterpret_cast<decltype(&ngeDlssV1)>(dlsym(lib, "ngeDlssV1")) : nullptr;
    if (!entry)
    {
        fprintf(stderr, "NGE probe: %s\n", dlerror());
        return 2;
    }
#endif
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "NGE DLSS probe";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    VkInstance instance{};
    VkResult result = vkCreateInstance(&ci, nullptr, &instance);
    if (result != VK_SUCCESS)
    {
        fprintf(stderr, "NGE probe: vkCreateInstance failed (%d)\n", result);
        return 2;
    }
    uint32_t count = 0;
    int status = 1;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS)
        count = 0;
    std::vector<VkPhysicalDevice> devices(count);
    if (count && vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS)
        devices.clear();
    for (auto gpu : devices)
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        fprintf(stderr, "NGE probe: %s\n", props.deviceName);
        if (props.vendorID != 0x10de || props.apiVersion < app.apiVersion)
            continue;
        uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, nullptr);
        std::vector<VkQueueFamilyProperties> queues(families);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, queues.data());
        const auto queue = std::find_if(queues.begin(), queues.end(), [](const auto &q) {
            return (q.queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                   (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
        });
        if (queue == queues.end())
            continue;
        float priority = 1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = static_cast<uint32_t>(queue - queues.begin());
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        VkPhysicalDeviceBufferDeviceAddressFeatures addr{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
        addr.bufferDeviceAddress = VK_TRUE;
        const auto &names = nge::kNgxDeviceExtensions;
        VkDeviceCreateInfo req{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        req.pNext = &addr;
        req.queueCreateInfoCount = 1;
        req.pQueueCreateInfos = &q;
        req.enabledExtensionCount = std::size(names);
        req.ppEnabledExtensionNames = names;
        VkDevice device{};
        result = vkCreateDevice(gpu, &req, nullptr, &device);
        if (result != VK_SUCCESS)
        {
            fprintf(stderr, "NGE probe: vkCreateDevice failed (%d)\n", result);
            continue;
        }
        const nge::Dlss *api = entry();
        void *session = api->create({instance, gpu, device, vkGetInstanceProcAddr,
                                     vkGetDeviceProcAddr, app.apiVersion, nullptr, 0, names, std::size(names)});
        if (session)
        {
            fprintf(stderr, "NGE probe: NGX initialized, RR=%d\n", int(api->supportsRR(session)));
            api->destroy(session);
            status = 0;
        }
        vkDestroyDevice(device, nullptr);
        if (!status)
            break;
    }
    vkDestroyInstance(instance, nullptr);
#ifdef _WIN32
    FreeLibrary(lib);
#else
    dlclose(lib);
#endif
    fprintf(stderr, "NGE probe: %s\n", status ? "NGX unavailable" : "initialization and shutdown OK");
    return status;
}
