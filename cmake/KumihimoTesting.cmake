# Registers every Kumihimo check. testing/TestRegistration.cmake, included
# before the optional modules, defines the CI suites and registration functions;
# each file below registers one suite's checks. They are included rather than
# added as subdirectories, so output paths and CTest working directories stay
# those of the top-level build.
include(${CMAKE_CURRENT_LIST_DIR}/testing/ContractTests.cmake)
if(KUMIHIMO_BUILD_EXAMPLES)
    include(${CMAKE_CURRENT_LIST_DIR}/testing/ExampleTests.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/testing/InspectorTests.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/testing/FixtureTests.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/testing/NativeTests.cmake)
endif()
include(${PROJECT_SOURCE_DIR}/tests/cmake/register.cmake)
# Fails configure on any test registered without a suite and writes the manifest.
kumihimo_finish_check_registration()
