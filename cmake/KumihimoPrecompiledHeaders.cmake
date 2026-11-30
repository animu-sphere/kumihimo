# Opt-in precompiled standard library headers for local builds, OFF by default.
# std gives kumihimo_core its own precompiled header and makes every other C++
# target in this directory compiled with its options reuse one shared header.
# The ordinary build keeps checking each file's own includes, and sccache
# cannot cache a compilation that uses a precompiled header.
set(KUMIHIMO_PRECOMPILE_HEADERS OFF CACHE STRING "Precompiled headers: OFF or std")
set_property(CACHE KUMIHIMO_PRECOMPILE_HEADERS PROPERTY STRINGS OFF std)
if(NOT KUMIHIMO_PRECOMPILE_HEADERS)
    return()
endif()
if(NOT KUMIHIMO_PRECOMPILE_HEADERS STREQUAL "std")
    message(FATAL_ERROR "KUMIHIMO_PRECOMPILE_HEADERS must be OFF or std, not '${KUMIHIMO_PRECOMPILE_HEADERS}'")
endif()

set(kumihimo_pch_std <algorithm> <array> <cmath> <cstdint> <functional> <iostream> <limits> <map> <memory>
    <optional> <set> <span> <string> <string_view> <utility> <variant> <vector>)
target_precompile_headers(kumihimo_core PRIVATE ${kumihimo_pch_std})

set(kumihimo_pch_source ${CMAKE_CURRENT_BINARY_DIR}/kumihimo_pch.cpp)
file(CONFIGURE OUTPUT ${kumihimo_pch_source} CONTENT "// Compiles the shared precompiled header.\n")
add_library(kumihimo_pch OBJECT ${kumihimo_pch_source})
target_link_libraries(kumihimo_pch PRIVATE kumihimo::core)
target_precompile_headers(kumihimo_pch PRIVATE ${kumihimo_pch_std})

get_property(kumihimo_pch_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS kumihimo_pch_targets)
    if(target STREQUAL "kumihimo_core" OR target STREQUAL "kumihimo_pch")
        continue()
    endif()
    get_target_property(type ${target} TYPE)
    if(NOT type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|OBJECT_LIBRARY)$")
        continue()
    endif()
    # Only targets compiled with the same options as the shared header can reuse it.
    get_target_property(options ${target} COMPILE_OPTIONS)
    get_target_property(definitions ${target} COMPILE_DEFINITIONS)
    get_target_property(links ${target} LINK_LIBRARIES)
    if(options OR definitions OR NOT links MATCHES "kumihimo(::|_)core")
        message(STATUS "Precompiled headers: ${target} keeps its own compilation")
        continue()
    endif()
    target_precompile_headers(${target} REUSE_FROM kumihimo_pch)
endforeach()
