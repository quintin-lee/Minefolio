find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
pkg_check_modules(WEBKIT2GTK REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
pkg_check_modules(APPINDICATOR QUIET IMPORTED_TARGET ayatana-appindicator3-0.1)

add_library(minefolio_desktop_env STATIC
    src/desktop_env.c
    src/desktop_config.c
    src/setup_page.c
)
target_include_directories(minefolio_desktop_env PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(minefolio_desktop_env PUBLIC _GNU_SOURCE)
target_compile_options(minefolio_desktop_env PRIVATE
    -Wall -Wextra -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
target_link_libraries(minefolio_desktop_env PUBLIC OpenSSL::Crypto)

add_executable(minefolio-desktop
    src/main.c
    src/embedded_server.c
    src/window_gtk3.c
)
set_target_properties(minefolio-desktop PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    INSTALL_RPATH "$ORIGIN/../lib"
)
target_include_directories(minefolio-desktop PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(minefolio-desktop PRIVATE
    _GNU_SOURCE
    MINEFOLIO_VERSION="${PROJECT_VERSION}"
)
if(APPINDICATOR_FOUND)
    target_compile_definitions(minefolio-desktop PRIVATE MINEFOLIO_HAVE_APPINDICATOR=1)
endif()
target_compile_options(minefolio-desktop PRIVATE
    -Wall -Wextra -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
if(UNIX AND NOT APPLE)
    target_link_options(minefolio-desktop PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
    if(OPENSSL_USE_STATIC_LIBS)
        target_link_options(minefolio-desktop PRIVATE
            -Wl,--exclude-libs,libssl.a
            -Wl,--exclude-libs,libcrypto.a
        )
    endif()
endif()
target_link_libraries(minefolio-desktop PRIVATE
    minefolio_desktop_env
    minefolio_core
    PkgConfig::GTK3
    PkgConfig::WEBKIT2GTK
    pthread
)
if(APPINDICATOR_FOUND)
    target_link_libraries(minefolio-desktop PRIVATE PkgConfig::APPINDICATOR)
endif()
add_dependencies(minefolio-desktop copy_assets)

add_executable(test_desktop_env
    tests/test_desktop_env.c
    src/embedded_server.c
)
set_target_properties(test_desktop_env PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_include_directories(test_desktop_env PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(test_desktop_env PRIVATE _GNU_SOURCE)
target_compile_options(test_desktop_env PRIVATE
    -Wall -Wextra -Wno-unused-parameter -UNDEBUG
)
target_link_libraries(test_desktop_env PRIVATE
    minefolio_desktop_env
    minefolio_core
    pthread
)
add_dependencies(test_desktop_env copy_assets)
add_test(NAME test_desktop_env COMMAND test_desktop_env)

add_executable(test_desktop_config
    tests/test_desktop_config.c
)
set_target_properties(test_desktop_config PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_include_directories(test_desktop_config PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(test_desktop_config PRIVATE _GNU_SOURCE)
target_compile_options(test_desktop_config PRIVATE
    -Wall -Wextra -Wno-unused-parameter -UNDEBUG
)
target_link_libraries(test_desktop_config PRIVATE
    minefolio_desktop_env
)
add_test(NAME test_desktop_config COMMAND test_desktop_config)

include(GNUInstallDirs)
install(TARGETS minefolio-desktop
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        COMPONENT minefolio_desktop)
install(FILES packaging/minefolio.desktop
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
        COMPONENT minefolio_desktop)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/public/android-chrome-192x192.png")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/public/android-chrome-192x192.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/192x192/apps"
            RENAME "minefolio.png"
            COMPONENT minefolio_desktop)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/public/android-chrome-512x512.png")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/public/android-chrome-512x512.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps"
            RENAME "minefolio.png"
            COMPONENT minefolio_desktop)
endif()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../backend/sql/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/minefolio/sql"
        COMPONENT minefolio_desktop)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/dist/index.html")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/dist/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/minefolio/dist"
            COMPONENT minefolio_desktop)
endif()
