# Embedded consumers opt into Kumihimo's development targets independently of
# their own BUILD_TESTING setting. Standalone workflows retain their defaults.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(kumihimo_development_defaults ON)
    include(CTest)
else()
    set(kumihimo_development_defaults OFF)
endif()
option(KUMIHIMO_BUILD_TESTING "Build Kumihimo checks when BUILD_TESTING is enabled" ${kumihimo_development_defaults})
option(KUMIHIMO_BUILD_EXAMPLES "Build the core-only examples" ${kumihimo_development_defaults})
option(KUMIHIMO_BUILD_TOOLS "Build the snapshot bundle library and kumihimo_snapshot CLI, and kumihimo_mcp with the agent adapter" ${kumihimo_development_defaults})
if(KUMIHIMO_BUILD_EXAMPLES AND NOT KUMIHIMO_BUILD_TOOLS)
    message(FATAL_ERROR "KUMIHIMO_BUILD_EXAMPLES requires KUMIHIMO_BUILD_TOOLS (examples emit snapshot bundles)")
endif()
# The installed package is static only (cmake/KumihimoInstall.cmake), so a
# shared standalone configure keeps building without install rules by default.
set(kumihimo_install_default ${kumihimo_development_defaults})
if(BUILD_SHARED_LIBS)
    set(kumihimo_install_default OFF)
endif()
option(KUMIHIMO_INSTALL "Register install rules for the static core library, headers and export targets"
    ${kumihimo_install_default})
option(KUMIHIMO_BUILD_VULKAN "Build the optional Vulkan renderer and GPU fixtures" OFF)
# Needs no external library, so it defaults ON in every configure.
option(KUMIHIMO_BUILD_FONTS_BUILTIN "Build the stb_truetype text services (kumihimo::fonts_builtin)" ON)
# Embeds the fonts of third_party/fonts; needs no external library either.
option(KUMIHIMO_BUILD_DEFAULT_FONTS "Build the embedded Inter and JetBrains Mono fonts (kumihimo::default_fonts)" ON)
# Needs no external library; a host opens a connection only by calling it.
option(KUMIHIMO_BUILD_AGENT_RPC "Build the JSON-RPC adapter of the agent API (kumihimo::agent_rpc)" ON)
option(KUMIHIMO_INSTALL_JAPANESE_FONTS
    "Install the optional Noto Sans JP pack under share/kumihimo/font-packs/japanese (with default fonts)" OFF)
option(KUMIHIMO_BUILD_FONTS "Build the optional HarfBuzz/FreeType text services and font fixtures" OFF)
# cmake/KumihimoFontBundle.cmake: the installed fonts component carries the
# static HarfBuzz and FreeType libraries it was built with.
option(KUMIHIMO_BUNDLE_FONT_DEPENDENCIES
    "Install the static HarfBuzz and FreeType libraries with the fonts component" OFF)
if(KUMIHIMO_BUNDLE_FONT_DEPENDENCIES AND NOT (KUMIHIMO_BUILD_FONTS AND KUMIHIMO_INSTALL))
    message(FATAL_ERROR "KUMIHIMO_BUNDLE_FONT_DEPENDENCIES requires KUMIHIMO_BUILD_FONTS and KUMIHIMO_INSTALL.")
endif()
if(WIN32 AND KUMIHIMO_BUILD_EXAMPLES)
    option(KUMIHIMO_TEST_NATIVE_HOST "Run application native smokes (requires a desktop session)" OFF)
endif()
