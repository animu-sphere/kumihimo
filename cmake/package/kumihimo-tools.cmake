# The tools component of an installed Kumihimo, included by kumihimoConfig.cmake
# when requested: the kumihimo::snapshot library and the kumihimo_snapshot and
# kumihimo_view executables as kumihimo::snapshot_cli and kumihimo::view_cli.
# Needs nothing beyond core. Sets kumihimo_tools_FOUND.
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoToolsTargets.cmake")
set(kumihimo_tools_FOUND TRUE)
