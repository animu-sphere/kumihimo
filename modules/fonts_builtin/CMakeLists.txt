# Basic shaping and rasterization from repository sources alone: the vendored
# stb_truetype in third_party/stb, compiled into this library with internal
# linkage. No library discovery and no download.
add_library(kumihimo_fonts_builtin builtin_font_shaper.cpp)
add_library(kumihimo::fonts_builtin ALIAS kumihimo_fonts_builtin)
target_include_directories(kumihimo_fonts_builtin PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
set_target_properties(kumihimo_fonts_builtin PROPERTIES EXPORT_NAME fonts_builtin)
target_link_libraries(kumihimo_fonts_builtin PUBLIC kumihimo::core)
# The header names its version only in its first comment line. BuiltinFontShaper::backend() reports it.
set(stb_truetype "${PROJECT_SOURCE_DIR}/third_party/stb/stb_truetype.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${stb_truetype}")
file(STRINGS "${stb_truetype}" stb_truetype_version LIMIT_COUNT 1)
if(NOT stb_truetype_version MATCHES "^// stb_truetype\\.h - v([0-9.]+) ")
    message(FATAL_ERROR "No version in the first line of '${stb_truetype}'.")
endif()
target_compile_definitions(kumihimo_fonts_builtin PRIVATE KUMIHIMO_STB_TRUETYPE_VERSION="${CMAKE_MATCH_1}")
if(MSVC)
    # C4505: stb_truetype's unused internal functions, reported after its warning scope ends.
    target_compile_options(kumihimo_fonts_builtin PRIVATE /W4 /permissive- /wd4505)
else()
    target_compile_options(kumihimo_fonts_builtin PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-function)
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    add_executable(kumihimo_builtin_font_shaper_tests ../../tests/text/builtin_font_shaper_tests.cpp)
    target_link_libraries(kumihimo_builtin_font_shaper_tests PRIVATE kumihimo::fonts_builtin)
    target_compile_definitions(kumihimo_builtin_font_shaper_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts")
    if(MSVC)
        target_compile_options(kumihimo_builtin_font_shaper_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(builtin_font_shaper kumihimo_builtin_font_shaper_tests contract core)
endif()
