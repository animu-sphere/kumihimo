# The tools component of an installed Kumihimo, included by kumihimoConfig.cmake
# when requested: the kumihimo::snapshot library and the kumihimo_snapshot and
# kumihimo_view executables as kumihimo::snapshot_cli and kumihimo::view_cli,
# and kumihimo_add_documents, which checks a host's .kumihimo documents at
# build time with kumihimo_view. Needs nothing beyond core. Sets kumihimo_tools_FOUND.
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoToolsTargets.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/KumihimoDocuments.cmake")
set(kumihimo_tools_FOUND TRUE)
