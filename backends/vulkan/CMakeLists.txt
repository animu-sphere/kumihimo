# No dependency discovery or shader compilation occurs in a core-only configuration.
if(CMAKE_VERSION VERSION_LESS 3.23)
    message(FATAL_ERROR "The optional Vulkan module requires CMake 3.23 for SDK version discovery.")
endif()
find_package(Vulkan 1.3 REQUIRED)
include(cmake/KumihimoShaders.cmake)
kumihimo_require_slangc()
set(shader_outputs)
foreach(stage IN ITEMS vertex batch fragment image backdrop)
    set(shader_stage ${stage})
    if(stage STREQUAL "image" OR stage STREQUAL "backdrop")
        set(shader_stage fragment)
    elseif(stage STREQUAL "batch")
        set(shader_stage vertex)
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/primitive.${stage}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${KUMIHIMO_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/primitive.slang"
            -target spirv -profile spirv_1_3 -entry ${stage}Main -stage ${shader_stage}
            -fvk-use-entrypoint-name
            -o "${output}"
        DEPENDS shaders/primitive.slang shaders/primitive_common.slang VERBATIM)
    list(APPEND shader_outputs "${output}")
endforeach()
add_custom_target(kumihimo_vulkan_shaders DEPENDS ${shader_outputs})
set(KUMIHIMO_VULKAN_SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders" CACHE INTERNAL "")
set(KUMIHIMO_VULKAN_CMAKE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/cmake" CACHE INTERNAL "")
set(KUMIHIMO_VULKAN_PRIMITIVE_SHADERS ${shader_outputs} CACHE INTERNAL "")
# Built only on demand, except when installed with the package.
if(KUMIHIMO_INSTALL)
    add_executable(kumihimo_shader_parameter_manifest cmake/shader_parameter_manifest.cpp)
else()
    add_executable(kumihimo_shader_parameter_manifest EXCLUDE_FROM_ALL cmake/shader_parameter_manifest.cpp)
endif()
target_link_libraries(kumihimo_shader_parameter_manifest PRIVATE kumihimo::core)
set_target_properties(kumihimo_shader_parameter_manifest PROPERTIES EXPORT_NAME shader_parameter_manifest)
set(KUMIHIMO_SHADER_MANIFEST_TOOL kumihimo_shader_parameter_manifest CACHE INTERNAL "")

add_library(kumihimo_vulkan renderer.cpp)
add_library(kumihimo::vulkan ALIAS kumihimo_vulkan)
target_include_directories(kumihimo_vulkan PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
set_target_properties(kumihimo_vulkan PROPERTIES EXPORT_NAME vulkan)
target_link_libraries(kumihimo_vulkan PUBLIC kumihimo::core Vulkan::Vulkan)
add_dependencies(kumihimo_vulkan kumihimo_vulkan_shaders)
if(MSVC)
    target_compile_options(kumihimo_vulkan PRIVATE /W4 /permissive-)
else()
    target_compile_options(kumihimo_vulkan PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    add_executable(kumihimo_vulkan_tests ../../tests/render/vulkan_tests.cpp)
    target_link_libraries(kumihimo_vulkan_tests PRIVATE kumihimo::vulkan)
    set(probe_metadata ../../tests/render/procedural/probe.editor.json)
    foreach(fill IN ITEMS solid probe texture)
        set(metadata_options)
        if(fill STREQUAL "probe")
            set(metadata_options EDITOR_METADATA "${probe_metadata}")
        endif()
        kumihimo_add_procedural_fill(kumihimo_vulkan_test_${fill}_fill ../../tests/render/procedural/${fill}.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.${fill}.spv" ${metadata_options})
        add_dependencies(kumihimo_vulkan_tests kumihimo_vulkan_test_${fill}_fill)
    endforeach()
    foreach(shape IN ITEMS ellipse rounded probe)
        kumihimo_add_custom_shape(kumihimo_vulkan_test_${shape}_shape ../../tests/render/shapes/${shape}.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/shape.${shape}.spv")
        add_dependencies(kumihimo_vulkan_tests kumihimo_vulkan_test_${shape}_shape)
    endforeach()
    kumihimo_add_fragment_artifact(kumihimo_vulkan_test_legacy_shape ../../tests/render/shapes/legacy.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/shape.legacy.spv" shapeMain parameters.slang sdf-v1)
    add_dependencies(kumihimo_vulkan_tests kumihimo_vulkan_test_legacy_shape)
    foreach(pair IN ITEMS ellipse-solid ellipse-texture probe-probe)
        string(REPLACE "-" ";" parts "${pair}")
        list(GET parts 0 shape)
        list(GET parts 1 fill)
        set(metadata_options)
        if(fill STREQUAL "probe")
            set(metadata_options FILL_METADATA "${probe_metadata}")
        endif()
        kumihimo_add_shaped_fill(kumihimo_vulkan_test_${shape}_${fill}_shaped_fill
            ../../tests/render/shapes/${shape}.slang ../../tests/render/procedural/${fill}.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/shaped.${pair}.spv" ${metadata_options})
        add_dependencies(kumihimo_vulkan_tests kumihimo_vulkan_test_${shape}_${fill}_shaped_fill)
    endforeach()
    target_compile_definitions(kumihimo_vulkan_tests PRIVATE
        KUMIHIMO_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        KUMIHIMO_GPU_ARTIFACT_DIR="${CMAKE_CURRENT_BINARY_DIR}/artifacts")
    kumihimo_add_check(vulkan kumihimo_vulkan_tests fixture vulkan)
    # Parameters structs the manifest step must reject; needs slangc but no device.
    kumihimo_add_command_check(vulkan_shader_parameters contract vulkan ${CMAKE_COMMAND} "-DSLANGC=${KUMIHIMO_SLANGC}"
        "-DABI=${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}" "-DSCRIPT=${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_parameters.cmake"
        "-DMANIFEST_TOOL=$<TARGET_FILE:kumihimo_shader_parameter_manifest>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/shader_parameter_checks"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/render/procedural/invalid/check.cmake")
    if(KUMIHIMO_BUILD_EXAMPLES)
        target_sources(kumihimo_vulkan_tests PRIVATE
            ../../tests/render/latest_ui/viewport_toolbar.cpp
            ../../tests/render/latest_ui/grid_inspector.cpp
            ../../tests/render/latest_ui/popup_tooltip.cpp
            ../../tests/render/latest_ui/modal_dialog.cpp
            ../../tests/render/latest_ui/tree_list.cpp
            ../../tests/render/latest_ui/menu_context.cpp
            ../../examples/settings-starter/main.cpp)
        target_compile_definitions(kumihimo_vulkan_tests PRIVATE
            KUMIHIMO_EXAMPLE_LIBRARY=1 KUMIHIMO_UI_FIXTURES=1)
        if(WIN32)
            target_link_libraries(kumihimo_vulkan_tests PRIVATE user32 gdi32)
        endif()
        kumihimo_add_check(vulkan_ui kumihimo_vulkan_tests fixture vulkan --latest-ui)
        set_tests_properties(vulkan_ui PROPERTIES TIMEOUT 300)
    endif()
    if(MSVC)
        target_compile_options(kumihimo_vulkan_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(kumihimo_vulkan_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
# Win32 example host: window, OS input, DPI, swapchain and presentation stay outside the backend.
if(WIN32 AND KUMIHIMO_BUILD_EXAMPLES)
    add_executable(kumihimo_vulkan_menu ../../examples/vulkan-menu/main.cpp)
    target_link_libraries(kumihimo_vulkan_menu PRIVATE kumihimo::vulkan xinput dinput8 dxguid dwmapi wtsapi32)
    kumihimo_add_procedural_fill(kumihimo_vulkan_menu_aurora ../../examples/vulkan-menu/shaders/aurora.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.aurora.spv"
        EDITOR_METADATA ../../examples/vulkan-menu/shaders/aurora.editor.json)
    kumihimo_add_custom_shape(kumihimo_vulkan_menu_blob ../../examples/vulkan-menu/shaders/blob.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/shape.blob.spv"
        EDITOR_METADATA ../../examples/vulkan-menu/shaders/blob.editor.json)
    kumihimo_add_procedural_fill(kumihimo_vulkan_menu_mosaic ../../examples/vulkan-menu/shaders/mosaic.slang
        "${CMAKE_CURRENT_BINARY_DIR}/shaders/procedural.mosaic.spv"
        EDITOR_METADATA ../../examples/vulkan-menu/shaders/mosaic.editor.json)
    kumihimo_add_shaped_fill(kumihimo_vulkan_menu_badge ../../examples/vulkan-menu/shaders/blob.slang
        ../../examples/vulkan-menu/shaders/aurora.slang "${CMAKE_CURRENT_BINARY_DIR}/shaders/shaped.blob-aurora.spv"
        SHAPE_METADATA ../../examples/vulkan-menu/shaders/blob.editor.json
        FILL_METADATA ../../examples/vulkan-menu/shaders/aurora.editor.json)
    # The menu's artifacts alone, which --hot-reload rebuilds while the executable runs.
    add_custom_target(kumihimo_vulkan_menu_shaders DEPENDS kumihimo_vulkan_menu_aurora kumihimo_vulkan_menu_blob
        kumihimo_vulkan_menu_mosaic kumihimo_vulkan_menu_badge)
    add_dependencies(kumihimo_vulkan_menu kumihimo_vulkan_menu_shaders)
    get_filename_component(menu_source_dir ../../examples/vulkan-menu ABSOLUTE)
    target_compile_definitions(kumihimo_vulkan_menu PRIVATE
        KUMIHIMO_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        KUMIHIMO_GPU_ARTIFACT_DIR="${CMAKE_CURRENT_BINARY_DIR}/artifacts"
        KUMIHIMO_HOT_RELOAD_VARIANT_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders/hot-reload"
        KUMIHIMO_MENU_SOURCE_DIR="${menu_source_dir}"
        KUMIHIMO_SHADER_SOURCE_DIR="${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}"
        KUMIHIMO_CMAKE_COMMAND="${CMAKE_COMMAND}"
        KUMIHIMO_BUILD_DIR="${CMAKE_BINARY_DIR}"
        KUMIHIMO_BUILD_CONFIG="$<CONFIG>")
    if(MSVC)
        target_compile_options(kumihimo_vulkan_menu PRIVATE /W4 /permissive-)
    endif()
    # --performance draws its text with the embedded fonts. Those modules are added after this one, so their targets
    # are named here and resolved at generation.
    if(KUMIHIMO_BUILD_FONTS_BUILTIN AND KUMIHIMO_BUILD_DEFAULT_FONTS)
        target_link_libraries(kumihimo_vulkan_menu PRIVATE kumihimo::fonts_builtin kumihimo::default_fonts)
        target_compile_definitions(kumihimo_vulkan_menu PRIVATE KUMIHIMO_MENU_PERFORMANCE=1)
    endif()
    # Times the UI Kit's screen and the menu offscreen, with the reference applications' benchmark report.
    get_filename_component(ui_kit_dir ../../examples/ui-kit ABSOLUTE)
    add_executable(kumihimo_vulkan_benchmark benchmark/main.cpp ../../examples/ui-kit/main.cpp)
    target_link_libraries(kumihimo_vulkan_benchmark PRIVATE kumihimo::vulkan kumihimo_benchmark kumihimo::snapshot)
    target_compile_definitions(kumihimo_vulkan_benchmark PRIVATE KUMIHIMO_EXAMPLE_LIBRARY=1
        UI_KIT_VIEW="${ui_kit_dir}/ui-kit.kumihimo"
        UI_KIT_APP_VIEW="${ui_kit_dir}/app-screen.kumihimo"
        UI_KIT_APP_STYLES="${ui_kit_dir}/app-screen.style.kumihimo"
        UI_KIT_THEMES="${ui_kit_dir}/themes.kumihimo"
        KUMIHIMO_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        KUMIHIMO_MENU_SOURCE_DIR="${menu_source_dir}")
    add_dependencies(kumihimo_vulkan_benchmark kumihimo_vulkan_menu_shaders)
    if(MSVC)
        target_compile_options(kumihimo_vulkan_benchmark PRIVATE /W4 /permissive-)
    endif()
    if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
        kumihimo_add_check(vulkan_benchmark kumihimo_vulkan_benchmark fixture vulkan
            --validate --benchmark all --warmup 0 --samples 2 --profile)
        if(KUMIHIMO_BUILD_FONTS_BUILTIN AND KUMIHIMO_BUILD_DEFAULT_FONTS)
            kumihimo_add_check(vulkan_menu_performance kumihimo_vulkan_menu native vulkan --performance-smoke)
            set_tests_properties(vulkan_menu_performance PROPERTIES RESOURCE_LOCK native_menu)
        endif()
        kumihimo_add_check(vulkan_menu_smoke kumihimo_vulkan_menu native vulkan
            --smoke --record-clock "${CMAKE_CURRENT_BINARY_DIR}/vulkan-menu-clock-$<CONFIG>.json")
        set_tests_properties(vulkan_menu_smoke PROPERTIES RESOURCE_LOCK native_menu)
        # A flat backdrop the hot reload smoke writes over its copy of the aurora artifact.
        kumihimo_add_procedural_fill(kumihimo_vulkan_menu_hot_reload_variant
            ../../examples/vulkan-menu/smoke/aurora_flat.slang
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/hot-reload/procedural.aurora.spv"
            EDITOR_METADATA ../../examples/vulkan-menu/smoke/aurora_flat.editor.json)
        add_dependencies(kumihimo_vulkan_menu kumihimo_vulkan_menu_hot_reload_variant)
        kumihimo_add_check(vulkan_menu_hot_reload kumihimo_vulkan_menu native vulkan
            --hot-reload-smoke "${CMAKE_CURRENT_BINARY_DIR}/hot-reload-$<CONFIG>")
        set_tests_properties(vulkan_menu_hot_reload PROPERTIES RESOURCE_LOCK native_menu)
        # Edits a copy of the menu's UI document while it runs.
        kumihimo_add_check(vulkan_menu_ui_reload kumihimo_vulkan_menu native vulkan
            --ui-reload-smoke "${CMAKE_CURRENT_BINARY_DIR}/ui-reload-$<CONFIG>")
        set_tests_properties(vulkan_menu_ui_reload PROPERTIES RESOURCE_LOCK native_menu)
    endif()
endif()
