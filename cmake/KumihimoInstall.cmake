# Install rules for an installed SDK, registered only with KUMIHIMO_INSTALL
# (ON standalone, OFF when embedded). Included after the targets it installs.
# docs/proposals/installed-sdk.md owns the remaining design: package
# configuration and the optional components follow in later slices.
include(GNUInstallDirs)

get_target_property(kumihimo_core_type kumihimo_core TYPE)
if(NOT kumihimo_core_type STREQUAL "STATIC_LIBRARY")
    # No public symbol carries an export annotation, so a shared core has no
    # usable import library on Windows and no ABI policy anywhere.
    message(FATAL_ERROR "KUMIHIMO_INSTALL installs a static kumihimo_core only; "
        "configure with BUILD_SHARED_LIBS=OFF or KUMIHIMO_INSTALL=OFF.")
endif()

set(KUMIHIMO_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/kumihimo")
# Debug and Release installed into one prefix keep distinct library files.
set_target_properties(kumihimo_core PROPERTIES DEBUG_POSTFIX d)
install(TARGETS kumihimo_core EXPORT kumihimoCoreTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
# Every header under include/kumihimo is public; internal headers stay in src/.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/kumihimo" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT kumihimoCoreTargets NAMESPACE kumihimo:: FILE kumihimoCoreTargets.cmake
    DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/kumihimo")
