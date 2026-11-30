# Opt-in precompiled headers, measured against the ordinary build (OFF, the
# default); the ordinary build keeps checking each file's own includes.
#   std     Standard library headers: tessera_core gets its own, and every other
#           C++ target in this directory linking it reuses one shared header.
#   public  As std, plus the Tessera public headers most checks and examples
#           include, in the shared header only.
set(TESSERA_PRECOMPILE_HEADERS OFF CACHE STRING "Precompiled headers: OFF, std or public")
set_property(CACHE TESSERA_PRECOMPILE_HEADERS PROPERTY STRINGS OFF std public)
if(NOT TESSERA_PRECOMPILE_HEADERS)
    return()
endif()
if(NOT TESSERA_PRECOMPILE_HEADERS MATCHES "^(std|public)$")
    message(FATAL_ERROR "TESSERA_PRECOMPILE_HEADERS must be OFF, std or public, not '${TESSERA_PRECOMPILE_HEADERS}'")
endif()

set(tessera_pch_std <algorithm> <array> <cmath> <cstdint> <functional> <iostream> <limits> <map> <memory>
    <optional> <set> <span> <string> <string_view> <utility> <variant> <vector>)
target_precompile_headers(tessera_core PRIVATE ${tessera_pch_std})

set(tessera_pch_shared ${tessera_pch_std})
if(TESSERA_PRECOMPILE_HEADERS STREQUAL "public")
    list(APPEND tessera_pch_shared <tessera/render/paint.hpp> <tessera/ui/authoring.hpp> <tessera/input/focus.hpp>
        <tessera/replay/replay_serialization.hpp> <tessera/semantics/semantic_snapshot.hpp>
        <tessera/render/cpu_renderer.hpp> <tessera/inspection/invariants.hpp> <tessera/input/pointer.hpp>)
endif()
set(tessera_pch_source ${CMAKE_CURRENT_BINARY_DIR}/tessera_pch.cpp)
file(CONFIGURE OUTPUT ${tessera_pch_source} CONTENT "// Compiles the shared precompiled header.\n")
add_library(tessera_pch OBJECT ${tessera_pch_source})
target_link_libraries(tessera_pch PRIVATE tessera::core)
target_precompile_headers(tessera_pch PRIVATE ${tessera_pch_shared})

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
