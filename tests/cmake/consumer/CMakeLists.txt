cmake_minimum_required(VERSION 3.20)
project(KumihimoSourceConsumer LANGUAGES CXX)

# A host's tests must stay enabled without pulling in Kumihimo's development
# targets. Do not set Kumihimo's test/example options: check embedded defaults.
include(CTest)
if(NOT BUILD_TESTING)
    message(FATAL_ERROR "This fixture requires the host's BUILD_TESTING=ON.")
endif()
set(KUMIHIMO_SOURCE_DIR "" CACHE PATH "Existing Kumihimo checkout (no network acquisition)")
set(KUMIHIMO_IMPORT_MODE "add_subdirectory" CACHE STRING "add_subdirectory or FetchContent")
option(CONSUMER_WITH_VULKAN "Link the optional Vulkan backend" OFF)
set(KUMIHIMO_BUILD_VULKAN ${CONSUMER_WITH_VULKAN} CACHE BOOL "" FORCE)
set(KUMIHIMO_BUILD_FONTS OFF CACHE BOOL "" FORCE)
if(NOT EXISTS "${KUMIHIMO_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Set KUMIHIMO_SOURCE_DIR to an existing Kumihimo checkout.")
endif()

if(KUMIHIMO_IMPORT_MODE STREQUAL "add_subdirectory")
    add_subdirectory("${KUMIHIMO_SOURCE_DIR}" kumihimo)
elseif(KUMIHIMO_IMPORT_MODE STREQUAL "FetchContent")
    include(FetchContent)
    FetchContent_Declare(kumihimo SOURCE_DIR "${KUMIHIMO_SOURCE_DIR}")
    FetchContent_MakeAvailable(kumihimo)
else()
    message(FATAL_ERROR "Use add_subdirectory or FetchContent for KUMIHIMO_IMPORT_MODE.")
endif()

if(NOT BUILD_TESTING OR NOT CMAKE_PROJECT_NAME STREQUAL "KumihimoSourceConsumer")
    message(FATAL_ERROR "Kumihimo changed the host's testing or project ownership.")
endif()
if(KUMIHIMO_BUILD_TESTING OR KUMIHIMO_BUILD_EXAMPLES OR KUMIHIMO_BUILD_TOOLS OR KUMIHIMO_INSTALL OR TARGET kumihimo_snapshot OR
   TARGET kumihimo_pr_tests OR TARGET kumihimo_fixture_tests OR TARGET kumihimo_wide_tests OR TARGET kumihimo_suite_core OR
   TARGET kumihimo_document_tests OR TARGET kumihimo_first_app OR TARGET kumihimo_vulkan_tests OR
   TARGET kumihimo_vulkan_menu OR TARGET kumihimo_fonts)
    message(FATAL_ERROR "Embedded defaults must exclude Kumihimo tests/examples/tools, install rules and fonts.")
endif()
if(NOT CONSUMER_WITH_VULKAN AND (TARGET kumihimo::vulkan OR TARGET Vulkan::Vulkan OR KUMIHIMO_SLANGC))
    message(FATAL_ERROR "Core-only consumption must perform no Vulkan/Slang discovery.")
endif()

add_executable(source_consumer main.cpp)
# Deliberately no manual include directories, compiler features or dependencies.
# The public alias must carry every compile and link requirement.
target_link_libraries(source_consumer PRIVATE kumihimo::core)
add_test(NAME source_consumer COMMAND source_consumer)
if(CONSUMER_WITH_VULKAN)
    add_executable(vulkan_consumer vulkan.cpp)
    target_link_libraries(vulkan_consumer PRIVATE kumihimo::vulkan)
    add_test(NAME vulkan_consumer COMMAND vulkan_consumer)
endif()
