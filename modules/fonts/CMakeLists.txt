# No font library discovery occurs in a core-only configuration. Installed packages are
# used as found; nothing is downloaded.
find_package(harfbuzz CONFIG REQUIRED)
find_package(Freetype 2.13.3 EXACT REQUIRED)
get_target_property(harfbuzz_include_dirs harfbuzz::harfbuzz INTERFACE_INCLUDE_DIRECTORIES)
find_file(KUMIHIMO_HB_VERSION_HEADER hb-version.h PATHS ${harfbuzz_include_dirs} NO_DEFAULT_PATH)
if(NOT KUMIHIMO_HB_VERSION_HEADER)
    message(FATAL_ERROR "Fonts could not find hb-version.h in '${harfbuzz_include_dirs}'.")
endif()
file(STRINGS "${KUMIHIMO_HB_VERSION_HEADER}" harfbuzz_version REGEX "^#define HB_VERSION_STRING ")
string(REGEX REPLACE "^#define HB_VERSION_STRING \"([^\"]*)\".*" "\\1" harfbuzz_version "${harfbuzz_version}")
# Shaping fixtures are exact; another HarfBuzz version needs its own adoption record.
if(NOT harfbuzz_version STREQUAL "10.2.0")
    message(FATAL_ERROR "Expected HarfBuzz 10.2.0, got '${harfbuzz_version}' from ${KUMIHIMO_HB_VERSION_HEADER}")
endif()

add_library(kumihimo_fonts font_shaper.cpp font_profile.cpp font_profile_serialization.cpp replay_fonts.cpp)
add_library(kumihimo::fonts ALIAS kumihimo_fonts)
target_include_directories(kumihimo_fonts PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
set_target_properties(kumihimo_fonts PROPERTIES EXPORT_NAME fonts)
if(KUMIHIMO_BUNDLE_FONT_DEPENDENCIES)
    # The installed library links the copies in its own prefix instead.
    include("${PROJECT_SOURCE_DIR}/cmake/KumihimoFontBundle.cmake")
    kumihimo_resolve_font_bundle()
    target_link_libraries(kumihimo_fonts PUBLIC kumihimo::core PRIVATE
        $<BUILD_INTERFACE:harfbuzz::harfbuzz> $<BUILD_INTERFACE:Freetype::Freetype>
        $<INSTALL_INTERFACE:kumihimo::font_dependencies>)
else()
    target_link_libraries(kumihimo_fonts PUBLIC kumihimo::core PRIVATE harfbuzz::harfbuzz Freetype::Freetype)
endif()
if(MSVC)
    target_compile_options(kumihimo_fonts PRIVATE /W4 /permissive-)
else()
    target_compile_options(kumihimo_fonts PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(TARGET kumihimo_vulkan_menu)
    target_link_libraries(kumihimo_vulkan_menu PRIVATE kumihimo::fonts)
    target_compile_definitions(kumihimo_vulkan_menu PRIVATE KUMIHIMO_MENU_FONTS=1)
    if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
        kumihimo_add_check(vulkan_menu_fonts_smoke kumihimo_vulkan_menu native fonts --smoke --fonts
            "${PROJECT_SOURCE_DIR}/tests/fixtures/fonts/NotoSans-Regular.ttf"
            "${PROJECT_SOURCE_DIR}/tests/fixtures/fonts/NotoSansJP-Regular.otf")
        # Native smokes own foreground focus/capture; they must not overlap each other.
        set_tests_properties(vulkan_menu_fonts_smoke PROPERTIES RESOURCE_LOCK native_menu)
    endif()
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING)
    if(TARGET kumihimo_vulkan_tests)
        target_link_libraries(kumihimo_vulkan_tests PRIVATE kumihimo::fonts)
        target_compile_definitions(kumihimo_vulkan_tests PRIVATE
            KUMIHIMO_REAL_GLYPH_FIXTURES=1
            KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts")
    endif()
    add_executable(kumihimo_font_shaper_tests ../../tests/text/font_shaper_tests.cpp)
    target_link_libraries(kumihimo_font_shaper_tests PRIVATE kumihimo::fonts)
    target_compile_definitions(kumihimo_font_shaper_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts")
    if(MSVC)
        target_compile_options(kumihimo_font_shaper_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(font_shaper kumihimo_font_shaper_tests contract fonts)
    add_executable(kumihimo_font_profile_tests ../../tests/text/font_profile_tests.cpp)
    target_link_libraries(kumihimo_font_profile_tests PRIVATE kumihimo::fonts)
    target_compile_definitions(kumihimo_font_profile_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts")
    if(MSVC)
        target_compile_options(kumihimo_font_profile_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(font_profile kumihimo_font_profile_tests contract fonts)
    add_executable(kumihimo_glyph_raster_tests ../../tests/text/glyph_raster_tests.cpp)
    target_link_libraries(kumihimo_glyph_raster_tests PRIVATE kumihimo::fonts)
    target_compile_definitions(kumihimo_glyph_raster_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts"
        KUMIHIMO_GLYPH_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/glyphs"
        KUMIHIMO_GLYPH_ARTIFACT_DIR="${CMAKE_CURRENT_BINARY_DIR}/artifacts")
    if(MSVC)
        target_compile_options(kumihimo_glyph_raster_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(glyph_raster kumihimo_glyph_raster_tests fixture fonts)
    # The fixed per-face raster policy must override this process default.
    set_tests_properties(glyph_raster PROPERTIES ENVIRONMENT "FREETYPE_PROPERTIES=cff:no-stem-darkening=0")
endif()
if(BUILD_TESTING AND KUMIHIMO_BUILD_TESTING AND TARGET kumihimo_fonts_builtin)
    # Both backends on the same fixture faces: what the basic shaper keeps from HarfBuzz.
    add_executable(kumihimo_font_backend_parity_tests ../../tests/text/font_backend_parity_tests.cpp)
    target_link_libraries(kumihimo_font_backend_parity_tests PRIVATE kumihimo::fonts kumihimo::fonts_builtin)
    target_compile_definitions(kumihimo_font_backend_parity_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts")
    if(TARGET kumihimo_default_fonts)
        target_link_libraries(kumihimo_font_backend_parity_tests PRIVATE kumihimo::default_fonts)
        target_compile_definitions(kumihimo_font_backend_parity_tests PRIVATE KUMIHIMO_HAS_DEFAULT_FONTS=1
            KUMIHIMO_PACK_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts/noto-sans-jp")
    endif()
    if(MSVC)
        target_compile_options(kumihimo_font_backend_parity_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(font_backend_parity kumihimo_font_backend_parity_tests contract fonts)
    # Shaped clusters, caret stops and drawn glyphs of marks, ligatures and mixed text on both backends.
    add_executable(kumihimo_text_geometry_tests ../../tests/text/text_geometry_tests.cpp)
    target_link_libraries(kumihimo_text_geometry_tests PRIVATE kumihimo::fonts kumihimo::fonts_builtin)
    target_compile_definitions(kumihimo_text_geometry_tests PRIVATE
        KUMIHIMO_FONT_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/fonts"
        KUMIHIMO_BUNDLED_FONT_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts")
    if(MSVC)
        target_compile_options(kumihimo_text_geometry_tests PRIVATE /W4 /permissive-)
    endif()
    kumihimo_add_check(text_geometry kumihimo_text_geometry_tests contract fonts)
endif()
