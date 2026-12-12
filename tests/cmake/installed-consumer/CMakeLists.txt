cmake_minimum_required(VERSION 3.20)
project(KumihimoInstalledConsumer LANGUAGES CXX)

# An independent host of an installed Kumihimo: the prefix comes through
# CMAKE_PREFIX_PATH alone, with no source checkout and no package registry.
include(CTest)
set(KUMIHIMO_EXPECTED_VERSION "" CACHE STRING "Version the installed package must report")
set(KUMIHIMO_CONSUMER_COMPONENTS "" CACHE STRING "Optional components to require and link, comma-separated: vulkan, fonts")
string(REPLACE "," ";" KUMIHIMO_CONSUMER_COMPONENTS "${KUMIHIMO_CONSUMER_COMPONENTS}")
if(NOT KUMIHIMO_EXPECTED_VERSION)
    message(FATAL_ERROR "Set KUMIHIMO_EXPECTED_VERSION to the installed version.")
endif()
find_package(kumihimo ${KUMIHIMO_EXPECTED_VERSION} EXACT CONFIG REQUIRED)
# A second request in the same configure is safe, and adds the components.
find_package(kumihimo CONFIG REQUIRED COMPONENTS core ${KUMIHIMO_CONSUMER_COMPONENTS})

if(NOT kumihimo_VERSION STREQUAL KUMIHIMO_EXPECTED_VERSION OR NOT TARGET kumihimo::core)
    message(FATAL_ERROR "find_package(kumihimo) gave version '${kumihimo_VERSION}' without kumihimo::core.")
endif()
foreach(target IN ITEMS core vulkan fonts)
    if(TARGET kumihimo::${target})
        get_target_property(imported kumihimo::${target} IMPORTED)
        if(NOT imported OR TARGET kumihimo_${target})
            message(FATAL_ERROR "kumihimo::${target} must be the installed imported target, not a source build.")
        endif()
    endif()
endforeach()
# A component nobody asked for is neither loaded nor searched for.
if(NOT "vulkan" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS AND (TARGET kumihimo::vulkan OR TARGET Vulkan::Vulkan))
    message(FATAL_ERROR "find_package(kumihimo) loaded or searched for vulkan unrequested.")
endif()
if(NOT "fonts" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS AND
   (TARGET kumihimo::fonts OR TARGET harfbuzz::harfbuzz OR TARGET Freetype::Freetype))
    message(FATAL_ERROR "find_package(kumihimo) loaded or searched for fonts unrequested.")
endif()

add_executable(installed_consumer main.cpp)
# Deliberately no include directories, compiler features or options: the
# imported targets carry every compile and link requirement.
target_link_libraries(installed_consumer PRIVATE kumihimo::core)
add_test(NAME installed_consumer COMMAND installed_consumer)
if("vulkan" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    add_executable(installed_vulkan_consumer vulkan.cpp)
    target_link_libraries(installed_vulkan_consumer PRIVATE kumihimo::vulkan)
    add_test(NAME installed_vulkan_consumer COMMAND installed_vulkan_consumer)
endif()
if("fonts" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    add_executable(installed_fonts_consumer fonts.cpp)
    target_link_libraries(installed_fonts_consumer PRIVATE kumihimo::fonts)
    add_test(NAME installed_fonts_consumer COMMAND installed_fonts_consumer)
endif()
