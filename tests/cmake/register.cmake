# Each CTest entry configures a separate host project. Its enabled host tests
# exercise embedded defaults, avoiding recursion into Tessera's own checks.
# Automatic checks use add_subdirectory only; FetchContent remains a manual path.
# Nested builds run serially regardless of the CTest worker count. Integration
# runs the same driver directly, one consumer and configuration per job.
configure_file("${CMAKE_CURRENT_LIST_DIR}/consumer-settings.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/consumer-settings.cmake" @ONLY)
function(tessera_add_consumer_check name consumer with_vulkan)
    add_test(NAME ${name}
        COMMAND "${CMAKE_COMMAND}"
            "-DSETTINGS=${CMAKE_CURRENT_BINARY_DIR}/consumer-settings.cmake"
            -DMODE=add_subdirectory "-DCONFIG=$<CONFIG>" -DCONSUMER=${consumer} -DWITH_VULKAN=${with_vulkan}
            -P "${CMAKE_CURRENT_LIST_DIR}/run-consumer.cmake")
    set_tests_properties(${name} PROPERTIES TIMEOUT 600 LABELS "import;suite_consumers" RUN_SERIAL TRUE)
endfunction()
tessera_add_consumer_check(renderer_diagnostics_consumer_add_subdirectory renderer-diagnostics OFF)
tessera_add_consumer_check(settings_starter_consumer_add_subdirectory settings-starter OFF)
tessera_add_consumer_check(first_app_consumer_add_subdirectory first-app OFF)
tessera_add_consumer_check(source_consumer_add_subdirectory core OFF)
if(TESSERA_BUILD_VULKAN)
    tessera_add_consumer_check(source_consumer_vulkan_add_subdirectory core ON)
endif()
