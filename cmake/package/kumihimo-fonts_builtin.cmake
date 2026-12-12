# The fonts_builtin component of an installed Kumihimo, included by
# kumihimoConfig.cmake when requested: kumihimo::fonts_builtin, whose
# stb_truetype is compiled into the library. Needs nothing beyond core.
# Sets kumihimo_fonts_builtin_FOUND.
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoFontsBuiltinTargets.cmake")
set(kumihimo_fonts_builtin_FOUND TRUE)
