# NGEGL loads the backend and effects from one DLL. Attach the SDK's own
# component sources after its Vulkan target has been declared.
function(ngegl_add_fsr_effects)
    target_sources(ffx_backend_vk_x64 PRIVATE
        "${FFX_COMPONENTS_PATH}/fsr3upscaler/ffx_fsr3upscaler.cpp"
        "${FFX_COMPONENTS_PATH}/opticalflow/ffx_opticalflow.cpp"
        "${FFX_COMPONENTS_PATH}/frameinterpolation/ffx_frameinterpolation.cpp"
        "${FFX_COMPONENTS_PATH}/spd/ffx_spd.cpp"
        "${FFX_SHARED_PATH}/ffx_object_management.cpp")
    set_target_properties(ffx_backend_vk_x64 PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
endfunction()

cmake_language(DEFER CALL ngegl_add_fsr_effects)
