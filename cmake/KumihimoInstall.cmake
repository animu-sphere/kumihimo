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
# package configuration includes when the component is requested; an optional
# fifth argument names a generated file to install in its place.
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
    set(component_file "${PROJECT_SOURCE_DIR}/cmake/package/kumihimo-${component}.cmake")
    if(ARGC GREATER 4)
        set(component_file "${ARGV4}")
    elseif(EXISTS "${component_file}.in")
        configure_file("${component_file}.in" "${PROJECT_BINARY_DIR}/package/kumihimo-${component}.cmake" @ONLY)
        set(component_file "${PROJECT_BINARY_DIR}/package/kumihimo-${component}.cmake")
    endif()
    if(NOT component STREQUAL "core")
        install(FILES "${component_file}" DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
    endif()
endfunction()

if(IS_ABSOLUTE "${CMAKE_INSTALL_DATADIR}")
    message(FATAL_ERROR "KUMIHIMO_INSTALL needs a relative CMAKE_INSTALL_DATADIR so the package can move.")
endif()
set(KUMIHIMO_INSTALL_DATADIR "${CMAKE_INSTALL_DATADIR}/kumihimo")

kumihimo_install_component(kumihimo_core core Core "${PROJECT_SOURCE_DIR}/include")
if(TARGET kumihimo_vulkan)
    kumihimo_install_component(kumihimo_vulkan vulkan Vulkan "${PROJECT_SOURCE_DIR}/backends/vulkan/include")
    # The primitive SPIR-V a host loads into RendererConfig, the shader ABI its
    # own Slang modules include, and the host shader functions with the
    # manifest tool they run.
    install(FILES ${KUMIHIMO_VULKAN_PRIMITIVE_SHADERS} DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/shaders")
    install(FILES
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/layer_effect.slang"
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/parameters.slang"
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/primitive_common.slang"
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/procedural.slang"
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/shape.slang"
        "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}/shaped_fill.slang"
        DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/slang")
    install(FILES "${KUMIHIMO_VULKAN_CMAKE_DIR}/KumihimoShaders.cmake" "${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_parameters.cmake"
        "${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_handles.cmake"
        DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
    install(TARGETS kumihimo_shader_parameter_manifest EXPORT kumihimoVulkanTargets
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET kumihimo_fonts_builtin)
    kumihimo_install_component(kumihimo_fonts_builtin fonts_builtin FontsBuiltin
        "${PROJECT_SOURCE_DIR}/modules/fonts_builtin/include")
endif()
if(TARGET kumihimo_default_fonts)
    # The fonts are compiled into the library; their manifest and license
    # texts install beside it for the application to ship with them.
    kumihimo_install_component(kumihimo_default_fonts default_fonts DefaultFonts
        "${PROJECT_SOURCE_DIR}/modules/default_fonts/include")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/manifest.json" DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/fonts")
    foreach(license IN LISTS KUMIHIMO_DEFAULT_FONT_LICENSES)
        get_filename_component(family_dir "${license}" DIRECTORY)
        get_filename_component(license_name "${license}" NAME)
        install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/${license}"
            DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/licenses/fonts/${family_dir}" RENAME "${license_name}")
    endforeach()
    if(KUMIHIMO_INSTALL_JAPANESE_FONTS)
        # The optional Japanese pack: files an application ships as its own
        # assets and passes to register_japanese_fonts, with their license.
        foreach(file IN LISTS KUMIHIMO_JAPANESE_FONT_FILES KUMIHIMO_JAPANESE_FONT_LICENSES)
            install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/${file}"
                DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/font-packs/japanese")
        endforeach()
    endif()
endif()
if(TARGET kumihimo_agent_rpc)
    kumihimo_install_component(kumihimo_agent_rpc agent_rpc AgentRpc "${PROJECT_SOURCE_DIR}/modules/agent_rpc/include")
    if(TARGET kumihimo_mcp)
        # Like the tools' CLIs, one name in either configuration.
        install(TARGETS kumihimo_mcp EXPORT kumihimoAgentRpcTargets RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
endif()
if(TARGET kumihimo_fonts)
    if(KUMIHIMO_BUNDLE_FONT_DEPENDENCIES)
        kumihimo_install_font_bundle(kumihimo_fonts_component_file)
        kumihimo_install_component(kumihimo_fonts fonts Fonts "${PROJECT_SOURCE_DIR}/modules/fonts/include"
            "${kumihimo_fonts_component_file}")
    else()
        kumihimo_install_component(kumihimo_fonts fonts Fonts "${PROJECT_SOURCE_DIR}/modules/fonts/include")
    endif()
endif()
if(TARGET kumihimo_snapshot)
    kumihimo_install_component(kumihimo_snapshot tools Tools "${PROJECT_SOURCE_DIR}/tools/snapshot/include")
    # The CLIs join the tools export set as imported executables. They keep one
    # name: either configuration's executable serves every consumer.
    install(TARGETS kumihimo_snapshot_cli kumihimo_view EXPORT kumihimoToolsTargets
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES "${PROJECT_SOURCE_DIR}/cmake/KumihimoDocuments.cmake" DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
endif()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${KUMIHIMO_INSTALL_DATADIR}")
# Core contains tables made from the Unicode Character Database.
install(FILES "${PROJECT_SOURCE_DIR}/third_party/unicode/LICENSE.txt"
    DESTINATION "${KUMIHIMO_INSTALL_DATADIR}/licenses" RENAME unicode.txt)

# The binary SDK archive name, kumihimo-<version>-<environment>, which
# cmake/pack-sdk.cmake gives the archive and its top-level directory.
set(KUMIHIMO_PACKAGE_ENVIRONMENT "" CACHE STRING
    "Environment a binary SDK archive names, such as windows-x64-msvc; empty derives it")
set(kumihimo_environment "${KUMIHIMO_PACKAGE_ENVIRONMENT}")
if(NOT kumihimo_environment)
    string(TOLOWER "${CMAKE_SYSTEM_NAME}" kumihimo_system)
    set(kumihimo_arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
    if(NOT kumihimo_arch)
        set(kumihimo_arch "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    string(TOLOWER "${kumihimo_arch}" kumihimo_arch)
    if(kumihimo_arch MATCHES "^(amd64|x86_64)$")
        set(kumihimo_arch x64)
    endif()
    if(MSVC)
        set(kumihimo_compiler msvc)
    else()
        string(TOLOWER "${CMAKE_CXX_COMPILER_ID}" kumihimo_compiler)
    endif()
    set(kumihimo_environment "${kumihimo_system}-${kumihimo_arch}-${kumihimo_compiler}")
endif()
set(kumihimo_package_name "kumihimo-${PROJECT_VERSION}-${kumihimo_environment}")
if(KUMIHIMO_BUNDLE_FONT_DEPENDENCIES)
    # The archive that carries the fonts component and its libraries.
    string(APPEND kumihimo_package_name "-fonts")
endif()
set(KUMIHIMO_PACKAGE_NAME "${kumihimo_package_name}" CACHE INTERNAL "")

# find_package(kumihimo CONFIG): core always, optional components on request.
# A component this build did not install is reported as such, not as unknown.
include(CMakePackageConfigHelpers)
set(KUMIHIMO_PACKAGE_OPTIONAL_COMPONENTS vulkan fonts fonts_builtin default_fonts agent_rpc tools)
configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/package/kumihimoConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/kumihimoConfig.cmake" INSTALL_DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
# 0.x releases promise no compatibility between versions.
write_basic_package_version_file("${PROJECT_BINARY_DIR}/kumihimoConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY ExactVersion)
install(FILES "${PROJECT_BINARY_DIR}/kumihimoConfig.cmake" "${PROJECT_BINARY_DIR}/kumihimoConfigVersion.cmake"
    DESTINATION "${KUMIHIMO_INSTALL_CMAKEDIR}")
