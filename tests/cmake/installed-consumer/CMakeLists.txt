cmake_minimum_required(VERSION 3.20)
project(KumihimoInstalledConsumer LANGUAGES CXX)

# An independent host of an installed Kumihimo: the prefix comes through
# CMAKE_PREFIX_PATH alone, with no source checkout and no package registry.
include(CTest)
set(KUMIHIMO_EXPECTED_VERSION "" CACHE STRING "Version the installed package must report")
if(NOT KUMIHIMO_EXPECTED_VERSION)
    message(FATAL_ERROR "Set KUMIHIMO_EXPECTED_VERSION to the installed version.")
endif()
find_package(kumihimo ${KUMIHIMO_EXPECTED_VERSION} EXACT CONFIG REQUIRED)
# A second request in the same configure is safe.
find_package(kumihimo CONFIG REQUIRED COMPONENTS core)

if(NOT kumihimo_VERSION STREQUAL KUMIHIMO_EXPECTED_VERSION OR NOT TARGET kumihimo::core)
    message(FATAL_ERROR "find_package(kumihimo) gave version '${kumihimo_VERSION}' without kumihimo::core.")
endif()
get_target_property(imported kumihimo::core IMPORTED)
if(NOT imported OR TARGET kumihimo_core)
    message(FATAL_ERROR "kumihimo::core must be the installed imported target, not a source build.")
endif()
if(TARGET kumihimo::vulkan OR TARGET kumihimo::fonts OR TARGET Vulkan::Vulkan OR TARGET harfbuzz::harfbuzz OR
   TARGET Freetype::Freetype)
    message(FATAL_ERROR "A core-only find_package must load and search for no optional component.")
endif()

add_executable(installed_consumer main.cpp)
# Deliberately no include directories, compiler features or options: the
# imported target carries every compile and link requirement.
target_link_libraries(installed_consumer PRIVATE kumihimo::core)
add_test(NAME installed_consumer COMMAND installed_consumer)
