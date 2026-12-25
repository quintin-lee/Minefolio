cmake_minimum_required(VERSION 3.20)
project(minefolio_desktop_win VERSION 1.6.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()

add_executable(test_win_config
    tests/test_win_config.cpp
    src/config.cpp
    src/setup_page.cpp
)
target_include_directories(test_win_config PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(MSVC)
    target_compile_options(test_win_config PRIVATE /W4 /utf-8 /UNDEBUG)
else()
    target_compile_options(test_win_config PRIVATE -Wall -Wextra -Werror -UNDEBUG)
endif()
add_test(NAME test_win_config COMMAND test_win_config)

if(WIN32)
    set(WEBVIEW2_SDK_DIR "" CACHE PATH "Path to extracted Microsoft.Web.WebView2 NuGet package")
    if(NOT WEBVIEW2_SDK_DIR OR NOT EXISTS "${WEBVIEW2_SDK_DIR}/build/native/include/WebView2.h")
        message(FATAL_ERROR
            "WEBVIEW2_SDK_DIR must point to an extracted Microsoft.Web.WebView2 NuGet package "
            "(missing build/native/include/WebView2.h).")
    endif()

    set(WEBVIEW2_INCLUDE_DIR "${WEBVIEW2_SDK_DIR}/build/native/include")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(WEBVIEW2_ARCH_DIR "x64")
    else()
        set(WEBVIEW2_ARCH_DIR "x86")
    endif()
    set(WEBVIEW2_LIB "${WEBVIEW2_SDK_DIR}/build/native/${WEBVIEW2_ARCH_DIR}/WebView2Loader.dll.lib")
    set(WEBVIEW2_DLL "${WEBVIEW2_SDK_DIR}/build/native/${WEBVIEW2_ARCH_DIR}/WebView2Loader.dll")
    if(NOT EXISTS "${WEBVIEW2_LIB}" OR NOT EXISTS "${WEBVIEW2_DLL}")
        message(FATAL_ERROR "Missing WebView2Loader library/DLL under ${WEBVIEW2_SDK_DIR}/build/native/${WEBVIEW2_ARCH_DIR}")
    endif()

    add_executable(minefolio-desktop WIN32
        src/main.cpp
        src/window_win32.cpp
        src/window_win32_handlers.cpp
        src/config.cpp
        src/setup_page.cpp
        resources/app.rc
        resources/app.manifest
    )
    target_include_directories(minefolio-desktop PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/public"
        "${WEBVIEW2_INCLUDE_DIR}"
    )
    target_compile_definitions(minefolio-desktop PRIVATE
        UNICODE
        _UNICODE
        MINEFOLIO_VERSION="${PROJECT_VERSION}"
    )
    if(MSVC)
        target_compile_options(minefolio-desktop PRIVATE /W4 /utf-8)
        target_link_options(minefolio-desktop PRIVATE /ENTRY:wmainCRTStartup)
    else()
        target_compile_options(minefolio-desktop PRIVATE -Wall -Wextra)
        target_link_options(minefolio-desktop PRIVATE -mwindows -municode)
    endif()
    target_link_libraries(minefolio-desktop PRIVATE
        "${WEBVIEW2_LIB}"
        user32
        shell32
        ole32
        shlwapi
        gdi32
        advapi32
    )
    add_custom_command(TARGET minefolio-desktop POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WEBVIEW2_DLL}"
            "$<TARGET_FILE_DIR:minefolio-desktop>/WebView2Loader.dll"
    )
endif()
