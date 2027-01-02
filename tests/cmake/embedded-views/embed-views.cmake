# Writes every file under DIRECTORY into the C++ source OUTPUT as bytes, with
# the lookup that embedded_views.hpp declares. Copy both into your project.
#   cmake -DDIRECTORY=<checked documents> -DOUTPUT=<file.cpp> -P embed-views.cmake
# Each file is found by its path within DIRECTORY, which is its path within
# ROOT. OUTPUT is written only when its contents change, so running this in
# every build compiles nothing again by itself.
cmake_minimum_required(VERSION 3.20)
foreach(input IN ITEMS DIRECTORY OUTPUT)
    if(NOT ${input})
        message(FATAL_ERROR "Supply ${input}.")
    endif()
endforeach()
file(GLOB_RECURSE files RELATIVE "${DIRECTORY}" "${DIRECTORY}/*")
list(SORT files)
if(NOT files)
    message(FATAL_ERROR "${DIRECTORY} holds no documents.")
endif()

string(REPEAT "[0-9a-f]" 64 row)
set(arrays "")
set(lookups "")
set(index 0)
foreach(name IN LISTS files)
    # Bytes, not a string literal: no delimiter to avoid and no length limit.
    file(READ "${DIRECTORY}/${name}" bytes HEX)
    string(REGEX REPLACE "(${row})" "\\1\n" bytes "${bytes}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
    # The last 0 ends the array and is not part of the file.
    string(APPEND arrays "const unsigned char file_${index}[] = {\n${bytes}0x00};\n")
    string(APPEND lookups "    if (file == \"${name}\")\n"
        "        return std::string(reinterpret_cast<const char*>(file_${index}), sizeof(file_${index}) - 1);\n")
    math(EXPR index "${index} + 1")
endforeach()

string(CONCAT source "// Written by embed-views.cmake.\n#include \"embedded_views.hpp\"\n\nnamespace {\n${arrays}} // namespace\n\n"
    "std::optional<std::string> embedded_view(std::string_view file) {\n${lookups}    return std::nullopt;\n}\n")
set(current "")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" current)
endif()
if(NOT current STREQUAL source)
    file(WRITE "${OUTPUT}" "${source}")
endif()
