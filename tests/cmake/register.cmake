# Each CTest entry configures a separate host project. Its enabled host tests
# exercise embedded defaults, avoiding recursion into Kumihimo's own checks.
# Automatic checks use add_subdirectory only; FetchContent remains a manual path.
# Nested builds run serially regardless of the CTest worker count. Integration
# runs the same driver directly, one consumer and configuration per job.
configure_file("${CMAKE_CURRENT_LIST_DIR}/consumer-settings.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/consumer-settings.cmake" @ONLY)
# Integration runs each consumers-suite host as its own job; the suite check
# fails if a -DCONSUMER value here is missing from that job's matrix. The Vulkan
# host belongs to the opt-in vulkan suite.
function(kumihimo_add_consumer_check name consumer with_vulkan suite)
    kumihimo_add_command_check(${name} import ${suite} "${CMAKE_COMMAND}"
        "-DSETTINGS=${CMAKE_CURRENT_BINARY_DIR}/consumer-settings.cmake"
        -DMODE=add_subdirectory "-DCONFIG=$<CONFIG>" -DCONSUMER=${consumer} -DWITH_VULKAN=${with_vulkan}
        -P "${CMAKE_CURRENT_LIST_DIR}/run-consumer.cmake")
    set_tests_properties(${name} PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE)
endfunction()
kumihimo_add_consumer_check(renderer_diagnostics_consumer_add_subdirectory renderer-diagnostics OFF consumers)
kumihimo_add_consumer_check(settings_starter_consumer_add_subdirectory settings-starter OFF consumers)
kumihimo_add_consumer_check(first_app_consumer_add_subdirectory first-app OFF consumers)
kumihimo_add_consumer_check(source_consumer_add_subdirectory core OFF consumers)
# Builds and installs its own core, then finds it with find_package.
kumihimo_add_consumer_check(installed_consumer installed OFF consumers)
if(KUMIHIMO_BUILD_VULKAN)
    kumihimo_add_consumer_check(source_consumer_vulkan_add_subdirectory core ON vulkan)
endif()
# The installed core: what cmake --install writes for the tested configuration.
if(KUMIHIMO_INSTALL)
    kumihimo_add_command_check(install_core contract core "${CMAKE_COMMAND}"
        "-DBUILD=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>" "-DSOURCE=${PROJECT_SOURCE_DIR}"
        "-DPREFIX=${CMAKE_CURRENT_BINARY_DIR}/install-checks/$<CONFIG>"
        "-DLIBRARY=$<TARGET_FILE_NAME:kumihimo_core>" "-DLIBDIR=${CMAKE_INSTALL_LIBDIR}"
        "-DINCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}" "-DDATADIR=${CMAKE_INSTALL_DATADIR}"
        -P "${CMAKE_CURRENT_LIST_DIR}/check-install.cmake")
    # The check installs the built library; its suite target builds it.
    add_dependencies(kumihimo_suite_core kumihimo_core)
endif()
