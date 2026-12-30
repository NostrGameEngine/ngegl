// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Optional NGX module. No dependency on libvulkan or NGX in ANGLE itself.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "NgeDlss.h"

#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>

namespace nge
{
namespace
{
constexpr char kProject[] = "cfca0a4b-beeb-408e-92fe-5170bab7e5fd";
constexpr char kEngine[] = "NGE 0.3";
std::mutex gMutex;
VkDevice gDevice = VK_NULL_HANDLE;
int gUsers = 0;

bool RequiredExtensions(const Device &d)
{
    // At presentation vkCreateDevice has already run. Validate what ANGLE enabled,
    // never call NGX's pre-device discovery API here (Linux driver 620 can fault).
    if (d.version < VK_API_VERSION_1_2 || !d.deviceExtensions)
        return false;
    for (const char *name : kNgxDeviceExtensions)
    {
        auto matches = [name](const char *candidate) { return candidate && !strcmp(candidate, name); };
        if (!std::any_of(d.deviceExtensions, d.deviceExtensions + d.deviceCount, matches))
        {
            fprintf(stderr, "NGE NGX missing Vulkan extension %s\n", name);
            return false;
        }
    }
    return true;
}

struct Session
{
    NVSDK_NGX_Parameter *capabilities = nullptr;
    NVSDK_NGX_Parameter *params = nullptr;
    NVSDK_NGX_Handle *feature = nullptr;
    alignas(16) float matrices[32]{};
    PFN_vkCmdPipelineBarrier barrier;
    bool rr = false, trace = false, reportedSize = false;
    int mode = 0, flags = 0;
    int rrRetry = 0;
    bool retriedRR = false;
    uint32_t width = 0, height = 0, maxW = 0, maxH = 0, minW = 0, minH = 0;

    void releaseFeature()
    {
        if (feature)
            NVSDK_NGX_VULKAN_ReleaseFeature(feature);
        if (params)
            NVSDK_NGX_VULKAN_DestroyParameters(params);
        feature = nullptr;
        params = nullptr;
    }

    ~Session()
    {
        releaseFeature();
        if (capabilities)
            NVSDK_NGX_VULKAN_DestroyParameters(capabilities);
        if (gUsers && --gUsers == 0)
        {
            NVSDK_NGX_VULKAN_Shutdown1(gDevice);
            gDevice = VK_NULL_HANDLE;
        }
    }
};

void *Create(const Device &d) try
{
    std::lock_guard<std::mutex> guard(gMutex);
    const char *disable = getenv("NGE_DISABLE_NGX");
    if (disable && !strcmp(disable, "1"))
    {
        fprintf(stderr, "NGE NGX disabled for this process, using FSR\n");
        return nullptr;
    }
    const char *debug = getenv("NGE_NGX_TRACE");
    const bool trace = debug && !strcmp(debug, "1");
    if (trace)
        fprintf(stderr, "NGE NGX checking Vulkan extensions\n");
    if ((gUsers && gDevice != d.device) || !RequiredExtensions(d))
        return nullptr;
    namespace fs = std::filesystem;
#ifdef _WIN32
    HMODULE module = nullptr;
    const wchar_t *base = _wgetenv(L"LOCALAPPDATA");
    if (!base || !fs::path(base).is_absolute() ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ngeDlssV1), &module))
        return nullptr;
    std::wstring filename(32768, L'\0');
    DWORD length = GetModuleFileNameW(module, filename.data(), static_cast<DWORD>(filename.size()));
    if (!length || length >= filename.size())
        return nullptr;
    filename.resize(length);
    auto directory = fs::path(filename).parent_path().wstring();
    auto cache = fs::path(base) / "ngegl" / "ngx";
#else
    Dl_info module{};
    const char *base = getenv("XDG_CACHE_HOME");
    const char *home = getenv("HOME");
    if ((!base && !home) || !dladdr(reinterpret_cast<void *>(&ngeDlssV1), &module))
        return nullptr;
    auto directory = fs::canonical(module.dli_fname).parent_path().wstring();
    auto cache = (base && *base == '/' ? fs::path(base) : fs::path(home ? home : "") / ".cache") /
                 "ngegl" / "ngx";
    if (!cache.is_absolute())
        return nullptr;
#endif
    fs::create_directories(cache);
    auto data = cache.wstring();
    auto path = directory.c_str();
    NVSDK_NGX_FeatureCommonInfo common{};
    common.PathListInfo = {&path, 1};
    if (trace)
    {
        common.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
        common.LoggingInfo.LoggingCallback = [](const char *message, NVSDK_NGX_Logging_Level,
                                                NVSDK_NGX_Feature feature) {
            if (message)
                fprintf(stderr, "NGE NGX SDK[%d] %s\n", int(feature), message);
        };
    }
    auto session = std::make_unique<Session>();
    session->trace = trace;
    if (!gUsers)
    {
        if (trace)
            fprintf(stderr, "NGE NGX initializing Vulkan\n");
        auto status = NVSDK_NGX_VULKAN_Init_with_ProjectID(
            kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngine, data.c_str(), d.instance,
            d.physical, d.device, d.instanceProc, d.deviceProc, &common);
        if (NVSDK_NGX_FAILED(status))
        {
            fprintf(stderr, "NGE NGX init failed %#x\n", unsigned(status));
            return nullptr;
        }
        gDevice = d.device;
    }
    ++gUsers;
    if (trace)
        fprintf(stderr, "NGE NGX querying capabilities\n");
    session->barrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(d.deviceProc(d.device, "vkCmdPipelineBarrier"));
    if (!session->barrier)
        return nullptr;
    auto caps = NVSDK_NGX_VULKAN_GetCapabilityParameters(&session->capabilities);
    if (NVSDK_NGX_FAILED(caps) || !session->capabilities)
    {
        fprintf(stderr, "NGE NGX capabilities unavailable (%#x)\n", unsigned(caps));
        return nullptr;
    }
    int supported = 0;
    session->capabilities->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &supported);
    if (!supported)
    {
        fprintf(stderr, "NGE NGX Super Resolution unavailable\n");
        return nullptr;
    }
    supported = 0;
    session->capabilities->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &supported);
    session->rr = supported != 0;
    if (trace)
        fprintf(stderr, "NGE NGX ready, ray reconstruction available=%d\n", int(session->rr));
    return session.release();
}
catch (...)
{
    // An inaccessible cache or plugin path must not prevent starting the game.
    return nullptr;
}

int Record(void *opaque, VkCommandBuffer cmd, const Frame &f)
{
    std::lock_guard<std::mutex> guard(gMutex);
    auto &s = *static_cast<Session *>(opaque);
    const auto &input = f.images[0].size;
    const auto &output = f.images[3].size;
    if (output.width < 32 || output.height < 32)
        return 0;
    const bool native = input.width == output.width && input.height == output.height;
    const bool rr = f.matrices && s.rr;
    const int mode = rr ? 4 : native ? 3 : 2;
    int flags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (f.images[0].format == VK_FORMAT_R16G16B16A16_SFLOAT)
        flags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    if (f.reversed)
        flags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;

    auto fail = [&](NVSDK_NGX_Result result) {
        fprintf(stderr, "NGE NGX mode %d failed %#x, falling back\n", mode, unsigned(result));
        const bool transient = result == NVSDK_NGX_Result_FAIL_PlatformError;
        if (!rr)
            return transient ? -2 : -1;
        // Keep SR available while RR recovers. Count successful SR frames only.
        s.rr = false;
        if (transient && !s.retriedRR)
            s.rrRetry = 180;
        return 0;
    };
    bool reset = f.reset;
    bool traceCreate = false;
    if (!s.feature || mode != s.mode || flags != s.flags ||
        s.width != output.width || s.height != output.height ||
        input.width < s.minW || input.height < s.minH || input.width > s.maxW || input.height > s.maxH)
    {
        float ratio = float(input.width) / float(output.width);
        auto quality = native ? NVSDK_NGX_PerfQuality_Value_DLAA
                       : ratio < .42f ? NVSDK_NGX_PerfQuality_Value_UltraPerformance
                       : ratio < .54f ? NVSDK_NGX_PerfQuality_Value_MaxPerf
                       : ratio < .63f ? NVSDK_NGX_PerfQuality_Value_Balanced
                                       : NVSDK_NGX_PerfQuality_Value_MaxQuality;
        uint32_t optW = 0, optH = 0, maxW = 0, maxH = 0, minW = 0, minH = 0;
        float unused = 0;
        if (s.trace && !s.reportedSize)
            fprintf(stderr, "NGE NGX mode=%d querying settings for %ux%u -> %ux%u\n",
                    mode, input.width, input.height, output.width, output.height);
        auto status = NGX_DLSS_GET_OPTIMAL_SETTINGS(s.capabilities, output.width, output.height, quality,
            &optW, &optH, &maxW, &maxH, &minW, &minH, &unused);
        if (NVSDK_NGX_FAILED(status))
            return fail(status);
        if (input.width < minW || input.height < minH || input.width > maxW || input.height > maxH)
        {
            if (s.trace && !s.reportedSize)
                fprintf(stderr, "NGE NGX input outside %ux%u..%ux%u, using FSR\n", minW, minH, maxW, maxH);
            s.reportedSize = true;
            return 0;
        }
        s.reportedSize = false;
        if (s.feature)
            f.wait(f.owner);
        // SR leaves RR-only keys untouched. Never reuse a previous feature's parameter map.
        s.releaseFeature();
        status = NVSDK_NGX_VULKAN_AllocateParameters(&s.params);
        if (NVSDK_NGX_FAILED(status) || !s.params)
            return fail(NVSDK_NGX_FAILED(status) ? status : NVSDK_NGX_Result_Fail);
        auto p = s.params;
        s.mode = mode;
        s.flags = flags;
        s.width = output.width;
        s.height = output.height;
        s.minW = rr ? input.width : minW;
        s.minH = rr ? input.height : minH;
        // The 4.5 models size their internal allocations at creation. Use the layer's
        // actual ceiling, not the entire display for a fixed downscaled scene.
        s.maxW = rr ? input.width : std::clamp(f.maxWidth, input.width, maxW);
        s.maxH = rr ? input.height : std::clamp(f.maxHeight, input.height, maxH);
        traceCreate = s.trace;
        if (traceCreate)
            fprintf(stderr, "NGE NGX creating mode=%d max=%ux%u\n", mode, s.maxW, s.maxH);
        if (rr)
        {
            NVSDK_NGX_DLSSD_Create_Params create{};
            create.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
            create.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
            create.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
            create.InWidth = input.width;
            create.InHeight = input.height;
            create.InTargetWidth = output.width;
            create.InTargetHeight = output.height;
            create.InPerfQualityValue = quality;
            create.InFeatureCreateFlags = flags;
            status = NGX_VULKAN_CREATE_DLSSD_EXT1(gDevice, cmd, 1, 1, &s.feature, p, &create);
        }
        else
        {
            for (auto key : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                             NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                             NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                             NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance})
                NVSDK_NGX_Parameter_SetUI(p, key, NVSDK_NGX_DLSS_Hint_Render_Preset_M);
            NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance,
                                      NVSDK_NGX_DLSS_Hint_Render_Preset_L);
            NVSDK_NGX_DLSS_Create_Params create{};
            create.Feature = {s.maxW, s.maxH, output.width, output.height, quality};
            create.InFeatureCreateFlags = flags;
            status = NGX_VULKAN_CREATE_DLSS_EXT1(gDevice, cmd, 1, 1, &s.feature, p, &create);
        }
        if (NVSDK_NGX_FAILED(status))
        {
            s.releaseFeature();
            return fail(status);
        }
        reset = true;
    }

    NVSDK_NGX_Resource_VK resources[8]{};
    VkImageMemoryBarrier barriers[7]{};
    uint32_t count = 0;
    for (int i = 0; i < (rr ? 8 : 4); ++i)
    {
        const auto &image = f.images[i];
        VkImageSubresourceRange range{image.aspect, 0, 1, 0, 1};
        resources[i] = NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range,
            image.format, image.size.width, image.size.height, i == 3);
        if (i != 3 && image.layout == VK_IMAGE_LAYOUT_GENERAL)
        {
            auto &b = barriers[count++];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.srcAccessMask = b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image.image;
            b.subresourceRange = range;
        }
    }
    auto transition = [&] {
        if (count)
            s.barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                      0, 0, nullptr, 0, nullptr, count, barriers);
    };
    transition();
    auto inputs = [&](auto &eval) {
        eval.pInDepth = &resources[1];
        eval.pInMotionVectors = &resources[2];
        eval.InReset = reset;
        eval.InRenderSubrectDimensions = {input.width, input.height};
        eval.InJitterOffsetX = f.jitterX;
        eval.InJitterOffsetY = f.jitterY;
        eval.InMVScaleX = f.motionX;
        eval.InMVScaleY = f.motionY;
        eval.InFrameTimeDeltaInMsec = f.milliseconds;
        eval.InPreExposure = f.preExposure;
        eval.InExposureScale = 1.f;
    };
    NVSDK_NGX_Result status;
    if (traceCreate)
        fprintf(stderr, "NGE NGX evaluating first frame for mode=%d\n", mode);
    if (rr)
    {
        NVSDK_NGX_VK_DLSSD_Eval_Params eval{};
        inputs(eval);
        eval.pInColor = &resources[0];
        eval.pInOutput = &resources[3];
        eval.pInDiffuseAlbedo = &resources[4];
        eval.pInSpecularAlbedo = &resources[5];
        eval.pInNormals = &resources[6];
        eval.pInSpecularHitDistance = &resources[7];
        // NGX stores pointers. The caller's frame storage expires after submission.
        std::memcpy(s.matrices, f.matrices, sizeof(s.matrices));
        eval.pInWorldToViewMatrix = s.matrices;
        eval.pInViewToClipMatrix = s.matrices + 16;
        status = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd, s.feature, s.params, &eval);
    }
    else
    {
        NVSDK_NGX_VK_DLSS_Eval_Params eval{};
        inputs(eval);
        eval.Feature.pInColor = &resources[0];
        eval.Feature.pInOutput = &resources[3];
        status = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, s.feature, s.params, &eval);
    }
    if (traceCreate)
        fprintf(stderr, "NGE NGX evaluation returned %#x\n", unsigned(status));
    for (uint32_t i = 0; i < count; ++i)
        std::swap(barriers[i].oldLayout, barriers[i].newLayout);
    transition();
    if (NVSDK_NGX_FAILED(status))
        return fail(status);
    if (s.rrRetry > 0 && --s.rrRetry == 0)
    {
        s.rr = true;
        s.retriedRR = true;
    }
    return mode;
}
}  // namespace
}  // namespace nge

extern "C"
#ifndef _WIN32
__attribute__((visibility("default")))
#endif
const nge::Dlss *ngeDlssV1()
{
    static const nge::Dlss api{nge::Create,
        [](void *p) { return static_cast<nge::Session *>(p)->rr; }, nge::Record,
        [](void *p) { std::lock_guard<std::mutex> guard(nge::gMutex); delete static_cast<nge::Session *>(p); }};
    return &api;
}
