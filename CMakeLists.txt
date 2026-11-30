cmake_minimum_required(VERSION 3.20)
# VERSION is the single release version source; cmake/release.cmake checks tags against it.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION KUMIHIMO_VERSION LIMIT_COUNT 1)
if(NOT KUMIHIMO_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must contain one MAJOR.MINOR.PATCH value, found '${KUMIHIMO_VERSION}'")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION)
project(Kumihimo VERSION ${KUMIHIMO_VERSION} LANGUAGES CXX)

# Include target definitions in this directory to preserve build output paths
# and CTest working directories for standalone and embedded consumers.
include(cmake/KumihimoOptions.cmake)
include(cmake/KumihimoCore.cmake)
if(KUMIHIMO_BUILD_TOOLS)
    include(cmake/KumihimoTools.cmake)
endif()
if(KUMIHIMO_BUILD_EXAMPLES)
    include(cmake/KumihimoExamples.cmake)
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    # Before the optional modules, which register their checks through it.
    include(cmake/testing/TestRegistration.cmake)
endif()
if(KUMIHIMO_BUILD_VULKAN)
    add_subdirectory(backends/vulkan)
endif()
if(KUMIHIMO_BUILD_FONTS)
    add_subdirectory(modules/fonts)
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    include(cmake/KumihimoTesting.cmake)
endif()
# Last, so it sees every target defined above.
include(cmake/KumihimoPrecompiledHeaders.cmake)
