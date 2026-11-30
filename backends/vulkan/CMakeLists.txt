# No dependency discovery or shader compilation occurs in a core-only configuration.
if(CMAKE_VERSION VERSION_LESS 3.23)
    message(FATAL_ERROR "The optional Vulkan module requires CMake 3.23 for SDK version discovery.")
endif()
find_package(Vulkan 1.3 REQUIRED)
find_program(TESSERA_SLANGC NAMES slangc HINTS "$ENV{VULKAN_SDK}/Bin")
if(NOT TESSERA_SLANGC)
    message(FATAL_ERROR "Vulkan requires slangc 2026.8; set TESSERA_SLANGC to the installed compiler.")
endif()
execute_process(COMMAND "${TESSERA_SLANGC}" -version
    OUTPUT_VARIABLE slang_version ERROR_VARIABLE slang_error RESULT_VARIABLE slang_result
    OUTPUT_STRIP_TRAILING_WHITESPACE)
string(STRIP "${slang_version}${slang_error}" slang_version)
if(NOT slang_result EQUAL 0 OR NOT slang_version STREQUAL "2026.8")
    message(FATAL_ERROR "Expected slangc 2026.8, got '${slang_version}' ${slang_error}")
endif()
set(shader_outputs)
foreach(stage IN ITEMS vertex batch fragment image)
    set(shader_stage ${stage})
    if(stage STREQUAL "image")
        set(shader_stage fragment)
    elseif(stage STREQUAL "batch")
        set(shader_stage vertex)
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/primitive.${stage}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${TESSERA_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/primitive.slang"
            -target spirv -profile spirv_1_3 -entry ${stage}Main -stage ${shader_stage}
            -fvk-use-entrypoint-name
            -o "${output}"
        DEPENDS shaders/primitive.slang shaders/primitive_common.slang VERBATIM)
    list(APPEND shader_outputs "${output}")
endforeach()
add_custom_target(tessera_vulkan_shaders DEPENDS ${shader_outputs})
set(TESSERA_VULKAN_SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders" CACHE INTERNAL "")
set(TESSERA_VULKAN_CMAKE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/cmake" CACHE INTERNAL "")
# Compiles one host shader module against an ABI header in shaders/ to a SPIR-V fragment artifact and
# reflects its Parameters struct into a parameter manifest beside it: <output> with its .spv
# extension replaced by .parameters.json (see shaders/parameters.slang and cmake/shader_parameters.cmake).
function(tessera_add_fragment_artifact target source output entry header profile)
    get_filename_component(source "${source}" ABSOLUTE)
    get_filename_component(directory "${output}" DIRECTORY)
    string(REGEX REPLACE "[.]spv$" "" stem "${output}")
    set(abi "${TESSERA_VULKAN_SHADER_SOURCE_DIR}")
    set(script "${TESSERA_VULKAN_CMAKE_DIR}/shader_parameters.cmake")
    add_custom_command(OUTPUT "${output}" "${stem}.parameters.json"
        BYPRODUCTS "${stem}.reflection.json"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${directory}"
        COMMAND "${TESSERA_SLANGC}" "${source}" -I "${abi}"
            -target spirv -profile spirv_1_3 -entry ${entry} -stage fragment
            -fvk-use-entrypoint-name
            -o "${output}" -reflection-json "${stem}.reflection.json"
        COMMAND ${CMAKE_COMMAND} "-DREFLECTION=${stem}.reflection.json" "-DMANIFEST=${stem}.parameters.json"
            "-DPROFILE=${profile}" "-DSOURCE=${source}" -P "${script}"
        DEPENDS "${source}" "${abi}/${header}" "${abi}/parameters.slang" "${abi}/primitive_common.slang" "${script}"
        VERBATIM)
    add_custom_target(${target} DEPENDS "${output}" "${stem}.parameters.json")
endfunction()
# Compiles one Slang procedural fill (fill-v1 ABI in shaders/procedural.slang) to a SPIR-V fragment
# artifact exposing `proceduralMain` and its parameter manifest; the host loads the manifest with
# load_shader_parameters and passes both to register_procedural_fill.
function(tessera_add_procedural_fill target source output)
    tessera_add_fragment_artifact(${target} "${source}" "${output}" proceduralMain procedural.slang fill-v1)
endfunction()
# Compiles one Slang custom shape (sdf-v1 ABI in shaders/shape.slang) to a SPIR-V fragment artifact
# exposing `shapeMain` and its parameter manifest; the host passes both to register_custom_shape.
function(tessera_add_custom_shape target source output)
    tessera_add_fragment_artifact(${target} "${source}" "${output}" shapeMain shape.slang sdf-v1)
endfunction()
add_library(tessera_vulkan renderer.cpp)
add_library(tessera::vulkan ALIAS tessera_vulkan)
target_include_directories(tessera_vulkan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(tessera_vulkan PUBLIC tessera::core Vulkan::Vulkan)
add_dependencies(tessera_vulkan tessera_vulkan_shaders)
if(MSVC)
    target_compile_options(tessera_vulkan PRIVATE /W4 /permissive-)
else()
    target_compile_options(tessera_vulkan PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(BUILD_TESTING AND TESSERA_BUILD_TESTING)
    add_executable(tessera_vulkan_tests ../../tests/render/vulkan_tests.cpp)
    target_link_libraries(tessera_vulkan_tests PRIVATE tessera::vulkan)
    foreach(fill IN ITEMS solid probe texture)
        tessera_add_procedural_fill(tessera_vulkan_test_${fill}_fill ../../tests/render/procedural/${fill}.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.${fill}.spv")
        add_dependencies(tessera_vulkan_tests tessera_vulkan_test_${fill}_fill)
    endforeach()
    foreach(shape IN ITEMS ellipse rounded probe)
        tessera_add_custom_shape(tessera_vulkan_test_${shape}_shape ../../tests/render/shapes/${shape}.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/shape.${shape}.spv")
        add_dependencies(tessera_vulkan_tests tessera_vulkan_test_${shape}_shape)
    endforeach()
    target_compile_definitions(tessera_vulkan_tests PRIVATE
        TESSERA_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        TESSERA_GPU_ARTIFACT_DIR="${CMAKE_CURRENT_BINARY_DIR}/artifacts")
    tessera_add_check(vulkan tessera_vulkan_tests fixture vulkan)
    # Parameters structs the manifest step must reject; needs slangc but no device.
    tessera_add_command_check(vulkan_shader_parameters contract vulkan ${CMAKE_COMMAND} "-DSLANGC=${TESSERA_SLANGC}"
        "-DABI=${TESSERA_VULKAN_SHADER_SOURCE_DIR}" "-DSCRIPT=${TESSERA_VULKAN_CMAKE_DIR}/shader_parameters.cmake"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/shader_parameter_checks"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/render/procedural/invalid/check.cmake")
    if(TESSERA_BUILD_EXAMPLES)
        target_sources(tessera_vulkan_tests PRIVATE
            ../../examples/viewport-toolbar/main.cpp
            ../../examples/grid-inspector/main.cpp
            ../../examples/popup-tooltip/main.cpp
            ../../examples/modal-dialog/main.cpp
            ../../examples/tree-list/main.cpp
            ../../examples/menu-context/main.cpp
            ../../examples/settings-starter/main.cpp)
        target_compile_definitions(tessera_vulkan_tests PRIVATE
            TESSERA_EXAMPLE_LIBRARY=1 TESSERA_UI_FIXTURES=1)
        if(WIN32)
            target_link_libraries(tessera_vulkan_tests PRIVATE user32 gdi32)
        endif()
        tessera_add_check(vulkan_ui tessera_vulkan_tests fixture vulkan --latest-ui)
        set_tests_properties(vulkan_ui PROPERTIES TIMEOUT 300)
    endif()
    if(MSVC)
        target_compile_options(tessera_vulkan_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(tessera_vulkan_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
# Win32 example host: window, OS input, DPI, swapchain and presentation stay outside the backend.
if(WIN32 AND TESSERA_BUILD_EXAMPLES)
    add_executable(tessera_vulkan_menu ../../examples/vulkan-menu/main.cpp)
    target_link_libraries(tessera_vulkan_menu PRIVATE tessera::vulkan xinput dinput8 dxguid)
    tessera_add_procedural_fill(tessera_vulkan_menu_aurora ../../examples/vulkan-menu/aurora.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.aurora.spv")
    tessera_add_custom_shape(tessera_vulkan_menu_blob ../../examples/vulkan-menu/blob.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/shape.blob.spv")
    tessera_add_procedural_fill(tessera_vulkan_menu_mosaic ../../examples/vulkan-menu/mosaic.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.mosaic.spv")
    add_dependencies(tessera_vulkan_menu tessera_vulkan_menu_aurora tessera_vulkan_menu_blob tessera_vulkan_menu_mosaic)
    target_compile_definitions(tessera_vulkan_menu PRIVATE
        TESSERA_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        TESSERA_GPU_ARTIFACT_DIR="${CMAKE_CURRENT_BINARY_DIR}/artifacts")
    if(MSVC)
        target_compile_options(tessera_vulkan_menu PRIVATE /W4 /permissive-)
    endif()
    if(BUILD_TESTING AND TESSERA_BUILD_TESTING)
        tessera_add_check(vulkan_menu_smoke tessera_vulkan_menu native vulkan --smoke)
        set_tests_properties(vulkan_menu_smoke PROPERTIES RESOURCE_LOCK native_menu)
    endif()
endif()
