# The core suite: runtime/widget contracts and the snapshot bundle/CLI checks.
function(kumihimo_add_contract_test name source)
    add_executable(kumihimo_${name}_tests ${source})
    target_link_libraries(kumihimo_${name}_tests PRIVATE kumihimo::core)
    kumihimo_add_check(${name} kumihimo_${name}_tests contract core)
endfunction()

kumihimo_add_contract_test(authoring tests/ui/authoring_tests.cpp)
kumihimo_add_contract_test(stack tests/layout/stack_tests.cpp)
kumihimo_add_contract_test(grid tests/layout/grid_tests.cpp)
kumihimo_add_contract_test(table tests/ui/table_tests.cpp)
kumihimo_add_contract_test(tree_table tests/ui/tree_table_tests.cpp)
kumihimo_add_contract_test(absolute tests/layout/absolute_tests.cpp)
kumihimo_add_contract_test(flex_wrap tests/layout/flex_wrap_tests.cpp)
kumihimo_add_contract_test(align_self tests/layout/align_self_tests.cpp)
kumihimo_add_contract_test(baseline tests/layout/baseline_tests.cpp)
kumihimo_add_contract_test(percent tests/layout/percent_tests.cpp)
kumihimo_add_contract_test(aspect_ratio tests/layout/aspect_ratio_tests.cpp)
kumihimo_add_contract_test(grid_cell tests/layout/grid_cell_tests.cpp)
kumihimo_add_contract_test(z_index tests/layout/z_index_tests.cpp)
kumihimo_add_contract_test(sticky tests/layout/sticky_tests.cpp)
kumihimo_add_contract_test(intrinsic tests/layout/intrinsic_tests.cpp)
kumihimo_add_contract_test(explain tests/layout/explain_tests.cpp)
kumihimo_add_contract_test(width_layout tests/layout/width_layout_tests.cpp)
kumihimo_add_contract_test(incremental_layout tests/layout/incremental_layout_tests.cpp)
kumihimo_add_contract_test(incremental_lowering tests/ui/incremental_lowering_tests.cpp)
kumihimo_add_contract_test(layout_transition tests/layout/layout_transition_tests.cpp)
kumihimo_add_contract_test(scroll_transition tests/layout/scroll_transition_tests.cpp)
kumihimo_add_contract_test(box_transform tests/layout/box_transform_tests.cpp)
kumihimo_add_contract_test(document tests/serialization/document_tests.cpp)
target_compile_definitions(kumihimo_document_tests PRIVATE
    KUMIHIMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/serialization/fixtures")
foreach(contract IN ITEMS agent/session agent/request_queue reactive/reactive ui/keyed ui/bindings ui/component ui/component_mount ui/component_tree_mount ui/component_cleanup ui/component_effect ui/component_async ui/component_event ui/component_style ui/component_invocation ui/component_source ui/source_diagnostic ui/document_reload ui/async ui/async_allocation ui/property_metadata ui/property_reflection ui/shader_parameter_editor ui/runtime ui/scope ui/view_source ui/widget_look ui/composed_containers style/style_sheet style/theme style/font_roles style/widget_tokens style/transition style/shader_parameters style/shader_set layout/layout_contract layout/layout text/text text/text_caret text/text_overflow text/text_boundary text/glyph_cache input/event input/text_edit input/pointer input/focus input/scroll commands/commands commands/transactions commands/gestures commands/shortcuts commands/palette render/draw_list render/paint render/external_texture render/glyph_atlas render/cpu_renderer render/vector_path replay/replay replay/replay_serialization replay/replay_host semantics/semantics semantics/semantic_snapshot inspection/inspection inspection/capabilities inspection/semantic_diff inspection/invariants inspection/offscreen_runner inspection/profiling inspection/text_fonts)
    get_filename_component(name ${contract} NAME)
    kumihimo_add_contract_test(${name} tests/${contract}_tests.cpp)
endforeach()
set_tests_properties(async_allocation PROPERTIES TIMEOUT 30)
target_compile_definitions(kumihimo_text_boundary_tests PRIVATE
    KUMIHIMO_UNICODE_DIR="${PROJECT_SOURCE_DIR}/third_party/unicode")
# One program whose groups are checks of their own, so that CTest runs them side by side: in Debug they take minutes.
add_executable(kumihimo_runtime_collection_tests tests/ui/runtime_collection_tests.cpp)
target_link_libraries(kumihimo_runtime_collection_tests PRIVATE kumihimo::core)
foreach(group IN ITEMS rows tables table-columns column-resizing selectable-columns grid-columns tree-columns)
    kumihimo_add_check(runtime_collection_${group} kumihimo_runtime_collection_tests contract core ${group})
endforeach()
# The header a shader set's build writes, from a fixture set so that it needs no shader compiler.
set(handle_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/tests/style/fixtures/shader_handles")
set(handle_script "${CMAKE_CURRENT_SOURCE_DIR}/backends/vulkan/cmake/shader_handles.cmake")
set(handle_header "${CMAKE_CURRENT_BINARY_DIR}/shader-handles/handles.hpp")
file(GLOB handle_inputs CONFIGURE_DEPENDS "${handle_fixtures}/*.json")
add_custom_command(OUTPUT "${handle_header}.stamp" BYPRODUCTS "${handle_header}"
    COMMAND ${CMAKE_COMMAND} "-DSET=${handle_fixtures}/handles.json" "-DNAMESPACE=test_app::shaders"
        "-DHEADER=${handle_header}" "-DSTAMP=${handle_header}.stamp" -P "${handle_script}"
    DEPENDS ${handle_inputs} "${handle_script}" VERBATIM)
add_custom_target(kumihimo_test_shader_handles DEPENDS "${handle_header}.stamp")
kumihimo_add_contract_test(shader_handle tests/style/shader_handle_tests.cpp)
add_dependencies(kumihimo_shader_handle_tests kumihimo_test_shader_handles)
target_include_directories(kumihimo_shader_handle_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shader-handles")
target_compile_definitions(kumihimo_shader_handle_tests PRIVATE KUMIHIMO_FIXTURE_DIR="${handle_fixtures}")
# The runtime facade and view source contracts exceed the default COFF section count in MSVC Debug builds.
if(MSVC)
    target_compile_options(kumihimo_runtime_tests PRIVATE /bigobj)
    target_compile_options(kumihimo_runtime_collection_tests PRIVATE /bigobj)
    target_compile_options(kumihimo_view_source_tests PRIVATE /bigobj)
endif()
target_compile_definitions(kumihimo_view_source_tests PRIVATE
    KUMIHIMO_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
kumihimo_add_contract_test(split_pane tests/input/split_pane_tests.cpp)
kumihimo_add_contract_test(scrollbar tests/input/scrollbar_tests.cpp)
kumihimo_add_contract_test(popup tests/input/popup_tests.cpp)
kumihimo_add_contract_test(portal tests/input/portal_tests.cpp)
kumihimo_add_contract_test(number_drag tests/input/number_drag_tests.cpp)
kumihimo_add_contract_test(text_pointer tests/input/text_pointer_tests.cpp)
kumihimo_add_contract_test(caret_blink tests/input/caret_blink_tests.cpp)
kumihimo_add_contract_test(text_history tests/input/text_history_tests.cpp)
kumihimo_add_contract_test(modal tests/input/modal_tests.cpp)
kumihimo_add_contract_test(collection tests/input/collection_tests.cpp)
kumihimo_add_contract_test(collection_drag tests/input/collection_drag_tests.cpp)
kumihimo_add_contract_test(dock tests/ui/dock_tests.cpp)
kumihimo_add_contract_test(drag_drop tests/input/drag_drop_tests.cpp)
kumihimo_add_contract_test(drag_preview tests/input/drag_preview_tests.cpp)
kumihimo_add_contract_test(collection_selection tests/input/collection_selection_tests.cpp)
kumihimo_add_contract_test(virtual_collection tests/input/virtual_collection_tests.cpp)
kumihimo_add_contract_test(shared_rows tests/ui/shared_rows_tests.cpp)
kumihimo_add_contract_test(menu tests/input/menu_tests.cpp)
kumihimo_add_contract_test(menu_bar tests/input/menu_bar_tests.cpp)
kumihimo_add_contract_test(radio_group tests/input/radio_group_tests.cpp)
kumihimo_add_contract_test(tabs tests/input/tabs_tests.cpp)
kumihimo_add_contract_test(toolbar tests/input/toolbar_tests.cpp)
kumihimo_add_contract_test(combobox tests/input/combobox_tests.cpp)
kumihimo_add_contract_test(searchable_combobox tests/input/searchable_combobox_tests.cpp)
kumihimo_add_contract_test(toggle tests/input/toggle_tests.cpp)
kumihimo_add_contract_test(edit_input tests/input/edit_input_tests.cpp)
kumihimo_add_contract_test(text_editor tests/input/text_editor_tests.cpp)
kumihimo_add_contract_test(search_box tests/input/search_box_tests.cpp)
kumihimo_add_contract_test(file_path_input tests/input/file_path_input_tests.cpp)
kumihimo_add_contract_test(command_palette tests/input/command_palette_tests.cpp)
kumihimo_add_contract_test(vector_input tests/input/vector_input_tests.cpp)
kumihimo_add_contract_test(color_picker tests/input/color_picker_tests.cpp)
kumihimo_add_contract_test(progress_bar tests/ui/progress_bar_tests.cpp)
kumihimo_add_contract_test(spinner tests/ui/spinner_tests.cpp)
kumihimo_add_contract_test(line_plot tests/ui/line_plot_tests.cpp)
kumihimo_add_contract_test(performance_panel tests/ui/performance_panel_tests.cpp)
kumihimo_add_contract_test(toast tests/ui/toast_tests.cpp)
kumihimo_add_contract_test(floating_panel tests/ui/floating_panel_tests.cpp)
kumihimo_add_contract_test(status_bar tests/ui/status_bar_tests.cpp)
kumihimo_add_contract_test(breadcrumb tests/ui/breadcrumb_tests.cpp)
kumihimo_add_contract_test(rich_text tests/ui/rich_text_tests.cpp)
if(KUMIHIMO_BUILD_TOOLS)
    add_executable(kumihimo_benchmark_tests tests/tools/benchmark_tests.cpp)
    target_link_libraries(kumihimo_benchmark_tests PRIVATE kumihimo_benchmark)
    kumihimo_add_check(benchmark kumihimo_benchmark_tests contract core ${CMAKE_CURRENT_BINARY_DIR})
    add_executable(kumihimo_snapshot_bundle_tests tests/tools/snapshot_bundle_tests.cpp)
    target_link_libraries(kumihimo_snapshot_bundle_tests PRIVATE kumihimo::snapshot)
    kumihimo_add_check(snapshot_bundle kumihimo_snapshot_bundle_tests contract core
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/menu.replay.json)
    # The CLI replaces its own earlier bundle, so repeated runs reuse one directory.
    kumihimo_add_check(snapshot_cli kumihimo_snapshot_cli contract core capture
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/menu.replay.json
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle --generation all)
    # verify and diff read the captured bundle; diff of a bundle with itself must exit 0 (equal).
    kumihimo_add_check(snapshot_cli_verify kumihimo_snapshot_cli contract core verify
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle)
    kumihimo_add_check(snapshot_cli_diff kumihimo_snapshot_cli contract core diff
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-diff.json)
    set_tests_properties(snapshot_cli PROPERTIES FIXTURES_SETUP snapshot_cli_bundle)
    # semantic-diff of a generation's Semantic JSON with itself must exit 0 (equal).
    kumihimo_add_check(snapshot_cli_semantic_diff kumihimo_snapshot_cli contract core semantic-diff
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle/g0/semantics.json
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle/g0/semantics.json
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-semantic-diff.json)
    set_tests_properties(snapshot_cli_verify snapshot_cli_diff snapshot_cli_semantic_diff
        PROPERTIES FIXTURES_REQUIRED snapshot_cli_bundle)
    # A capture with layout explanations, then why one menu item has its size.
    kumihimo_add_check(snapshot_cli_explain_capture kumihimo_snapshot_cli contract core capture
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/menu.replay.json
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-explained --core-only --explain-layout)
    kumihimo_add_check(snapshot_cli_explain kumihimo_snapshot_cli contract core explain
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-explained quit)
    set_tests_properties(snapshot_cli_explain_capture PROPERTIES FIXTURES_SETUP snapshot_cli_explained)
    set_tests_properties(snapshot_cli_explain PROPERTIES FIXTURES_REQUIRED snapshot_cli_explained
        PASS_REGULAR_EXPRESSION "width 134.3: stretched by its parent from 96")
    # Every .kumihimo source in the repository is formatted.
    kumihimo_add_check(view_format kumihimo_view contract core format --check
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.style.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/themes.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/game-ui.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/hud.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/game-ui.style.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/first-app/first-app.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/settings-starter/settings.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/settings-starter/field.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/settings-starter/stacked/field.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vulkan-menu/menu.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/documents/views/main.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/documents/views/part.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/installed-consumer/views/consumer.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/installed-consumer/views/caption.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/anchor-view.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/broken-view.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shader-view.kumihimo)
    # Every repository view passes kumihimo_view check, a mistake is reported at its file, line and column, and
    # the widget schema prints.
    kumihimo_add_check(view_check kumihimo_view contract core check
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/app-screen.style.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui-kit/themes.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/game-ui.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/hud.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/game-ui/ui/game-ui.style.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/first-app/first-app.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/settings-starter/settings.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vulkan-menu/menu.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/documents/views/main.kumihimo
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/installed-consumer/views/consumer.kumihimo)
    kumihimo_add_check(view_check_location kumihimo_view contract core check
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/broken-view.kumihimo)
    set_tests_properties(view_check_location PROPERTIES
        PASS_REGULAR_EXPRESSION "broken-view.kumihimo:8:58: view_name: Declare 'of'")
    kumihimo_add_check(view_check_element_name kumihimo_view contract core check
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/anchor-view.kumihimo)
    set_tests_properties(view_check_element_name PROPERTIES PASS_REGULAR_EXPRESSION
        "anchor-view.kumihimo:11:21: warning: element_name: `anchor` takes the bare name 'cell'")
    # A style module is checked by itself.
    kumihimo_add_check(view_check_styles kumihimo_view contract core check
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/broken.style.kumihimo)
    set_tests_properties(view_check_styles PROPERTIES
        PASS_REGULAR_EXPRESSION "broken.style.kumihimo:4:17: view_name: No token named 'acent'")
    # Given its manifest, a shader instance is checked against the declaration, and a fill without a fallback is a
    # warning that alone passes the check.
    kumihimo_add_check(view_check_shader kumihimo_view contract core check
        --shader shaders/aurora.slang=${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shaders/aurora.parameters.json
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shader-view.kumihimo)
    set_tests_properties(view_check_shader PROPERTIES
        PASS_REGULAR_EXPRESSION "shader-view.kumihimo:9:48: view_property: 'Aurora' declares no parameter 'glow'")
    kumihimo_add_check(view_check_shader_fallback kumihimo_view contract core check
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shader-view.kumihimo)
    set_tests_properties(view_check_shader_fallback PROPERTIES
        PASS_REGULAR_EXPRESSION "shader-view.kumihimo:9:21: warning: shader_fallback")
    set(view_fixture_shaders ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shaders)
    kumihimo_add_check(view_check_shaped_fill kumihimo_view contract core check
        --shader shaders/aurora.slang=${view_fixture_shaders}/aurora.parameters.json
        --shader shaders/blob.slang=${view_fixture_shaders}/blob.parameters.json
        --shaped-fill shaders/blob.slang+shaders/aurora.slang=${view_fixture_shaders}/blob-aurora.shape.parameters.json,${view_fixture_shaders}/blob-aurora.fill.parameters.json
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/shaped-view.kumihimo)
    set_tests_properties(view_check_shaped_fill PROPERTIES PASS_REGULAR_EXPRESSION
        "shaped-view.kumihimo:12:30: view_property: 'Aurora' in its shaped fill with 'Blob' declares no parameter 'intensity'")
    kumihimo_add_check(view_schema kumihimo_view contract core schema)
    set_tests_properties(view_schema PROPERTIES PASS_REGULAR_EXPRESSION "\"kind\": \"LinePlot\"")
endif()
