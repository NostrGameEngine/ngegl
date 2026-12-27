cmake_minimum_required(VERSION 3.10)
project(OpenXRBindings LANGUAGES C)

if (ANDROID)
    find_package(OpenXR REQUIRED CONFIG)
else()
    # The generated dispatch directly calls xrLocateSpaces, a core 1.1 entry point.
    find_package(OpenXR 1.1 REQUIRED CONFIG)
endif()
add_library(openxrjni SHARED
    src/com_onemillionworlds_tamarin_openxrbindings_memory_MemoryUtil.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../main/generated/native/src/com_onemillionworlds_tamarin_openxrbindings_XR10.c
)
target_include_directories(openxrjni PRIVATE
    include/openxr
    headers
)
target_link_libraries(openxrjni PRIVATE OpenXR::openxr_loader)

if (ANDROID)
    target_sources(openxrjni PRIVATE
        src/com_onemillionworlds_tamarin_openxrbindings_thickc_ThickC.c
        src/com_onemillionworlds_tamarin_openxrbindings_AngleInterop.c
    )
    target_link_libraries(openxrjni PRIVATE android log ${CMAKE_DL_LIBS})
else()
    enable_language(CXX)
    target_sources(openxrjni PRIVATE src/OpenXrVulkan.cpp)
    target_compile_features(openxrjni PRIVATE cxx_std_17)
    find_package(JNI REQUIRED)
    find_path(VULKAN_HEADERS vulkan/vulkan_core.h REQUIRED)
    # The generated dispatch uses Android logging even on desktop.
    target_include_directories(openxrjni PRIVATE ${JNI_INCLUDE_DIRS} ${VULKAN_HEADERS}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../sim/stub)
    if (UNIX)
        target_sources(openxrjni PRIVATE src/com_onemillionworlds_tamarin_openxrbindings_AngleInterop.c)
        target_link_libraries(openxrjni PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()
