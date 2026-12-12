# Release metadata check and note extraction; run in script mode:
#   cmake [-DKUMIHIMO_SOURCE_DIR=<repo>] [-DKUMIHIMO_RELEASE_TAG=vX.Y.Z]
#         [-DKUMIHIMO_NOTES_OUTPUT=<file> -DKUMIHIMO_REPOSITORY_URL=<url>] -P cmake/release.cmake
# The source directory defaults to this script's repository and the tag to v<VERSION>.
# The check requires the tag to equal v<VERSION> and CHANGELOG.md to contain a dated
# "## vX.Y.Z — YYYY-MM-DD" section with content. Notes over GitHub's release body
# limit are the section's first paragraph and a link to the whole section.
cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED KUMIHIMO_SOURCE_DIR OR KUMIHIMO_SOURCE_DIR STREQUAL "")
    get_filename_component(KUMIHIMO_SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
endif()

file(STRINGS ${KUMIHIMO_SOURCE_DIR}/VERSION version LIMIT_COUNT 1)
if(NOT version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must contain one MAJOR.MINOR.PATCH value, found '${version}'")
endif()
if(NOT DEFINED KUMIHIMO_RELEASE_TAG OR KUMIHIMO_RELEASE_TAG STREQUAL "")
    set(KUMIHIMO_RELEASE_TAG "v${version}")
endif()
if(NOT KUMIHIMO_RELEASE_TAG MATCHES "^v[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "release tag '${KUMIHIMO_RELEASE_TAG}' must have the form vMAJOR.MINOR.PATCH")
endif()
if(NOT KUMIHIMO_RELEASE_TAG STREQUAL "v${version}")
    message(FATAL_ERROR "release tag ${KUMIHIMO_RELEASE_TAG} does not match VERSION ${version}")
endif()

file(READ ${KUMIHIMO_SOURCE_DIR}/CHANGELOG.md changelog)
string(REPLACE "\r\n" "\n" changelog "${changelog}")
string(REPLACE "." "\\." escaped "${version}")
string(REGEX MATCH "(^|\n)## v${escaped} — [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]\n" heading "${changelog}")
if(heading STREQUAL "")
    message(FATAL_ERROR "CHANGELOG.md has no dated '## v${version} — YYYY-MM-DD' section")
endif()

# The section runs from its heading to the next level-2 heading or the end of the file.
string(FIND "${changelog}" "${heading}" start)
string(LENGTH "${heading}" heading_length)
math(EXPR start "${start} + ${heading_length}")
string(SUBSTRING "${changelog}" ${start} -1 notes)
string(FIND "${notes}" "\n## " next)
if(next GREATER_EQUAL 0)
    string(SUBSTRING "${notes}" 0 ${next} notes)
endif()
string(STRIP "${notes}" notes)
if(notes STREQUAL "")
    message(FATAL_ERROR "CHANGELOG.md section v${version} is empty")
endif()

if(DEFINED KUMIHIMO_NOTES_OUTPUT)
    if(NOT DEFINED KUMIHIMO_REPOSITORY_URL)
        message(FATAL_ERROR "KUMIHIMO_REPOSITORY_URL is required with KUMIHIMO_NOTES_OUTPUT")
    endif()
    # Release pages do not resolve repository-relative links; pin them to the tag.
    set(base "${KUMIHIMO_REPOSITORY_URL}/blob/${KUMIHIMO_RELEASE_TAG}/")
    string(REPLACE "](" "](${base}" notes "${notes}")
    string(REPLACE "](${base}http" "](http" notes "${notes}")
    string(REPLACE "](${base}#" "](#" notes "${notes}")
    # GitHub rejects a release body over 125000 characters. A longer section is
    # published as its first paragraph, the release summary, with a link to the
    # whole section.
    string(LENGTH "${notes}" notes_length)
    if(notes_length GREATER 125000)
        string(FIND "${notes}" "\n\n" summary_end)
        if(summary_end LESS 0)
            message(FATAL_ERROR "CHANGELOG.md section v${version} is too long for a release body and has no summary paragraph")
        endif()
        string(SUBSTRING "${notes}" 0 ${summary_end} notes)
        string(REGEX MATCH "[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]" date "${heading}")
        string(REPLACE "." "" anchor "v${version}")
        string(APPEND notes "\n\nThe full list of changes is in the [changelog](${base}CHANGELOG.md#${anchor}--${date}).")
    endif()
    file(WRITE ${KUMIHIMO_NOTES_OUTPUT} "${notes}\n")
endif()
message(STATUS "Release metadata agrees: ${KUMIHIMO_RELEASE_TAG}")
