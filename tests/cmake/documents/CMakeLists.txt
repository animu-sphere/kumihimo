cmake_minimum_required(VERSION 3.21)
project(KumihimoDocumentsCheck LANGUAGES NONE)

# The host check-documents.cmake builds: a target whose view imports a
# component, checked by the kumihimo_view that KUMIHIMO_VIEW_EXECUTABLE names.
include("${KUMIHIMO_DOCUMENTS_MODULE}")
add_custom_target(documents_host ALL)
kumihimo_add_documents(documents_host FILES views/main.kumihimo
    SHADERS views/shaders/glow.slang=${CMAKE_CURRENT_SOURCE_DIR}/manifests/glow.parameters.json)
get_target_property(directory documents_host KUMIHIMO_DOCUMENT_DIR)
if(NOT directory STREQUAL "${CMAKE_CURRENT_BINARY_DIR}/kumihimo/documents_host")
    message(FATAL_ERROR "KUMIHIMO_DOCUMENT_DIR is '${directory}'.")
endif()
