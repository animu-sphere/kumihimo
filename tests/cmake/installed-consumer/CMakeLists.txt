cmake_minimum_required(VERSION 3.20)
project(KumihimoInstalledConsumer LANGUAGES CXX)

# An independent host of an installed Kumihimo: the prefix comes through
# CMAKE_PREFIX_PATH alone, with no source checkout and no package registry.
include(CTest)
set(KUMIHIMO_EXPECTED_VERSION "" CACHE STRING "Version the installed package must report")
set(KUMIHIMO_EXPECTED_PREFIX "" CACHE PATH "Prefix the installed package must come from")
set(KUMIHIMO_CONSUMER_COMPONENTS "" CACHE STRING "Optional components to require and link, comma-separated: vulkan, fonts, fonts_builtin, tools")
string(REPLACE "," ";" KUMIHIMO_CONSUMER_COMPONENTS "${KUMIHIMO_CONSUMER_COMPONENTS}")
option(KUMIHIMO_EXPECT_BUNDLED_FONTS "The fonts component must carry its own HarfBuzz and FreeType" OFF)
if(NOT KUMIHIMO_EXPECTED_VERSION)
    message(FATAL_ERROR "Set KUMIHIMO_EXPECTED_VERSION to the installed version.")
endif()
find_package(kumihimo ${KUMIHIMO_EXPECTED_VERSION} EXACT CONFIG REQUIRED)
# A second request in the same configure is safe, and adds the components.
find_package(kumihimo CONFIG REQUIRED COMPONENTS core ${KUMIHIMO_CONSUMER_COMPONENTS})

# The package under test, not one a kept cache or another location supplies.
# A toolchain such as vcpkg's adds its own entries to CMAKE_PREFIX_PATH.
if(NOT KUMIHIMO_EXPECTED_PREFIX)
    message(FATAL_ERROR "Set KUMIHIMO_EXPECTED_PREFIX to the installed prefix.")
endif()
file(TO_CMAKE_PATH "${KUMIHIMO_EXPECTED_PREFIX}" prefix)
string(FIND "${kumihimo_DIR}" "${prefix}/" at)
if(NOT at EQUAL 0)
    message(FATAL_ERROR "find_package(kumihimo) used ${kumihimo_DIR}, outside the package under test ${prefix}.")
endif()
if(NOT kumihimo_VERSION STREQUAL KUMIHIMO_EXPECTED_VERSION OR NOT TARGET kumihimo::core)
    message(FATAL_ERROR "find_package(kumihimo) gave version '${kumihimo_VERSION}' without kumihimo::core.")
endif()
foreach(target IN ITEMS core vulkan fonts fonts_builtin snapshot)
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
if(NOT "fonts_builtin" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS AND TARGET kumihimo::fonts_builtin)
    message(FATAL_ERROR "find_package(kumihimo) loaded fonts_builtin unrequested.")
endif()
if(NOT "tools" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS AND (TARGET kumihimo::snapshot OR TARGET kumihimo::view_cli))
    message(FATAL_ERROR "find_package(kumihimo) loaded tools unrequested.")
endif()

add_executable(installed_consumer main.cpp)
# Deliberately no include directories, compiler features or options: the
# imported targets carry every compile and link requirement.
target_link_libraries(installed_consumer PRIVATE kumihimo::core)
add_test(NAME installed_consumer COMMAND installed_consumer)
if("vulkan" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    add_executable(installed_vulkan_consumer vulkan.cpp)
    target_link_libraries(installed_vulkan_consumer PRIVATE kumihimo::vulkan)
    # The installed host shader functions compile against the installed ABI;
    # editor metadata runs the installed manifest tool.
    set(shaders "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    kumihimo_add_procedural_fill(installed_consumer_fill consumer_fill.slang "${shaders}/fill.spv"
        EDITOR_METADATA consumer_fill.editor.json)
    kumihimo_add_shaped_fill(installed_consumer_shaped consumer_shape.slang consumer_fill.slang "${shaders}/shaped.spv")
    add_dependencies(installed_vulkan_consumer installed_consumer_fill installed_consumer_shaped)
    string(FIND "${kumihimo_VULKAN_SHADER_DIR}" "${prefix}/" at)
    if(NOT at EQUAL 0)
        message(FATAL_ERROR "kumihimo_VULKAN_SHADER_DIR is outside the package: ${kumihimo_VULKAN_SHADER_DIR}")
    endif()
    target_compile_definitions(installed_vulkan_consumer PRIVATE
        KUMIHIMO_PRIMITIVE_SHADER_DIR="${kumihimo_VULKAN_SHADER_DIR}" KUMIHIMO_CONSUMER_SHADER_DIR="${shaders}")
    add_test(NAME installed_vulkan_consumer COMMAND installed_vulkan_consumer)
endif()
if("tools" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    add_executable(installed_tools_consumer tools.cpp)
    target_link_libraries(installed_tools_consumer PRIVATE kumihimo::snapshot)
    # The installed kumihimo_add_documents checks the view and its import with the installed kumihimo_view and
    # writes them into this build, where the consumer loads them.
    kumihimo_add_documents(installed_tools_consumer FILES views/consumer.kumihimo)
    target_compile_definitions(installed_tools_consumer PRIVATE
        KUMIHIMO_CONSUMER_DOCUMENTS="$<TARGET_PROPERTY:installed_tools_consumer,KUMIHIMO_DOCUMENT_DIR>")
    add_test(NAME installed_tools_consumer COMMAND installed_tools_consumer)
    # The installed executables run from the prefix through their imported targets.
    add_test(NAME installed_view_cli COMMAND kumihimo::view_cli schema)
    set_tests_properties(installed_view_cli PROPERTIES PASS_REGULAR_EXPRESSION "\"widgets\"")
    add_test(NAME installed_snapshot_cli COMMAND kumihimo::snapshot_cli --help)
endif()
if("fonts" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    # A bundling prefix links its own static libraries; otherwise the host's
    # HarfBuzz and FreeType packages serve the link.
    if(KUMIHIMO_EXPECT_BUNDLED_FONTS)
        if(NOT kumihimo_fonts_BUNDLED OR NOT TARGET kumihimo::font_dependencies OR
           TARGET harfbuzz::harfbuzz OR TARGET Freetype::Freetype OR TARGET freetype)
            message(FATAL_ERROR "The fonts component must resolve its bundled libraries without searching for any.")
        endif()
        # Binary copies carry their license notices.
        foreach(license IN ITEMS harfbuzz freetype)
            if(NOT EXISTS "${prefix}/share/kumihimo/licenses/${license}.txt")
                message(FATAL_ERROR "The bundled ${license} library has no license text in ${prefix}/share/kumihimo/licenses.")
            endif()
        endforeach()
    elseif(kumihimo_fonts_BUNDLED OR NOT TARGET harfbuzz::harfbuzz)
        message(FATAL_ERROR "The fonts component must link the HarfBuzz and FreeType packages the host found.")
    endif()
    add_executable(installed_fonts_consumer fonts.cpp)
    target_link_libraries(installed_fonts_consumer PRIVATE kumihimo::fonts)
    add_test(NAME installed_fonts_consumer COMMAND installed_fonts_consumer)
endif()
if("fonts_builtin" IN_LIST KUMIHIMO_CONSUMER_COMPONENTS)
    add_executable(installed_fonts_builtin_consumer fonts_builtin.cpp)
    target_link_libraries(installed_fonts_builtin_consumer PRIVATE kumihimo::fonts_builtin)
    add_test(NAME installed_fonts_builtin_consumer COMMAND installed_fonts_builtin_consumer)
endif()
