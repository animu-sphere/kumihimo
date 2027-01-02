# Text between each window and another process through the Windows clipboard, in a window station other than the user's, so
# it needs no desktop session and leaves the user's clipboard alone.
if(WIN32)
    add_executable(kumihimo_clipboard_exchange tests/native/clipboard_exchange.cpp)
    target_link_libraries(kumihimo_clipboard_exchange PRIVATE kumihimo::core user32)
    add_dependencies(kumihimo_clipboard_exchange kumihimo_settings_starter kumihimo_inspector_hierarchy)
    kumihimo_add_check(settings_starter_clipboard kumihimo_clipboard_exchange smoke examples
        line $<TARGET_FILE:kumihimo_settings_starter>)
    kumihimo_add_check(inspector_hierarchy_clipboard kumihimo_clipboard_exchange smoke inspector
        lines $<TARGET_FILE:kumihimo_inspector_hierarchy>)
    set_tests_properties(settings_starter_clipboard inspector_hierarchy_clipboard PROPERTIES TIMEOUT 120)
endif()
# The native suite: desktop checks opted in with KUMIHIMO_TEST_NATIVE_HOST.
if(WIN32 AND KUMIHIMO_TEST_NATIVE_HOST)
    kumihimo_add_check(settings_starter_native kumihimo_settings_starter native native --native-smoke)
    kumihimo_add_check(inspector_hierarchy_native kumihimo_inspector_hierarchy native native --native-smoke)
    # Native windows share desktop focus and OS pointer capture.
    set_tests_properties(settings_starter_native inspector_hierarchy_native
        PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
