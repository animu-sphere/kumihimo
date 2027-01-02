# The inspector suite: window-free smoke cases, benchmark checks and observation exports.
kumihimo_add_check(inspector_hierarchy_benchmark kumihimo_inspector_hierarchy smoke inspector
    --benchmark all --warmup 0 --samples 2)
kumihimo_add_check(inspector_hierarchy_benchmark_profile kumihimo_inspector_hierarchy smoke inspector
    --benchmark all --warmup 0 --samples 2 --profile)

# One process per window-free smoke case. inspector_hierarchy_smoke_cases fails when this list and the
# Inspector's case table disagree, so no case can drop out of CTest unnoticed.
set(KUMIHIMO_INSPECTOR_SMOKE_CASES transition sections items-grid help notes placement toolbar menu-bar scale position
    scrub history label reorder color-drop multiple-selection search check notice notice-motion status-bar breadcrumb palette
    dock panels performance visibility shadows purpose material texture color appearance gradient-card metal-sheen analytic-fill shadow-card stacking
    inset-name outline edit-rejection composition clipboard cut workflow)
kumihimo_add_check(inspector_hierarchy_smoke_cases kumihimo_inspector_hierarchy smoke inspector
    --smoke-cases ${KUMIHIMO_INSPECTOR_SMOKE_CASES})
foreach(smoke_case IN LISTS KUMIHIMO_INSPECTOR_SMOKE_CASES)
    kumihimo_add_check(inspector_hierarchy.${smoke_case} kumihimo_inspector_hierarchy smoke inspector --smoke ${smoke_case})
    # The slowest local serial Debug case takes 31 s; the limit leaves room for slower hosted runners.
    set_tests_properties(inspector_hierarchy.${smoke_case} PROPERTIES TIMEOUT 600)
endforeach()
set_tests_properties(inspector_hierarchy.history PROPERTIES COST 31)
set_tests_properties(inspector_hierarchy.workflow PROPERTIES COST 26)
set_tests_properties(inspector_hierarchy.notes PROPERTIES COST 21)
set_tests_properties(inspector_hierarchy.menu-bar PROPERTIES COST 18)
# Integration Debug keeps the end-to-end workflow case and every case under 60 s
# in hosted Debug (run 46455027496), and all the exports below, which replay the
# menus, palette, drags and docking. These cases are extended: they run in every
# Release run, and in Debug in Nightly and the release workflow.
set(KUMIHIMO_INSPECTOR_EXTENDED_SMOKE_CASES history notes material)
list(TRANSFORM KUMIHIMO_INSPECTOR_EXTENDED_SMOKE_CASES PREPEND inspector_hierarchy.)
kumihimo_mark_extended_checks(${KUMIHIMO_INSPECTOR_EXTENDED_SMOKE_CASES})
# One process per snapshot scenario writes its bundle, capability manifest and
# semantic diff from a single run. inspector_hierarchy_snapshot_scenarios fails
# when this list and the Inspector's scenario table disagree.
set(KUMIHIMO_INSPECTOR_SCENARIOS initial edit-name ime multi-select search palette menu-bar submenu display items-grid
    material texture row-drag color-drag dock-drag docked tabbed panel-closed check-collecting check check-done notices long-names narrow
    shadows-motion notice-motion performance fonts)
kumihimo_add_check(inspector_hierarchy_snapshot_scenarios kumihimo_inspector_hierarchy smoke inspector
    --snapshot-scenarios ${KUMIHIMO_INSPECTOR_SCENARIOS})
foreach(scenario IN LISTS KUMIHIMO_INSPECTOR_SCENARIOS)
    kumihimo_add_check(inspector_hierarchy_export.${scenario} kumihimo_inspector_hierarchy smoke inspector
        --export ${scenario} ${CMAKE_CURRENT_BINARY_DIR}/inspector-exports/${scenario})
endforeach()
# --snapshot, --capabilities and --semantic-diff each run edit-name on their
# own, and together must write exactly what its shared export wrote.
set(inspector_single ${CMAKE_CURRENT_BINARY_DIR}/inspector-single/edit-name)
kumihimo_add_check(inspector_hierarchy_snapshot.edit-name kumihimo_inspector_hierarchy smoke inspector
    --snapshot edit-name ${inspector_single}/snapshot)
kumihimo_add_check(inspector_hierarchy_capabilities.edit-name kumihimo_inspector_hierarchy smoke inspector
    --capabilities edit-name ${inspector_single}/capabilities.json)
kumihimo_add_check(inspector_hierarchy_semantic_diff.edit-name kumihimo_inspector_hierarchy smoke inspector
    --semantic-diff edit-name ${inspector_single}/semantic-diff.json)
set_tests_properties(inspector_hierarchy_export.edit-name inspector_hierarchy_snapshot.edit-name
    inspector_hierarchy_capabilities.edit-name inspector_hierarchy_semantic_diff.edit-name
    PROPERTIES FIXTURES_SETUP inspector_hierarchy_edit_name_exports)
kumihimo_add_command_check(inspector_hierarchy_export_equivalence smoke inspector "${CMAKE_COMMAND}"
    -DEXPECTED=${inspector_single} -DACTUAL=${CMAKE_CURRENT_BINARY_DIR}/inspector-exports/edit-name
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/compare-directories.cmake)
set_tests_properties(inspector_hierarchy_export_equivalence
    PROPERTIES FIXTURES_REQUIRED inspector_hierarchy_edit_name_exports)
# A snapshot with layout explanations says why the fit-content Selected chip has its width.
set(inspector_explained ${CMAKE_CURRENT_BINARY_DIR}/inspector-explained/initial)
kumihimo_add_check(inspector_hierarchy_snapshot_explained kumihimo_inspector_hierarchy smoke inspector
    --snapshot initial ${inspector_explained} --explain-layout)
set_tests_properties(inspector_hierarchy_snapshot_explained PROPERTIES FIXTURES_SETUP inspector_hierarchy_explained)
if(TARGET kumihimo_snapshot_cli)
    kumihimo_add_check(inspector_hierarchy_explain kumihimo_snapshot_cli smoke inspector explain
        ${inspector_explained} selected)
    set_tests_properties(inspector_hierarchy_explain PROPERTIES FIXTURES_REQUIRED inspector_hierarchy_explained
        PASS_REGULAR_EXPRESSION "width 120: fit-content: the available 670 kept between 29 and 120")
endif()
# The same workloads with the pinned real fonts of each backend this build has.
if(KUMIHIMO_BUILD_FONTS_BUILTIN AND KUMIHIMO_BUILD_DEFAULT_FONTS)
    kumihimo_add_check(inspector_hierarchy_benchmark_fonts.builtin kumihimo_inspector_hierarchy smoke inspector
        --benchmark all --warmup 0 --samples 2 --profile --fonts builtin)
    if(KUMIHIMO_BUILD_FONTS)
        kumihimo_add_check(inspector_hierarchy_benchmark_fonts.profile kumihimo_inspector_hierarchy smoke inspector
            --benchmark all --warmup 0 --samples 2 --profile --fonts profile)
    endif()
endif()
# An agent's palette command after a scenario writes the resulting screen as a bundle.
kumihimo_add_check(inspector_hierarchy_invoke kumihimo_inspector_hierarchy smoke inspector
    --invoke edit-name edit.undo ${CMAKE_CURRENT_BINARY_DIR}/inspector-invoke/edit-name-undo)
# Real text at launch, in a Japanese composition, in a table with an inline edit and in the smallest window.
kumihimo_add_reference_font_checks(inspector_hierarchy kumihimo_inspector_hierarchy inspector initial ime items-grid narrow fonts performance)
