# The native suite: desktop checks opted in with TESSERA_TEST_NATIVE_HOST.
if(WIN32 AND TESSERA_TEST_NATIVE_HOST)
    tessera_add_check(settings_starter_native tessera_settings_starter native native --native-smoke)
    tessera_add_check(inspector_hierarchy_native tessera_inspector_hierarchy native native --native-smoke)
    # Native windows share desktop focus and OS pointer capture.
    set_tests_properties(settings_starter_native inspector_hierarchy_native
        PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
