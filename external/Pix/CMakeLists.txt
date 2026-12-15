add_library(Pix STATIC dummy.cpp)

target_include_directories(Pix INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(Pix INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/lib/x64/WinPixEventRuntime.lib)
# pix3.h only emits markers in debug/profile builds unless USE_PIX is defined
target_compile_definitions(Pix INTERFACE USE_PIX)

add_custom_command(TARGET Pix POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lib/x64/WinPixEventRuntime.dll"
        "$<TARGET_FILE_DIR:RenderEngineLauncher>")
