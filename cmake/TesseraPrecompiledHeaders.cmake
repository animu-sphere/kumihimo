# Opt-in precompiled standard library headers for local builds, OFF by default.
# std gives tessera_core its own precompiled header and makes every other C++
# target in this directory compiled with its options reuse one shared header.
# The ordinary build keeps checking each file's own includes, and sccache
# cannot cache a compilation that uses a precompiled header.
set(TESSERA_PRECOMPILE_HEADERS OFF CACHE STRING "Precompiled headers: OFF or std")
set_property(CACHE TESSERA_PRECOMPILE_HEADERS PROPERTY STRINGS OFF std)
if(NOT TESSERA_PRECOMPILE_HEADERS)
    return()
endif()
if(NOT TESSERA_PRECOMPILE_HEADERS STREQUAL "std")
    message(FATAL_ERROR "TESSERA_PRECOMPILE_HEADERS must be OFF or std, not '${TESSERA_PRECOMPILE_HEADERS}'")
endif()

set(tessera_pch_std <algorithm> <array> <cmath> <cstdint> <functional> <iostream> <limits> <map> <memory>
    <optional> <set> <span> <string> <string_view> <utility> <variant> <vector>)
target_precompile_headers(tessera_core PRIVATE ${tessera_pch_std})

set(tessera_pch_source ${CMAKE_CURRENT_BINARY_DIR}/tessera_pch.cpp)
file(CONFIGURE OUTPUT ${tessera_pch_source} CONTENT "// Compiles the shared precompiled header.\n")
add_library(tessera_pch OBJECT ${tessera_pch_source})
target_link_libraries(tessera_pch PRIVATE tessera::core)
target_precompile_headers(tessera_pch PRIVATE ${tessera_pch_std})

get_property(tessera_pch_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS tessera_pch_targets)
    if(target STREQUAL "tessera_core" OR target STREQUAL "tessera_pch")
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
    if(options OR definitions OR NOT links MATCHES "tessera(::|_)core")
        message(STATUS "Precompiled headers: ${target} keeps its own compilation")
        continue()
    endif()
    target_precompile_headers(${target} REUSE_FROM tessera_pch)
endforeach()
