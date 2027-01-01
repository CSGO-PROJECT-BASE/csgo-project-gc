project(launcher)

# messy
function(launcher_target NAME DEDICATED)
    if (WIN32)
        add_executable(${NAME} WIN32 launcher_win.cpp launcher.rc)
    else()
        add_executable(${NAME} launcher_unix.cpp)
    endif()
    
    set_target_properties(${NAME} PROPERTIES OUTPUT_NAME ${NAME}${GC_EXE_SUFFIX})

    # The Windows game exe players start is built as "CSGO Project.exe"
    # (29 Sep 2026; before that it was built as csgo.exe and shipped renamed
    # to csgo_runtime.exe). The target keeps the name csgo, so
    # "--target csgo" in build-game.bat is unchanged. The icon is game.ico,
    # the minimalist CS logo.
    if (WIN32 AND NOT DEDICATED)
        set_target_properties(${NAME} PROPERTIES OUTPUT_NAME "CSGO Project${GC_EXE_SUFFIX}")
    endif()
    
    if (MSVC)
        # we need large address awareness and a larger stack to not crash
        target_link_options(${NAME} PRIVATE /LARGEADDRESSAWARE /STACK:1572864)
    endif()
    
    # apple message box
    if (APPLE)
        target_link_libraries(${NAME} PRIVATE "-framework Foundation")
    endif()

    if (DEDICATED)
        target_compile_definitions(${NAME} PRIVATE DEDICATED)
    endif()
    
    target_compile_definitions(${NAME} PRIVATE
        GC_LIB_DIR="${GC_LIB_DIR}"
        GC_LIB_SUFFIX="${GC_LIB_SUFFIX}"
        GC_LIB_EXTENSION="${CMAKE_SHARED_LIBRARY_SUFFIX}")
    
    if (OUTDIR)
        add_custom_command(TARGET ${NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
            $<TARGET_FILE:${NAME}>
            ${OUTDIR}/$<TARGET_FILE_NAME:${NAME}>
            VERBATIM)
    endif()
endfunction()

launcher_target(csgo OFF)

if (WIN32 OR (IS_32BIT AND NOT APPLE))
    launcher_target(srcds ON)
endif()
