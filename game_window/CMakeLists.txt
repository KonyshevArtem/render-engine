add_library(
        GameWindow
        STATIC
        engine_view.cpp
        engine_view.h
        top_menu_bar.cpp
        top_menu_bar.h
        pix_capture_popup.cpp
        pix_capture_popup.h
        windows/base_window.cpp
        windows/base_window.h
        windows/game_window.cpp
        windows/game_window.h
        windows/debug_console_window.cpp
        windows/debug_console_window.h
        windows/windows_id_pool.cpp
        windows/windows_id_pool.h
        windows/scene_hierarchy_window.cpp
        windows/scene_hierarchy_window.h
        windows/inspector_window.cpp
        windows/inspector_window.h
        window_manager.cpp
        window_manager.h
        windows/graphics_settings_window.cpp
        windows/graphics_settings_window.h
        windows/profiler_window.cpp
        windows/profiler_window.h
        windows/texture_viewer_window.h
        windows/texture_viewer_window.cpp
)

target_include_directories(GameWindow PUBLIC .)
target_link_libraries(GameWindow Core)

if (${ENABLE_IMGUI})
    target_link_libraries(GameWindow ImGui)
    target_compile_definitions(GameWindow PRIVATE ENABLE_IMGUI)
endif()