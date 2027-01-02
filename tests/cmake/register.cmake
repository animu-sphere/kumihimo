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
# An optional fifth argument ON adds the fonts module, for the installed consumer only.
function(kumihimo_add_consumer_check name consumer with_vulkan suite)
    set(with_fonts OFF)
    if(ARGC GREATER 4)
        set(with_fonts ${ARGV4})
    endif()
    kumihimo_add_command_check(${name} import ${suite} "${CMAKE_COMMAND}"
        "-DSETTINGS=${CMAKE_CURRENT_BINARY_DIR}/consumer-settings.cmake"
        -DMODE=add_subdirectory "-DCONFIG=$<CONFIG>" -DCONSUMER=${consumer} -DWITH_VULKAN=${with_vulkan}
        -DWITH_FONTS=${with_fonts} -P "${CMAKE_CURRENT_LIST_DIR}/run-consumer.cmake")
    set_tests_properties(${name} PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE)
endfunction()
kumihimo_add_consumer_check(renderer_diagnostics_consumer_add_subdirectory renderer-diagnostics OFF consumers)
kumihimo_add_consumer_check(settings_starter_consumer_add_subdirectory settings-starter OFF consumers)
kumihimo_add_consumer_check(first_app_consumer_add_subdirectory first-app OFF consumers)
kumihimo_add_consumer_check(source_consumer_add_subdirectory core OFF consumers)
# Builds and installs its own core, then finds it with find_package; the
# optional modules' variants install and require their package components.
kumihimo_add_consumer_check(installed_consumer installed OFF consumers)
if(KUMIHIMO_BUILD_VULKAN)
    kumihimo_add_consumer_check(installed_consumer_vulkan installed ON vulkan)
endif()
if(KUMIHIMO_BUILD_FONTS)
    kumihimo_add_consumer_check(installed_consumer_fonts installed OFF fonts ON)
endif()
if(KUMIHIMO_BUILD_VULKAN AND KUMIHIMO_BUILD_FONTS)
    kumihimo_add_consumer_check(installed_consumer_vulkan_fonts installed ON vulkan ON)
endif()
if(KUMIHIMO_BUILD_VULKAN)
    kumihimo_add_consumer_check(source_consumer_vulkan_add_subdirectory core ON vulkan)
endif()
# kumihimo_add_documents in a host built with this build's generator and kumihimo_view.
if(TARGET kumihimo_view)
    kumihimo_add_command_check(view_documents contract core "${CMAKE_COMMAND}"
        "-DVIEW=$<TARGET_FILE:kumihimo_view>" "-DSOURCE=${PROJECT_SOURCE_DIR}"
        "-DBINARY=${CMAKE_CURRENT_BINARY_DIR}/documents-checks/$<CONFIG>" "-DCONFIG=$<CONFIG>"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DINSTANCE=${CMAKE_GENERATOR_INSTANCE}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        -P "${CMAKE_CURRENT_LIST_DIR}/check-documents.cmake")
    add_dependencies(kumihimo_suite_core kumihimo_view)
endif()
# The host shader functions in a host built with this build's generator; needs slangc but no device.
if(KUMIHIMO_BUILD_VULKAN)
    kumihimo_add_command_check(vulkan_shader_dependencies contract vulkan "${CMAKE_COMMAND}"
        "-DSLANGC=${KUMIHIMO_SLANGC}" "-DSOURCE=${PROJECT_SOURCE_DIR}"
        "-DBINARY=${CMAKE_CURRENT_BINARY_DIR}/shader-checks/$<CONFIG>" "-DCONFIG=$<CONFIG>"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DINSTANCE=${CMAKE_GENERATOR_INSTANCE}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        -P "${CMAKE_CURRENT_LIST_DIR}/check-shaders.cmake")
endif()
# The installed core: what cmake --install writes for the tested configuration.
if(KUMIHIMO_INSTALL)
    set(kumihimo_include_roots "${PROJECT_SOURCE_DIR}/include")
    if(KUMIHIMO_BUILD_VULKAN)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/backends/vulkan/include")
    endif()
    if(KUMIHIMO_BUILD_FONTS)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/modules/fonts/include")
    endif()
    if(KUMIHIMO_BUILD_FONTS_BUILTIN)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/modules/fonts_builtin/include")
    endif()
    if(KUMIHIMO_BUILD_DEFAULT_FONTS)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/modules/default_fonts/include")
    endif()
    if(KUMIHIMO_BUILD_AGENT_RPC)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/modules/agent_rpc/include")
    endif()
    if(KUMIHIMO_BUILD_TOOLS)
        string(APPEND kumihimo_include_roots "|${PROJECT_SOURCE_DIR}/tools/snapshot/include")
    endif()
    kumihimo_add_command_check(install_core contract core "${CMAKE_COMMAND}"
        "-DBUILD=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>" "-DSOURCE=${PROJECT_SOURCE_DIR}"
        "-DPREFIX=${CMAKE_CURRENT_BINARY_DIR}/install-checks/$<CONFIG>"
        "-DLIBRARY=$<TARGET_FILE_NAME:kumihimo_core>" "-DLIBDIR=${CMAKE_INSTALL_LIBDIR}"
        "-DINCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}" "-DDATADIR=${CMAKE_INSTALL_DATADIR}"
        "-DINCLUDE_ROOTS=${kumihimo_include_roots}" "-DVULKAN=${KUMIHIMO_BUILD_VULKAN}"
        -P "${CMAKE_CURRENT_LIST_DIR}/check-install.cmake")
    # The check installs every built library; its suite target builds them.
    add_dependencies(kumihimo_suite_core kumihimo_core)
    foreach(module IN ITEMS kumihimo_vulkan kumihimo_shader_parameter_manifest kumihimo_fonts kumihimo_fonts_builtin kumihimo_default_fonts kumihimo_agent_rpc kumihimo_mcp kumihimo_snapshot kumihimo_snapshot_cli kumihimo_view)
        if(TARGET ${module})
            add_dependencies(kumihimo_suite_core ${module})
        endif()
    endforeach()
    # A host of that install that carries its checked views in the executable.
    if(TARGET kumihimo_view)
        kumihimo_add_command_check(embedded_views contract core "${CMAKE_COMMAND}"
            "-DBUILD=${CMAKE_BINARY_DIR}" "-DSOURCE=${PROJECT_SOURCE_DIR}"
            "-DBINARY=${CMAKE_CURRENT_BINARY_DIR}/embedded-checks/$<CONFIG>" "-DCONFIG=$<CONFIG>"
            "-DGENERATOR=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
            "-DINSTANCE=${CMAKE_GENERATOR_INSTANCE}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCOMPILER=${CMAKE_CXX_COMPILER}" -P "${CMAKE_CURRENT_LIST_DIR}/check-embedded-views.cmake")
    endif()
endif()
