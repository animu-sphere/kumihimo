# .kumihimo documents of a host target: checked at build time by kumihimo_view
# and written into the consumer's binary directory. Included by
# cmake/KumihimoTools.cmake in a source build with KUMIHIMO_BUILD_TOOLS and by
# the installed tools component.
#
#   kumihimo_add_documents(<target> FILES <view>... [ROOT <dir>] [OUTPUT_DIRECTORY <dir>]
#                          [SHADERS <file>=<manifest>...]
#                          [SHAPED_FILLS <shape>+<fill>=<shape manifest>,<fill manifest>...])
#
# Each view is checked with every file it imports, .svg icons included, which resolve within ROOT
# (default: the current source directory). When none has problems, the views
# and their imports are written under OUTPUT_DIRECTORY (default:
# <current binary dir>/kumihimo/<target>) at their paths within ROOT, and the
# target's KUMIHIMO_DOCUMENT_DIR property names that directory. A dependency
# file records the imports, so editing a view or anything it imports checks the
# documents again, as a missing copy does, and nothing else does. The copy of a
# file no view imports any more is deleted, so the directory holds exactly the
# documents and is installed as a whole:
#   install(DIRECTORY "$<TARGET_PROPERTY:<target>,KUMIHIMO_DOCUMENT_DIR>/" DESTINATION <dir>)
# Give no two targets the same OUTPUT_DIRECTORY. A problem fails the build with
# <file>:<line>:<column>: <code>: <message>; a warning alone does not.
#
# SHADERS names, for a shader a view imports by its path within ROOT, the
# parameter manifest the build wrote for it (relative to the current binary
# directory), such as shaders/aurora.slang=procedural.aurora.parameters.json.
# With SHADERS, the views' shader instances are checked against the manifests,
# a shader import without one is a problem, and a changed manifest checks the
# documents again.
#
# SHAPED_FILLS names, for a shape shader and a fill shader a view gives one
# element together, by their paths within ROOT, the two manifests the build
# wrote for the pair (relative to the current binary directory), such as
# shaders/blob.slang+shaders/aurora.slang=shaped.blob-aurora.shape.parameters.json,shaped.blob-aurora.fill.parameters.json.
# Such an element is checked against the pair's manifests instead of the
# standalone shaders' SHADERS names.
#
# The check runs on the build machine: KUMIHIMO_VIEW_EXECUTABLE names a
# kumihimo_view built for it, and is required when cross compiling, where
# kumihimo::view_cli is built for the target. Otherwise kumihimo::view_cli runs.
include_guard(GLOBAL)

set(KUMIHIMO_VIEW_EXECUTABLE "" CACHE FILEPATH
    "kumihimo_view for the build machine that checks .kumihimo documents; required when cross compiling")

function(kumihimo_add_documents target)
    cmake_parse_arguments(PARSE_ARGV 1 args "" "ROOT;OUTPUT_DIRECTORY" "FILES;SHADERS;SHAPED_FILLS")
    if(args_UNPARSED_ARGUMENTS OR args_KEYWORDS_MISSING_VALUES OR NOT args_FILES)
        message(FATAL_ERROR "kumihimo_add_documents(${target}): expected FILES <view>... "
            "[ROOT <dir>] [OUTPUT_DIRECTORY <dir>] [SHADERS <file>=<manifest>...] "
            "[SHAPED_FILLS <shape>+<fill>=<shape manifest>,<fill manifest>...].")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "kumihimo_add_documents(${target}): ${target} is not a target.")
    endif()
    if(TARGET ${target}_kumihimo_documents)
        message(FATAL_ERROR "kumihimo_add_documents(${target}): call it once per target, with every view.")
    endif()
    # Visual Studio and Xcode read a custom command's dependency file from CMake 3.21.
    if(CMAKE_VERSION VERSION_LESS 3.21 AND CMAKE_GENERATOR MATCHES "^(Visual Studio|Xcode)")
        message(FATAL_ERROR "kumihimo_add_documents needs CMake 3.21 or later with ${CMAKE_GENERATOR}.")
    endif()

    if(KUMIHIMO_VIEW_EXECUTABLE)
        set(tool "${KUMIHIMO_VIEW_EXECUTABLE}")
    elseif(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "kumihimo_add_documents(${target}): when cross compiling, set KUMIHIMO_VIEW_EXECUTABLE "
            "to a kumihimo_view built for the build machine; kumihimo::view_cli is built for the target.")
    elseif(TARGET kumihimo::view_cli)
        set(tool kumihimo::view_cli)
    else()
        message(FATAL_ERROR "kumihimo_add_documents(${target}) runs kumihimo_view: request "
            "find_package(kumihimo COMPONENTS tools), build Kumihimo with KUMIHIMO_BUILD_TOOLS, "
            "or set KUMIHIMO_VIEW_EXECUTABLE.")
    endif()

    set(root "${CMAKE_CURRENT_SOURCE_DIR}")
    if(args_ROOT)
        get_filename_component(root "${args_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/kumihimo/${target}")
    if(args_OUTPUT_DIRECTORY)
        get_filename_component(output "${args_OUTPUT_DIRECTORY}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    set(views "")
    set(copies "")
    foreach(view IN LISTS args_FILES)
        get_filename_component(view "${view}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        file(RELATIVE_PATH relative "${root}" "${view}")
        if(relative MATCHES "^[.][.]/" OR IS_ABSOLUTE "${relative}")
            message(FATAL_ERROR "kumihimo_add_documents(${target}): ${view} is not inside ROOT ${root}.")
        endif()
        list(APPEND views "${view}")
        list(APPEND copies "${output}/${relative}")
    endforeach()
    # Each shader a view imports, by its path within ROOT, and the parameter manifest the build wrote for it, which
    # the check checks the view's shader instances against.
    set(shaders "")
    set(manifests "")
    foreach(shader IN LISTS args_SHADERS)
        if(NOT shader MATCHES "^([^=]+)=(.+)$")
            message(FATAL_ERROR "kumihimo_add_documents(${target}): SHADERS takes <file>=<manifest>, not '${shader}'.")
        endif()
        get_filename_component(manifest "${CMAKE_MATCH_2}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        list(APPEND shaders --shader "${CMAKE_MATCH_1}=${manifest}")
        list(APPEND manifests "${manifest}")
    endforeach()
    foreach(pair IN LISTS args_SHAPED_FILLS)
        if(NOT pair MATCHES "^([^=+]+\\+[^=+]+)=([^,]+),(.+)$")
            message(FATAL_ERROR "kumihimo_add_documents(${target}): SHAPED_FILLS takes "
                "<shape>+<fill>=<shape manifest>,<fill manifest>, not '${pair}'.")
        endif()
        set(shaders_of_pair "${CMAKE_MATCH_1}")
        get_filename_component(shape_manifest "${CMAKE_MATCH_2}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        get_filename_component(fill_manifest "${CMAKE_MATCH_3}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        list(APPEND shaders --shaped-fill "${shaders_of_pair}=${shape_manifest},${fill_manifest}")
        list(APPEND manifests "${shape_manifest}" "${fill_manifest}")
    endforeach()
    # The imports are known only to the check, which names them and their copies in
    # this file with absolute paths; CMP0116 has every generator read them so, whatever the
    # policies of the caller.
    cmake_policy(SET CMP0116 NEW)
    set(depfile "${CMAKE_CURRENT_BINARY_DIR}/kumihimo/${target}.d")
    set(list "${CMAKE_CURRENT_BINARY_DIR}/kumihimo/${target}.files")
    add_custom_command(OUTPUT ${copies}
        COMMAND ${tool} check --root "${root}" --output "${output}" --depfile "${depfile}" --list "${list}" ${shaders} ${views}
        DEPENDS ${views} ${manifests} ${tool}
        DEPFILE "${depfile}"
        COMMENT "Checking the .kumihimo documents of ${target}"
        VERBATIM)
    add_custom_target(${target}_kumihimo_documents DEPENDS ${copies})
    add_dependencies(${target} ${target}_kumihimo_documents)
    set_property(TARGET ${target} PROPERTY KUMIHIMO_DOCUMENT_DIR "${output}")
endfunction()
