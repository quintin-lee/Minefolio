#pragma once

#include "core/ledger/ledger_engine.h"
#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "common/db.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Verify caller's read or write access to an asset (owner or shared ledger role)
 *        and resolve the asset's canonical owner user_id and FIFO mode.
 */
int ledger_internal_resolve_asset_owner(csilk_db_pool_t* pool,
                                        int64_t          asset_id,
                                        int64_t          caller_user_id,
                                        bool             require_write,
                                        int64_t*         out_owner_id,
                                        bool*            out_is_fifo);

/**
 * @brief Check whether an asset uses FIFO cost basis tracking (owner or shared ledger).
 */
bool ledger_internal_asset_is_fifo(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id);

/**
 * @brief Compute per-unit cost basis (including fee) and insert an open FIFO buy lot.
 */
int64_t ledger_internal_create_buy_lot(csilk_db_pool_t* pool,
                                       int64_t          user_id,
                                       int64_t          asset_id,
                                       int64_t          tx_id,
                                       const char*      tx_date,
                                       money_t          amount,
                                       price_t          price,
                                       quantity_t       qty,
                                       money_t          fee);

void    ledger_internal_format_now_timestamp(char* buf, size_t cap);
money_t ledger_internal_compute_linked_delta(
    ledger_tx_type_t tx_type, const char* type_str, money_t amount, price_t price, quantity_t qty);
int ledger_internal_reverse_fee_children(csilk_db_pool_t* pool,
                                         int64_t          user_id,
                                         int64_t          tx_id,
                                         currency_t       cur,
                                         double           fx_rate_to_cny,
                                         const char*      tx_date);
int ledger_internal_invalidate_asset_snapshot_safe(csilk_db_pool_t* pool,
                                                   int64_t          user_id,
                                                   int64_t          asset_id,
                                                   const char*      event_date);
