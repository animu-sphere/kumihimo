add_executable(kumihimo_first_app examples/first-app/main.cpp)
target_link_libraries(kumihimo_first_app PRIVATE kumihimo::core)
target_compile_definitions(kumihimo_first_app PRIVATE
    FIRST_APP_VIEW="${CMAKE_CURRENT_SOURCE_DIR}/examples/first-app/first-app.kumihimo")
add_executable(kumihimo_settings_starter examples/settings-starter/main.cpp)
target_link_libraries(kumihimo_settings_starter PRIVATE kumihimo::core)
target_compile_definitions(kumihimo_settings_starter PRIVATE
    SETTINGS_STARTER_VIEW="${CMAKE_CURRENT_SOURCE_DIR}/examples/settings-starter/settings.kumihimo")
if(KUMIHIMO_BUILD_AGENT_RPC)
    target_link_libraries(kumihimo_settings_starter PRIVATE kumihimo::agent_rpc)
    target_compile_definitions(kumihimo_settings_starter PRIVATE SETTINGS_STARTER_AGENT_RPC)
endif()
if(WIN32)
    target_link_libraries(kumihimo_settings_starter PRIVATE user32 gdi32 imm32)
endif()
add_executable(kumihimo_renderer_diagnostics examples/renderer-diagnostics/main.cpp
    examples/renderer-diagnostics/panel.cpp examples/renderer-diagnostics/host.cpp)
target_link_libraries(kumihimo_renderer_diagnostics PRIVATE kumihimo::core)
add_executable(kumihimo_external_texture examples/external-texture/main.cpp)
target_link_libraries(kumihimo_external_texture PRIVATE kumihimo::core)
add_executable(kumihimo_inspector_hierarchy
    examples/inspector-hierarchy/main.cpp examples/inspector-hierarchy/benchmark.cpp)
target_link_libraries(kumihimo_inspector_hierarchy PRIVATE kumihimo::core kumihimo::snapshot)
target_compile_definitions(kumihimo_inspector_hierarchy PRIVATE
    KUMIHIMO_BENCHMARK_CONFIG="$<CONFIG>"
    KUMIHIMO_BENCHMARK_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
    KUMIHIMO_BENCHMARK_SYSTEM="${CMAKE_SYSTEM_NAME}")
# The single-file reference application exceeds the default COFF section count in MSVC Debug builds.
if(MSVC)
    target_compile_options(kumihimo_inspector_hierarchy PRIVATE /bigobj)
endif()
if(WIN32)
    target_link_libraries(kumihimo_inspector_hierarchy PRIVATE user32 gdi32 imm32 ole32 shell32)
endif()
add_executable(kumihimo_tool_panel examples/tool-panel/main.cpp)
target_link_libraries(kumihimo_tool_panel PRIVATE kumihimo::core)
add_executable(kumihimo_editor_prototype examples/editor-prototype/main.cpp)
target_link_libraries(kumihimo_editor_prototype PRIVATE kumihimo::core)
target_compile_definitions(kumihimo_editor_prototype PRIVATE
    KUMIHIMO_EDITOR_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/examples/editor-prototype/preview.json")
add_executable(kumihimo_settings examples/settings/main.cpp)
target_link_libraries(kumihimo_settings PRIVATE kumihimo::core)
add_executable(kumihimo_ui_kit examples/ui-kit/main.cpp)
target_link_libraries(kumihimo_ui_kit PRIVATE kumihimo::core kumihimo::snapshot)
target_compile_definitions(kumihimo_ui_kit PRIVATE
    UI_KIT_VIEW="${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/ui-kit.kumihimo"
    UI_KIT_APP_VIEW="${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.kumihimo"
    UI_KIT_APP_STYLES="${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.style.kumihimo"
    UI_KIT_THEMES="${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/themes.kumihimo")
if(WIN32)
    target_link_libraries(kumihimo_ui_kit PRIVATE user32 gdi32 imm32)
endif()
add_executable(kumihimo_game_ui examples/game-ui/main.cpp)
target_link_libraries(kumihimo_game_ui PRIVATE kumihimo::core kumihimo::snapshot)
target_compile_definitions(kumihimo_game_ui PRIVATE
    GAME_UI_VIEW="${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/game-ui.kumihimo"
    GAME_UI_HUD="${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/hud.kumihimo"
    GAME_UI_STYLES="${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/game-ui.style.kumihimo")
if(WIN32)
    target_link_libraries(kumihimo_game_ui PRIVATE user32 gdi32 imm32)
endif()
