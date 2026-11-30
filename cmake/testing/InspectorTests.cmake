# The inspector suite: the Inspector's window-free smoke cases, snapshot,
# capabilities, semantic-diff and invoke exports.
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
# Integration Debug keeps the end-to-end workflow case and every case under 60 s
# in hosted Debug (run 46347542945), and all the exports below, which replay the
# menus, palette, drags and docking. These cases are extended: they run in every
# Release run, and in Debug in Nightly and the release workflow.
set(TESSERA_INSPECTOR_EXTENDED_SMOKE_CASES history notes menu-bar color-drop material multiple-selection palette
    scale composition purpose search scrub reorder toolbar breadcrumb cut clipboard label dock color notice position
    visibility status-bar check sections)
list(TRANSFORM TESSERA_INSPECTOR_EXTENDED_SMOKE_CASES PREPEND inspector_hierarchy.)
tessera_mark_extended_checks(${TESSERA_INSPECTOR_EXTENDED_SMOKE_CASES})
# One process per snapshot scenario writes its bundle, capability manifest and
# semantic diff from a single run. inspector_hierarchy_snapshot_scenarios fails
# when this list and the Inspector's scenario table disagree.
set(TESSERA_INSPECTOR_SCENARIOS initial edit-name ime multi-select search palette menu-bar submenu display
    material row-drag color-drag dock-drag docked tabbed check-collecting check check-done notices narrow)
tessera_add_check(inspector_hierarchy_snapshot_scenarios tessera_inspector_hierarchy smoke inspector
    --snapshot-scenarios ${TESSERA_INSPECTOR_SCENARIOS})
foreach(scenario IN LISTS TESSERA_INSPECTOR_SCENARIOS)
    tessera_add_check(inspector_hierarchy_export.${scenario} tessera_inspector_hierarchy smoke inspector
        --export ${scenario} ${CMAKE_CURRENT_BINARY_DIR}/inspector-exports/${scenario})
endforeach()
# --snapshot, --capabilities and --semantic-diff each run edit-name on their
# own, and together must write exactly what its shared export wrote.
set(inspector_single ${CMAKE_CURRENT_BINARY_DIR}/inspector-single/edit-name)
tessera_add_check(inspector_hierarchy_snapshot.edit-name tessera_inspector_hierarchy smoke inspector
    --snapshot edit-name ${inspector_single}/snapshot)
tessera_add_check(inspector_hierarchy_capabilities.edit-name tessera_inspector_hierarchy smoke inspector
    --capabilities edit-name ${inspector_single}/capabilities.json)
tessera_add_check(inspector_hierarchy_semantic_diff.edit-name tessera_inspector_hierarchy smoke inspector
    --semantic-diff edit-name ${inspector_single}/semantic-diff.json)
set_tests_properties(inspector_hierarchy_export.edit-name inspector_hierarchy_snapshot.edit-name
    inspector_hierarchy_capabilities.edit-name inspector_hierarchy_semantic_diff.edit-name
    PROPERTIES FIXTURES_SETUP inspector_hierarchy_edit_name_exports)
tessera_add_command_check(inspector_hierarchy_export_equivalence smoke inspector "${CMAKE_COMMAND}"
    -DEXPECTED=${inspector_single} -DACTUAL=${CMAKE_CURRENT_BINARY_DIR}/inspector-exports/edit-name
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/compare-directories.cmake)
set_tests_properties(inspector_hierarchy_export_equivalence
    PROPERTIES FIXTURES_REQUIRED inspector_hierarchy_edit_name_exports)
# An agent's palette command after a scenario writes the resulting screen as a bundle.
tessera_add_check(inspector_hierarchy_invoke tessera_inspector_hierarchy smoke inspector
    --invoke edit-name edit.undo ${CMAKE_CURRENT_BINARY_DIR}/inspector-invoke/edit-name-undo)
