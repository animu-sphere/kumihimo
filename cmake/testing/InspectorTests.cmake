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
