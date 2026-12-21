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
