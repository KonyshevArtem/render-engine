add_library(DXC INTERFACE)

if (${RENDER_ENGINE_WINDOWS_PLATFORM})

    set(DXC_WINDOWS_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib/windows/arch_x64)

    target_link_libraries(DXC INTERFACE ${DXC_WINDOWS_LIB_DIR}/dxcompiler.lib)

    # dxcompiler.dll is loaded at startup, and dxcompiler.dll loads dxil.dll to sign the DXIL it produces,
    # so both have to sit next to every executable that links DXC
    set(DXC_RUNTIME_DLLS
        ${DXC_WINDOWS_LIB_DIR}/dxcompiler.dll
        ${DXC_WINDOWS_LIB_DIR}/dxil.dll)

    add_custom_target(DXCRuntime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DXC_RUNTIME_DLLS} "$<TARGET_FILE_DIR:RenderEngineLauncher>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DXC_RUNTIME_DLLS} "$<TARGET_FILE_DIR:ShaderCompiler>"
        COMMENT "Copying DXC runtime DLLs")

    # dependencies of an interface library are followed transitively by every target that links it
    add_dependencies(DXC DXCRuntime)

elseif (${RENDER_ENGINE_APPLE_PLATFORM})

    target_link_libraries(DXC INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/lib/macos/arch_${CMAKE_HOST_SYSTEM_PROCESSOR}/libdxcompiler.dylib)
    target_include_directories(DXC INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include/stubs)
    target_compile_definitions(DXC INTERFACE __EMULATE_UUID INTERFACE COM_NO_WINDOWS_H)

endif()

target_include_directories(DXC INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include/dxc)
