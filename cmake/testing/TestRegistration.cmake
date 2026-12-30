# Every Kumihimo check is registered through this file, so each one belongs to
# exactly one CI suite. A suite has a suite_<name> CTest label and, unless its
# checks build their own hosts, a kumihimo_suite_<name> target that builds only
# the executables its checks run. Suites do not depend on each other.
#
# Integration runs each hosted suite in Debug and Release: one job per suite,
# and one job per source consumer for consumers; its Debug jobs leave out the
# extended checks, which Nightly and the release workflow run in Debug as well
# (kumihimo_mark_extended_checks below). The opt-in suites need a
# desktop session, a GPU or SDKs the hosted runners lack, and run through their
# own procedures. scripts/check-ci-suites.ps1 compares these lists with the
# Integration workflow, so a suite no job runs fails the inventory check.
set(KUMIHIMO_HOSTED_SUITES core examples inspector fixtures consumers)
set(KUMIHIMO_OPT_IN_SUITES native vulkan fonts)
set(KUMIHIMO_CI_SUITES ${KUMIHIMO_HOSTED_SUITES} ${KUMIHIMO_OPT_IN_SUITES})
# Consumers configure and build their own hosts while they run.
set(KUMIHIMO_SUITES_WITHOUT_TARGET consumers)
foreach(suite IN LISTS KUMIHIMO_CI_SUITES)
    if(NOT suite IN_LIST KUMIHIMO_SUITES_WITHOUT_TARGET)
        add_custom_target(kumihimo_suite_${suite})
    endif()
endforeach()
# The earlier cumulative targets remain as aggregates of the suite targets.
add_custom_target(kumihimo_pr_tests)
add_dependencies(kumihimo_pr_tests kumihimo_suite_core kumihimo_suite_examples kumihimo_suite_inspector)
add_custom_target(kumihimo_fixture_tests)
add_dependencies(kumihimo_fixture_tests kumihimo_pr_tests kumihimo_suite_fixtures)
add_custom_target(kumihimo_wide_tests)
add_dependencies(kumihimo_wide_tests kumihimo_fixture_tests kumihimo_suite_native)

# A kind belongs to the suites listed for it. smoke is shared by examples and
# the Inspector; the optional module suites hold every kind their module needs.
set(KUMIHIMO_SUITES_FOR_contract core vulkan fonts)
set(KUMIHIMO_SUITES_FOR_smoke examples inspector)
set(KUMIHIMO_SUITES_FOR_fixture fixtures vulkan fonts)
set(KUMIHIMO_SUITES_FOR_native native vulkan fonts)
set(KUMIHIMO_SUITES_FOR_import consumers vulkan fonts)

# Shared by both registration forms: validates the pairing, adds the test with
# its kind and suite labels, and records it for the manifest and the
# completeness check.
function(kumihimo_register_check name kind suite target command)
    if(NOT name MATCHES "^[A-Za-z0-9_.-]+$")
        message(FATAL_ERROR "Kumihimo check name '${name}' may use only letters, digits, '_', '.' and '-'")
    endif()
    if(NOT DEFINED KUMIHIMO_SUITES_FOR_${kind})
        message(FATAL_ERROR "Unknown Kumihimo check kind '${kind}' for ${name}")
    endif()
    if(NOT suite IN_LIST KUMIHIMO_SUITES_FOR_${kind})
        message(FATAL_ERROR "Kumihimo ${kind} check ${name} cannot belong to suite '${suite}'")
    endif()
    get_property(registered GLOBAL PROPERTY KUMIHIMO_CHECKS)
    if(name IN_LIST registered)
        message(FATAL_ERROR "Kumihimo check ${name} is registered twice")
    endif()
    add_test(NAME ${name} COMMAND "${command}" ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "${kind};suite_${suite}")
    set_property(GLOBAL APPEND PROPERTY KUMIHIMO_CHECKS ${name})
    set_property(GLOBAL PROPERTY KUMIHIMO_CHECK_KIND_${name} ${kind})
    set_property(GLOBAL PROPERTY KUMIHIMO_CHECK_SUITE_${name} ${suite})
    set_property(GLOBAL PROPERTY KUMIHIMO_CHECK_TARGET_${name} "${target}")
    set_property(GLOBAL PROPERTY KUMIHIMO_CHECK_COMMAND_${name} "${command}")
endfunction()

# Extended checks run in every Release run, but in Debug only with full Debug
# coverage: the Nightly and release workflows. Integration Debug runs a
# representative selection without them (measure-core-ci.ps1 -Coverage
# representative). Mark only checks whose Debug cost is large and whose
# behavior other checks in the same suite also reach in Debug.
function(kumihimo_mark_extended_checks)
    get_property(registered GLOBAL PROPERTY KUMIHIMO_CHECKS)
    foreach(name IN LISTS ARGN)
        if(NOT name IN_LIST registered)
            message(FATAL_ERROR "Cannot mark ${name} extended: it is not a registered Kumihimo check")
        endif()
        get_property(extended GLOBAL PROPERTY KUMIHIMO_CHECK_EXTENDED_${name})
        if(extended)
            message(FATAL_ERROR "Kumihimo check ${name} is marked extended twice")
        endif()
        set_property(TEST ${name} APPEND PROPERTY LABELS extended)
        set_property(GLOBAL PROPERTY KUMIHIMO_CHECK_EXTENDED_${name} true)
    endforeach()
endfunction()

# Runs a built target. Its suite target builds it, so the suite runs alone.
function(kumihimo_add_check name target kind suite)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "Kumihimo check ${name} runs '${target}', which is not a target")
    endif()
    if(suite IN_LIST KUMIHIMO_SUITES_WITHOUT_TARGET)
        message(FATAL_ERROR "Kumihimo check ${name} runs a built target, which suite '${suite}' does not build")
    endif()
    kumihimo_register_check(${name} ${kind} ${suite} ${target} ${target} ${ARGN})
    add_dependencies(kumihimo_suite_${suite} ${target})
endfunction()

# Runs a command that needs nothing built first, such as cmake -P.
function(kumihimo_add_command_check name kind suite command)
    if(TARGET "${command}")
        message(FATAL_ERROR "Kumihimo check ${name} runs target '${command}'; use kumihimo_add_check")
    endif()
    kumihimo_register_check(${name} ${kind} ${suite} "" ${command} ${ARGN})
endfunction()

function(kumihimo_collect_tests directory result)
    get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
    get_property(subdirectories DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
    foreach(subdirectory IN LISTS subdirectories)
        kumihimo_collect_tests(${subdirectory} nested)
        list(APPEND tests ${nested})
    endforeach()
    set(${result} ${tests} PARENT_SCOPE)
endfunction()

# Called once every check is registered. Configure fails if a test anywhere in
# Kumihimo's directories was added without a suite, then writes the manifest
# that scripts/check-ci-suites.ps1 compares with the CTest inventory:
# <build>/ci-suites/<configuration>.json, one file per configuration.
function(kumihimo_finish_check_registration)
    kumihimo_collect_tests(${PROJECT_SOURCE_DIR} tests)
    get_property(registered GLOBAL PROPERTY KUMIHIMO_CHECKS)
    set(unregistered ${tests})
    if(registered)
        list(REMOVE_ITEM unregistered ${registered})
    endif()
    if(unregistered)
        list(JOIN unregistered ", " unregistered)
        message(FATAL_ERROR "Tests added without a CI suite: ${unregistered}. Register them with "
            "kumihimo_add_check or kumihimo_add_command_check (cmake/testing/TestRegistration.cmake).")
    endif()

    set(suites "")
    foreach(suite IN LISTS KUMIHIMO_CI_SUITES)
        if(suite IN_LIST KUMIHIMO_HOSTED_SUITES)
            set(hosted true)
        else()
            set(hosted false)
        endif()
        if(suite IN_LIST KUMIHIMO_SUITES_WITHOUT_TARGET)
            set(target null)
        else()
            set(target "\"kumihimo_suite_${suite}\"")
        endif()
        list(APPEND suites "    {\"name\": \"${suite}\", \"target\": ${target}, \"hosted\": ${hosted}}")
    endforeach()
    set(checks "")
    foreach(name IN LISTS registered)
        get_property(kind GLOBAL PROPERTY KUMIHIMO_CHECK_KIND_${name})
        get_property(suite GLOBAL PROPERTY KUMIHIMO_CHECK_SUITE_${name})
        get_property(target GLOBAL PROPERTY KUMIHIMO_CHECK_TARGET_${name})
        get_property(command GLOBAL PROPERTY KUMIHIMO_CHECK_COMMAND_${name})
        get_property(extended GLOBAL PROPERTY KUMIHIMO_CHECK_EXTENDED_${name})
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
  \"kind\": \"kumihimoCiSuites\",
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

# Bundles of a reference application's scenarios with the pinned real fonts, one per font backend this build has,
# each verified. The first scenario is written twice: equal builds draw equal text, whatever fonts the system has.
function(kumihimo_add_reference_font_checks name target suite)
    if(NOT (KUMIHIMO_BUILD_FONTS_BUILTIN AND KUMIHIMO_BUILD_DEFAULT_FONTS))
        return()
    endif()
    set(backends builtin)
    if(KUMIHIMO_BUILD_FONTS)
        list(APPEND backends profile)
    endif()
    list(GET ARGN 0 repeated)
    foreach(backend IN LISTS backends)
        set(check ${name}_fonts_${backend})
        set(bundles ${CMAKE_CURRENT_BINARY_DIR}/reference-fonts/${name}/${backend})
        foreach(scenario IN LISTS ARGN)
            kumihimo_add_check(${check}.${scenario} ${target} smoke ${suite}
                --snapshot ${scenario} ${bundles}/${scenario} --fonts ${backend})
            set_tests_properties(${check}.${scenario} PROPERTIES FIXTURES_SETUP ${check}_${scenario})
            if(TARGET kumihimo_snapshot_cli)
                kumihimo_add_check(${check}_verify.${scenario} kumihimo_snapshot_cli smoke ${suite}
                    verify ${bundles}/${scenario})
                set_tests_properties(${check}_verify.${scenario} PROPERTIES FIXTURES_REQUIRED ${check}_${scenario})
            endif()
        endforeach()
        kumihimo_add_check(${check}_repeat.${repeated} ${target} smoke ${suite}
            --snapshot ${repeated} ${bundles}/repeat --fonts ${backend})
        set_tests_properties(${check}_repeat.${repeated} PROPERTIES FIXTURES_SETUP ${check}_repeated)
        kumihimo_add_command_check(${check}_equal smoke ${suite} "${CMAKE_COMMAND}"
            -DEXPECTED=${bundles}/${repeated} -DACTUAL=${bundles}/repeat
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/compare-directories.cmake)
        set_tests_properties(${check}_equal PROPERTIES FIXTURES_REQUIRED "${check}_${repeated};${check}_repeated")
    endforeach()
endfunction()
