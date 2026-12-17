if (${RENDER_ENGINE_WINDOWS_PLATFORM})

    set(GLEW_WINDOWS_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib/x64)

    add_library(GLEW INTERFACE)
    target_include_directories(GLEW INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(GLEW INTERFACE ${GLEW_WINDOWS_LIB_DIR}/glew32.lib)

    # glew32.dll is loaded at startup, so it has to sit next to the executable
    add_custom_target(GLEWRuntime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${GLEW_WINDOWS_LIB_DIR}/glew32.dll "$<TARGET_FILE_DIR:RenderEngineLauncher>"
        COMMENT "Copying GLEW runtime DLL")

    # dependencies of an interface library are followed transitively by every target that links it
    add_dependencies(GLEW GLEWRuntime)

endif ()
