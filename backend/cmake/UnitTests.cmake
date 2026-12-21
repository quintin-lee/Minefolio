# ==========================================
# Unit Tests (included in root directory scope)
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

function(add_domain_unit_test test_target)
    add_executable(${test_target} ${ARGN})
    target_include_directories(${test_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
    target_link_libraries(${test_target} PRIVATE m)
    add_test(NAME ${test_target} COMMAND ${test_target})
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

# Pure domain unit tests
add_domain_unit_test(test_domain_transaction tests/unit/test_domain_transaction.c ${FINANCIAL_CORE_SOURCES} src/domain/transaction/rules.c)
add_domain_unit_test(test_domain_asset tests/unit/test_domain_asset.c ${FINANCIAL_CORE_SOURCES} src/domain/asset/rules.c)
add_domain_unit_test(test_domain_portfolio tests/unit/test_domain_portfolio.c ${FINANCIAL_CORE_SOURCES} src/domain/portfolio/portfolio.c src/domain/portfolio/fx_table.c src/domain/portfolio/rules.c src/domain/asset/cost_basis.c src/domain/asset/pnl.c)
add_domain_unit_test(test_domain_cashflow tests/unit/test_domain_cashflow.c ${FINANCIAL_CORE_SOURCES} src/domain/cashflow/rules.c)
add_domain_unit_test(test_domain_recurring tests/unit/test_domain_recurring.c ${FINANCIAL_CORE_SOURCES} src/domain/recurring/rules.c)
add_domain_unit_test(test_domain_market tests/unit/test_domain_market.c ${FINANCIAL_CORE_SOURCES} src/domain/market/rules.c)
add_domain_unit_test(test_domain_auth tests/unit/test_domain_auth.c src/domain/auth/rules.c)
target_link_libraries(test_domain_auth PRIVATE OpenSSL::Crypto)
add_domain_unit_test(test_domain_ai tests/unit/test_domain_ai.c src/domain/ai/rules.c)
add_domain_unit_test(test_domain_mcp tests/unit/test_domain_mcp.c src/domain/mcp/rules.c)
add_domain_unit_test(test_domain_skill tests/unit/test_domain_skill.c src/domain/skill/rules.c)
add_domain_unit_test(test_domain_cost_basis tests/unit/test_domain_cost_basis.c src/domain/asset/cost_basis.c ${FINANCIAL_CORE_SOURCES})
add_domain_unit_test(test_domain_pnl tests/unit/test_domain_pnl.c src/domain/asset/pnl.c ${FINANCIAL_CORE_SOURCES})
add_domain_unit_test(test_domain_performance tests/unit/test_domain_performance.c src/domain/asset/performance.c ${FINANCIAL_CORE_SOURCES})
add_domain_unit_test(test_domain_position tests/unit/test_domain_position.c src/domain/asset/position.c src/domain/asset/cost_basis.c src/domain/asset/pnl.c ${FINANCIAL_CORE_SOURCES})
add_domain_unit_test(test_domain_multi_currency tests/unit/test_domain_multi_currency.c src/domain/portfolio/fx_table.c ${FINANCIAL_CORE_SOURCES})
add_domain_unit_test(test_domain_account tests/unit/test_domain_account.c src/domain/account/rules.c)
add_domain_unit_test(test_domain_tag tests/unit/test_domain_tag.c src/domain/tag/rules.c)
add_domain_unit_test(test_domain_category tests/unit/test_domain_category.c src/domain/category/rules.c)
add_domain_unit_test(test_domain_ledger tests/unit/test_domain_ledger.c src/domain/ledger/rules.c)
add_domain_unit_test(test_domain_dca tests/unit/test_domain_dca.c src/domain/dca/rules.c)
add_domain_unit_test(test_domain_insight tests/unit/test_domain_insight.c src/domain/insight/rules.c)
add_domain_unit_test(test_domain_holding_import tests/unit/test_domain_holding_import.c ${FINANCIAL_CORE_SOURCES} src/domain/holding_import/rules.c)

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
