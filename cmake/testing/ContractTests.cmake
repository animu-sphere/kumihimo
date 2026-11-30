# The core suite: runtime/widget contracts and the snapshot bundle/CLI checks.
function(tessera_add_contract_test name source)
    add_executable(tessera_${name}_tests ${source})
    target_link_libraries(tessera_${name}_tests PRIVATE tessera::core)
    tessera_add_check(${name} tessera_${name}_tests contract core)
endfunction()

tessera_add_contract_test(authoring tests/ui/authoring_tests.cpp)
tessera_add_contract_test(stack tests/layout/stack_tests.cpp)
tessera_add_contract_test(grid tests/layout/grid_tests.cpp)
tessera_add_contract_test(absolute tests/layout/absolute_tests.cpp)
tessera_add_contract_test(flex_wrap tests/layout/flex_wrap_tests.cpp)
tessera_add_contract_test(z_index tests/layout/z_index_tests.cpp)
tessera_add_contract_test(document tests/serialization/document_tests.cpp)
target_compile_definitions(tessera_document_tests PRIVATE
    TESSERA_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/serialization/fixtures")
foreach(contract IN ITEMS reactive/reactive ui/keyed ui/bindings ui/component ui/component_mount ui/component_tree_mount ui/component_cleanup ui/component_effect ui/component_async ui/component_event ui/component_style ui/component_invocation ui/component_source ui/source_diagnostic ui/async ui/async_allocation ui/property_metadata ui/property_reflection style/style_sheet style/theme style/transition style/shader_parameters layout/layout_contract layout/layout text/text text/text_caret text/glyph_cache input/event input/text_edit input/pointer input/focus input/scroll commands/commands commands/transactions commands/gestures commands/shortcuts commands/palette render/draw_list render/paint render/external_texture render/glyph_atlas render/cpu_renderer replay/replay replay/replay_serialization replay/replay_host semantics/semantics semantics/semantic_snapshot inspection/inspection inspection/capabilities inspection/semantic_diff inspection/invariants inspection/offscreen_runner)
    get_filename_component(name ${contract} NAME)
    tessera_add_contract_test(${name} tests/${contract}_tests.cpp)
endforeach()
set_tests_properties(async_allocation PROPERTIES TIMEOUT 30)
tessera_add_contract_test(split_pane tests/input/split_pane_tests.cpp)
tessera_add_contract_test(scrollbar tests/input/scrollbar_tests.cpp)
tessera_add_contract_test(popup tests/input/popup_tests.cpp)
tessera_add_contract_test(number_drag tests/input/number_drag_tests.cpp)
tessera_add_contract_test(text_pointer tests/input/text_pointer_tests.cpp)
tessera_add_contract_test(modal tests/input/modal_tests.cpp)
tessera_add_contract_test(collection tests/input/collection_tests.cpp)
tessera_add_contract_test(collection_drag tests/input/collection_drag_tests.cpp)
tessera_add_contract_test(dock tests/ui/dock_tests.cpp)
tessera_add_contract_test(drag_drop tests/input/drag_drop_tests.cpp)
tessera_add_contract_test(drag_preview tests/input/drag_preview_tests.cpp)
tessera_add_contract_test(collection_selection tests/input/collection_selection_tests.cpp)
tessera_add_contract_test(virtual_collection tests/input/virtual_collection_tests.cpp)
tessera_add_contract_test(menu tests/input/menu_tests.cpp)
tessera_add_contract_test(menu_bar tests/input/menu_bar_tests.cpp)
tessera_add_contract_test(radio_group tests/input/radio_group_tests.cpp)
tessera_add_contract_test(tabs tests/input/tabs_tests.cpp)
tessera_add_contract_test(toolbar tests/input/toolbar_tests.cpp)
tessera_add_contract_test(combobox tests/input/combobox_tests.cpp)
tessera_add_contract_test(searchable_combobox tests/input/searchable_combobox_tests.cpp)
tessera_add_contract_test(toggle tests/input/toggle_tests.cpp)
tessera_add_contract_test(edit_input tests/input/edit_input_tests.cpp)
tessera_add_contract_test(text_editor tests/input/text_editor_tests.cpp)
tessera_add_contract_test(search_box tests/input/search_box_tests.cpp)
tessera_add_contract_test(command_palette tests/input/command_palette_tests.cpp)
tessera_add_contract_test(vector_input tests/input/vector_input_tests.cpp)
tessera_add_contract_test(color_picker tests/input/color_picker_tests.cpp)
tessera_add_contract_test(progress_bar tests/ui/progress_bar_tests.cpp)
tessera_add_contract_test(spinner tests/ui/spinner_tests.cpp)
tessera_add_contract_test(toast tests/ui/toast_tests.cpp)
tessera_add_contract_test(status_bar tests/ui/status_bar_tests.cpp)
tessera_add_contract_test(breadcrumb tests/ui/breadcrumb_tests.cpp)
if(TESSERA_BUILD_TOOLS)
    add_executable(tessera_snapshot_bundle_tests tests/tools/snapshot_bundle_tests.cpp)
    target_link_libraries(tessera_snapshot_bundle_tests PRIVATE tessera::snapshot)
    tessera_add_check(snapshot_bundle tessera_snapshot_bundle_tests contract core
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/menu.replay.json)
    # The CLI replaces its own earlier bundle, so repeated runs reuse one directory.
    tessera_add_check(snapshot_cli tessera_snapshot_cli contract core capture
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/fixtures/menu.replay.json
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle --generation all)
    # verify and diff read the captured bundle; diff of a bundle with itself must exit 0 (equal).
    tessera_add_check(snapshot_cli_verify tessera_snapshot_cli contract core verify
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle)
    tessera_add_check(snapshot_cli_diff tessera_snapshot_cli contract core diff
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-diff.json)
    set_tests_properties(snapshot_cli PROPERTIES FIXTURES_SETUP snapshot_cli_bundle)
    # semantic-diff of a generation's Semantic JSON with itself must exit 0 (equal).
    tessera_add_check(snapshot_cli_semantic_diff tessera_snapshot_cli contract core semantic-diff
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle/g0/semantics.json
        ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-bundle/g0/semantics.json
        --out ${CMAKE_CURRENT_BINARY_DIR}/snapshot-cli-semantic-diff.json)
    set_tests_properties(snapshot_cli_verify snapshot_cli_diff snapshot_cli_semantic_diff
        PROPERTIES FIXTURES_REQUIRED snapshot_cli_bundle)
endif()
