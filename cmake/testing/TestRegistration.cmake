# Every Tessera check is registered through this file, so each one belongs to
# exactly one CI suite. A suite has a suite_<name> CTest label and, unless its
# checks build their own hosts, a tessera_suite_<name> target that builds only
# the executables its checks run. Suites do not depend on each other.
#
# Integration runs each hosted suite in Debug and Release: one job per suite,
# and one job per source consumer for consumers; its Debug jobs leave out the
# extended checks, which Nightly and the release workflow run in Debug as well
# (tessera_mark_extended_checks below). The opt-in suites need a
# desktop session, a GPU or SDKs the hosted runners lack, and run through their
# own procedures. scripts/check-ci-suites.ps1 compares these lists with the
# Integration workflow, so a suite no job runs fails the inventory check.
set(TESSERA_HOSTED_SUITES core examples inspector fixtures consumers)
set(TESSERA_OPT_IN_SUITES native vulkan fonts)
set(TESSERA_CI_SUITES ${TESSERA_HOSTED_SUITES} ${TESSERA_OPT_IN_SUITES})
# Consumers configure and build their own hosts while they run.
set(TESSERA_SUITES_WITHOUT_TARGET consumers)
foreach(suite IN LISTS TESSERA_CI_SUITES)
    if(NOT suite IN_LIST TESSERA_SUITES_WITHOUT_TARGET)
        add_custom_target(tessera_suite_${suite})
    endif()
endforeach()
# The earlier cumulative targets remain as aggregates of the suite targets.
add_custom_target(tessera_pr_tests)
add_dependencies(tessera_pr_tests tessera_suite_core tessera_suite_examples tessera_suite_inspector)
add_custom_target(tessera_fixture_tests)
add_dependencies(tessera_fixture_tests tessera_pr_tests tessera_suite_fixtures)
add_custom_target(tessera_wide_tests)
add_dependencies(tessera_wide_tests tessera_fixture_tests tessera_suite_native)

# A kind belongs to the suites listed for it. smoke is shared by examples and
# the Inspector; the optional module suites hold every kind their module needs.
set(TESSERA_SUITES_FOR_contract core vulkan fonts)
set(TESSERA_SUITES_FOR_smoke examples inspector)
set(TESSERA_SUITES_FOR_fixture fixtures vulkan fonts)
set(TESSERA_SUITES_FOR_native native vulkan fonts)
set(TESSERA_SUITES_FOR_import consumers vulkan)

# Shared by both registration forms: validates the pairing, adds the test with
# its kind and suite labels, and records it for the manifest and the
# completeness check.
function(tessera_register_check name kind suite target command)
    if(NOT name MATCHES "^[A-Za-z0-9_.-]+$")
        message(FATAL_ERROR "Tessera check name '${name}' may use only letters, digits, '_', '.' and '-'")
    endif()
    if(NOT DEFINED TESSERA_SUITES_FOR_${kind})
        message(FATAL_ERROR "Unknown Tessera check kind '${kind}' for ${name}")
    endif()
    if(NOT suite IN_LIST TESSERA_SUITES_FOR_${kind})
        message(FATAL_ERROR "Tessera ${kind} check ${name} cannot belong to suite '${suite}'")
    endif()
    get_property(registered GLOBAL PROPERTY TESSERA_CHECKS)
    if(name IN_LIST registered)
        message(FATAL_ERROR "Tessera check ${name} is registered twice")
    endif()
    add_test(NAME ${name} COMMAND "${command}" ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "${kind};suite_${suite}")
    set_property(GLOBAL APPEND PROPERTY TESSERA_CHECKS ${name})
    set_property(GLOBAL PROPERTY TESSERA_CHECK_KIND_${name} ${kind})
    set_property(GLOBAL PROPERTY TESSERA_CHECK_SUITE_${name} ${suite})
    set_property(GLOBAL PROPERTY TESSERA_CHECK_TARGET_${name} "${target}")
    set_property(GLOBAL PROPERTY TESSERA_CHECK_COMMAND_${name} "${command}")
endfunction()

# Extended checks run in every Release run, but in Debug only with full Debug
# coverage: the Nightly and release workflows. Integration Debug runs a
# representative selection without them (measure-core-ci.ps1 -Coverage
# representative). Mark only checks whose Debug cost is large and whose
# behavior other checks in the same suite also reach in Debug.
function(tessera_mark_extended_checks)
    get_property(registered GLOBAL PROPERTY TESSERA_CHECKS)
    foreach(name IN LISTS ARGN)
        if(NOT name IN_LIST registered)
            message(FATAL_ERROR "Cannot mark ${name} extended: it is not a registered Tessera check")
        endif()
        get_property(extended GLOBAL PROPERTY TESSERA_CHECK_EXTENDED_${name})
        if(extended)
            message(FATAL_ERROR "Tessera check ${name} is marked extended twice")
        endif()
        set_property(TEST ${name} APPEND PROPERTY LABELS extended)
        set_property(GLOBAL PROPERTY TESSERA_CHECK_EXTENDED_${name} true)
    endforeach()
endfunction()

# Runs a built target. Its suite target builds it, so the suite runs alone.
function(tessera_add_check name target kind suite)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "Tessera check ${name} runs '${target}', which is not a target")
    endif()
    if(suite IN_LIST TESSERA_SUITES_WITHOUT_TARGET)
        message(FATAL_ERROR "Tessera check ${name} runs a built target, which suite '${suite}' does not build")
    endif()
    tessera_register_check(${name} ${kind} ${suite} ${target} ${target} ${ARGN})
    add_dependencies(tessera_suite_${suite} ${target})
endfunction()

# Runs a command that needs nothing built first, such as cmake -P.
function(tessera_add_command_check name kind suite command)
    if(TARGET "${command}")
        message(FATAL_ERROR "Tessera check ${name} runs target '${command}'; use tessera_add_check")
    endif()
    tessera_register_check(${name} ${kind} ${suite} "" ${command} ${ARGN})
endfunction()

function(tessera_collect_tests directory result)
    get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
    get_property(subdirectories DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
    foreach(subdirectory IN LISTS subdirectories)
        tessera_collect_tests(${subdirectory} nested)
        list(APPEND tests ${nested})
    endforeach()
    set(${result} ${tests} PARENT_SCOPE)
endfunction()

# Called once every check is registered. Configure fails if a test anywhere in
# Tessera's directories was added without a suite, then writes the manifest
# that scripts/check-ci-suites.ps1 compares with the CTest inventory:
# <build>/ci-suites/<configuration>.json, one file per configuration.
function(tessera_finish_check_registration)
    tessera_collect_tests(${PROJECT_SOURCE_DIR} tests)
    get_property(registered GLOBAL PROPERTY TESSERA_CHECKS)
    set(unregistered ${tests})
    if(registered)
        list(REMOVE_ITEM unregistered ${registered})
    endif()
    if(unregistered)
        list(JOIN unregistered ", " unregistered)
        message(FATAL_ERROR "Tests added without a CI suite: ${unregistered}. Register them with "
            "tessera_add_check or tessera_add_command_check (cmake/testing/TestRegistration.cmake).")
    endif()

    set(suites "")
    foreach(suite IN LISTS TESSERA_CI_SUITES)
        if(suite IN_LIST TESSERA_HOSTED_SUITES)
            set(hosted true)
        else()
            set(hosted false)
        endif()
        if(suite IN_LIST TESSERA_SUITES_WITHOUT_TARGET)
            set(target null)
        else()
            set(target "\"tessera_suite_${suite}\"")
        endif()
        list(APPEND suites "    {\"name\": \"${suite}\", \"target\": ${target}, \"hosted\": ${hosted}}")
    endforeach()
    set(checks "")
    foreach(name IN LISTS registered)
        get_property(kind GLOBAL PROPERTY TESSERA_CHECK_KIND_${name})
        get_property(suite GLOBAL PROPERTY TESSERA_CHECK_SUITE_${name})
        get_property(target GLOBAL PROPERTY TESSERA_CHECK_TARGET_${name})
        get_property(command GLOBAL PROPERTY TESSERA_CHECK_COMMAND_${name})
        get_property(extended GLOBAL PROPERTY TESSERA_CHECK_EXTENDED_${name})
        if(NOT extended)
            set(extended false)
        endif()
        # The program CTest starts: the built file of a target, or the command.
        if(target)
            set(target_json "\"${target}\"")
            set(command "$<TARGET_FILE:${target}>")
        else()
            set(target_json null)
            string(REPLACE "\\" "\\\\" command "${command}")
            string(REPLACE "\"" "\\\"" command "${command}")
        endif()
        list(APPEND checks "    {\"name\": \"${name}\", \"kind\": \"${kind}\", \"suite\": \"${suite}\", \"extended\": ${extended}, \"target\": ${target_json}, \"program\": \"${command}\"}")
    endforeach()
    list(JOIN suites ",\n" suites)
    list(JOIN checks ",\n" checks)
    file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/ci-suites/$<CONFIG>.json" CONTENT
"{
  \"kind\": \"tesseraCiSuites\",
  \"version\": 1,
  \"configuration\": \"$<CONFIG>\",
  \"suites\": [
${suites}
  ],
  \"checks\": [
${checks}
  ]
}
")
endfunction()
