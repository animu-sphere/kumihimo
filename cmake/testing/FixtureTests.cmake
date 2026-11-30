# The fixtures suite: Renderer Diagnostics scenarios and the Settings fixture.
add_executable(kumihimo_renderer_diagnostics_tests tests/integrations/renderer_diagnostics_tests.cpp
    examples/renderer-diagnostics/panel.cpp examples/renderer-diagnostics/host.cpp)
target_link_libraries(kumihimo_renderer_diagnostics_tests PRIVATE kumihimo::core)
# Names match the scenario table in the fixture, which rejects unknown ones.
set(KUMIHIMO_DIAGNOSTICS_SCENARIOS telemetry numeric_direct numeric_ambient two_numeric_fields
    msaa outlines scene_lights material_view key_direction reset)
foreach(scenario IN LISTS KUMIHIMO_DIAGNOSTICS_SCENARIOS)
    kumihimo_add_check(renderer_diagnostics_contract.${scenario}
        kumihimo_renderer_diagnostics_tests fixture fixtures ${scenario})
endforeach()
kumihimo_add_check(settings kumihimo_settings fixture fixtures)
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
