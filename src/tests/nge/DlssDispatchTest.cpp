// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
// Host-side dispatch regression. No NVIDIA driver, GPU, or device commands required.
#include <vulkan/vulkan.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#include <cassert>
#include <cstring>

namespace
{
int created, waited, barriers, allocated, destroyed;
bool expectReset = true;
bool failEvaluation, failPlatform, failAllocation;
unsigned int preset;
NVSDK_NGX_PerfQuality_Value quality;
constexpr auto ok = NVSDK_NGX_Result_Success;

// Model an NGX parameter shared across evaluations of one feature.
struct Parameters
{
    float *view = nullptr;
} caps, featureParams;
auto *capabilities = reinterpret_cast<NVSDK_NGX_Parameter *>(&caps);
NVSDK_NGX_Parameter *active;

auto Allocate(NVSDK_NGX_Parameter **p)
{
    assert(!active);
    if (failAllocation)
        return NVSDK_NGX_Result_Fail;
    ++allocated;
    featureParams = {};
    *p = active = reinterpret_cast<NVSDK_NGX_Parameter *>(&featureParams);
    return ok;
}

void Destroy(NVSDK_NGX_Parameter *p)
{
    if (p == capabilities)
    {
        assert(!active && allocated == destroyed);
        return;
    }
    assert(p == active);
    active = nullptr;
    ++destroyed;
}

auto Settings(NVSDK_NGX_Parameter *p, unsigned w, unsigned h, NVSDK_NGX_PerfQuality_Value q,
              unsigned *ow, unsigned *oh, unsigned *maxW, unsigned *maxH,
              unsigned *minW, unsigned *minH, float *)
{
    assert(p == capabilities);
    quality = q;
    *ow = w / 2;
    *oh = h / 2;
    *minW = w / 3;
    *minH = h / 3;
    *maxW = w;
    *maxH = h;
    return ok;
}

void Preset(NVSDK_NGX_Parameter *, const char *key, unsigned value)
{
    if (!strcmp(key, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance))
        preset = value;
}

template <typename T>
auto CreateFeature(VkDevice, VkCommandBuffer, unsigned, unsigned, NVSDK_NGX_Handle **handle,
                   NVSDK_NGX_Parameter *params, T *p)
{
    assert(params && params == active && !featureParams.view);
    if (failPlatform)
        return NVSDK_NGX_Result_FAIL_PlatformError;
    ++created;
    assert(p->InFeatureCreateFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes);
    assert(p->InFeatureCreateFlags & NVSDK_NGX_DLSS_Feature_Flags_IsHDR);
    *handle = reinterpret_cast<NVSDK_NGX_Handle *>(&created);
    return ok;
}

auto Evaluate(VkCommandBuffer, NVSDK_NGX_Handle *, NVSDK_NGX_Parameter *params,
              NVSDK_NGX_VK_DLSS_Eval_Params *p)
{
    assert(params == active && !featureParams.view);
    assert(p->InReset == expectReset);
    assert(p->InJitterOffsetX == -.25f && p->InJitterOffsetY == .125f);
    assert(p->InMVScaleX == -480 && p->InMVScaleY == -270);
    assert(p->pInMotionVectors && p->pInDepth && p->Feature.pInOutput);
    return failEvaluation ? NVSDK_NGX_Result_Fail : ok;
}

auto Evaluate(VkCommandBuffer, NVSDK_NGX_Handle *, NVSDK_NGX_Parameter *params,
              NVSDK_NGX_VK_DLSSD_Eval_Params *p)
{
    assert(params == active);
    assert(p->pInWorldToViewMatrix && p->pInViewToClipMatrix == p->pInWorldToViewMatrix + 16);
    featureParams.view = p->pInWorldToViewMatrix;
    assert(p->pInDiffuseAlbedo && p->pInSpecularAlbedo && p->pInNormals && p->pInSpecularHitDistance);
    return failEvaluation ? NVSDK_NGX_Result_Fail : ok;
}
}  // namespace

// Intercept only the SDK boundary, retaining production decisions and Vulkan transitions.
#define NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements ForbiddenAfterDeviceCreation
#define NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements ForbiddenAfterDeviceCreation
#define NGX_DLSS_GET_OPTIMAL_SETTINGS Settings
#define NGX_VULKAN_CREATE_DLSS_EXT1 CreateFeature
#define NGX_VULKAN_CREATE_DLSSD_EXT1 CreateFeature
#define NGX_VULKAN_EVALUATE_DLSS_EXT Evaluate
#define NGX_VULKAN_EVALUATE_DLSSD_EXT Evaluate
#define NVSDK_NGX_Parameter_SetUI Preset
#define NVSDK_NGX_VULKAN_AllocateParameters Allocate
#define NVSDK_NGX_VULKAN_DestroyParameters Destroy
#define NVSDK_NGX_VULKAN_ReleaseFeature(handle) ((void)(handle))
#include "libANGLE/renderer/vulkan/NgeDlss.cpp"

int main()
{
    // Match EGL's null-terminated list. No driver discovery calls are valid at this stage.
    const char *device[] = {"VK_NVX_image_view_handle", "VK_KHR_push_descriptor",
                            "VK_NVX_binary_import", nullptr};
    nge::Device d{};
    d.version = VK_API_VERSION_1_2;
    d.deviceExtensions = device;
    d.deviceCount = 4;
    assert(nge::RequiredExtensions(d));
    for (auto &name : device)
    {
        if (!name)
            break;
        const char *saved = name;
        name = "VK_KHR_swapchain";
        assert(!nge::RequiredExtensions(d));
        name = saved;
    }
    d.version = VK_API_VERSION_1_1;
    assert(!nge::RequiredExtensions(d));
    d.version = VK_API_VERSION_1_2;
    d.deviceExtensions = nullptr;
    d.deviceCount = 0;
    assert(!nge::RequiredExtensions(d));

    nge::Session session{};
    session.capabilities = capabilities;
    session.rr = true;
    session.barrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
                         VkDependencyFlags, uint32_t, const VkMemoryBarrier *, uint32_t,
                         const VkBufferMemoryBarrier *, uint32_t n, const VkImageMemoryBarrier *b) {
        assert(n == 3 || n == 7);
        assert((barriers % 2 == 0 ? b->oldLayout : b->newLayout) == VK_IMAGE_LAYOUT_GENERAL);
        ++barriers;
    };
    nge::Frame f{};
    for (auto &image : f.images)
    {
        image.size = {960, 540, 1};
        image.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        image.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    f.images[3].size = {1920, 1080, 1};
    f.maxWidth = 1440;
    f.maxHeight = 810;
    f.wait = [](void *) { ++waited; };
    f.jitterX = -.25f;
    f.jitterY = .125f;
    f.motionX = -480;
    f.motionY = -270;
    auto submit = [&] { return ngeDlssV1()->record(&session, VK_NULL_HANDLE, f); };
    assert(submit() == 2 && quality == NVSDK_NGX_PerfQuality_Value_MaxPerf);
    assert(preset == NVSDK_NGX_DLSS_Hint_Render_Preset_M);
    assert(session.maxW == 1440 && session.maxH == 810);
    expectReset = false;
    f.images[0].size = {1280, 720, 1};
    assert(submit() == 2 && created == 1 && waited == 0);
    f.images[0].size = {480, 270, 1};
    assert(submit() == 0 && created == 1 && barriers == 4);
    expectReset = true;
    f.images[0].size = f.images[3].size;
    assert(submit() == 3 && quality == NVSDK_NGX_PerfQuality_Value_DLAA && waited == 1);
    float matrices[32]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
                       1, 0, 0, 0, 0, 2, 0, 0, 0, 0, -1, -1, 0, 0, -.2f, 0};
    f.matrices = matrices;
    assert(submit() == 4 && created == 3 && waited == 2);
    assert(featureParams.view != matrices && !memcmp(featureParams.view, matrices, sizeof(matrices)));
    matrices[12] = 3.f;
    assert(quality == NVSDK_NGX_PerfQuality_Value_DLAA);
    failEvaluation = true;
    assert(submit() == 0 && !session.rr);
    assert(featureParams.view[12] == 3.f);
    failEvaluation = false;
    assert(submit() == 3 && created == 4);
    failEvaluation = true;
    expectReset = false;
    assert(submit() == -1 && barriers == 14);
    // A platform error during a preset switch must not permanently disable Auto.
    failEvaluation = false;
    failPlatform = true;
    f.images[0].size = {1100, 620, 1};
    session.rr = true;
    assert(submit() == 0 && !session.rr && session.rrRetry == 180);
    assert(submit() == -2);
    failPlatform = false;
    expectReset = true;
    assert(submit() == 2);
    expectReset = false;
    for (int i = 1; i < 180; ++i)
        assert(!session.rr && submit() == 2);
    expectReset = true;
    assert(session.rr && submit() == 4);
    const int before = allocated;
    assert(submit() == 4 && allocated == before);
    // The Java frame buffer is cleared and reused when RR guides are disabled.
    memset(matrices, 0, sizeof(matrices));
    f.matrices = nullptr;
    assert(featureParams.view[0] == 1 && featureParams.view[16] == 1);
    assert(submit() == 2 && allocated == before + 1);
    expectReset = false;
    assert(submit() == 2 && allocated == before + 1);
    failAllocation = true;
    f.images[0].size = f.images[3].size;
    assert(submit() == -1 && !active && !session.feature);
    failAllocation = false;
    expectReset = true;
    assert(submit() == 3 && allocated == before + 2);
    puts("NGX dispatch checks passed");
}
