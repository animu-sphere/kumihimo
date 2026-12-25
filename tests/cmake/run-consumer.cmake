cmake_minimum_required(VERSION 3.20)
# Configures, builds and tests one independent host project that imports this
# checkout. Registered CTest entries pass SETTINGS from the parent configure.
# CONSUMER=installed instead builds Kumihimo with tools in CONFIG and one other
# configuration, installs both into a staging prefix, packs it into the binary
# SDK archive (cmake/pack-sdk.cmake) and deletes the Kumihimo build and the
# staging prefix. It extracts the archive, checks find_package diagnostics
# there, and builds a host and the copied first app that find the extracted
# prefix through CMAKE_PREFIX_PATH only. PACKAGE_OUTPUT names the directory the
# archive is written to (default <run>/package); ARCHIVE=<zip> instead checks an
# archive already packed, without building Kumihimo:
#   cmake -DCONSUMER=installed -DCONFIG=Debug -DARCHIVE=<zip> -P tests/cmake/run-consumer.cmake
# A direct installed run with WITH_FONTS=ON builds the fonts archive, which
# carries static HarfBuzz and FreeType (KUMIHIMO_BUNDLE_FONT_DEPENDENCIES):
# FONTS_TOOLCHAIN and FONTS_TRIPLET give the vcpkg toolchain file and static
# triplet for the Kumihimo build only, and the host finds neither library.
# With ARCHIVE, WITH_FONTS=ON checks such an archive.
#   cmake -DCONSUMER=installed -DCONFIG=Release -DWITH_FONTS=ON -DFONTS_TOOLCHAIN=<vcpkg>/scripts/buildsystems/vcpkg.cmake
#     -DFONTS_TRIPLET=x64-windows-static-md -P tests/cmake/run-consumer.cmake
# Without SETTINGS the driver runs directly, without configuring Kumihimo itself:
#   cmake -DCONSUMER=first-app -DCONFIG=Debug -P tests/cmake/run-consumer.cmake
# Optional: CONSUMER_ROOT, PARALLEL, GENERATOR, PLATFORM, TOOLSET, TOOLCHAIN and,
# for generators other than Visual Studio and Xcode, CXX_COMPILER and
# COMPILER_LAUNCHER. Ninja with MSVC needs the x64 developer environment
# (scripts/import-msvc-environment.ps1):
#   cmake -DCONSUMER=core -DCONFIG=Debug -DGENERATOR=Ninja -DCXX_COMPILER=cl -P tests/cmake/run-consumer.cmake
# A COMPILER_LAUNCHER such as sccache also embeds Debug debug information in
# each object (/Z7), which compiler caches need; registered entries inherit the
# parent configure's launcher and debug information format instead. With
# sccache, phases.json records the cache statistics of the build.
if(SETTINGS)
    include("${SETTINGS}")
    # Below the registered entry's CTest limit, so a stuck phase still reports its log.
    set(phase_timeout 480)
else()
    # Building Kumihimo has taken over 480 s on a slow hosted runner.
    set(phase_timeout 900)
    get_filename_component(kumihimo_source "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    if(NOT CONSUMER_ROOT)
        set(CONSUMER_ROOT "${kumihimo_source}/build/source-consumers")
    endif()
    get_filename_component(consumer_root "${CONSUMER_ROOT}" ABSOLUTE)
    set(consumer_generator "${GENERATOR}")
    set(consumer_platform "${PLATFORM}")
    set(consumer_toolset "${TOOLSET}")
    set(consumer_toolchain "${TOOLCHAIN}")
    set(consumer_cxx "${CXX_COMPILER}")
    set(consumer_launcher "${COMPILER_LAUNCHER}")
    if(COMPILER_LAUNCHER)
        set(consumer_cmp0141 NEW)
        set(consumer_debug_format "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
    endif()
    set(consumer_ctest "${CMAKE_CTEST_COMMAND}")
    if(WITH_VULKAN)
        message(FATAL_ERROR "Vulkan consumers need SETTINGS from a configure that enables them.")
    endif()
    # Without SETTINGS, fonts are bundled: built from FONTS_TOOLCHAIN, or checked in ARCHIVE.
    if(WITH_FONTS)
        set(bundled_fonts ON)
        if(NOT ARCHIVE AND NOT (FONTS_TOOLCHAIN AND FONTS_TRIPLET))
            message(FATAL_ERROR "A fonts consumer without SETTINGS needs FONTS_TOOLCHAIN and FONTS_TRIPLET, or ARCHIVE.")
        endif()
        if(TOOLCHAIN)
            message(FATAL_ERROR "TOOLCHAIN would let the host find the libraries the fonts archive bundles.")
        endif()
    endif()
endif()
if(NOT bundled_fonts)
    set(bundled_fonts OFF)
    if(FONTS_TOOLCHAIN OR FONTS_TRIPLET)
        message(FATAL_ERROR "FONTS_TOOLCHAIN and FONTS_TRIPLET apply to a direct installed fonts run only.")
    endif()
endif()
if(NOT MODE)
    set(MODE add_subdirectory)
endif()
if(NOT WITH_VULKAN)
    set(WITH_VULKAN OFF)
endif()
if(NOT WITH_FONTS)
    set(WITH_FONTS OFF)
endif()
if(NOT MODE STREQUAL "add_subdirectory" AND NOT MODE STREQUAL "FetchContent" AND NOT CONSUMER STREQUAL "installed")
    message(FATAL_ERROR "Supply a supported consumer import mode.")
endif()
if(NOT CONSUMER)
    set(CONSUMER core)
endif()
set(starters first-app settings-starter renderer-diagnostics)
if(NOT CONSUMER STREQUAL "core" AND NOT CONSUMER STREQUAL "installed" AND NOT CONSUMER IN_LIST starters)
    message(FATAL_ERROR "CONSUMER must be core, installed, first-app, settings-starter or renderer-diagnostics.")
endif()
if(CONSUMER STREQUAL "installed")
    # The installed host imports no source: the mode names the package.
    set(MODE install)
elseif(WITH_FONTS)
    message(FATAL_ERROR "Only the installed consumer has a fonts variant.")
endif()
if(ARCHIVE OR PACKAGE_OUTPUT)
    if(NOT CONSUMER STREQUAL "installed")
        message(FATAL_ERROR "ARCHIVE and PACKAGE_OUTPUT apply to the installed consumer only.")
    endif()
    if(ARCHIVE AND (WITH_VULKAN OR PACKAGE_OUTPUT OR FONTS_TOOLCHAIN))
        message(FATAL_ERROR "ARCHIVE checks an archive as it is, without other inputs.")
    endif()
endif()
if(NOT CONFIG)
    message(FATAL_ERROR "Supply CONFIG, for example Debug or Release.")
endif()
if(NOT PARALLEL)
    set(PARALLEL 2)
endif()
if(NOT PARALLEL MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "PARALLEL must be a positive integer.")
endif()

set(consumer_binary "${consumer_root}/${MODE}")
set(consumer_source "${kumihimo_source}/tests/cmake/consumer")
if(CONSUMER STREQUAL "installed")
    set(consumer_binary "${consumer_root}/installed")
elseif(NOT CONSUMER STREQUAL "core")
    set(consumer_binary "${consumer_root}/${CONSUMER}/${MODE}")
endif()
if(WITH_VULKAN)
    string(APPEND consumer_binary "-vulkan")
endif()
if(WITH_FONTS)
    string(APPEND consumer_binary "-fonts")
endif()
# Separate configurations also keep logs intact after Debug/Release verification.
string(APPEND consumer_binary "/${CONFIG}")
file(MAKE_DIRECTORY "${consumer_binary}")
if(NOT CONSUMER STREQUAL "core")
    # Build exactly the documented files in a separate CMake project.
    set(consumer_source "${consumer_binary}/source")
    file(MAKE_DIRECTORY "${consumer_source}")
    set(copy_files CMakeLists.txt main.cpp)
    set(copy_from "${kumihimo_source}/examples/${CONSUMER}")
    if(CONSUMER STREQUAL "installed")
        set(copy_from "${kumihimo_source}/tests/cmake/installed-consumer")
        list(APPEND copy_files vulkan.cpp consumer_fill.slang consumer_fill.editor.json consumer_shape.slang fonts.cpp fonts_builtin.cpp default_fonts.cpp agent_rpc.cpp tools.cpp
            views/consumer.kumihimo views/caption.kumihimo)
    elseif(CONSUMER STREQUAL "first-app")
        list(APPEND copy_files first-app.kumihimo)
    elseif(CONSUMER STREQUAL "settings-starter")
        list(APPEND copy_files native_win32.hpp view_watch.hpp settings.kumihimo field.kumihimo stacked/field.kumihimo)
    elseif(CONSUMER STREQUAL "renderer-diagnostics")
        list(APPEND copy_files panel.hpp panel.cpp host.hpp host.cpp sample_data.hpp)
    endif()
    foreach(file IN LISTS copy_files)
        configure_file("${copy_from}/${file}" "${consumer_source}/${file}" COPYONLY)
    endforeach()
endif()
# Generator and toolchain arguments every project this driver configures shares.
set(generator_args "")
if(consumer_generator)
    list(APPEND generator_args -G "${consumer_generator}")
endif()
if(consumer_platform)
    list(APPEND generator_args -A "${consumer_platform}")
endif()
if(consumer_toolset)
    list(APPEND generator_args -T "${consumer_toolset}")
endif()
if(consumer_instance)
    list(APPEND generator_args "-DCMAKE_GENERATOR_INSTANCE:INTERNAL=${consumer_instance}")
endif()
if(consumer_generator AND NOT consumer_generator MATCHES "^Visual Studio" AND NOT consumer_generator STREQUAL "Xcode")
    if(consumer_make_program)
        list(APPEND generator_args "-DCMAKE_MAKE_PROGRAM:FILEPATH=${consumer_make_program}")
    endif()
endif()
set(toolchain_args ${generator_args})
if(NOT SETTINGS)
    # Direct runs do not know yet whether the generator is multi-config.
    list(APPEND toolchain_args --no-warn-unused-cli "-DCMAKE_BUILD_TYPE:STRING=${CONFIG}")
elseif(NOT consumer_configurations)
    list(APPEND toolchain_args "-DCMAKE_BUILD_TYPE:STRING=${CONFIG}")
endif()
if(consumer_toolchain)
    list(APPEND toolchain_args "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${consumer_toolchain}")
endif()
if(consumer_generator AND NOT consumer_generator MATCHES "^Visual Studio" AND NOT consumer_generator STREQUAL "Xcode")
    if(consumer_cxx)
        list(APPEND toolchain_args "-DCMAKE_CXX_COMPILER:FILEPATH=${consumer_cxx}")
    endif()
    if(consumer_launcher)
        list(APPEND toolchain_args "-DCMAKE_CXX_COMPILER_LAUNCHER:STRING=${consumer_launcher}")
    endif()
endif()
if(consumer_cmp0141)
    list(APPEND toolchain_args "-DCMAKE_POLICY_DEFAULT_CMP0141:STRING=${consumer_cmp0141}")
endif()
if(consumer_debug_format)
    list(APPEND toolchain_args "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT:STRING=${consumer_debug_format}")
endif()

set(configure_args -S "${consumer_source}" -B "${consumer_binary}" ${toolchain_args}
    -DBUILD_SHARED_LIBS:BOOL=OFF -DBUILD_TESTING:BOOL=ON)
if(CONSUMER STREQUAL "installed")
    # The prefix alone: no user or system package registry, no source checkout.
    file(STRINGS "${kumihimo_source}/VERSION" kumihimo_version LIMIT_COUNT 1)
    set(installed_build "${consumer_binary}/kumihimo-build")
    set(installed_staging "${consumer_binary}/staging")
    set(installed_package "${consumer_binary}/package")
    if(PACKAGE_OUTPUT)
        get_filename_component(installed_package "${PACKAGE_OUTPUT}" ABSOLUTE)
    endif()
    if(ARCHIVE)
        get_filename_component(installed_archive "${ARCHIVE}" ABSOLUTE)
        if(NOT EXISTS "${installed_archive}" OR NOT installed_archive MATCHES "[.]zip$")
            message(FATAL_ERROR "ARCHIVE must name an existing .zip archive: ${installed_archive}")
        endif()
    endif()
    # Where the extracted prefix is moved before anything consumes it.
    set(installed_prefix "${consumer_binary}/moved/kumihimo-sdk")
    set(package_args "-DCMAKE_PREFIX_PATH:PATH=${installed_prefix}"
        -DCMAKE_FIND_USE_PACKAGE_REGISTRY:BOOL=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY:BOOL=OFF
        "-DKUMIHIMO_EXPECTED_VERSION:STRING=${kumihimo_version}")
    # Optional components, comma-separated so each list stays one argument.
    # Every installed run includes the components that need no dependency.
    set(installed_components tools fonts_builtin default_fonts agent_rpc)
    set(kumihimo_component_args "")
    if(WITH_VULKAN)
        list(APPEND installed_components vulkan)
        list(APPEND kumihimo_component_args -DKUMIHIMO_BUILD_VULKAN:BOOL=ON
            "-DKUMIHIMO_SLANGC:FILEPATH=${consumer_slangc}")
    endif()
    if(WITH_FONTS)
        list(APPEND installed_components fonts)
        list(APPEND kumihimo_component_args -DKUMIHIMO_BUILD_FONTS:BOOL=ON)
    endif()
    if(bundled_fonts)
        # The dependency toolchain reaches the Kumihimo build alone; the host
        # is told not to search, so only the bundled copies can satisfy it.
        list(APPEND kumihimo_component_args -DKUMIHIMO_BUNDLE_FONT_DEPENDENCIES:BOOL=ON
            "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${FONTS_TOOLCHAIN}" "-DVCPKG_TARGET_TRIPLET:STRING=${FONTS_TRIPLET}")
        list(APPEND configure_args -DKUMIHIMO_EXPECT_BUNDLED_FONTS:BOOL=ON
            -DCMAKE_DISABLE_FIND_PACKAGE_harfbuzz:BOOL=TRUE -DCMAKE_DISABLE_FIND_PACKAGE_Freetype:BOOL=TRUE
            -DCMAKE_DISABLE_FIND_PACKAGE_freetype:BOOL=TRUE)
    endif()
    list(JOIN installed_components "," installed_components)
    list(APPEND package_args "-DKUMIHIMO_INSTALLED_COMPONENTS:STRING=${installed_components}")
    list(APPEND configure_args ${package_args} "-DKUMIHIMO_CONSUMER_COMPONENTS:STRING=${installed_components}"
        "-DKUMIHIMO_EXPECTED_PREFIX:PATH=${installed_prefix}")
    # Dependencies such as HarfBuzz stay where the parent configure found them.
    if(consumer_prefix_path)
        set(ENV{CMAKE_PREFIX_PATH} "${consumer_prefix_path}")
    endif()
else()
    list(APPEND configure_args
        "-DKUMIHIMO_SOURCE_DIR:PATH=${kumihimo_source}" "-DKUMIHIMO_IMPORT_MODE:STRING=${MODE}")
endif()
if(CONSUMER STREQUAL "core")
    list(APPEND configure_args "-DCONSUMER_WITH_VULKAN:BOOL=${WITH_VULKAN}")
endif()
set(vulkan_args "")
if(WITH_VULKAN)
    set(vulkan_args "-DVulkan_INCLUDE_DIR:PATH=${consumer_vulkan_include}"
        "-DVulkan_LIBRARY:FILEPATH=${consumer_vulkan_library}")
    list(APPEND configure_args ${vulkan_args} "-DKUMIHIMO_SLANGC:FILEPATH=${consumer_slangc}")
endif()

# phases.json is rewritten when each phase starts and ends, so a timed-out or
# cancelled run still shows which phase was running.
function(json_string out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()
set(consumer_phases "")
set(consumer_sccache "")
set(consumer_cache_json "")
function(write_phases)
    if(WITH_VULKAN)
        set(vulkan true)
    else()
        set(vulkan false)
    endif()
    if(WITH_FONTS)
        set(fonts true)
    else()
        set(fonts false)
    endif()
    json_string(generator "${consumer_generator}")
    json_string(binary "${consumer_binary}")
    string(JOIN ",\n    " phases ${consumer_phases} ${ARGN})
    set(cache "")
    if(consumer_cache_json)
        set(cache "  \"compiler_cache\": ${consumer_cache_json},\n")
    endif()
    file(WRITE "${consumer_binary}/phases.json" "{\n  \"consumer\": \"${CONSUMER}\",\n"
        "  \"mode\": \"${MODE}\",\n  \"configuration\": \"${CONFIG}\",\n  \"vulkan\": ${vulkan},\n  \"fonts\": ${fonts},\n"
        "  \"generator\": ${generator},\n  \"build_parallelism\": ${PARALLEL},\n${cache}"
        "  \"build\": ${binary},\n  \"phases\": [\n    ${phases}\n  ]\n}\n")
endfunction()
# Sums sccache's per-language counts, such as {"C/C++": 412}, at a stats path.
function(sum_sccache_counts out stats)
    set(total 0)
    string(JSON members ERROR_VARIABLE missing LENGTH "${stats}" ${ARGN} counts)
    if(NOT missing AND members GREATER 0)
        math(EXPR last "${members} - 1")
        foreach(index RANGE ${last})
            string(JSON member MEMBER "${stats}" ${ARGN} counts ${index})
            string(JSON value GET "${stats}" ${ARGN} counts "${member}")
            math(EXPR total "${total} + ${value}")
        endforeach()
    endif()
    set(${out} ${total} PARENT_SCOPE)
endfunction()
# The build's statistics from the sccache server, zeroed before the build. A
# cache that cannot be read or written counts as a miss and the compiler runs
# as usual, so cache errors are recorded rather than failing the run.
function(record_compiler_cache)
    json_string(path "${consumer_sccache}")
    execute_process(COMMAND "${consumer_sccache}" --version RESULT_VARIABLE result
        OUTPUT_VARIABLE version ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 60)
    json_string(version "${version}")
    set(fields "\"tool\": \"sccache\", \"path\": ${path}, \"version\": ${version}")
    execute_process(COMMAND "${consumer_sccache}" --show-stats --stats-format json RESULT_VARIABLE result
        OUTPUT_VARIABLE report ERROR_VARIABLE report_error TIMEOUT 60)
    if(NOT result STREQUAL "0" OR consumer_cache_error)
        json_string(error "${consumer_cache_error}sccache --show-stats: ${result} ${report_error}")
        set(consumer_cache_json "{${fields}, \"statistics_error\": ${error}}" PARENT_SCOPE)
        return()
    endif()
    string(JSON stats ERROR_VARIABLE missing GET "${report}" stats)
    if(missing)
        json_string(error "sccache --show-stats printed no stats object: ${missing}")
        set(consumer_cache_json "{${fields}, \"statistics_error\": ${error}}" PARENT_SCOPE)
        return()
    endif()
    sum_sccache_counts(hits "${stats}" cache_hits)
    sum_sccache_counts(misses "${stats}" cache_misses)
    sum_sccache_counts(errors "${stats}" cache_errors)
    # Counters a different sccache version leaves out count as zero.
    foreach(counter compile_requests requests_not_cacheable cache_writes cache_read_errors cache_write_errors cache_timeouts)
        string(JSON ${counter} ERROR_VARIABLE missing GET "${stats}" ${counter})
        if(missing)
            set(${counter} 0)
        endif()
    endforeach()
    math(EXPR errors "${errors} + ${cache_read_errors} + ${cache_write_errors} + ${cache_timeouts}")
    set(requests ${compile_requests})
    set(not_cacheable ${requests_not_cacheable})
    set(writes ${cache_writes})
    string(JSON reasons ERROR_VARIABLE missing GET "${stats}" not_cached)
    if(missing)
        set(reasons "{}")
    endif()
    string(JSON location ERROR_VARIABLE missing GET "${report}" cache_location)
    json_string(location "${location}")
    math(EXPR lookups "${hits} + ${misses}")
    set(rate null)
    if(lookups GREATER 0)
        math(EXPR permille "(1000 * ${hits} + ${lookups} / 2) / ${lookups}")
        math(EXPR whole "${permille} / 10")
        math(EXPR tenth "${permille} % 10")
        set(rate "${whole}.${tenth}")
    endif()
    string(APPEND fields ", \"location\": ${location}, \"compile_requests\": ${requests}, \"hits\": ${hits}"
        ", \"misses\": ${misses}, \"hit_rate_percent\": ${rate}, \"not_cacheable\": ${not_cacheable}"
        ", \"not_cacheable_reasons\": ${reasons}, \"cache_errors\": ${errors}, \"cache_writes\": ${writes}")
    set(consumer_cache_json "{${fields}}" PARENT_SCOPE)
endfunction()
macro(consumer_step phase)
    string(TIMESTAMP started_utc "%Y-%m-%dT%H:%M:%SZ" UTC)
    write_phases("{\"name\": \"${phase}\", \"status\": \"running\", \"started_utc\": \"${started_utc}\"}")
    string(TIMESTAMP started "%s" UTC)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result
        OUTPUT_FILE "${consumer_binary}/${phase}.log"
        ERROR_FILE "${consumer_binary}/${phase}.log" TIMEOUT ${phase_timeout})
    string(TIMESTAMP finished "%s" UTC)
    math(EXPR seconds "${finished} - ${started}")
    if("${phase}" STREQUAL "build" AND consumer_sccache)
        record_compiler_cache()
    endif()
    if(result STREQUAL "0")
        set(status completed)
    else()
        set(status failed)
    endif()
    json_string(result_json "${result}")
    list(APPEND consumer_phases
        "{\"name\": \"${phase}\", \"status\": \"${status}\", \"started_utc\": \"${started_utc}\", \"seconds\": ${seconds}, \"result\": ${result_json}}")
    write_phases()
    message(STATUS "Consumer ${phase}: ${status} in ${seconds} s")
    if(NOT result STREQUAL "0")
        file(READ "${consumer_binary}/${phase}.log" output)
        message(FATAL_ERROR "Consumer ${phase} failed (${result}).\n${output}")
    endif()
endmacro()
# Fails when a file under directory names one of the paths, in either slash
# direction or case: a consumer of a moved prefix must not reach the source
# headers or the deleted Kumihimo build.
function(check_no_paths directory)
    set(forbidden "")
    foreach(path IN LISTS ARGN)
        file(TO_CMAKE_PATH "${path}" path)
        string(TOLOWER "${path}" path)
        string(REPLACE "/" "\\" native "${path}")
        list(APPEND forbidden "${path}" "${native}")
    endforeach()
    file(GLOB_RECURSE files "${directory}/CMakeCache.txt" "${directory}/*.ninja" "${directory}/*.vcxproj"
        "${directory}/*.rsp" "${directory}/*.make" "${directory}/*flags.make")
    foreach(file IN LISTS files)
        file(READ "${file}" text)
        string(TOLOWER "${text}" text)
        foreach(path IN LISTS forbidden)
            string(FIND "${text}" "${path}" found)
            if(NOT found EQUAL -1)
                message(FATAL_ERROR "${file} names ${path}, outside the moved prefix.")
            endif()
        endforeach()
    endforeach()
    if(NOT files)
        message(FATAL_ERROR "${directory} holds no build files to check.")
    endif()
endfunction()
if(CONSUMER STREQUAL "installed")
    # A fresh Kumihimo build, archive and prefix every run.
    # The host's cache too: a kept kumihimo_DIR would bypass the prefix under test.
    file(REMOVE_RECURSE "${installed_build}" "${installed_build}-other" "${installed_staging}"
        "${consumer_binary}/package" "${consumer_binary}/moved" "${consumer_binary}/diagnostics"
        "${consumer_binary}/first-app" "${consumer_binary}/CMakeCache.txt" "${consumer_binary}/CMakeFiles")
endif()
if(CONSUMER STREQUAL "installed" AND NOT ARCHIVE)
    # Debug and Release share the prefix; the run consumes CONFIG.
    set(other_config Debug)
    if(CONFIG STREQUAL "Debug")
        set(other_config Release)
    endif()
    # Debug information inside the installed libraries (/Z7): a compiler PDB
    # left in the deleted build would make Debug consumers warn LNK4099.
    set(kumihimo_args -S "${kumihimo_source}" -DBUILD_SHARED_LIBS:BOOL=OFF -DBUILD_TESTING:BOOL=OFF
        -DKUMIHIMO_BUILD_TESTING:BOOL=OFF -DKUMIHIMO_BUILD_EXAMPLES:BOOL=OFF -DKUMIHIMO_BUILD_TOOLS:BOOL=ON
        -DKUMIHIMO_BUILD_FONTS_BUILTIN:BOOL=ON -DKUMIHIMO_BUILD_DEFAULT_FONTS:BOOL=ON
        -DKUMIHIMO_INSTALL:BOOL=ON -DCMAKE_POLICY_DEFAULT_CMP0141:STRING=NEW
        "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT:STRING=$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>"
        ${kumihimo_component_args} ${vulkan_args})
    consumer_step(kumihimo-configure "${CMAKE_COMMAND}" -B "${installed_build}" ${toolchain_args} ${kumihimo_args})
    file(STRINGS "${installed_build}/CMakeCache.txt" generator_entry REGEX "^CMAKE_GENERATOR:INTERNAL=")
    file(STRINGS "${installed_build}/CMakeCache.txt" types_entry REGEX "^CMAKE_CONFIGURATION_TYPES:")
    file(STRINGS "${installed_build}/CMakeCache.txt" name_entry REGEX "^KUMIHIMO_PACKAGE_NAME:")
    string(REGEX REPLACE "^[^=]*=" "" package_name "${name_entry}")
    if(NOT package_name)
        message(FATAL_ERROR "The Kumihimo configure recorded no KUMIHIMO_PACKAGE_NAME.")
    endif()
    set(native_args "")
    if(generator_entry MATCHES "=Visual Studio")
        set(native_args -- /nodeReuse:false)
    endif()
    # A multi-config build builds both configurations; otherwise a second
    # single-configuration build provides the other one.
    set(other_build "${installed_build}")
    if(NOT types_entry)
        set(other_build "${installed_build}-other")
        consumer_step(kumihimo-configure-other "${CMAKE_COMMAND}" -B "${other_build}" ${toolchain_args}
            "-DCMAKE_BUILD_TYPE:STRING=${other_config}" ${kumihimo_args})
    endif()
    consumer_step(kumihimo-build "${CMAKE_COMMAND}" --build "${installed_build}" --config "${CONFIG}"
        --parallel "${PARALLEL}" ${native_args})
    consumer_step(kumihimo-build-other "${CMAKE_COMMAND}" --build "${other_build}" --config "${other_config}"
        --parallel "${PARALLEL}" ${native_args})
    # The executables keep one name, so the configuration installed last
    # supplies them: Release, which needs no debug runtime.
    if(CONFIG STREQUAL "Debug")
        consumer_step(install "${CMAKE_COMMAND}" --install "${installed_build}" --config "${CONFIG}"
            --prefix "${installed_staging}/${package_name}")
    endif()
    consumer_step(install-other "${CMAKE_COMMAND}" --install "${other_build}" --config "${other_config}"
        --prefix "${installed_staging}/${package_name}")
    if(NOT CONFIG STREQUAL "Debug")
        consumer_step(install "${CMAKE_COMMAND}" --install "${installed_build}" --config "${CONFIG}"
            --prefix "${installed_staging}/${package_name}")
    endif()
    consumer_step(pack "${CMAKE_COMMAND}" "-DPREFIX=${installed_staging}/${package_name}"
        "-DOUTPUT=${installed_package}" -P "${kumihimo_source}/cmake/pack-sdk.cmake")
    set(installed_archive "${installed_package}/${package_name}.zip")
    file(SHA256 "${installed_archive}" digest)
    file(READ "${installed_archive}.sha256" checksum HEX)
    string(HEX "${digest}  ${package_name}.zip\n" expected)
    if(NOT checksum STREQUAL expected)
        message(FATAL_ERROR "${installed_archive}.sha256 is not the archive's sha256sum line with LF.")
    endif()
    # Leave no Kumihimo build or staged prefix to fall back on.
    file(REMOVE_RECURSE "${installed_build}" "${installed_build}-other" "${installed_staging}")
endif()
if(CONSUMER STREQUAL "installed")
    # Extract the archive and move its one top-level directory: the prefix
    # a host unpacks wherever it likes.
    string(REGEX REPLACE "[.]zip$" "" package_name "${installed_archive}")
    get_filename_component(package_name "${package_name}" NAME)
    set(extracted "${consumer_binary}/moved/extracted")
    file(ARCHIVE_EXTRACT INPUT "${installed_archive}" DESTINATION "${extracted}")
    file(GLOB top_level RELATIVE "${extracted}" "${extracted}/*")
    if(NOT top_level STREQUAL package_name)
        message(FATAL_ERROR "${installed_archive} holds '${top_level}', not the single directory ${package_name}/.")
    endif()
    file(RENAME "${extracted}/${package_name}" "${installed_prefix}")
    file(REMOVE_RECURSE "${extracted}")
    # Needs no compiler, so only the generator is passed.
    consumer_step(diagnostics "${CMAKE_COMMAND}" -S "${kumihimo_source}/tests/cmake/installed-diagnostics"
        -B "${consumer_binary}/diagnostics" ${generator_args} ${package_args}
        "-DKUMIHIMO_BUNDLED_FONTS:BOOL=${bundled_fonts}")
endif()
consumer_step(configure "${CMAKE_COMMAND}" ${configure_args})
if(CONSUMER STREQUAL "installed")
    check_no_paths("${consumer_binary}" "${kumihimo_source}/include" "${kumihimo_source}/src" "${installed_build}")
endif()
# The generator is known once the host project's cache exists.
file(STRINGS "${consumer_binary}/CMakeCache.txt" generator_entry REGEX "^CMAKE_GENERATOR:INTERNAL=")
string(REGEX REPLACE "^CMAKE_GENERATOR:INTERNAL=" "" consumer_generator "${generator_entry}")
set(build_args --build "${consumer_binary}" --config "${CONFIG}" --parallel "${PARALLEL}")
if(consumer_generator MATCHES "^Visual Studio")
    # Reusable MSBuild workers must not outlive the nested build invocation.
    list(APPEND build_args -- /nodeReuse:false)
    set(native_args -- /nodeReuse:false)
elseif(NOT consumer_generator STREQUAL "Xcode")
    # Only these generators honour the launcher; statistics come from sccache.
    file(STRINGS "${consumer_binary}/CMakeCache.txt" launcher_entry REGEX "^CMAKE_CXX_COMPILER_LAUNCHER:[A-Z]+=")
    string(REGEX REPLACE "^CMAKE_CXX_COMPILER_LAUNCHER:[A-Z]+=" "" launcher "${launcher_entry}")
    if(launcher)
        list(GET launcher 0 launcher_program)
        get_filename_component(launcher_name "${launcher_program}" NAME_WE)
        if(launcher_name STREQUAL "sccache")
            set(consumer_sccache "${launcher_program}")
        endif()
    endif()
endif()
set(consumer_cache_error "")
if(consumer_sccache)
    # Starts the server when none runs, so configure's compiler checks stay
    # out of the build's statistics. A server that cannot start leaves the
    # statistics missing, not the build failing.
    execute_process(COMMAND "${consumer_sccache}" --zero-stats RESULT_VARIABLE result
        OUTPUT_QUIET ERROR_QUIET TIMEOUT 60)
    if(NOT result STREQUAL "0")
        set(consumer_cache_error "sccache --zero-stats: ${result}; ")
    endif()
endif()
consumer_step(build "${CMAKE_COMMAND}" ${build_args})
if(CONSUMER STREQUAL "installed")
    # Every library in the prefix carries its own debug information.
    file(STRINGS "${consumer_binary}/build.log" missing_pdb REGEX "LNK4099")
    if(missing_pdb)
        list(GET missing_pdb 0 first)
        message(FATAL_ERROR "Linking the installed libraries looked for a missing PDB: ${first}")
    endif()
endif()
consumer_step(test "${consumer_ctest}" --test-dir "${consumer_binary}" -C "${CONFIG}" --output-on-failure --no-tests=error)
if(CONSUMER STREQUAL "installed")
    # The getting-started application, copied as documented, on the moved prefix.
    set(first_app "${consumer_binary}/first-app")
    foreach(file IN ITEMS CMakeLists.txt main.cpp first-app.kumihimo)
        configure_file("${kumihimo_source}/examples/first-app/${file}" "${first_app}/source/${file}" COPYONLY)
    endforeach()
    consumer_step(first-app-configure "${CMAKE_COMMAND}" -S "${first_app}/source" -B "${first_app}/build"
        ${toolchain_args} ${package_args})
    check_no_paths("${first_app}/build" "${kumihimo_source}/include" "${kumihimo_source}/src" "${installed_build}")
    consumer_step(first-app-build "${CMAKE_COMMAND}" --build "${first_app}/build" --config "${CONFIG}"
        --parallel "${PARALLEL}" ${native_args})
    consumer_step(first-app-test "${consumer_ctest}" --test-dir "${first_app}/build" -C "${CONFIG}"
        --output-on-failure --no-tests=error)
endif()
message(STATUS "${CONSUMER} ${MODE} consumer passed (Vulkan=${WITH_VULKAN}, fonts=${WITH_FONTS}, bundled fonts=${bundled_fonts}, ${CONFIG}); logs: ${consumer_binary}")
