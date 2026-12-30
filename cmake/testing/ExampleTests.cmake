# The examples suite: smokes of every example application except the Inspector.
kumihimo_add_check(first_app kumihimo_first_app smoke examples)
kumihimo_add_check(settings_starter kumihimo_settings_starter smoke examples)
if(TARGET kumihimo_agent_rpc)
    # A client in another process: starts the Settings starter and operates its form over standard input and output.
    add_executable(kumihimo_agent_stdio_client tests/agent/stdio_client.cpp)
    target_link_libraries(kumihimo_agent_stdio_client PRIVATE kumihimo::core)
    add_dependencies(kumihimo_agent_stdio_client kumihimo_settings_starter)
    kumihimo_add_check(settings_starter_agent kumihimo_agent_stdio_client smoke examples
        $<TARGET_FILE:kumihimo_settings_starter> $<$<TARGET_EXISTS:kumihimo_mcp>:$<TARGET_FILE:kumihimo_mcp>>)
    if(TARGET kumihimo_mcp)
        add_dependencies(kumihimo_agent_stdio_client kumihimo_mcp)
    endif()
    set_tests_properties(settings_starter_agent PROPERTIES TIMEOUT 60)
endif()
kumihimo_add_check(renderer_diagnostics kumihimo_renderer_diagnostics smoke examples)
kumihimo_add_check(external_texture_host kumihimo_external_texture smoke examples)
kumihimo_add_check(tool_panel kumihimo_tool_panel smoke examples)
kumihimo_add_check(editor_prototype kumihimo_editor_prototype smoke examples)
# The game UI: its scripted gamepad session, then one verified bundle per snapshot scenario.
kumihimo_add_check(game_ui kumihimo_game_ui smoke examples)
# Every workload with its own checks, then two runs of one that must report the same work and allocations.
kumihimo_add_check(game_ui_benchmark kumihimo_game_ui smoke examples --benchmark all --warmup 0 --samples 2 --profile)
foreach(run IN ITEMS 1 2)
    kumihimo_add_check(game_ui_benchmark_run.${run} kumihimo_game_ui smoke examples
        --benchmark hud-active --warmup 1 --samples 2 --out ${CMAKE_CURRENT_BINARY_DIR}/game-ui-benchmark-${run}.json)
    set_tests_properties(game_ui_benchmark_run.${run} PROPERTIES FIXTURES_SETUP game_ui_benchmark_runs)
endforeach()
kumihimo_add_check(game_ui_benchmark_compare kumihimo_game_ui smoke examples --benchmark --compare
    ${CMAKE_CURRENT_BINARY_DIR}/game-ui-benchmark-1.json ${CMAKE_CURRENT_BINARY_DIR}/game-ui-benchmark-2.json)
set_tests_properties(game_ui_benchmark_compare PROPERTIES FIXTURES_REQUIRED game_ui_benchmark_runs)
foreach(scenario IN ITEMS title settings hud pause pack confirm)
    set(game_ui_bundle ${CMAKE_CURRENT_BINARY_DIR}/game-ui/${scenario})
    kumihimo_add_check(game_ui_snapshot.${scenario} kumihimo_game_ui smoke examples
        --snapshot ${scenario} ${game_ui_bundle})
    set_tests_properties(game_ui_snapshot.${scenario} PROPERTIES FIXTURES_SETUP game_ui_${scenario})
    if(TARGET kumihimo_snapshot_cli)
        kumihimo_add_check(game_ui_verify.${scenario} kumihimo_snapshot_cli smoke examples verify ${game_ui_bundle})
        set_tests_properties(game_ui_verify.${scenario} PROPERTIES FIXTURES_REQUIRED game_ui_${scenario})
    endif()
endforeach()
# The UI Kit: its inventory against the view schema, then one bundle per snapshot scenario, each verified.
# ui_kit_snapshot_scenarios fails when this list and the UI Kit's scenario table disagree.
kumihimo_add_check(ui_kit kumihimo_ui_kit smoke examples)
set(KUMIHIMO_UI_KIT_SCENARIOS baseline dark brand brand-dark states rows overlays choices modal dialog panel palette
    app-narrow app-medium app-wide edges edges-dark)
kumihimo_add_check(ui_kit_snapshot_scenarios kumihimo_ui_kit smoke examples
    --snapshot-scenarios ${KUMIHIMO_UI_KIT_SCENARIOS})
foreach(scenario IN LISTS KUMIHIMO_UI_KIT_SCENARIOS)
    set(ui_kit_bundle ${CMAKE_CURRENT_BINARY_DIR}/ui-kit/${scenario})
    kumihimo_add_check(ui_kit_snapshot.${scenario} kumihimo_ui_kit smoke examples
        --snapshot ${scenario} ${ui_kit_bundle})
    set_tests_properties(ui_kit_snapshot.${scenario} PROPERTIES FIXTURES_SETUP ui_kit_${scenario})
    if(TARGET kumihimo_snapshot_cli)
        kumihimo_add_check(ui_kit_verify.${scenario} kumihimo_snapshot_cli smoke examples verify ${ui_kit_bundle})
        set_tests_properties(ui_kit_verify.${scenario} PROPERTIES FIXTURES_REQUIRED ui_kit_${scenario})
    endif()
endforeach()
# Real text at one scale, in choice lists, in a narrow window and at five scales.
kumihimo_add_reference_font_checks(ui_kit kumihimo_ui_kit examples baseline choices app-narrow edges)
