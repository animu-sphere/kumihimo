# Development tooling above kumihimo::core: snapshot bundles and the kumihimo_snapshot CLI.
# Core never depends on these targets; hosts link kumihimo::snapshot explicitly.
add_library(kumihimo_snapshot
    tools/snapshot/src/json.cpp
    tools/snapshot/src/png.cpp
    tools/snapshot/src/snapshot_bundle.cpp
    tools/snapshot/src/snapshot_diff.cpp
    tools/snapshot/src/snapshot_load.cpp
)
add_library(kumihimo::snapshot ALIAS kumihimo_snapshot)
target_include_directories(kumihimo_snapshot PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools/snapshot/include)
target_link_libraries(kumihimo_snapshot PUBLIC kumihimo::core)
set_target_properties(kumihimo_snapshot PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(kumihimo_snapshot PRIVATE /W4 /permissive-)
else()
    target_compile_options(kumihimo_snapshot PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kumihimo_snapshot_cli tools/snapshot/src/main.cpp)
set_target_properties(kumihimo_snapshot_cli PROPERTIES OUTPUT_NAME kumihimo_snapshot)
target_link_libraries(kumihimo_snapshot_cli PRIVATE kumihimo::snapshot)
