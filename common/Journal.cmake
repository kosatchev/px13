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
