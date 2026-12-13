# The default fonts, compiled into the library as data. third_party/fonts/manifest.json
# lists each file with its size, SHA-256 and license; the build fails when a
# file differs from its entry. No library discovery and no download.
set(kumihimo_fonts_dir "${PROJECT_SOURCE_DIR}/third_party/fonts")
set(kumihimo_fonts_manifest "${kumihimo_fonts_dir}/manifest.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kumihimo_fonts_manifest}")
file(READ "${kumihimo_fonts_manifest}" kumihimo_manifest)
string(JSON kumihimo_format GET "${kumihimo_manifest}" format)
string(JSON kumihimo_version GET "${kumihimo_manifest}" version)
if(NOT kumihimo_format STREQUAL "kumihimo-font-manifest" OR NOT kumihimo_version EQUAL 1)
    message(FATAL_ERROR "${kumihimo_fonts_manifest} is not a version 1 kumihimo-font-manifest.")
endif()
string(JSON kumihimo_count LENGTH "${kumihimo_manifest}" fonts)
math(EXPR kumihimo_last "${kumihimo_count} - 1")

set(kumihimo_generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(kumihimo_embed "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake")
set(kumihimo_sources "")
set(kumihimo_licenses "")
set(KUMIHIMO_DEFAULT_FONT_COUNT ${kumihimo_count})
set(KUMIHIMO_DEFAULT_FONT_DECLARATIONS "")
set(KUMIHIMO_DEFAULT_FONT_RECORDS "")
# Embeds one file as the array detail::<symbol> and detail::<symbol>_size.
function(kumihimo_embed_font_file file symbol)
    add_custom_command(OUTPUT "${kumihimo_generated}/${symbol}.cpp"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=${kumihimo_fonts_dir}/${file}"
            "-DOUTPUT=${kumihimo_generated}/${symbol}.cpp" "-DSYMBOL=${symbol}" ${ARGN} -P "${kumihimo_embed}"
        DEPENDS "${kumihimo_fonts_dir}/${file}" "${kumihimo_embed}" "${kumihimo_fonts_manifest}"
        COMMENT "Embedding third_party/fonts/${file}" VERBATIM)
endfunction()
foreach(index RANGE ${kumihimo_last})
    foreach(field IN ITEMS id family weight version file bytes sha256 license license_file)
        string(JSON kumihimo_${field} GET "${kumihimo_manifest}" fonts ${index} ${field})
    endforeach()
    kumihimo_embed_font_file("${kumihimo_file}" "${kumihimo_id}" "-DBYTES=${kumihimo_bytes}"
        "-DSHA256=${kumihimo_sha256}")
    list(APPEND kumihimo_sources "${kumihimo_generated}/${kumihimo_id}.cpp")
    string(MAKE_C_IDENTIFIER "license_${kumihimo_license_file}" kumihimo_license_symbol)
    if(NOT kumihimo_license_file IN_LIST kumihimo_licenses)
        list(APPEND kumihimo_licenses "${kumihimo_license_file}")
        kumihimo_embed_font_file("${kumihimo_license_file}" "${kumihimo_license_symbol}")
        list(APPEND kumihimo_sources "${kumihimo_generated}/${kumihimo_license_symbol}.cpp")
        string(APPEND KUMIHIMO_DEFAULT_FONT_DECLARATIONS "extern const unsigned char ${kumihimo_license_symbol}[];\n"
            "extern const std::size_t ${kumihimo_license_symbol}_size;\n")
    endif()
    string(APPEND KUMIHIMO_DEFAULT_FONT_DECLARATIONS "extern const unsigned char ${kumihimo_id}[];\n"
        "extern const std::size_t ${kumihimo_id}_size;\n")
    get_filename_component(kumihimo_name "${kumihimo_file}" NAME)
    string(APPEND KUMIHIMO_DEFAULT_FONT_RECORDS
        "        {DefaultFont::${kumihimo_id}, \"${kumihimo_id}\", \"${kumihimo_family}\", ${kumihimo_weight}, "
        "\"${kumihimo_version}\", \"${kumihimo_name}\", \"${kumihimo_sha256}\", \"${kumihimo_license}\",\n"
        "         text(detail::${kumihimo_license_symbol}, detail::${kumihimo_license_symbol}_size),\n"
        "         bytes(detail::${kumihimo_id}, detail::${kumihimo_id}_size)},\n")
endforeach()
configure_file(default_fonts.cpp.in "${kumihimo_generated}/default_fonts.cpp" @ONLY)
# The installed component's license files, one per license file of the manifest.
set(KUMIHIMO_DEFAULT_FONT_LICENSES "${kumihimo_licenses}" CACHE INTERNAL "")

add_library(kumihimo_default_fonts "${kumihimo_generated}/default_fonts.cpp" font_roles.cpp ${kumihimo_sources})
add_library(kumihimo::default_fonts ALIAS kumihimo_default_fonts)
target_include_directories(kumihimo_default_fonts PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(kumihimo_default_fonts PUBLIC cxx_std_20)
# Only register_default_fonts uses core: its FontRegistrar and font roles.
target_link_libraries(kumihimo_default_fonts PUBLIC kumihimo::core)
set_target_properties(kumihimo_default_fonts PROPERTIES EXPORT_NAME default_fonts)
if(MSVC)
    target_compile_options(kumihimo_default_fonts PRIVATE /W4 /permissive-)
else()
    target_compile_options(kumihimo_default_fonts PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    add_executable(kumihimo_default_fonts_tests ../../tests/text/default_fonts_tests.cpp)
    target_link_libraries(kumihimo_default_fonts_tests PRIVATE kumihimo::default_fonts kumihimo::core)
    if(TARGET kumihimo_fonts_builtin)
        target_link_libraries(kumihimo_default_fonts_tests PRIVATE kumihimo::fonts_builtin)
        target_compile_definitions(kumihimo_default_fonts_tests PRIVATE KUMIHIMO_HAS_FONTS_BUILTIN=1)
    endif()
    target_compile_definitions(kumihimo_default_fonts_tests PRIVATE
        KUMIHIMO_FONT_MANIFEST="${kumihimo_fonts_manifest}")
    if(MSVC)
        target_compile_options(kumihimo_default_fonts_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(default_fonts kumihimo_default_fonts_tests contract core)
endif()
