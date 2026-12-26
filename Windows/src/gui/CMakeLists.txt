file(READ "${CMAKE_CURRENT_SOURCE_DIR}/catalog.json" FLOPPA_CATALOG_JSON)
string(LENGTH "${FLOPPA_CATALOG_JSON}" _floppa_catalog_length)
if(_floppa_catalog_length GREATER 15000)
    message(FATAL_ERROR "catalog.json is ${_floppa_catalog_length} bytes; MSVC string literals are limited to about 16000 bytes. Split the embedded text.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/catalog.json")
configure_file(catalog_data.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/catalog_data.cpp" @ONLY)

add_library(floppa_gui_core STATIC
    core/text.cpp
    core/catalog.cpp
    core/config.cpp
    core/paths.cpp
    core/profiles.cpp
    core/settings.cpp
    core/stats.cpp
    core/output_parser.cpp
    core/log_buffer.cpp
    core/process_common.cpp
    core/hardware.cpp
    core/controller.cpp
    core/sysmon.cpp
    core/netprobe.cpp
    core/updater.cpp
    core/geometry.cpp
    core/tester.cpp
    core/cpu_sensors.cpp
    core/hw_format.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/catalog_data.cpp"
)
target_include_directories(floppa_gui_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(floppa_gui_core SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/third_party")
target_link_libraries(floppa_gui_core PUBLIC floppa_version Threads::Threads)

if(WIN32)
    target_sources(floppa_gui_core PRIVATE core/process_win32.cpp core/http_win32.cpp)
    target_link_libraries(floppa_gui_core PUBLIC ws2_32 winhttp psapi)
else()
    target_sources(floppa_gui_core PRIVATE core/process_posix.cpp core/http_posix.cpp)
    find_package(OpenSSL QUIET)
    if(OpenSSL_FOUND)
        target_compile_definitions(floppa_gui_core PRIVATE FLOPPA_GUI_HAVE_OPENSSL=1)
        target_link_libraries(floppa_gui_core PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    else()
        message(STATUS "GUI: OpenSSL not found; HTTPS update checks are unavailable in this GUI build")
    endif()
    target_link_libraries(floppa_gui_core PUBLIC ${CMAKE_DL_LIBS})
endif()

if(FLOPPA_BUILD_TESTS)
    set(_gui_tests "${PROJECT_SOURCE_DIR}/test/gui")

    add_executable(gui_script_player "${_gui_tests}/gui_script_player.cpp")
    target_link_libraries(gui_script_player PRIVATE Threads::Threads)
    target_compile_definitions(gui_script_player PRIVATE _CRT_SECURE_NO_WARNINGS)
    add_custom_command(TARGET gui_script_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${_gui_tests}/scenarios" "$<TARGET_FILE_DIR:gui_script_player>/scenarios")

    add_executable(gui_core_test "${_gui_tests}/gui_core_test.cpp")
    target_include_directories(gui_core_test PRIVATE "${_gui_tests}")
    target_link_libraries(gui_core_test PRIVATE floppa_gui_core)
    add_test(NAME gui_core_test COMMAND gui_core_test)
    set_tests_properties(gui_core_test PROPERTIES TIMEOUT 60)

    add_executable(gui_controller_test "${_gui_tests}/gui_controller_test.cpp")
    target_include_directories(gui_controller_test PRIVATE "${_gui_tests}")
    target_link_libraries(gui_controller_test PRIVATE floppa_gui_core)
    add_dependencies(gui_controller_test gui_script_player)
    add_test(NAME gui_controller_test COMMAND gui_controller_test $<TARGET_FILE:gui_script_player>)
    set_tests_properties(gui_controller_test PROPERTIES TIMEOUT 120)

    add_executable(gui_tester_test "${_gui_tests}/gui_tester_test.cpp")
    target_include_directories(gui_tester_test PRIVATE "${_gui_tests}")
    target_link_libraries(gui_tester_test PRIVATE floppa_gui_core)
    add_dependencies(gui_tester_test gui_script_player)
    add_test(NAME gui_tester_test COMMAND gui_tester_test $<TARGET_FILE:gui_script_player>)
    set_tests_properties(gui_tester_test PROPERTIES TIMEOUT 180)

    if(WIN32)
        add_executable(gui_tray_test "${_gui_tests}/gui_tray_test.cpp" ui/tray_win32.cpp)
        target_include_directories(gui_tray_test PRIVATE "${_gui_tests}" "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(gui_tray_test PRIVATE shell32 user32)
        add_test(NAME gui_tray_test COMMAND gui_tray_test)
        set_tests_properties(gui_tray_test PROPERTIES TIMEOUT 60)
    endif()

    if(TARGET floppaminer)
        add_executable(gui_engine_args_test "${_gui_tests}/gui_engine_args_test.cpp")
        target_include_directories(gui_engine_args_test PRIVATE "${_gui_tests}")
        target_link_libraries(gui_engine_args_test PRIVATE floppa_gui_core)
        add_dependencies(gui_engine_args_test floppaminer)
        add_test(NAME gui_engine_args_test COMMAND gui_engine_args_test $<TARGET_FILE:floppaminer>)
        set_tests_properties(gui_engine_args_test PROPERTIES TIMEOUT 300)
    endif()

    if(FLOPPA_GUI_TEST_OUTPUT_DIR)
        foreach(_floppa_gui_test gui_script_player gui_core_test gui_controller_test gui_tester_test gui_tray_test gui_engine_args_test)
            if(TARGET ${_floppa_gui_test})
                set_target_properties(${_floppa_gui_test} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${FLOPPA_GUI_TEST_OUTPUT_DIR}")
            endif()
        endforeach()
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME gui_catalog_test COMMAND "${Python3_EXECUTABLE}" "${_gui_tests}/gui_catalog_test.py")
        set_tests_properties(gui_catalog_test PROPERTIES TIMEOUT 30)
    endif()
endif()

set(FLTK_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLUID OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FORMS OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_GL OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_HTML_DOCS OFF CACHE BOOL "" FORCE)
set(FLTK_MSVC_RUNTIME_DLL OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_SVG OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_PRINT_SUPPORT OFF CACHE BOOL "" FORCE)
set(FLTK_BACKEND_WAYLAND OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_LIBJPEG OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_LIBPNG OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
set(FLTK_USE_PANGO OFF CACHE BOOL "" FORCE)
add_subdirectory("${PROJECT_SOURCE_DIR}/third_party/FLTK" "${CMAKE_BINARY_DIR}/fltk" EXCLUDE_FROM_ALL)
foreach(_floppa_fltk_target fltk fltk_images fltk_png fltk_jpeg fltk_z)
    if(TARGET ${_floppa_fltk_target})
        if(MSVC)
            target_compile_options(${_floppa_fltk_target} PRIVATE /w)
        else()
            target_compile_options(${_floppa_fltk_target} PRIVATE -w)
        endif()
    endif()
endforeach()

set(FLOPPA_GUI_UI_SOURCES
    main_gui.cpp
    ui/theme.cpp
    ui/widgets.cpp
    ui/app.cpp
    ui/dialogs.cpp
    ui/platform.cpp
    ui/page_dashboard.cpp
    ui/page_mining.cpp
    ui/page_setup.cpp
    ui/page_tester.cpp
    ui/page_hardware.cpp
    ui/page_profiles.cpp
    ui/page_logs.cpp
    ui/page_settings.cpp
    ui/main_window.cpp
)
if(WIN32)
    list(APPEND FLOPPA_GUI_UI_SOURCES ui/tray_win32.cpp)
else()
    list(APPEND FLOPPA_GUI_UI_SOURCES ui/tray_stub.cpp)
endif()
if(WIN32)
    configure_file("${PROJECT_SOURCE_DIR}/asset/floppaminer-gui.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/floppaminer-gui.rc" @ONLY)
    list(APPEND FLOPPA_GUI_UI_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/floppaminer-gui.rc")
    add_executable(floppaminer_gui WIN32 ${FLOPPA_GUI_UI_SOURCES})
else()
    add_executable(floppaminer_gui ${FLOPPA_GUI_UI_SOURCES})
endif()
set_target_properties(floppaminer_gui PROPERTIES OUTPUT_NAME floppaminer-gui)
if(TARGET floppaminer)
    set_target_properties(floppaminer_gui PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:floppaminer>")
endif()
target_include_directories(floppaminer_gui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(floppaminer_gui PRIVATE floppa_gui_core fltk)
get_target_property(_floppa_fltk_includes fltk INTERFACE_INCLUDE_DIRECTORIES)
if(_floppa_fltk_includes)
    target_include_directories(floppaminer_gui SYSTEM PRIVATE ${_floppa_fltk_includes})
endif()
if(MSVC)
    target_link_options(floppaminer_gui PRIVATE /ENTRY:mainCRTStartup /DEPENDENTLOADFLAG:0x800)
endif()
