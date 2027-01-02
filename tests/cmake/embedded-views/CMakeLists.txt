cmake_minimum_required(VERSION 3.21)
project(KumihimoEmbeddedViews LANGUAGES CXX)

# A host that carries its checked views in the executable.
find_package(kumihimo CONFIG REQUIRED COMPONENTS tools)

# Checks the views, then embeds the checked copies. The target runs in every
# build, since only the check knows the imports; it rewrites the source, and so
# compiles it again, only when a document changed, came or went.
set(embedded_source "${CMAKE_CURRENT_BINARY_DIR}/embedded_views.cpp")
add_custom_target(embedded_views
    COMMAND "${CMAKE_COMMAND}" "-DDIRECTORY=$<TARGET_PROPERTY:embedded_views,KUMIHIMO_DOCUMENT_DIR>"
        "-DOUTPUT=${embedded_source}" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed-views.cmake"
    BYPRODUCTS "${embedded_source}"
    VERBATIM)
kumihimo_add_documents(embedded_views FILES views/main.kumihimo)

add_executable(embedded_host main.cpp "${embedded_source}")
add_dependencies(embedded_host embedded_views)
target_include_directories(embedded_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(embedded_host PRIVATE kumihimo::core)
# One directory for every generator, where check-embedded-views.cmake finds it.
set_target_properties(embedded_host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
