cmake_minimum_required(VERSION 3.16)
project(minefolio VERSION 1.6.5 LANGUAGES C)

if(NOT CMAKE_C_COMPILER_LAUNCHER AND DEFINED ENV{CMAKE_C_COMPILER_LAUNCHER} AND NOT "$ENV{CMAKE_C_COMPILER_LAUNCHER}" STREQUAL "")
    set(CMAKE_C_COMPILER_LAUNCHER "$ENV{CMAKE_C_COMPILER_LAUNCHER}" CACHE STRING "C compiler launcher")
endif()
if(NOT CMAKE_CXX_COMPILER_LAUNCHER AND DEFINED ENV{CMAKE_CXX_COMPILER_LAUNCHER} AND NOT "$ENV{CMAKE_CXX_COMPILER_LAUNCHER}" STREQUAL "")
    set(CMAKE_CXX_COMPILER_LAUNCHER "$ENV{CMAKE_CXX_COMPILER_LAUNCHER}" CACHE STRING "CXX compiler launcher")
endif()

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Dependencies.cmake")

# Opt-in sanitizer build for dev (default flags untouched):
#   cmake -S backend -B backend/build-asan -DMINEFOLIO_SANITIZE=ON
option(MINEFOLIO_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
option(MINEFOLIO_TSAN "Build with ThreadSanitizer" OFF)
option(MINEFOLIO_COVERAGE "Build with gcov line/branch coverage instrumentation" OFF)
set(MINEFOLIO_ASAN_RSS_LIMIT_MB "2048" CACHE STRING "Hard RSS limit (MB) for ASan test binaries")

# cmocka-backed unit tests. AUTO uses cmocka when pkg-config finds it (CI
# installs libcmocka-dev); ON makes it mandatory; OFF skips those targets so
# builds without the dependency stay unchanged.
set(MINEFOLIO_CMOCKA "AUTO" CACHE STRING "cmocka unit tests: AUTO / ON / OFF")
set_property(CACHE MINEFOLIO_CMOCKA PROPERTY STRINGS AUTO ON OFF)
set(MINEFOLIO_HAVE_CMOCKA OFF)
if(NOT MINEFOLIO_CMOCKA STREQUAL "OFF")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(CMOCKA QUIET cmocka)
    endif()
    if(CMOCKA_FOUND)
        set(MINEFOLIO_HAVE_CMOCKA ON)
    elseif(MINEFOLIO_CMOCKA STREQUAL "ON")
        message(FATAL_ERROR "MINEFOLIO_CMOCKA=ON but cmocka was not found via pkg-config")
    else()
        message(STATUS "cmocka not found — skipping cmocka-backed unit tests (AUTO)")
    endif()
endif()
if(MINEFOLIO_COVERAGE)
    add_compile_options(-O0 -g --coverage)
    add_link_options(--coverage)
endif()
if(MINEFOLIO_SANITIZE AND MINEFOLIO_TSAN)
    message(FATAL_ERROR "MINEFOLIO_SANITIZE and MINEFOLIO_TSAN cannot be enabled simultaneously")
endif()
if(MINEFOLIO_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CTestCustom.cmake.in"
        "${CMAKE_BINARY_DIR}/CTestCustom.cmake"
        @ONLY
    )
else()
    file(REMOVE "${CMAKE_BINARY_DIR}/CTestCustom.cmake")
endif()
if(MINEFOLIO_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

# Pure-C financial core + domain rules (zero csilk / DB / HTTP dependencies)
file(GLOB_RECURSE DOMAIN_SOURCES CONFIGURE_DEPENDS
    "src/core/financial/*.c"
    "src/domain/*.c"
)

# decimal.c / decimal_parse.c 在原生 __int128 后端下豁免 -Wpedantic；
# 便携回退目标（MINEFOLIO_DECIMAL_PORTABLE_STRICT）不豁免，强制走严格 -Wpedantic -Werror
set_source_files_properties(
    src/core/financial/decimal.c
    src/core/financial/decimal_parse.c
    PROPERTIES COMPILE_OPTIONS
        "$<$<AND:$<C_COMPILER_ID:GNU,Clang>,$<NOT:$<BOOL:$<TARGET_PROPERTY:MINEFOLIO_DECIMAL_PORTABLE_STRICT>>>>:-Wno-pedantic>"
)

add_library(minefolio_domain STATIC ${DOMAIN_SOURCES})
target_include_directories(minefolio_domain PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(minefolio_domain PUBLIC _GNU_SOURCE)
target_compile_options(minefolio_domain PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
target_link_libraries(minefolio_domain PUBLIC OpenSSL::Crypto m)

# Minefolio application / infrastructure / interface sources
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.c")
set(LIB_SOURCES ${SOURCES})
list(FILTER LIB_SOURCES EXCLUDE REGEX "src/(main\\.c$|core/financial/|domain/)")

add_library(minefolio_core STATIC ${LIB_SOURCES})
target_include_directories(minefolio_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(PQ_INCLUDE_DIRS)
    target_include_directories(minefolio_core PUBLIC ${PQ_INCLUDE_DIRS})
endif()
target_compile_definitions(minefolio_core PUBLIC
    _GNU_SOURCE
    MINEFOLIO_VERSION="${PROJECT_VERSION}"
)
target_compile_definitions(minefolio_core PRIVATE
    MINEFOLIO_STRICT_DB_JSON=1
)
target_compile_options(minefolio_core PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
target_link_libraries(minefolio_core PUBLIC
    minefolio_domain
    csilk
    csilk_ai::ai
    csilk_workflow::core
    csilk_workflow::agent
    csilk_workflow::grid
    csilk_vector::vector
    csilk_raft::raft
    OpenSSL::Crypto
    CURL::libcurl
    ${PQ_LIBRARIES}
    m
)

add_executable(minefolio src/main.c)
target_compile_options(minefolio PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
if(UNIX AND NOT APPLE)
    target_link_options(minefolio PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()
target_link_libraries(minefolio PRIVATE minefolio_core)

# ---------------------------------------------------------------------------
# reset-password: 独立运维 CLI（重置用户密码/关闭 2FA）
#
# 设计：本工具**不链接 minefolio_core**——它只需 csilk 的 db + bcrypt + json
# 与数据库驱动（sqlite3 / libpq），与运行时容器已安装的共享库保持一致，
# 避免拉入整个应用层。哈希算法与 cost 与 application/auth/usecases.c 严格
# 一致，保证写回的 hash 可被 Web 登录路径 csilk_bcrypt_verify 直接验证。
#
# 链接项：csilk（驱动 + bcrypt + json）+ OpenSSL(crypto) + libpq（仅当可用）
# + pthread。工具二进制随 build 目录产出，Dockerfile 将其拷入 /usr/local/bin，
# 使 `docker exec minefolio /usr/local/bin/reset-password ...` 可直接用于后台维护。
# ---------------------------------------------------------------------------
add_executable(reset-password tools/reset-password.c src/common/mf_bcrypt.c)
target_include_directories(reset-password PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(reset-password PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
if(UNIX AND NOT APPLE)
    target_link_options(reset-password PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()
target_link_libraries(reset-password PRIVATE csilk OpenSSL::Crypto pthread ${PQ_LIBRARIES})

add_executable(delete-user
    tools/delete-user.c
    src/common/user_purge.c
    src/common/user_purge_inspect.c
    src/common/user_purge_transfer.c
    src/common/user_purge_transfer_cats.c
)
target_include_directories(delete-user PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(PQ_INCLUDE_DIRS)
    target_include_directories(delete-user PRIVATE ${PQ_INCLUDE_DIRS})
endif()
target_compile_definitions(delete-user PRIVATE _GNU_SOURCE)
target_compile_options(delete-user PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
    -fstack-protector-strong -Wformat -Wformat-security
    $<$<AND:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>,$<NOT:$<BOOL:${MINEFOLIO_COVERAGE}>>>:-D_FORTIFY_SOURCE=2>
)
if(UNIX AND NOT APPLE)
    target_link_options(delete-user PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()
target_link_libraries(delete-user PRIVATE csilk OpenSSL::Crypto pthread sqlite3 ${PQ_LIBRARIES})

# ---------------------------------------------------------------------------
# Pre-build auto-format: keep src/**/*.{c,h} conformant to .clang-format
# Requires clang-format >= 14 (.clang-format uses AlignTrailingComments Kind:)
# Third-party / generated code (build/, deps/, _deps/, vendor/, third_party/)
# is explicitly excluded so the hook never touches external libraries.
# ---------------------------------------------------------------------------
find_program(CLANG_FORMAT_EXE
    NAMES clang-format clang-format-18 clang-format-17 clang-format-16
          clang-format-15 clang-format-14
)

if(CLANG_FORMAT_EXE)
    file(GLOB_RECURSE FORMAT_SOURCES "src/*.c" "src/*.h")
    # Hard guarantee: never format third-party or generated code
    list(FILTER FORMAT_SOURCES EXCLUDE REGEX "(/|^)(build|deps|_deps|vendor|third[_-]?party)/")
    if(FORMAT_SOURCES)
        set(FORMAT_STAMP "${CMAKE_BINARY_DIR}/clang-format.stamp")
        add_custom_command(
            OUTPUT "${FORMAT_STAMP}"
            COMMAND ${CMAKE_COMMAND}
                -DCLANG_FORMAT="${CLANG_FORMAT_EXE}"
                "-DSOURCES=${FORMAT_SOURCES}"
                -DSTAMP="${FORMAT_STAMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/FormatSources.cmake"
            DEPENDS ${FORMAT_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/.clang-format"
            COMMENT "Checking source formatting"
            VERBATIM
        )
        # Opt-in manual target (`cmake --build build --target format_sources`) so normal builds
        # never mutate tracked source files in-place.
        add_custom_target(format_sources DEPENDS "${FORMAT_STAMP}")
    else()
        message(STATUS "no sources to format - skipping pre-build auto-format")
    endif()
else()
    message(STATUS "clang-format not found - skipping pre-build auto-format")
endif()

# Copy config and sql on build
add_custom_target(copy_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "${CMAKE_BINARY_DIR}/config"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/sql"
        "${CMAKE_BINARY_DIR}/sql"
)
add_dependencies(minefolio copy_assets)
if(DEFINED csilk_SOURCE_DIR)
    add_custom_command(TARGET minefolio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${csilk_SOURCE_DIR}/share"
            "${CMAKE_BINARY_DIR}/share"
    )
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UnitTests.cmake")

# ==========================================
# Micro-benchmarks (opt-in; see scripts/benchmark.sh)
# ==========================================
option(MINEFOLIO_BUILD_BENCHMARKS "Build micro-benchmark executables (decimal, ledger math)" OFF)
if(MINEFOLIO_BUILD_BENCHMARKS)
    add_executable(bench_decimal
        benchmarks/bench_util.c
        benchmarks/bench_decimal.c
    )
    target_include_directories(bench_decimal PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src benchmarks)
    target_compile_options(bench_decimal PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(bench_decimal PRIVATE minefolio_core m)

    add_executable(bench_ledger_math
        benchmarks/bench_util.c
        benchmarks/bench_ledger_math.c
    )
    target_include_directories(bench_ledger_math PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src benchmarks)
    target_compile_options(bench_ledger_math PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(bench_ledger_math PRIVATE minefolio_core m)
endif()

# ==========================================
# Linux Desktop Client (opt-in; GTK3 + WebKitGTK 4.1)
# ==========================================
option(MINEFOLIO_BUILD_DESKTOP "Build Linux desktop application (GTK3 + WebKitGTK)" OFF)
if(MINEFOLIO_BUILD_DESKTOP)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../desktop" "${CMAKE_BINARY_DIR}/desktop")
endif()
