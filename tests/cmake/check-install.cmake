cmake_minimum_required(VERSION 3.20)
# Installs a configured build into a fresh prefix and checks what it wrote:
# the core library under its configuration's file name, every public header
# byte for byte, the export targets and the license files, with no installed
# CMake file naming the source tree, the build tree or the prefix itself.
#   cmake -DBUILD=<build> -DCONFIG=<config> -DSOURCE=<repo> -DPREFIX=<empty directory>
#         -DLIBRARY=<core library file name> -DLIBDIR=<lib> -DINCLUDEDIR=<include> -DDATADIR=<share>
#         -DINCLUDE_ROOTS=<root>[|<root>...] -P tests/cmake/check-install.cmake
# INCLUDE_ROOTS are the public include directories of every installed library.
# With -DVULKAN=ON it also checks the primitive SPIR-V, the shader ABI and the
# host shader functions of the vulkan component.
# The directories are the build's GNUInstallDirs values, relative to the prefix.
foreach(input IN ITEMS BUILD CONFIG SOURCE PREFIX LIBRARY LIBDIR INCLUDEDIR DATADIR INCLUDE_ROOTS)
    if(NOT ${input})
        message(FATAL_ERROR "Supply ${input}.")
    endif()
endforeach()
file(REMOVE_RECURSE "${PREFIX}")
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD}" --config "${CONFIG}" --prefix "${PREFIX}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "cmake --install failed (${result}).\n${output}")
endif()

set(problems "")
set(cmake_dir "${PREFIX}/${LIBDIR}/cmake/kumihimo")
foreach(file IN ITEMS "${LIBDIR}/${LIBRARY}" "${LIBDIR}/cmake/kumihimo/kumihimoCoreTargets.cmake"
        "${DATADIR}/kumihimo/LICENSE" "${DATADIR}/kumihimo/THIRD_PARTY_NOTICES.md"
        "${DATADIR}/kumihimo/licenses/unicode.txt")
    if(NOT EXISTS "${PREFIX}/${file}")
        list(APPEND problems "missing ${file}")
    endif()
endforeach()
if(VULKAN)
    set(vulkan_files "${LIBDIR}/cmake/kumihimo/KumihimoShaders.cmake" "${LIBDIR}/cmake/kumihimo/shader_parameters.cmake"
        "${LIBDIR}/cmake/kumihimo/shader_handles.cmake")
    foreach(stage IN ITEMS vertex batch fragment image backdrop)
        list(APPEND vulkan_files "${DATADIR}/kumihimo/shaders/primitive.${stage}.spv")
    endforeach()
    foreach(header IN ITEMS layer_effect parameters primitive_common procedural shape shaped_fill)
        list(APPEND vulkan_files "${DATADIR}/kumihimo/slang/${header}.slang")
    endforeach()
    foreach(file IN LISTS vulkan_files)
        if(NOT EXISTS "${PREFIX}/${file}")
            list(APPEND problems "missing ${file}")
        endif()
    endforeach()
endif()
file(GLOB config_targets "${cmake_dir}/kumihimoCoreTargets-*.cmake")
if(NOT config_targets)
    list(APPEND problems "missing the per-configuration kumihimoCoreTargets-<config>.cmake")
endif()

# The installed include tree is exactly the union of the public ones.
set(expected_include "${PREFIX}-expected-include")
file(REMOVE_RECURSE "${expected_include}")
string(REPLACE "|" ";" INCLUDE_ROOTS "${INCLUDE_ROOTS}")
foreach(root IN LISTS INCLUDE_ROOTS)
    file(COPY "${root}/" DESTINATION "${expected_include}")
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DEXPECTED=${expected_include}" "-DACTUAL=${PREFIX}/${INCLUDEDIR}"
    -P "${CMAKE_CURRENT_LIST_DIR}/compare-directories.cmake" RESULT_VARIABLE result OUTPUT_VARIABLE output
    ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    list(APPEND problems "installed headers differ from the public include directories:\n${output}")
endif()

set(targets "")
if(EXISTS "${cmake_dir}/kumihimoCoreTargets.cmake")
    file(READ "${cmake_dir}/kumihimoCoreTargets.cmake" targets)
endif()
foreach(expected IN ITEMS "add_library(kumihimo::core STATIC IMPORTED)"
        "INTERFACE_INCLUDE_DIRECTORIES \"\${_IMPORT_PREFIX}/${INCLUDEDIR}\"" "cxx_std_20")
    string(FIND "${targets}" "${expected}" found)
    if(found EQUAL -1)
        list(APPEND problems "kumihimoCoreTargets.cmake lacks '${expected}'")
    endif()
endforeach()

# A relocatable prefix names none of these, in either slash direction or case.
set(forbidden)
foreach(path IN ITEMS "${SOURCE}" "${BUILD}" "${PREFIX}")
    get_filename_component(path "${path}" ABSOLUTE)
    file(TO_CMAKE_PATH "${path}" path)
    string(TOLOWER "${path}" path)
    string(REPLACE "/" "\\" native "${path}")
    list(APPEND forbidden "${path}" "${native}")
endforeach()
file(GLOB_RECURSE installed_cmake "${PREFIX}/*.cmake")
foreach(file IN LISTS installed_cmake)
    file(READ "${file}" text)
    string(TOLOWER "${text}" text)
    foreach(path IN LISTS forbidden)
        string(FIND "${text}" "${path}" found)
        if(NOT found EQUAL -1)
            file(RELATIVE_PATH name "${PREFIX}" "${file}")
            list(APPEND problems "${name} names ${path}")
        endif()
    endforeach()
endforeach()

if(problems)
    list(JOIN problems "\n  " report)
    message(FATAL_ERROR "Install check failed:\n  ${report}")
endif()
message(STATUS "Install check passed (${CONFIG}): ${PREFIX}")
