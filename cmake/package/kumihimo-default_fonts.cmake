# The default_fonts component of an installed Kumihimo, included by
# kumihimoConfig.cmake when requested: kumihimo::default_fonts, whose Inter and
# JetBrains Mono fonts are compiled into the library. Needs nothing beyond core.
# Sets kumihimo_default_fonts_FOUND.
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoDefaultFontsTargets.cmake")
set(kumihimo_default_fonts_FOUND TRUE)
