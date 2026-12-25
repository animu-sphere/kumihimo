cmake_minimum_required(VERSION 3.20)
# Packs an installed prefix into a binary SDK archive: <OUTPUT>/<name>.zip,
# whose only top-level entry is the prefix directory <name>/, and
# <name>.zip.sha256 beside it in sha256sum format.
#   cmake -DPREFIX=<staging>/<name> -DOUTPUT=<directory> -P cmake/pack-sdk.cmake
# <name> is the build's KUMIHIMO_PACKAGE_NAME, kumihimo-<version>-<environment>.
# It fails when an executable in bin/ imports the MSVC debug runtime.
foreach(input IN ITEMS PREFIX OUTPUT)
    if(NOT ${input})
        message(FATAL_ERROR "Supply ${input}.")
    endif()
endforeach()
get_filename_component(PREFIX "${PREFIX}" ABSOLUTE)
get_filename_component(OUTPUT "${OUTPUT}" ABSOLUTE)
if(NOT IS_DIRECTORY "${PREFIX}/lib/cmake/kumihimo")
    message(FATAL_ERROR "${PREFIX} holds no installed Kumihimo package.")
endif()
# Executables run on machines without Visual Studio, so none imports the
# debug runtime a Debug build links.
file(GLOB executables "${PREFIX}/bin/*.exe")
foreach(executable IN LISTS executables)
    file(STRINGS "${executable}" debug_runtime REGEX "(VCRUNTIME140D|MSVCP140D|ucrtbased)[.]dll")
    if(debug_runtime)
        message(FATAL_ERROR "${executable} imports the MSVC debug runtime; install the Release configuration last.")
    endif()
endforeach()
get_filename_component(name "${PREFIX}" NAME)
get_filename_component(parent "${PREFIX}" DIRECTORY)
set(archive "${OUTPUT}/${name}.zip")
file(MAKE_DIRECTORY "${OUTPUT}")
file(REMOVE "${archive}" "${archive}.sha256")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${archive}" --format=zip "${name}"
    WORKING_DIRECTORY "${parent}" RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Packing ${name} failed (${result}): ${error}")
endif()

# Every entry sits under the one top-level directory.
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${archive}" RESULT_VARIABLE result
    OUTPUT_VARIABLE listing ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Listing ${archive} failed (${result}): ${error}")
endif()
string(REPLACE "\r" "" listing "${listing}")
string(REPLACE "\n" ";" listing "${listing}")
foreach(entry IN LISTS listing)
    string(FIND "${entry}" "${name}/" at)
    if(entry AND NOT entry STREQUAL "${name}" AND NOT at EQUAL 0)
        message(FATAL_ERROR "${archive} holds ${entry} outside ${name}/.")
    endif()
endforeach()

file(SHA256 "${archive}" digest)
# LF on every host: sha256sum may read the CR of a CRLF as part of the name.
file(CONFIGURE OUTPUT "${archive}.sha256" CONTENT "${digest}  ${name}.zip\n" @ONLY NEWLINE_STYLE LF)
message(STATUS "Packed ${archive} (sha256 ${digest})")
