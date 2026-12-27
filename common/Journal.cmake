set(PX13_SYSTEMD_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/build/sys/usr/include" CACHE PATH "Local libsystemd headers")
if(NOT EXISTS "${PX13_SYSTEMD_INCLUDE}/systemd/sd-bus.h")
    # Compatibility with the original project-local SDK.
    set(PX13_SYSTEMD_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/../gpu/build/sys/usr/include")
endif()
function(px13_journal target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}"
        "${PX13_SYSTEMD_INCLUDE}")
    target_link_libraries(${target} PRIVATE -l:libsystemd.so.0)
endfunction()

function(px13_journal_tests)
    add_executable(journal-editors "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/JournalEditors.cpp")
    target_link_libraries(journal-editors PRIVATE Qt6::Widgets)
    px13_journal(journal-editors)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp")
    add_test(NAME journal-editors COMMAND journal-editors)
    set_tests_properties(journal-editors PROPERTIES TIMEOUT 10 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;TMPDIR=${CMAKE_BINARY_DIR}/tmp;DBUS_SYSTEM_BUS_ADDRESS=disabled:;DBUS_SESSION_BUS_ADDRESS=disabled:")
endfunction()
