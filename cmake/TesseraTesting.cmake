# Every check belongs to exactly one CI suite. Each suite has its own build
# target, which builds only the executables its checks run, and a suite_<name>
# CTest label that selects them. Suites do not depend on each other.
set(TESSERA_CI_SUITES core examples inspector fixtures native)
foreach(suite IN LISTS TESSERA_CI_SUITES)
    add_custom_target(tessera_suite_${suite})
endforeach()
# The earlier cumulative targets remain as aggregates of the suite targets.
add_custom_target(tessera_pr_tests)
add_dependencies(tessera_pr_tests tessera_suite_core tessera_suite_examples tessera_suite_inspector)
add_custom_target(tessera_fixture_tests)
add_dependencies(tessera_fixture_tests tessera_pr_tests tessera_suite_fixtures)
add_custom_target(tessera_wide_tests)
add_dependencies(tessera_wide_tests tessera_fixture_tests tessera_suite_native)

# Register execution, kind label, suite label and build membership together.
# A kind belongs to one suite, except smoke, which examples and inspector share.
# Imports build their own hosts and are registered in tests/cmake/register.cmake.
function(tessera_add_check name target kind suite)
    set(allowed_contract core)
    set(allowed_smoke examples inspector)
    set(allowed_fixture fixtures)
    set(allowed_native native)
    if(NOT DEFINED allowed_${kind})
        message(FATAL_ERROR "Unknown Tessera check kind '${kind}' for ${name}")
    endif()
    if(NOT suite IN_LIST allowed_${kind})
        message(FATAL_ERROR "Tessera ${kind} check ${name} cannot belong to suite '${suite}'")
    endif()
    add_test(NAME ${name} COMMAND ${target} ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "${kind};suite_${suite}")
    add_dependencies(tessera_suite_${suite} ${target})
endfunction()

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
if(TESSERA_BUILD_EXAMPLES)
    tessera_add_check(first_app tessera_first_app smoke examples)
    tessera_add_check(settings_starter tessera_settings_starter smoke examples)
    if(WIN32 AND TESSERA_TEST_NATIVE_HOST)
        tessera_add_check(settings_starter_native tessera_settings_starter native native --native-smoke)
        tessera_add_check(inspector_hierarchy_native tessera_inspector_hierarchy native native --native-smoke)
        # Native windows share desktop focus and OS pointer capture.
        set_tests_properties(settings_starter_native inspector_hierarchy_native
            PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    endif()
    tessera_add_check(renderer_diagnostics tessera_renderer_diagnostics smoke examples)
    add_executable(tessera_renderer_diagnostics_tests tests/integrations/renderer_diagnostics_tests.cpp
        examples/renderer-diagnostics/panel.cpp examples/renderer-diagnostics/host.cpp)
    target_link_libraries(tessera_renderer_diagnostics_tests PRIVATE tessera::core)
    # Names match the scenario table in the fixture, which rejects unknown ones.
    set(TESSERA_DIAGNOSTICS_SCENARIOS telemetry numeric_direct numeric_ambient two_numeric_fields
        msaa outlines scene_lights material_view key_direction reset)
    foreach(scenario IN LISTS TESSERA_DIAGNOSTICS_SCENARIOS)
        tessera_add_check(renderer_diagnostics_contract.${scenario}
            tessera_renderer_diagnostics_tests fixture fixtures ${scenario})
    endforeach()
    tessera_add_check(hello_ui tessera_hello_ui smoke examples)
    tessera_add_check(flex_layout tessera_flex_layout smoke examples)
    tessera_add_check(viewport_toolbar tessera_viewport_toolbar smoke examples)
    tessera_add_check(external_texture_host tessera_external_texture smoke examples)
    tessera_add_check(grid_inspector tessera_grid_inspector smoke examples)
    # One process per window-free smoke case. inspector_hierarchy_smoke_cases fails when this list and the
    # Inspector's case table disagree, so no case can drop out of CTest unnoticed.
    set(TESSERA_INSPECTOR_SMOKE_CASES transition sections help notes placement toolbar menu-bar scale position
        scrub history label reorder color-drop multiple-selection search check notice status-bar breadcrumb palette
        dock visibility shadows purpose material color appearance gradient-card analytic-fill shadow-card stacking
        inset-name outline edit-rejection composition clipboard cut workflow)
    tessera_add_check(inspector_hierarchy_smoke_cases tessera_inspector_hierarchy smoke inspector
        --smoke-cases ${TESSERA_INSPECTOR_SMOKE_CASES})
    foreach(smoke_case IN LISTS TESSERA_INSPECTOR_SMOKE_CASES)
        tessera_add_check(inspector_hierarchy.${smoke_case} tessera_inspector_hierarchy smoke inspector --smoke ${smoke_case})
        # The slowest local serial Debug case takes 120 s; the limit leaves room for slower hosted runners.
        set_tests_properties(inspector_hierarchy.${smoke_case} PROPERTIES TIMEOUT 600)
    endforeach()
    set_tests_properties(inspector_hierarchy.history PROPERTIES COST 120)
    set_tests_properties(inspector_hierarchy.notes PROPERTIES COST 84)
    set_tests_properties(inspector_hierarchy.workflow PROPERTIES COST 77)
    set_tests_properties(inspector_hierarchy.menu-bar PROPERTIES COST 67)
    # Names match the Inspector's snapshot scenario table, which rejects unknown ones.
    foreach(scenario IN ITEMS initial edit-name ime search palette menu-bar submenu display material row-drag color-drag dock-drag docked tabbed check-collecting check check-done notices narrow)
        tessera_add_check(inspector_hierarchy_snapshot.${scenario} tessera_inspector_hierarchy smoke inspector
            --snapshot ${scenario} ${CMAKE_CURRENT_BINARY_DIR}/inspector-snapshots/${scenario})
        tessera_add_check(inspector_hierarchy_capabilities.${scenario} tessera_inspector_hierarchy smoke inspector
            --capabilities ${scenario} ${CMAKE_CURRENT_BINARY_DIR}/inspector-capabilities/${scenario}.json)
        tessera_add_check(inspector_hierarchy_semantic_diff.${scenario} tessera_inspector_hierarchy smoke inspector
            --semantic-diff ${scenario} ${CMAKE_CURRENT_BINARY_DIR}/inspector-semantic-diff/${scenario}.json)
    endforeach()
    # An agent's palette command after a scenario writes the resulting screen as a bundle.
    tessera_add_check(inspector_hierarchy_invoke tessera_inspector_hierarchy smoke inspector
        --invoke edit-name edit.undo ${CMAKE_CURRENT_BINARY_DIR}/inspector-invoke/edit-name-undo)
    tessera_add_check(popup_tooltip tessera_popup_tooltip smoke examples)
    tessera_add_check(modal_dialog tessera_modal_dialog smoke examples)
    tessera_add_check(tree_list tessera_tree_list smoke examples)
    tessera_add_check(virtual_list tessera_virtual_list smoke examples)
    tessera_add_check(menu_context tessera_menu_context smoke examples)
    tessera_add_check(pointer_menu tessera_pointer_menu smoke examples)
    tessera_add_check(tool_panel tessera_tool_panel smoke examples)
    tessera_add_check(editor_prototype tessera_editor_prototype smoke examples)
    tessera_add_check(settings tessera_settings fixture fixtures)
    # Rounded local Debug seconds schedule long fixtures first on fresh builds.
    set_tests_properties(settings PROPERTIES COST 70)
    set_tests_properties(renderer_diagnostics_contract.outlines PROPERTIES COST 22)
    set_tests_properties(renderer_diagnostics_contract.scene_lights PROPERTIES COST 21)
    set_tests_properties(renderer_diagnostics_contract.msaa PROPERTIES COST 19)
    set_tests_properties(renderer_diagnostics_contract.numeric_ambient renderer_diagnostics_contract.key_direction
        PROPERTIES COST 24)
    set_tests_properties(renderer_diagnostics_contract.numeric_direct renderer_diagnostics_contract.telemetry
        PROPERTIES COST 23)
    set_tests_properties(renderer_diagnostics_contract.two_numeric_fields PROPERTIES COST 21)
    set_tests_properties(renderer_diagnostics_contract.material_view PROPERTIES COST 5)
    set_tests_properties(renderer_diagnostics_contract.reset PROPERTIES COST 9)
endif()
