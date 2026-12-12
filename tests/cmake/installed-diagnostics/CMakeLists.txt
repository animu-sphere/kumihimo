cmake_minimum_required(VERSION 3.20)
# What find_package(kumihimo) reports for requests an installed prefix cannot
# satisfy. Needs no compiler: each request is made QUIET and its result checked.
project(KumihimoInstalledDiagnostics LANGUAGES NONE)
set(KUMIHIMO_EXPECTED_VERSION "" CACHE STRING "Version the installed package must report")
if(NOT KUMIHIMO_EXPECTED_VERSION)
    message(FATAL_ERROR "Set KUMIHIMO_EXPECTED_VERSION to the installed version.")
endif()

set(problems "")
# Fails unless the last find_package(kumihimo) failed with a message containing text.
function(expect_rejected request text)
    if(kumihimo_FOUND)
        set(problems ${problems} "${request} was found" PARENT_SCOPE)
        return()
    endif()
    string(FIND "${kumihimo_NOT_FOUND_MESSAGE}" "${text}" at)
    if(at EQUAL -1)
        set(problems ${problems} "${request} said '${kumihimo_NOT_FOUND_MESSAGE}', expected '${text}'" PARENT_SCOPE)
    endif()
endfunction()

find_package(kumihimo CONFIG QUIET COMPONENTS banana)
expect_rejected("COMPONENTS banana" "'banana' is not a kumihimo component")
# Known components this prefix does not hold.
foreach(component IN ITEMS vulkan fonts)
    find_package(kumihimo CONFIG QUIET COMPONENTS ${component})
    expect_rejected("COMPONENTS ${component}" "component '${component}' was not installed")
endforeach()
# A missing optional component leaves the package found.
find_package(kumihimo CONFIG QUIET COMPONENTS core OPTIONAL_COMPONENTS vulkan banana)
if(NOT kumihimo_FOUND OR NOT kumihimo_core_FOUND OR kumihimo_vulkan_FOUND OR kumihimo_banana_FOUND)
    list(APPEND problems "OPTIONAL_COMPONENTS vulkan banana changed what was found")
endif()

# ExactVersion: any other requested version is unsuitable.
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$" parts "${KUMIHIMO_EXPECTED_VERSION}")
math(EXPR next_patch "${CMAKE_MATCH_3} + 1")
foreach(version IN ITEMS "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${next_patch}" "0.0.1")
    find_package(kumihimo ${version} CONFIG QUIET)
    if(kumihimo_FOUND)
        list(APPEND problems "version ${version} was accepted by ${KUMIHIMO_EXPECTED_VERSION}")
    endif()
endforeach()

find_package(kumihimo ${KUMIHIMO_EXPECTED_VERSION} EXACT CONFIG QUIET)
if(NOT kumihimo_FOUND OR NOT TARGET kumihimo::core)
    list(APPEND problems "the installed version ${KUMIHIMO_EXPECTED_VERSION} was not found")
endif()

if(problems)
    list(JOIN problems "\n  " report)
    message(FATAL_ERROR "find_package(kumihimo) diagnostics:\n  ${report}")
endif()
message(STATUS "find_package(kumihimo) diagnostics passed")
