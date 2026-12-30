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
    enable_language(CXX)
    target_compile_features(openxrjni PRIVATE cxx_std_17)
    set(renderer_src "${CMAKE_CURRENT_SOURCE_DIR}/../../../../src")
    target_include_directories(openxrjni PRIVATE "${renderer_src}" "${CMAKE_CURRENT_BINARY_DIR}")
    # Reuse the renderer kernels without linking ANGLE into the Android runtime.
    set(effects "${renderer_src}/libGLESv2/effects/ImageEffects.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${effects}")
    file(READ "${effects}" source)
    foreach(kernel reduce diffuse)
        string(FIND "${source}" [=[R"GLSL(#version 310 es]=] first)
        string(FIND "${source}" [=[)GLSL"]=] last)
        if(first LESS 0 OR last LESS first)
            message(FATAL_ERROR "Cannot locate GLES ${kernel} kernel")
        endif()
        math(EXPR end "${last}+6")
        math(EXPR length "${end}-${first}")
        string(SUBSTRING "${source}" ${first} ${length} code)
        if((kernel STREQUAL "reduce" AND NOT code MATCHES "copyDepth") OR
           (kernel STREQUAL "diffuse" AND NOT code MATCHES "outputDiffuse"))
            message(FATAL_ERROR "Unexpected ${kernel} kernel")
        endif()
        string(APPEND kernels "constexpr char ${kernel}[] = ${code};\n")
        string(SUBSTRING "${source}" ${end} -1 source)
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/QuestKernels.inc" CONTENT "${kernels}")
    target_sources(openxrjni PRIVATE
        src/QuestEffects.cpp
        src/com_onemillionworlds_tamarin_openxrbindings_thickc_ThickC.c
        src/com_onemillionworlds_tamarin_openxrbindings_AngleInterop.c
    )
    target_link_libraries(openxrjni PRIVATE android log GLESv3 EGL ${CMAKE_DL_LIBS})
else()
    enable_language(CXX)
    target_sources(openxrjni PRIVATE src/OpenXrVulkan.cpp
        src/com_onemillionworlds_tamarin_openxrbindings_AngleInterop.c)
    target_compile_features(openxrjni PRIVATE cxx_std_17)
    find_package(JNI REQUIRED)
    find_path(VULKAN_HEADERS vulkan/vulkan_core.h
        HINTS "$ENV{VULKAN_SDK}/Include" "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/vulkan-headers/src/include"
        REQUIRED)
    # The generated dispatch uses Android logging even on desktop.
    target_include_directories(openxrjni PRIVATE ${JNI_INCLUDE_DIRS} ${VULKAN_HEADERS}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../sim/stub)
    if (UNIX)
        target_link_libraries(openxrjni PRIVATE ${CMAKE_DL_LIBS})
    elseif (WIN32)
        get_target_property(loader_type OpenXR::openxr_loader TYPE)
        if (loader_type STREQUAL "SHARED_LIBRARY")
            add_custom_command(TARGET openxrjni POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:OpenXR::openxr_loader> $<TARGET_FILE_DIR:openxrjni>
                VERBATIM)
        endif()
    endif()
endif()

if (ANDROID AND NGE_QUEST_SMOKE)
    add_executable(quest-effects-smoke ../test/native/QuestEffectsSmoke.cpp)
    target_compile_features(quest-effects-smoke PRIVATE cxx_std_17)
    target_include_directories(quest-effects-smoke PRIVATE "${renderer_src}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(quest-effects-smoke PRIVATE log GLESv3 EGL)
endif()
