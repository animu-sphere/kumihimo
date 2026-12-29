# Host shader functions of the Vulkan backend: compile a host's Slang module
# against the backend's shader ABI into a SPIR-V artifact with its parameter
# manifest. Included by backends/vulkan/CMakeLists.txt in a source build and by
# the installed vulkan package component; each sets, before including it:
#   KUMIHIMO_VULKAN_SHADER_SOURCE_DIR  the ABI .slang headers
#   KUMIHIMO_VULKAN_CMAKE_DIR          the directory holding shader_parameters.cmake and shader_handles.cmake
#   KUMIHIMO_SHADER_MANIFEST_TOOL      the manifest tool target
# KUMIHIMO_SLANGC names slangc 2026.8; when unset, the first function call finds
# it on PATH or under $ENV{VULKAN_SDK}/Bin and checks its version.
include_guard(GLOBAL)

function(kumihimo_require_slangc)
    get_property(checked GLOBAL PROPERTY KUMIHIMO_SLANGC_CHECKED)
    if(checked)
        return()
    endif()
    find_program(KUMIHIMO_SLANGC NAMES slangc HINTS "$ENV{VULKAN_SDK}/Bin")
    if(NOT KUMIHIMO_SLANGC)
        message(FATAL_ERROR "Kumihimo shader functions need slangc 2026.8; set KUMIHIMO_SLANGC to the installed compiler.")
    endif()
    execute_process(COMMAND "${KUMIHIMO_SLANGC}" -version
        OUTPUT_VARIABLE version ERROR_VARIABLE error RESULT_VARIABLE result OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(STRIP "${version}${error}" version)
    if(NOT result EQUAL 0 OR NOT version STREQUAL "2026.8")
        message(FATAL_ERROR "Kumihimo shader functions expect slangc 2026.8, got '${version}' from ${KUMIHIMO_SLANGC}")
    endif()
    set_property(GLOBAL PROPERTY KUMIHIMO_SLANGC_CHECKED TRUE)
endfunction()

function(kumihimo_shader_metadata_options path out_options out_dependencies)
    if(NOT path)
        set(${out_options} "" PARENT_SCOPE)
        set(${out_dependencies} "" PARENT_SCOPE)
        return()
    endif()
    get_filename_component(path "${path}" ABSOLUTE)
    set(${out_options} "-DEDITOR_METADATA=${path}"
        "-DMANIFEST_TOOL=$<TARGET_FILE:${KUMIHIMO_SHADER_MANIFEST_TOOL}>" PARENT_SCOPE)
    set(${out_dependencies} "${path}" ${KUMIHIMO_SHADER_MANIFEST_TOOL} PARENT_SCOPE)
endfunction()

# Compiles one host shader module against the ABI headers in shaders/ to a SPIR-V fragment artifact and
# reflects its Parameters struct into a parameter manifest beside it: <output> with its .spv
# extension replaced by .parameters.json (see shaders/parameters.slang and cmake/shader_parameters.cmake).
# slangc names every file the module includes or imports in <output stem>.d, so editing a module that several
# shaders share rebuilds each of them; CMP0116 has every generator read it alike, whatever the caller's policies.
function(kumihimo_add_fragment_artifact target source output entry profile)
    kumihimo_require_slangc()
    cmake_parse_arguments(PARSE_ARGV 5 args "" "EDITOR_METADATA" "")
    if(args_UNPARSED_ARGUMENTS OR args_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "${target}: expected optional EDITOR_METADATA <path>.")
    endif()
    kumihimo_shader_metadata_options("${args_EDITOR_METADATA}" metadata_options metadata_dependencies)
    get_filename_component(source "${source}" ABSOLUTE)
    get_filename_component(directory "${output}" DIRECTORY)
    string(REGEX REPLACE "[.]spv$" "" stem "${output}")
    set(abi "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}")
    set(script "${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_parameters.cmake")
    cmake_policy(SET CMP0116 NEW)
    add_custom_command(OUTPUT "${output}" "${stem}.parameters.json"
        BYPRODUCTS "${stem}.reflection.json"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${directory}"
        COMMAND "${KUMIHIMO_SLANGC}" "${source}" -I "${abi}"
            -target spirv -profile spirv_1_3 -entry ${entry} -stage fragment
            -fvk-use-entrypoint-name
            -o "${output}" -reflection-json "${stem}.reflection.json" -depfile "${stem}.d"
        COMMAND ${CMAKE_COMMAND} "-DREFLECTION=${stem}.reflection.json" "-DMANIFEST=${stem}.parameters.json"
            "-DPROFILE=${profile}" "-DSOURCE=${source}" "-DARTIFACT=${output}" ${metadata_options} -P "${script}"
        DEPENDS "${source}" "${script}" ${metadata_dependencies}
        DEPFILE "${stem}.d"
        VERBATIM)
    add_custom_target(${target} DEPENDS "${output}" "${stem}.parameters.json")
endfunction()
# Compiles one Slang procedural fill (fill-v1 ABI in shaders/procedural.slang) to a SPIR-V fragment
# artifact exposing `proceduralMain` and its parameter manifest; the host loads the manifest with
# load_shader_parameters and passes both to register_procedural_fill.
function(kumihimo_add_procedural_fill target source output)
    kumihimo_add_fragment_artifact(${target} "${source}" "${output}" proceduralMain fill-v1 ${ARGN})
endfunction()
# Compiles one Slang custom shape (sdf-v1 ABI in shaders/shape.slang) to a SPIR-V fragment artifact
# exposing `shapeEffectsMain` and its parameter manifest; the host passes both to register_custom_shape.
function(kumihimo_add_custom_shape target source output)
    kumihimo_add_fragment_artifact(${target} "${source}" "${output}" shapeEffectsMain sdf-v1 ${ARGN})
endfunction()
# Compiles one Slang layer effect (effect-v1 ABI in shaders/layer_effect.slang) to a SPIR-V fragment artifact
# exposing `layerEffectMain` and its parameter manifest; the host passes both to register_layer_effect.
function(kumihimo_add_layer_effect target source output)
    kumihimo_add_fragment_artifact(${target} "${source}" "${output}" layerEffectMain effect-v1 ${ARGN})
endfunction()
# Compiles one custom shape source and one procedural fill source, unchanged, into a single-pass SPIR-V
# fragment artifact exposing `shapedFillEffectsMain` (shaders/shaped_fill.slang), with the shape's manifest
# <stem>.shape.parameters.json and the fill's <stem>.fill.parameters.json beside it. The two sources
# share one generated module, so their top-level names must differ, except those of a module both include with
# #pragma once or import. The host passes the words and both manifests to register_shaped_fill.
function(kumihimo_add_shaped_fill target shape fill output)
    kumihimo_require_slangc()
    cmake_parse_arguments(PARSE_ARGV 4 args "" "SHAPE_METADATA;FILL_METADATA" "")
    if(args_UNPARSED_ARGUMENTS OR args_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "${target}: expected optional SHAPE_METADATA <path> and FILL_METADATA <path>.")
    endif()
    kumihimo_shader_metadata_options("${args_SHAPE_METADATA}" shape_options shape_dependencies)
    kumihimo_shader_metadata_options("${args_FILL_METADATA}" fill_options fill_dependencies)
    get_filename_component(shape "${shape}" ABSOLUTE)
    get_filename_component(fill "${fill}" ABSOLUTE)
    get_filename_component(directory "${output}" DIRECTORY)
    string(REGEX REPLACE "[.]spv$" "" stem "${output}")
    set(abi "${KUMIHIMO_VULKAN_SHADER_SOURCE_DIR}")
    set(script "${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_parameters.cmake")
    set(module "${stem}.slang")
    file(CONFIGURE OUTPUT "${module}" CONTENT
        "// Generated by kumihimo_add_shaped_fill: @shape@ painted with @fill@.\n#include \"shaped_fill.slang\"\n#include \"@shape@\"\n#include \"@fill@\"\nKUMIHIMO_SHAPED_FILL\n"
        @ONLY NEWLINE_STYLE UNIX)
    cmake_policy(SET CMP0116 NEW)
    add_custom_command(OUTPUT "${output}" "${stem}.shape.parameters.json" "${stem}.fill.parameters.json"
        BYPRODUCTS "${stem}.reflection.json"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${directory}"
        COMMAND "${KUMIHIMO_SLANGC}" "${module}" -I "${abi}"
            -target spirv -profile spirv_1_3 -entry shapedFillEffectsMain -stage fragment
            -fvk-use-entrypoint-name
            -o "${output}" -reflection-json "${stem}.reflection.json" -depfile "${stem}.d"
        COMMAND ${CMAKE_COMMAND} "-DREFLECTION=${stem}.reflection.json" "-DMANIFEST=${stem}.shape.parameters.json"
            -DPROFILE=sdf-v1 "-DSOURCE=${shape}" "-DARTIFACT=${output}" -DDECLARATION=kumihimoShapeParameterDeclaration
            ${shape_options}
            -P "${script}"
        COMMAND ${CMAKE_COMMAND} "-DREFLECTION=${stem}.reflection.json" "-DMANIFEST=${stem}.fill.parameters.json"
            -DPROFILE=fill-v1 "-DSOURCE=${fill}" "-DARTIFACT=${output}" -DDECLARATION=kumihimoFillParameterDeclaration
            ${fill_options}
            -P "${script}"
        DEPENDS "${module}" "${shape}" "${fill}" "${script}" ${shape_dependencies} ${fill_dependencies}
        DEPFILE "${stem}.d"
        VERBATIM)
    add_custom_target(${target} DEPENDS "${output}" "${stem}.shape.parameters.json" "${stem}.fill.parameters.json")
endfunction()

# Compiles a host's fills, shapes and layer effects and the shaped fills that combine the first two, and lists them in
# one shader set file:
#
#   kumihimo_add_shader_set(<target> OUTPUT_DIRECTORY <dir> [FILLS <source>...] [SHAPES <source>...]
#                           [EFFECTS <source>...] [SHAPED_FILLS <shape>+<fill>...|NONE]
#                           [IDENTITY_PREFIX <prefix>] [CPP_NAMESPACE <namespace>])
#
# A shader's name is its source's file name without .slang, an identifier, and <prefix><name> the identity that
# requests and registration use. Editor metadata comes from <name>.editor.json beside the source when that file
# exists. Every shape is combined with every fill, unless SHAPED_FILLS names the combinations or NONE. The artifacts
# are procedural.<fill>.spv, shape.<shape>.spv, effect.<effect>.spv and shaped.<shape>-<fill>.spv in <dir> with their
# manifests, and <dir>/<target>.json lists them for load_shader_set. With CPP_NAMESPACE the build also writes
# <dir>/<target>.hpp, where <namespace>::fills::<name>, <namespace>::shapes::<name> and <namespace>::effects::<name>
# hold a typed handle for each parameter.
function(kumihimo_add_shader_set target)
    cmake_parse_arguments(PARSE_ARGV 1 args "" "OUTPUT_DIRECTORY;IDENTITY_PREFIX;CPP_NAMESPACE" "FILLS;SHAPES;EFFECTS;SHAPED_FILLS")
    set(context "kumihimo_add_shader_set(${target})")
    if(args_UNPARSED_ARGUMENTS OR args_KEYWORDS_MISSING_VALUES OR NOT args_OUTPUT_DIRECTORY OR
       NOT (args_FILLS OR args_SHAPES OR args_EFFECTS))
        message(FATAL_ERROR "${context}: expected OUTPUT_DIRECTORY <dir>, FILLS, SHAPES or EFFECTS <source>..., "
            "[SHAPED_FILLS <shape>+<fill>...|NONE], [IDENTITY_PREFIX <prefix>] and [CPP_NAMESPACE <namespace>].")
    endif()
    if(NOT "${args_IDENTITY_PREFIX}" MATCHES "^[A-Za-z0-9_.:/-]*$")
        message(FATAL_ERROR "${context}: IDENTITY_PREFIX takes letters, digits and _ . : / -.")
    endif()
    if(DEFINED args_CPP_NAMESPACE AND
       NOT "${args_CPP_NAMESPACE}" MATCHES "^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)*$")
        message(FATAL_ERROR "${context}: CPP_NAMESPACE takes a C++ namespace, such as my_app::shaders.")
    endif()
    get_filename_component(directory "${args_OUTPUT_DIRECTORY}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    set(targets "")
    set(entries "")
    set(manifests "")
    foreach(kind IN ITEMS fill shape effect)
        string(TOUPPER "${kind}S" sources)
        set(${kind}_names "")
        foreach(source IN LISTS args_${sources})
            get_filename_component(source "${source}" ABSOLUTE)
            get_filename_component(name "${source}" NAME)
            string(REGEX REPLACE "[.]slang$" "" name "${name}")
            if(NOT name MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
                message(FATAL_ERROR "${context}: ${source} must be named <identifier>.slang.")
            endif()
            if(name IN_LIST ${kind}_names)
                message(FATAL_ERROR "${context}: two ${kind}s are named ${name}.")
            endif()
            list(APPEND ${kind}_names ${name})
            set(${kind}_source_${name} "${source}")
            get_filename_component(source_directory "${source}" DIRECTORY)
            # Configures again when the file appears or goes.
            file(GLOB ${kind}_metadata_${name} CONFIGURE_DEPENDS "${source_directory}/${name}.editor.json")
            set(options "")
            if(${kind}_metadata_${name})
                set(options EDITOR_METADATA "${${kind}_metadata_${name}}")
            endif()
            set(identity "${args_IDENTITY_PREFIX}${name}")
            if(kind STREQUAL "fill")
                set(stem "procedural.${name}")
                kumihimo_add_procedural_fill(${target}_${stem} "${source}" "${directory}/${stem}.spv" ${options})
            elseif(kind STREQUAL "shape")
                set(stem "shape.${name}")
                kumihimo_add_custom_shape(${target}_${stem} "${source}" "${directory}/${stem}.spv" ${options})
            else()
                set(stem "effect.${name}")
                kumihimo_add_layer_effect(${target}_${stem} "${source}" "${directory}/${stem}.spv" ${options})
            endif()
            list(APPEND targets ${target}_${stem})
            list(APPEND manifests "${directory}/${stem}.parameters.json")
            list(APPEND entries "{\"${kind}\":\"${identity}\",\"artifact\":\"${stem}.spv\",\"${kind}_parameters\":\"${stem}.parameters.json\"}")
        endforeach()
    endforeach()
    set(pairs "")
    if(NOT DEFINED args_SHAPED_FILLS)
        foreach(shape IN LISTS shape_names)
            foreach(fill IN LISTS fill_names)
                list(APPEND pairs "${shape}+${fill}")
            endforeach()
        endforeach()
    elseif(NOT args_SHAPED_FILLS STREQUAL "NONE")
        set(pairs ${args_SHAPED_FILLS})
        list(REMOVE_DUPLICATES pairs)
    endif()
    list(LENGTH pairs count)
    if(count GREATER 64)
        message(FATAL_ERROR "${context}: ${count} shaped fills exceed the renderer's 64; name the ones the host "
            "draws with SHAPED_FILLS <shape>+<fill>....")
    endif()
    foreach(pair IN LISTS pairs)
        if(NOT pair MATCHES "^([^+]+)[+]([^+]+)$")
            message(FATAL_ERROR "${context}: SHAPED_FILLS takes <shape>+<fill>, not '${pair}'.")
        endif()
        set(shape "${CMAKE_MATCH_1}")
        set(fill "${CMAKE_MATCH_2}")
        if(NOT shape IN_LIST shape_names OR NOT fill IN_LIST fill_names)
            message(FATAL_ERROR "${context}: '${pair}' must name one of SHAPES and one of FILLS.")
        endif()
        set(options "")
        if(shape_metadata_${shape})
            list(APPEND options SHAPE_METADATA "${shape_metadata_${shape}}")
        endif()
        if(fill_metadata_${fill})
            list(APPEND options FILL_METADATA "${fill_metadata_${fill}}")
        endif()
        set(stem "shaped.${shape}-${fill}")
        kumihimo_add_shaped_fill(${target}_${stem} "${shape_source_${shape}}" "${fill_source_${fill}}"
            "${directory}/${stem}.spv" ${options})
        list(APPEND targets ${target}_${stem})
        set(shape "${args_IDENTITY_PREFIX}${shape}")
        set(fill "${args_IDENTITY_PREFIX}${fill}")
        list(APPEND entries "{\"shape\":\"${shape}\",\"fill\":\"${fill}\",\"artifact\":\"${stem}.spv\",\"shape_parameters\":\"${stem}.shape.parameters.json\",\"fill_parameters\":\"${stem}.fill.parameters.json\"}")
    endforeach()
    list(JOIN entries ",\n" entries)
    file(CONFIGURE OUTPUT "${directory}/${target}.json"
        CONTENT "{\"format\":\"kumihimo-shader-set\",\"version\":1,\"shaders\":[\n@entries@\n]}\n" @ONLY NEWLINE_STYLE UNIX)
    if(DEFINED args_CPP_NAMESPACE)
        set(header "${directory}/${target}.hpp")
        set(script "${KUMIHIMO_VULKAN_CMAKE_DIR}/shader_handles.cmake")
        # The stamp is the output, since an unchanged header keeps its time.
        add_custom_command(OUTPUT "${header}.stamp" BYPRODUCTS "${header}"
            COMMAND ${CMAKE_COMMAND} "-DSET=${directory}/${target}.json" "-DNAMESPACE=${args_CPP_NAMESPACE}"
                "-DHEADER=${header}" "-DSTAMP=${header}.stamp" -P "${script}"
            DEPENDS "${directory}/${target}.json" "${script}" ${manifests}
            VERBATIM)
        add_custom_target(${target}_handles DEPENDS "${header}.stamp")
        # The manifests' own targets build them first, so this one never compiles a shader itself.
        add_dependencies(${target}_handles ${targets})
        list(APPEND targets ${target}_handles)
    endif()
    add_custom_target(${target} DEPENDS ${targets})
endfunction()
