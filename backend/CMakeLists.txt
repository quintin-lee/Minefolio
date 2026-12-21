cmake_minimum_required(VERSION 3.16)
project(minefolio VERSION 1.6.4 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries by default" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "Build static libraries" FORCE)
set(CSILK_BUILD_SHARED OFF CACHE BOOL "Build shared library (in addition to static)" FORCE)
set(CSILK_ENABLE_DB            ON CACHE BOOL "Enable csilk DB drivers & migrations" FORCE)
set(CSILK_ENABLE_MIDDLEWARE    ON CACHE BOOL "Enable csilk middleware & JWT" FORCE)
set(CSILK_ENABLE_OBSERVABILITY ON CACHE BOOL "Enable csilk observability & admin dashboard" FORCE)
set(CSILK_ENABLE_MQ            ON CACHE BOOL "Enable csilk messaging/MQ" FORCE)
set(CSILK_ENABLE_OPENAPI       OFF CACHE BOOL "Disable csilk OpenAPI module" FORCE)
set(CSILK_BUILD_TESTS          OFF CACHE BOOL "Disable csilk internal tests" FORCE)
set(CSILK_BUILD_EXAMPLES       OFF CACHE BOOL "Disable csilk internal examples" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Don't update already-populated dependencies" FORCE)

# Optional csilk DB driver controls. Minefolio only uses SQLite and PostgreSQL
# (and desktop builds only use embedded SQLite); disabling unused drivers avoids
# accidentally linking runner-installed libraries such as libmysqlclient.so.21.
option(MINEFOLIO_ENABLE_MYSQL    "Enable csilk MySQL driver" OFF)
option(MINEFOLIO_ENABLE_POSTGRES "Enable PostgreSQL (libpq) driver" ON)
option(MINEFOLIO_ENABLE_MONGODB  "Enable csilk MongoDB driver" OFF)
option(MINEFOLIO_ENABLE_REDIS    "Enable csilk Redis (hiredis) driver" OFF)

function(_minefolio_toggle_csilk_dep enabled)
    foreach(var_name IN LISTS ARGN)
        if(NOT ${enabled})
            set(${var_name} OFF CACHE STRING "Disabled by Minefolio build option" FORCE)
        elseif(DEFINED CACHE{${var_name}} AND "$CACHE{${var_name}}" STREQUAL "OFF")
            unset(${var_name} CACHE)
        endif()
    endforeach()
endfunction()

_minefolio_toggle_csilk_dep(MINEFOLIO_ENABLE_MYSQL    MYSQL_LIB MYSQL_INCLUDE_DIR)
_minefolio_toggle_csilk_dep(MINEFOLIO_ENABLE_POSTGRES PQ_LIB PQ_INCLUDE_DIR)
_minefolio_toggle_csilk_dep(MINEFOLIO_ENABLE_MONGODB  MONGOC_LIB MONGOC_INCLUDE_DIR BSON_LIB BSON_INCLUDE_DIR)
_minefolio_toggle_csilk_dep(MINEFOLIO_ENABLE_REDIS    HIREDIS_LIB HIREDIS_INCLUDE_DIR)

# csilk 版本可通过 -DMINEFOLIO_CSILK_GIT_TAG=... 覆盖，便于升级演练与兼容性验证；
# 可选通过 -DMINEFOLIO_CSILK_SOURCE_DIR=... 指定本地 checkout（或使用 deps/csilk）。
set(MINEFOLIO_CSILK_GIT_TAG    "v2.0.3" CACHE STRING "csilk framework git tag/branch to fetch when no local checkout exists")
set(MINEFOLIO_CSILK_AI_GIT_TAG "v2.1.1" CACHE STRING "csilk-ai git tag/branch to fetch when no local checkout exists")
set(MINEFOLIO_CMOD_GIT_TAG     "v0.1.0" CACHE STRING "cmod git tag/branch to fetch when no local checkout exists")
set(MINEFOLIO_CSILK_SOURCE_DIR    "" CACHE PATH "Optional local path to csilk v2.x source checkout")
set(MINEFOLIO_CSILK_AI_SOURCE_DIR "" CACHE PATH "Optional local path to csilk-ai source checkout")
set(MINEFOLIO_CMOD_SOURCE_DIR     "" CACHE PATH "Optional local path to cmod source checkout")

if(MINEFOLIO_CSILK_SOURCE_DIR AND EXISTS "${MINEFOLIO_CSILK_SOURCE_DIR}/CMakeLists.txt")
    FetchContent_Declare(csilk SOURCE_DIR "${MINEFOLIO_CSILK_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../deps/csilk/CMakeLists.txt")
    FetchContent_Declare(
        csilk
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../deps/csilk"
    )
else()
    FetchContent_Declare(
        csilk
        GIT_REPOSITORY https://github.com/csilk-dev/csilk.git
        GIT_TAG        ${MINEFOLIO_CSILK_GIT_TAG}
    )
endif()

FetchContent_MakeAvailable(csilk)

set(CMODEL_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(CMODEL_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(CMODEL_WITH_LIBUV OFF CACHE BOOL "" FORCE)
set(CMODEL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CMODEL_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CMODEL_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(CMODEL_ENABLE_FUZZ OFF CACHE BOOL "" FORCE)
if(MINEFOLIO_CMOD_SOURCE_DIR AND EXISTS "${MINEFOLIO_CMOD_SOURCE_DIR}/CMakeLists.txt")
    FetchContent_Declare(cmodel SOURCE_DIR "${MINEFOLIO_CMOD_SOURCE_DIR}")
else()
    FetchContent_Declare(
        cmodel
        GIT_REPOSITORY https://github.com/csilk-dev/cmod.git
        GIT_TAG        ${MINEFOLIO_CMOD_GIT_TAG}
        GIT_SHALLOW    TRUE
        GIT_SUBMODULES ""
    )
endif()
if(TARGET yyjson AND NOT TARGET yyjson::yyjson)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/yyjson-shim")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/yyjson-shim/yyjson-config.cmake"
        "add_library(yyjson::yyjson INTERFACE IMPORTED)\n"
        "set_target_properties(yyjson::yyjson PROPERTIES INTERFACE_LINK_LIBRARIES yyjson)\n")
    set(yyjson_DIR "${CMAKE_CURRENT_BINARY_DIR}/yyjson-shim")
endif()
FetchContent_MakeAvailable(cmodel)

if(MINEFOLIO_CSILK_AI_SOURCE_DIR AND EXISTS "${MINEFOLIO_CSILK_AI_SOURCE_DIR}/packages/ai/CMakeLists.txt")
    set(csilk_ai_SOURCE_DIR "${MINEFOLIO_CSILK_AI_SOURCE_DIR}")
else()
    FetchContent_Declare(
        csilk_ai
        GIT_REPOSITORY https://github.com/csilk-dev/csilk-ai.git
        GIT_TAG        ${MINEFOLIO_CSILK_AI_GIT_TAG}
        GIT_SHALLOW    TRUE
        GIT_SUBMODULES ""
    )
    FetchContent_GetProperties(csilk_ai)
    if(NOT csilk_ai_POPULATED)
        FetchContent_Populate(csilk_ai)
    endif()
endif()

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)
if(NOT TARGET csilk::yaml)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(WF_YAML QUIET IMPORTED_TARGET yaml-0.1)
    endif()
    if(TARGET PkgConfig::WF_YAML)
        add_library(csilk_wf_yaml INTERFACE)
        target_link_libraries(csilk_wf_yaml INTERFACE PkgConfig::WF_YAML)
    else()
        find_library(WF_YAML_LIB NAMES yaml libyaml REQUIRED)
        find_path(WF_YAML_INCLUDE_DIR yaml.h PATH_SUFFIXES yaml REQUIRED)
        add_library(csilk_wf_yaml INTERFACE)
        target_include_directories(csilk_wf_yaml INTERFACE "${WF_YAML_INCLUDE_DIR}")
        target_link_libraries(csilk_wf_yaml INTERFACE "${WF_YAML_LIB}")
    endif()
    set(_csilk_wf_yaml_target csilk_wf_yaml)
else()
    set(_csilk_wf_yaml_target csilk::yaml)
endif()

add_library(csilk_vector STATIC
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/vector_hnsw.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/vector_hnsw_io.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/vector_simd.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/vector_embedded.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/hnsw_plugin.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/vector.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/milvus.c"
    "${csilk_ai_SOURCE_DIR}/packages/vector/src/qdrant.c"
)
add_library(csilk_vector::vector ALIAS csilk_vector)
target_compile_features(csilk_vector PUBLIC c_std_23)
target_include_directories(csilk_vector
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/vector/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/vector/src"
)
target_link_libraries(csilk_vector PUBLIC csilk::runtime csilk::base CURL::libcurl)
if(UNIX)
    target_link_libraries(csilk_vector PUBLIC m)
endif()

add_library(csilk_raft STATIC
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/common/wal.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_wal.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_consensus.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_transport.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_rpc.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_snapshot.c"
    "${csilk_ai_SOURCE_DIR}/packages/raft/src/raft_membership.c"
)
add_library(csilk_raft::raft ALIAS csilk_raft)
target_compile_features(csilk_raft PUBLIC c_std_23)
target_include_directories(csilk_raft
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/raft/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/raft/src"
)
target_link_libraries(csilk_raft PUBLIC csilk::runtime csilk::base Threads::Threads)
if(UNIX)
    target_link_libraries(csilk_raft PUBLIC m)
endif()

add_library(csilk_ai STATIC
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/ai.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/ai_monitor.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/ai_context.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/ai_trace.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/cmodel_driver.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/cmodel_driver_specs.c"
    "${csilk_ai_SOURCE_DIR}/packages/ai/src/tool_registry.c"
)
add_library(csilk_ai::ai ALIAS csilk_ai)
target_compile_features(csilk_ai PUBLIC c_std_23)
target_include_directories(csilk_ai
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/ai/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/ai/src"
)
target_link_libraries(csilk_ai
    PUBLIC
    csilk::app
    csilk::http
    csilk::runtime
    csilk::base
    csilk::mq
    CURL::libcurl
    PRIVATE
    cmodel_static
)
if(UNIX)
    target_link_libraries(csilk_ai PUBLIC m ${CMAKE_DL_LIBS})
endif()

add_library(csilk_workflow_core STATIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/common/wal.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/wf_ctx.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/wf_graph.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/wf_node.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/wf_run.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/wf_resume.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/workflow_loader.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/workflow_dsl.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/dag/workflow_manager.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/policy/wf_monitor.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/policy/wf_trace.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/policy/workflow_wal.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/policy/workflow_debug.c"
)
add_library(csilk_workflow::core ALIAS csilk_workflow_core)
target_compile_features(csilk_workflow_core PUBLIC c_std_23)
target_include_directories(csilk_workflow_core
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src"
)
target_link_libraries(csilk_workflow_core
    PUBLIC
    csilk_ai::ai
    csilk_vector::vector
    csilk_raft::raft
    csilk::app
    csilk::http
    csilk::runtime
    csilk::base
    csilk::mq
    Threads::Threads
    PRIVATE
    ${_csilk_wf_yaml_target}
)
if(UNIX)
    target_link_libraries(csilk_workflow_core PUBLIC m)
endif()

add_library(csilk_workflow_agent STATIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/wf_ai_utils.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/wf_ai_nodes.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/wf_ai_agents.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/wf_ai_react_loop.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/skill.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/skill_remote.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/skill_exec.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/agent/wf_tools.c"
)
add_library(csilk_workflow::agent ALIAS csilk_workflow_agent)
target_compile_features(csilk_workflow_agent PUBLIC c_std_23)
target_include_directories(csilk_workflow_agent
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src"
)
target_link_libraries(csilk_workflow_agent
    PUBLIC
    csilk_workflow::core
    csilk_ai::ai
    csilk_vector::vector
    csilk::mq
)
if(UNIX AND NOT APPLE)
    target_compile_definitions(csilk_workflow_agent PRIVATE CSILK_HAS_SECCOMP_SANDBOX=1)
endif()

add_library(csilk_workflow_grid STATIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/grid/wf_grid.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/grid/wf_cluster_sm.c"
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src/grid/wf_distributed.c"
)
add_library(csilk_workflow::grid ALIAS csilk_workflow_grid)
target_compile_features(csilk_workflow_grid PUBLIC c_std_23)
target_compile_definitions(csilk_workflow_grid PRIVATE CSILK_WF_CLUSTER_MAX_BINDINGS=128)
target_include_directories(csilk_workflow_grid
    PUBLIC
    "${csilk_ai_SOURCE_DIR}/packages/workflow/include"
    PRIVATE
    "${csilk_ai_SOURCE_DIR}/packages/workflow/src"
)
target_link_libraries(csilk_workflow_grid
    PUBLIC
    csilk_workflow::core
    csilk_raft::raft
    csilk::mq
)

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

# Find libpq for PostgreSQL support (opt-out for SQLite-only desktop builds)
if(MINEFOLIO_ENABLE_POSTGRES)
    find_package(PkgConfig QUIET)
    pkg_check_modules(PQ libpq)
    if(PQ_FOUND)
        add_compile_definitions(HAVE_LIBPQ)
    endif()
else()
    set(PQ_LIBRARIES "")
    set(PQ_INCLUDE_DIRS "")
endif()

find_package(OpenSSL 1.1.1 REQUIRED)

# Minefolio sources (recursive glob for all subdirectories)
file(GLOB_RECURSE SOURCES "src/*.c")
set(LIB_SOURCES ${SOURCES})
list(FILTER LIB_SOURCES EXCLUDE REGEX "src/main.c$")

find_package(CURL REQUIRED)

# decimal.c / decimal_parse.c 在原生 __int128 后端下豁免 -Wpedantic；
# 便携回退目标（MINEFOLIO_DECIMAL_PORTABLE_STRICT）不豁免，强制走严格 -Wpedantic -Werror
set_source_files_properties(
    src/core/financial/decimal.c
    src/core/financial/decimal_parse.c
    PROPERTIES COMPILE_OPTIONS
        "$<$<AND:$<C_COMPILER_ID:GNU,Clang>,$<NOT:$<BOOL:$<TARGET_PROPERTY:MINEFOLIO_DECIMAL_PORTABLE_STRICT>>>>:-Wno-pedantic>"
)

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
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>
)
target_link_libraries(minefolio_core PUBLIC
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
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>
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
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>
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
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>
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

# ==========================================
# Unit Tests (Financial Core)
# ==========================================
enable_testing()

set(FINANCIAL_CORE_SOURCES
    src/core/financial/currency.c
    src/core/financial/decimal.c
    src/core/financial/decimal_parse.c
    src/core/financial/money.c
    src/core/financial/quantity.c
    src/core/financial/price.c
    src/core/financial/rate.c
    src/core/financial/percentage.c
    src/core/financial/analytics.c
    src/core/financial/amortization.c
    src/core/financial/rebalance.c
)

# Shared helper: applies base schema + all dialect migrations to a fresh test DB.
add_library(test_db_setup STATIC tests/util/test_db_setup.c)
target_include_directories(test_db_setup PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tests/util)
target_link_libraries(test_db_setup PUBLIC minefolio_core)

function(add_minefolio_unit_test test_target test_source)
    add_executable(${test_target} ${test_source})
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
    target_link_libraries(${test_target} PRIVATE minefolio_core ${ARGN})
    add_test(NAME ${test_target} COMMAND ${test_target})
endfunction()

function(add_financial_unit_test test_target test_source)
    add_minefolio_unit_test(${test_target} ${test_source} ${ARGN})
endfunction()

# cmocka-based unit test with the same CTest failure semantics as other suites:
# a non-zero cmocka_run_group_tests() result fails the ctest entry. Skipped
# entirely when cmocka is unavailable (MINEFOLIO_CMOCKA=AUTO/OFF).
function(add_cmocka_test test_target test_source)
    if(NOT MINEFOLIO_HAVE_CMOCKA)
        return()
    endif()
    add_executable(${test_target} ${test_source})
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
    target_include_directories(${test_target} PRIVATE
        ${CMOCKA_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
    )
    target_link_directories(${test_target} PRIVATE ${CMOCKA_LIBRARY_DIRS})
    target_link_libraries(${test_target} PRIVATE minefolio_core ${CMOCKA_LIBRARIES} ${ARGN})
    set_target_properties(${test_target} PROPERTIES
        BUILD_RPATH "${CMOCKA_LIBRARY_DIRS}"
    )
    add_test(NAME ${test_target} COMMAND ${test_target}
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endfunction()

add_financial_unit_test(test_currency tests/unit/test_currency.c)
add_financial_unit_test(test_decimal tests/unit/test_decimal.c)

add_executable(test_decimal_portable
    tests/unit/test_decimal.c
    src/core/financial/decimal.c
    src/core/financial/decimal_parse.c
)
target_include_directories(test_decimal_portable PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(test_decimal_portable PRIVATE MINEFOLIO_DECIMAL_FORCE_PORTABLE=1)
set_target_properties(test_decimal_portable PROPERTIES MINEFOLIO_DECIMAL_PORTABLE_STRICT ON)
if(MSVC)
    target_compile_options(test_decimal_portable PRIVATE /W4 /WX /UNDEBUG)
else()
    target_compile_options(test_decimal_portable PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
endif()
target_link_libraries(test_decimal_portable PRIVATE m)
add_test(NAME test_decimal_portable COMMAND test_decimal_portable)
add_financial_unit_test(test_money tests/unit/test_money.c)
add_financial_unit_test(test_quantity tests/unit/test_quantity.c)
add_financial_unit_test(test_price tests/unit/test_price.c)
add_financial_unit_test(test_rate tests/unit/test_rate.c)
add_financial_unit_test(test_percentage tests/unit/test_percentage.c)
add_financial_unit_test(test_pnl tests/unit/test_pnl.c)
add_financial_unit_test(test_fx tests/unit/test_fx.c)
add_financial_unit_test(test_amortization tests/unit/test_amortization.c)
add_financial_unit_test(test_ledger_math tests/unit/test_ledger_math.c)
add_financial_unit_test(test_ledger_engine tests/unit/test_ledger_engine.c test_db_setup)
add_financial_unit_test(test_ledger_rebuild_checkpoint tests/unit/test_ledger_rebuild_checkpoint.c test_db_setup)
add_financial_unit_test(test_ledger_fifo_reverse tests/unit/test_ledger_fifo_reverse.c test_db_setup)
add_financial_unit_test(test_ledger_infra_hardening tests/unit/test_ledger_infra_hardening.c test_db_setup)
add_minefolio_unit_test(test_shared_ledger_rbac_closure tests/unit/test_shared_ledger_rbac_closure.c)
add_minefolio_unit_test(test_fx_and_valuation_unification tests/unit/test_fx_and_valuation_unification.c)
add_minefolio_unit_test(test_corporate_actions tests/unit/test_corporate_actions.c test_db_setup)
add_minefolio_unit_test(test_portfolio_analytics tests/unit/test_portfolio_analytics.c test_db_setup)
add_minefolio_unit_test(test_portfolio_rebalance tests/unit/test_portfolio_rebalance.c test_db_setup)
add_financial_unit_test(test_transaction_lots tests/unit/test_transaction_lots.c test_db_setup)
add_financial_unit_test(test_cost_basis_fifo tests/unit/test_cost_basis_fifo.c test_db_setup)
add_financial_unit_test(test_ai_token_compact tests/unit/test_ai_token_compact.c)
add_financial_unit_test(test_ai_batch_confirmation tests/unit/test_ai_batch_confirmation.c)
add_financial_unit_test(test_ai_action_confirm tests/unit/test_ai_action_confirm.c test_db_setup)

# AI Tool System (propose_batch_actions, propose_daily_expense, propose_transfer, web_search, etc.)
add_minefolio_unit_test(test_ai_tools tests/unit/test_ai_tools.c pthread test_db_setup)
add_minefolio_unit_test(test_ai_policy tests/unit/test_ai_policy.c)
add_minefolio_unit_test(test_mcp_pool tests/unit/test_mcp_pool.c)
add_minefolio_unit_test(test_policy_mcp_risk tests/unit/test_policy_mcp_risk.c)
add_minefolio_unit_test(test_ai_runtime tests/unit/test_ai_runtime.c)
add_minefolio_unit_test(test_ai_page_context tests/unit/test_ai_page_context.c)
add_minefolio_unit_test(test_ai_summary tests/unit/test_ai_summary.c test_db_setup)
add_minefolio_unit_test(test_ai_mask tests/unit/test_ai_mask.c m)

# 该测试经 ai_config_provider_init(NULL) 回退读取相对路径 config/ai.json。
# config/ai.json 被 .gitignore 排除，CI 干净克隆里不存在，copy_assets 也无从复制；
# 因此测试改为在 main() 里自建临时 config 并用 AI_CONFIG 绝对路径覆盖（见
# tests/unit/test_ai_config_provider.c），不依赖构建目录里的 config/。
#
# 如需恢复对构建目录 config/ 的依赖，应同时把 config/ai.json 纳入版本控制。
add_minefolio_unit_test(test_ai_config_provider tests/unit/test_ai_config_provider.c)
add_minefolio_unit_test(test_secret_provider tests/unit/test_secret_provider.c)
add_minefolio_unit_test(test_legacy_bcrypt_compat tests/unit/test_legacy_bcrypt_compat.c)

add_executable(test_domain_transaction tests/unit/test_domain_transaction.c ${FINANCIAL_CORE_SOURCES} src/domain/transaction/rules.c)
target_include_directories(test_domain_transaction PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_transaction PRIVATE -UNDEBUG)
target_link_libraries(test_domain_transaction PRIVATE m)
add_test(NAME test_domain_transaction COMMAND test_domain_transaction)

add_executable(test_domain_asset tests/unit/test_domain_asset.c ${FINANCIAL_CORE_SOURCES} src/domain/asset/rules.c)
target_include_directories(test_domain_asset PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_asset PRIVATE -UNDEBUG)
target_link_libraries(test_domain_asset PRIVATE m)
add_test(NAME test_domain_asset COMMAND test_domain_asset)

add_executable(test_domain_portfolio tests/unit/test_domain_portfolio.c ${FINANCIAL_CORE_SOURCES} src/domain/portfolio/portfolio.c src/domain/portfolio/fx_table.c src/domain/portfolio/rules.c src/domain/asset/cost_basis.c src/domain/asset/pnl.c)
target_include_directories(test_domain_portfolio PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_portfolio PRIVATE -UNDEBUG)
target_link_libraries(test_domain_portfolio PRIVATE m)
add_test(NAME test_domain_portfolio COMMAND test_domain_portfolio)

add_executable(test_domain_cashflow tests/unit/test_domain_cashflow.c ${FINANCIAL_CORE_SOURCES} src/domain/cashflow/rules.c)
target_include_directories(test_domain_cashflow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_cashflow PRIVATE -UNDEBUG)
target_link_libraries(test_domain_cashflow PRIVATE m)
add_test(NAME test_domain_cashflow COMMAND test_domain_cashflow)

add_executable(test_domain_recurring tests/unit/test_domain_recurring.c ${FINANCIAL_CORE_SOURCES} src/domain/recurring/rules.c)
target_include_directories(test_domain_recurring PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_recurring PRIVATE -UNDEBUG)
target_link_libraries(test_domain_recurring PRIVATE m)
add_test(NAME test_domain_recurring COMMAND test_domain_recurring)

add_executable(test_domain_market tests/unit/test_domain_market.c ${FINANCIAL_CORE_SOURCES} src/domain/market/rules.c)
target_include_directories(test_domain_market PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_market PRIVATE -UNDEBUG)
target_link_libraries(test_domain_market PRIVATE m)
add_test(NAME test_domain_market COMMAND test_domain_market)

add_executable(test_domain_auth tests/unit/test_domain_auth.c src/domain/auth/rules.c)
target_include_directories(test_domain_auth PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_auth PRIVATE -UNDEBUG)
target_link_libraries(test_domain_auth PRIVATE OpenSSL::Crypto m)
add_test(NAME test_domain_auth COMMAND test_domain_auth)

add_executable(test_domain_ai tests/unit/test_domain_ai.c src/domain/ai/rules.c)
target_include_directories(test_domain_ai PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_ai PRIVATE -UNDEBUG)
target_link_libraries(test_domain_ai PRIVATE m)
add_test(NAME test_domain_ai COMMAND test_domain_ai)

add_executable(test_domain_mcp tests/unit/test_domain_mcp.c src/domain/mcp/rules.c)
target_include_directories(test_domain_mcp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_mcp PRIVATE -UNDEBUG)
target_link_libraries(test_domain_mcp PRIVATE m)
add_test(NAME test_domain_mcp COMMAND test_domain_mcp)

add_executable(test_domain_skill tests/unit/test_domain_skill.c src/domain/skill/rules.c)
target_include_directories(test_domain_skill PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_skill PRIVATE -UNDEBUG)
target_link_libraries(test_domain_skill PRIVATE m)
add_test(NAME test_domain_skill COMMAND test_domain_skill)

set(CORE_FINANCIAL_SRCS
    src/core/financial/currency.c
    src/core/financial/decimal.c
    src/core/financial/decimal_parse.c
    src/core/financial/money.c
    src/core/financial/price.c
    src/core/financial/quantity.c
    src/core/financial/rate.c
    src/core/financial/percentage.c
    src/core/financial/analytics.c
    src/core/financial/amortization.c
    src/core/financial/rebalance.c
)

add_executable(test_domain_cost_basis tests/unit/test_domain_cost_basis.c src/domain/asset/cost_basis.c ${CORE_FINANCIAL_SRCS})
target_include_directories(test_domain_cost_basis PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_cost_basis PRIVATE -UNDEBUG)
target_link_libraries(test_domain_cost_basis PRIVATE m)
add_test(NAME test_domain_cost_basis COMMAND test_domain_cost_basis)

add_executable(test_domain_pnl tests/unit/test_domain_pnl.c src/domain/asset/pnl.c ${CORE_FINANCIAL_SRCS})
target_include_directories(test_domain_pnl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_pnl PRIVATE -UNDEBUG)
target_link_libraries(test_domain_pnl PRIVATE m)
add_test(NAME test_domain_pnl COMMAND test_domain_pnl)

add_executable(test_domain_performance tests/unit/test_domain_performance.c src/domain/asset/performance.c ${CORE_FINANCIAL_SRCS})
target_include_directories(test_domain_performance PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_performance PRIVATE -UNDEBUG)
target_link_libraries(test_domain_performance PRIVATE m)
add_test(NAME test_domain_performance COMMAND test_domain_performance)

add_executable(test_domain_position tests/unit/test_domain_position.c src/domain/asset/position.c src/domain/asset/cost_basis.c src/domain/asset/pnl.c ${CORE_FINANCIAL_SRCS})
target_include_directories(test_domain_position PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_position PRIVATE -UNDEBUG)
target_link_libraries(test_domain_position PRIVATE m)
add_test(NAME test_domain_position COMMAND test_domain_position)

add_executable(test_domain_multi_currency tests/unit/test_domain_multi_currency.c src/domain/portfolio/fx_table.c ${CORE_FINANCIAL_SRCS})
target_include_directories(test_domain_multi_currency PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_multi_currency PRIVATE -UNDEBUG)
target_link_libraries(test_domain_multi_currency PRIVATE m)
add_test(NAME test_domain_multi_currency COMMAND test_domain_multi_currency)

add_cmocka_test(test_cmocka_smoke tests/unit/test_cmocka_smoke.c)

add_minefolio_unit_test(test_skill_repository tests/unit/test_skill_repository.c)
add_dependencies(test_skill_repository copy_assets)

add_minefolio_unit_test(test_migration_engine tests/unit/test_migration_engine.c)
add_dependencies(test_migration_engine copy_assets)
add_minefolio_unit_test(test_domain_repositories tests/unit/test_domain_repositories.c)
add_minefolio_unit_test(test_market_indices tests/unit/test_market_indices.c)
add_minefolio_unit_test(test_fx_semantics tests/unit/test_fx_semantics.c)
add_minefolio_unit_test(test_portfolio_pnl_alignment tests/unit/test_portfolio_pnl_alignment.c)
add_minefolio_unit_test(test_market_price_correction tests/unit/test_market_price_correction.c)
add_minefolio_unit_test(test_gold_holding_filter tests/unit/test_gold_holding_filter.c)
add_dependencies(test_gold_holding_filter copy_assets)
add_minefolio_unit_test(test_mcp_client_io tests/unit/test_mcp_client_io.c)
add_minefolio_unit_test(test_mcp_stderr_capture tests/unit/test_mcp_stderr_capture.c)
add_minefolio_unit_test(test_mcp_child_sanitation tests/unit/test_mcp_child_sanitation.c)
add_minefolio_unit_test(test_ai_parallel_tools tests/unit/test_ai_parallel_tools.c)
add_minefolio_unit_test(test_workflow_step_error tests/unit/test_workflow_step_error.c)
add_minefolio_unit_test(test_workflow_branching tests/unit/test_workflow_branching.c)
add_minefolio_unit_test(test_summary_worker_pool tests/unit/test_summary_worker_pool.c)
add_minefolio_unit_test(test_tx_scope_nesting tests/unit/test_tx_scope_nesting.c)
add_minefolio_unit_test(test_financial_precision_edge tests/unit/test_financial_precision_edge.c test_db_setup)
add_minefolio_unit_test(test_core_edges tests/unit/test_core_edges.c)
add_minefolio_unit_test(test_mcp_unauth_protocol tests/unit/test_mcp_unauth_protocol.c)
add_minefolio_unit_test(test_nonce_persistence tests/unit/test_nonce_persistence.c)
add_minefolio_unit_test(test_file_parser_mkstemps tests/unit/test_file_parser_mkstemps.c)
add_minefolio_unit_test(test_auth_2fa_lifecycle tests/unit/test_auth_2fa_lifecycle.c)
add_minefolio_unit_test(test_auth_mobile_refresh tests/unit/test_auth_mobile_refresh.c)
add_minefolio_unit_test(test_oauth_security tests/unit/test_oauth_security.c)
add_minefolio_unit_test(test_ai_prompt_injection_defense tests/unit/test_ai_prompt_injection_defense.c)

add_executable(test_domain_account tests/unit/test_domain_account.c src/domain/account/rules.c)
target_include_directories(test_domain_account PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_account PRIVATE -UNDEBUG)
target_link_libraries(test_domain_account PRIVATE m)
add_test(NAME test_domain_account COMMAND test_domain_account)

add_executable(test_domain_tag tests/unit/test_domain_tag.c src/domain/tag/rules.c)
target_include_directories(test_domain_tag PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_tag PRIVATE -UNDEBUG)
target_link_libraries(test_domain_tag PRIVATE m)
add_test(NAME test_domain_tag COMMAND test_domain_tag)

add_executable(test_domain_category tests/unit/test_domain_category.c src/domain/category/rules.c)
target_include_directories(test_domain_category PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_category PRIVATE -UNDEBUG)
target_link_libraries(test_domain_category PRIVATE m)
add_test(NAME test_domain_category COMMAND test_domain_category)

add_executable(test_domain_ledger tests/unit/test_domain_ledger.c src/domain/ledger/rules.c)
target_include_directories(test_domain_ledger PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_ledger PRIVATE -UNDEBUG)
target_link_libraries(test_domain_ledger PRIVATE m)
add_test(NAME test_domain_ledger COMMAND test_domain_ledger)

add_executable(test_domain_dca tests/unit/test_domain_dca.c src/domain/dca/rules.c)
target_include_directories(test_domain_dca PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_dca PRIVATE -UNDEBUG)
target_link_libraries(test_domain_dca PRIVATE m)
add_test(NAME test_domain_dca COMMAND test_domain_dca)

add_executable(test_domain_insight tests/unit/test_domain_insight.c src/domain/insight/rules.c)
target_include_directories(test_domain_insight PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_insight PRIVATE -UNDEBUG)
target_link_libraries(test_domain_insight PRIVATE m)
add_test(NAME test_domain_insight COMMAND test_domain_insight)

add_executable(test_domain_holding_import tests/unit/test_domain_holding_import.c ${FINANCIAL_CORE_SOURCES} src/domain/holding_import/rules.c)
target_include_directories(test_domain_holding_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_holding_import PRIVATE -UNDEBUG)
target_link_libraries(test_domain_holding_import PRIVATE m)
add_test(NAME test_domain_holding_import COMMAND test_domain_holding_import)

add_minefolio_unit_test(test_account_usecases tests/unit/test_account_usecases.c)
add_dependencies(test_account_usecases copy_assets)

add_minefolio_unit_test(test_account_rbac tests/unit/test_account_rbac.c)
add_dependencies(test_account_rbac copy_assets)

add_minefolio_unit_test(test_tag_usecases tests/unit/test_tag_usecases.c)
add_dependencies(test_tag_usecases copy_assets)

add_minefolio_unit_test(test_sync_incremental tests/unit/test_sync_incremental.c)
add_dependencies(test_sync_incremental copy_assets)

add_minefolio_unit_test(test_budget_and_probe_usecases tests/unit/test_budget_and_probe_usecases.c)
add_dependencies(test_budget_and_probe_usecases copy_assets)

add_minefolio_unit_test(test_ai_contract_and_workers tests/unit/test_ai_contract_and_workers.c)
add_dependencies(test_ai_contract_and_workers copy_assets)

add_minefolio_unit_test(test_insight_usecases tests/unit/test_insight_usecases.c)
add_dependencies(test_insight_usecases copy_assets)

add_minefolio_unit_test(test_ai_memory tests/unit/test_ai_memory.c)
add_dependencies(test_ai_memory copy_assets)

add_minefolio_unit_test(test_ai_memory_v2 tests/unit/test_ai_memory_v2.c)
add_dependencies(test_ai_memory_v2 copy_assets)

add_minefolio_unit_test(test_ai_memory_lifecycle tests/unit/test_ai_memory_lifecycle.c)
add_dependencies(test_ai_memory_lifecycle copy_assets)

add_minefolio_unit_test(test_ai_memory_retrieval_eval tests/unit/test_ai_memory_retrieval_eval.c)
add_dependencies(test_ai_memory_retrieval_eval copy_assets)

add_minefolio_unit_test(test_ai_memory_decay_merge tests/unit/test_ai_memory_decay_merge.c)
add_dependencies(test_ai_memory_decay_merge copy_assets)

add_minefolio_unit_test(test_ai_memory_auto_merge tests/unit/test_ai_memory_auto_merge.c)
add_dependencies(test_ai_memory_auto_merge copy_assets)

add_minefolio_unit_test(test_ai_write_tools tests/unit/test_ai_write_tools.c)
add_dependencies(test_ai_write_tools copy_assets)

add_minefolio_unit_test(test_recurring_ai_insight tests/unit/test_recurring_ai_insight.c)
add_dependencies(test_recurring_ai_insight copy_assets)

add_minefolio_unit_test(test_ai_privacy_mode tests/unit/test_ai_privacy_mode.c)
add_dependencies(test_ai_privacy_mode copy_assets)

add_minefolio_unit_test(test_category_usecases tests/unit/test_category_usecases.c)
add_dependencies(test_category_usecases copy_assets)

add_minefolio_unit_test(test_report_services tests/unit/test_report_services.c)
add_dependencies(test_report_services copy_assets)

add_minefolio_unit_test(test_ai_news_privacy tests/unit/test_ai_news_privacy.c)
add_dependencies(test_ai_news_privacy copy_assets)

add_minefolio_unit_test(test_scheduler_migration tests/unit/test_scheduler_migration.c)
add_dependencies(test_scheduler_migration copy_assets)

add_minefolio_unit_test(test_scheduler_repo tests/unit/test_scheduler_repo.c)
add_dependencies(test_scheduler_repo copy_assets)

add_minefolio_unit_test(test_cron_parser tests/unit/test_cron_parser.c)
add_dependencies(test_cron_parser copy_assets)

add_minefolio_unit_test(test_wechat_push_service tests/unit/test_wechat_push_service.c pthread)
add_dependencies(test_wechat_push_service copy_assets)

add_minefolio_unit_test(test_im_push_outbox tests/unit/test_im_push_outbox.c pthread)
add_dependencies(test_im_push_outbox copy_assets)

add_minefolio_unit_test(test_im_bookkeeping tests/unit/test_im_bookkeeping.c pthread)
add_dependencies(test_im_bookkeeping copy_assets)

add_minefolio_unit_test(test_im_unified_confirm tests/unit/test_im_unified_confirm.c pthread)
add_dependencies(test_im_unified_confirm copy_assets)

add_minefolio_unit_test(test_im_ocr_bookkeeping tests/unit/test_im_ocr_bookkeeping.c pthread)
add_dependencies(test_im_ocr_bookkeeping copy_assets)

add_minefolio_unit_test(test_migration_checksum_heal tests/unit/test_migration_checksum_heal.c)
add_dependencies(test_migration_checksum_heal copy_assets)

add_minefolio_unit_test(test_scheduler_engine tests/unit/test_scheduler_engine.c pthread)
add_dependencies(test_scheduler_engine copy_assets)

add_minefolio_unit_test(test_scheduler_hardening tests/unit/test_scheduler_hardening.c pthread)
add_dependencies(test_scheduler_hardening copy_assets)

add_minefolio_unit_test(test_scheduler_idle_sleep tests/unit/test_scheduler_idle_sleep.c pthread)
add_dependencies(test_scheduler_idle_sleep copy_assets)

add_minefolio_unit_test(test_scheduler_channel tests/unit/test_scheduler_channel.c pthread)
add_dependencies(test_scheduler_channel copy_assets)

add_minefolio_unit_test(test_wal_checkpoint tests/unit/test_wal_checkpoint.c pthread)
add_dependencies(test_wal_checkpoint copy_assets)

add_minefolio_unit_test(test_db_backup tests/unit/test_db_backup.c pthread sqlite3)
add_dependencies(test_db_backup copy_assets)

add_minefolio_unit_test(test_async_task_manager tests/unit/test_async_task_manager.c pthread)
add_dependencies(test_async_task_manager copy_assets)

add_minefolio_unit_test(test_sse_async tests/unit/test_sse_async.c pthread)
add_dependencies(test_sse_async copy_assets)

add_minefolio_unit_test(test_admin_user_management tests/unit/test_admin_user_management.c)
add_dependencies(test_admin_user_management copy_assets)

add_minefolio_unit_test(test_security_audit_regressions tests/unit/test_security_audit_regressions.c pthread)
add_dependencies(test_security_audit_regressions copy_assets)

add_minefolio_unit_test(test_token_version_cache tests/unit/test_token_version_cache.c pthread)

add_minefolio_unit_test(test_sql_builder tests/unit/test_sql_builder.c)

add_minefolio_unit_test(test_ai_workflow_repo tests/unit/test_ai_workflow_repo.c)
add_dependencies(test_ai_workflow_repo copy_assets)

add_minefolio_unit_test(test_notification_usecases tests/unit/test_notification_usecases.c pthread)
add_dependencies(test_notification_usecases copy_assets)

add_minefolio_unit_test(test_ai_tool_router tests/unit/test_ai_tool_router.c)
add_minefolio_unit_test(test_ai_vision tests/unit/test_ai_vision.c)
add_minefolio_unit_test(test_holding_import_usecases tests/unit/test_holding_import_usecases.c pthread)
add_dependencies(test_holding_import_usecases copy_assets)

add_minefolio_unit_test(test_bill_import tests/unit/test_bill_import.c)
add_dependencies(test_bill_import copy_assets)

add_minefolio_unit_test(test_account_reconcile tests/unit/test_account_reconcile.c)
add_dependencies(test_account_reconcile copy_assets)

add_minefolio_unit_test(test_tx_transfer_usecases tests/unit/test_tx_transfer_usecases.c test_db_setup)
add_dependencies(test_tx_transfer_usecases copy_assets)

add_minefolio_unit_test(test_core_repositories tests/unit/test_core_repositories.c test_db_setup)
add_dependencies(test_core_repositories copy_assets)

add_minefolio_unit_test(test_recurring_repo tests/unit/test_recurring_repo.c test_db_setup)
add_dependencies(test_recurring_repo copy_assets)

add_minefolio_unit_test(test_recurring_usecases tests/unit/test_recurring_usecases.c test_db_setup)
add_dependencies(test_recurring_usecases copy_assets)

add_minefolio_unit_test(test_migration_upgrade_path tests/unit/test_migration_upgrade_path.c)
add_dependencies(test_migration_upgrade_path copy_assets)

add_executable(test_user_purge
    tests/unit/test_user_purge.c
    src/common/user_purge.c
    src/common/user_purge_inspect.c
    src/common/user_purge_transfer.c
    src/common/user_purge_transfer_cats.c
)
target_include_directories(test_user_purge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(PQ_INCLUDE_DIRS)
    target_include_directories(test_user_purge PRIVATE ${PQ_INCLUDE_DIRS})
endif()
target_compile_definitions(test_user_purge PRIVATE _GNU_SOURCE)
target_compile_options(test_user_purge PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter -UNDEBUG)
target_link_libraries(test_user_purge PRIVATE test_db_setup csilk OpenSSL::Crypto pthread sqlite3 ${PQ_LIBRARIES} m)
add_dependencies(test_user_purge copy_assets)
add_test(NAME test_user_purge COMMAND test_user_purge)

add_executable(test_user_purge_edge
    tests/unit/test_user_purge_edge.c
    src/common/user_purge.c
    src/common/user_purge_inspect.c
    src/common/user_purge_transfer.c
    src/common/user_purge_transfer_cats.c
)
target_include_directories(test_user_purge_edge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(PQ_INCLUDE_DIRS)
    target_include_directories(test_user_purge_edge PRIVATE ${PQ_INCLUDE_DIRS})
endif()
target_compile_definitions(test_user_purge_edge PRIVATE _GNU_SOURCE)
target_compile_options(test_user_purge_edge PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter -UNDEBUG)
target_link_libraries(test_user_purge_edge PRIVATE test_db_setup csilk OpenSSL::Crypto pthread sqlite3 ${PQ_LIBRARIES} m)
add_dependencies(test_user_purge_edge copy_assets)
add_test(NAME test_user_purge_edge COMMAND test_user_purge_edge)

add_minefolio_unit_test(test_payload_crypto tests/unit/test_payload_crypto.c)
add_minefolio_unit_test(test_report_controller_parse tests/unit/test_report_controller_parse.c test_db_setup)
add_dependencies(test_report_controller_parse copy_assets)

add_test(
    NAME test_delete_user_cli
    COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_delete_user_cli.sh"
        "$<TARGET_FILE:delete-user>"
        "${CMAKE_CURRENT_SOURCE_DIR}/sql"
)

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
