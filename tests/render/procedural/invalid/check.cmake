# Owner check for build-time manifest rejection, through reflection and optional editor metadata.
#   cmake -DSLANGC=<slangc> -DABI=<backends/vulkan/shaders> -DSCRIPT=<shader_parameters.cmake>
#         -DMANIFEST_TOOL=<executable> -DWORK=<scratch directory> -P check.cmake
set(cases "plain|Parameters.alpha has type float32" "array|Parameters.colors has type array"
    "wide|Parameters declares 17 fields" "textures|Parameters declares 4 textures"
    "editor|unknown_parameter at /renamed_alpha")
file(MAKE_DIRECTORY "${WORK}")
foreach(entry IN LISTS cases)
    string(FIND "${entry}" "|" split)
    string(SUBSTRING "${entry}" 0 ${split} name)
    math(EXPR start "${split} + 1")
    string(SUBSTRING "${entry}" ${start} -1 expected)
    set(source "${CMAKE_CURRENT_LIST_DIR}/${name}.slang")
    set(options)
    set(expected_location "${name}.slang: ")
    if(name STREQUAL "editor")
        set(source "${CMAKE_CURRENT_LIST_DIR}/../probe.slang")
        set(sidecar "${WORK}/editor.json")
        file(WRITE "${sidecar}" [=[{"renamed_alpha": {"label": "Opacity"}}]=])
        set(expected_location "editor.json\": ")
        set(options "-DEDITOR_METADATA=${sidecar}" "-DMANIFEST_TOOL=${MANIFEST_TOOL}")
    endif()
    execute_process(COMMAND "${SLANGC}" "${source}" -I "${ABI}"
            -target spirv -profile spirv_1_3 -entry proceduralMain -stage fragment -fvk-use-entrypoint-name
            -o "${WORK}/${name}.spv" -reflection-json "${WORK}/${name}.reflection.json"
        RESULT_VARIABLE compiled ERROR_VARIABLE compile_output OUTPUT_VARIABLE compile_output)
    if(NOT compiled EQUAL 0)
        message(FATAL_ERROR "${name}.slang must compile: ${compile_output}")
    endif()
    file(REMOVE "${WORK}/${name}.parameters.json")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DREFLECTION=${WORK}/${name}.reflection.json"
            "-DMANIFEST=${WORK}/${name}.parameters.json" -DPROFILE=fill-v1 "-DSOURCE=${name}.slang"
            ${options} -P "${SCRIPT}"
        RESULT_VARIABLE generated ERROR_VARIABLE output OUTPUT_VARIABLE output)
    string(REGEX REPLACE "[ \t\r\n]+" " " output "${output}")
    if(generated EQUAL 0 OR EXISTS "${WORK}/${name}.parameters.json")
        message(FATAL_ERROR "${name}.slang must not produce a parameter manifest.")
    endif()
    string(FIND "${output}" "${expected_location}${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${name}.slang reported an unexpected failure: ${output}")
    endif()
endforeach()
message(STATUS "Shader parameter rejection checks passed")
