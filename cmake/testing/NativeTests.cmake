# The native suite: desktop checks opted in with KUMIHIMO_TEST_NATIVE_HOST.
if(WIN32 AND KUMIHIMO_TEST_NATIVE_HOST)
    kumihimo_add_check(settings_starter_native kumihimo_settings_starter native native --native-smoke)
    kumihimo_add_check(inspector_hierarchy_native kumihimo_inspector_hierarchy native native --native-smoke)
    # Native windows share desktop focus and OS pointer capture.
    set_tests_properties(settings_starter_native inspector_hierarchy_native
        PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
