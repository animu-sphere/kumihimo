# Install rules for an installed SDK, registered only with KUMIHIMO_INSTALL
# (ON standalone, OFF when embedded). Included after the targets it installs.
# docs/proposals/installed-sdk.md owns the remaining design.
include(GNUInstallDirs)

get_target_property(kumihimo_core_type kumihimo_core TYPE)
if(NOT kumihimo_core_type STREQUAL "STATIC_LIBRARY")
    # No public symbol carries an export annotation, so a shared core has no
    # usable import library on Windows and no ABI policy anywhere.
    message(FATAL_ERROR "KUMIHIMO_INSTALL installs a static kumihimo_core only; "
        "configure with BUILD_SHARED_LIBS=OFF or KUMIHIMO_INSTALL=OFF.")
endif()

set(KUMIHIMO_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/kumihimo")
# Installs one library as a package component: the library (Debug and Release
# installed into one prefix keep distinct files), the public headers under
# include_root/kumihimo and kumihimo<Export>Targets.cmake. An optional
# component also installs package/kumihimo-<component>.cmake, which the
# package configuration includes when the component is requested.
function(kumihimo_install_component target component export include_root)
    set_target_properties(${target} PROPERTIES DEBUG_POSTFIX d)
    install(TARGETS ${target} EXPORT kumihimo${export}Targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    # Every header under include_root/kumihimo is public; internal ones stay beside the sources.
    install(DIRECTORY "${include_root}/kumihimo" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(EXPORT kumihimo${export}Targets NAMESPACE kumihimo:: FILE kumihimo${export}Targets.cmake
        DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
    if(NOT component STREQUAL "core")
        install(FILES "${PROJECT_SOURCE_DIR}/cmake/package/kumihimo-${component}.cmake"
            DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
    endif()
endfunction()

kumihimo_install_component(kumihimo_core core Core "${PROJECT_SOURCE_DIR}/include")
if(TARGET kumihimo_vulkan)
    kumihimo_install_component(kumihimo_vulkan vulkan Vulkan "${PROJECT_SOURCE_DIR}/backends/vulkan/include")
endif()
if(TARGET kumihimo_fonts)
    kumihimo_install_component(kumihimo_fonts fonts Fonts "${PROJECT_SOURCE_DIR}/modules/fonts/include")
endif()
if(TARGET kumihimo_snapshot)
    kumihimo_install_component(kumihimo_snapshot tools Tools "${PROJECT_SOURCE_DIR}/tools/snapshot/include")
    # The CLIs join the tools export set as imported executables. They keep one
    # name: either configuration's executable serves every consumer.
    install(TARGETS kumihimo_snapshot_cli kumihimo_view EXPORT kumihimoToolsTargets
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/kumihimo")

# find_package(kumihimo CONFIG): core always, optional components on request.
# A component this build did not install is reported as such, not as unknown.
include(CMakePackageConfigHelpers)
set(KUMIHIMO_PACKAGE_OPTIONAL_COMPONENTS vulkan fonts tools)
configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/package/kumihimoConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/kumihimoConfig.cmake" INSTALL_DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
# 0.x releases promise no compatibility between versions.
write_basic_package_version_file("${PROJECT_BINARY_DIR}/kumihimoConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY ExactVersion)
install(FILES "${PROJECT_BINARY_DIR}/kumihimoConfig.cmake" "${PROJECT_BINARY_DIR}/kumihimoConfigVersion.cmake"
    DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
