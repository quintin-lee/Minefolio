#pragma once

            const char* key = csilk_json_object_key(client_body, i);
            const csilk_json_t* val = csilk_json_object_val(client_body, i);
            if (!key || strcmp(key, "action_type") == 0 || strcmp(key, "draft_token") == 0) {
                continue;
            }
            csilk_json_add_object(args, key, csilk_json_copy((csilk_json_t*)val));
        }
        csilk_json_add_string(args, "draft_token", saved_draft_token);

        /* 4. Dispatch confirm tool */
        char* confirm_res = ai_tool_dispatch_parsed(ctx, "confirm_proposed_expense", args);
        assert(confirm_res != NULL);
        assert(strstr(confirm_res, "success") != NULL);
        printf("  ✅ Tool execution response: %s\n", confirm_res);

        /* 5. Verify balance changed from 1000.0 to 915.0 */
        csilk_json_t* asset = asset_get(pool, user_id, 0, a1);
        assert(asset != NULL && csilk_json_array_size(asset) > 0);
        double bal = db_get_num(csilk_json_array_get(asset, 0), "current_value");
        assert(bal == 915.0);
        csilk_json_free(asset);
        printf("  ✅ Asset balance verified: 1000.0 -> %.2f\n", bal);

        /* 6. Verify daily_expenses table contains row */
        char uid_str[32];
        snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
        csilk_json_t* exp_rows = csilk_db_query_param_json(
            pool,
            "SELECT id, amount, note FROM daily_expenses WHERE user_id = ? ORDER BY id DESC LIMIT 1",
            (const char*[]){uid_str, NULL});
        assert(exp_rows != NULL && csilk_json_array_size(exp_rows) > 0);
        const csilk_json_t* r0 = csilk_json_array_get(exp_rows, 0);
        assert(db_get_num(r0, "amount") == 85.0);
        assert(strcmp(csilk_json_get_string(r0, "note"), "下午茶") == 0);
        csilk_json_free(exp_rows);
        printf("  ✅ Database row in daily_expenses verified\n");

        free(confirm_res);
        csilk_json_free(args);
        csilk_json_free(client_body);
        csilk_json_free(prop_obj);
        free(prop_res);
    }

    /* ----------------------------------------------------------------- */
    /* Test 3: Anti-Replay Defense on Single Action Confirm             */
    /* ----------------------------------------------------------------- */
    printf("[Test 3] Anti-replay defense on re-executing same draft_token...\n");
    {
        csilk_json_t* replay_args = csilk_json_object();
        csilk_json_add_number(replay_args, "amount", 85.0);
        csilk_json_add_string(replay_args, "type", "expense");
        csilk_json_add_string(replay_args, "date", saved_date ? saved_date : "2026-11-17");
        csilk_json_add_number(replay_args, "category_id", (double)cat);
        csilk_json_add_number(replay_args, "asset_id", (double)a1);
        csilk_json_add_string(replay_args, "note", "下午茶");
        csilk_json_add_string(replay_args, "draft_token", saved_draft_token);

        char* replay_res = ai_tool_dispatch_parsed(ctx, "confirm_proposed_expense", replay_args);
        assert(replay_res != NULL);
        assert(strstr(replay_res, "error") != NULL);
        assert(strstr(replay_res, "已被使用") != NULL || strstr(replay_res, "replay") != NULL || strstr(replay_res, "consumed") != NULL);
        printf("  ✅ Replay blocked with expected error: %s\n", replay_res);

        free(replay_res);
        if (saved_date) {
            free(saved_date);
        }
        csilk_json_free(replay_args);
    }

    /* ----------------------------------------------------------------- */
    /* Test 4: ai_message_mark_action_executed Message Persistence      */
    /* ----------------------------------------------------------------- */
    printf("[Test 4] Verifying ai_message_mark_action_executed status rewrite...\n");
    {
        /* Create session */
        char uid_str[32];
        snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
        csilk_json_free(csilk_db_query_param_json(
            pool,
            "INSERT INTO ai_sessions (id, user_id, title) VALUES (1, ?, '测试会话')",
            (const char*[]){uid_str, NULL}));

        /* Create message with action card containing saved_draft_token and pending status */
        char msg_content[2048];
        snprintf(msg_content, sizeof(msg_content),
                 "好的，已为您准备记账信息：\n"
                 "```json:minefolio-action\n"
                 "{\n"
                 "  \"action_type\": \"daily_expense\",\n"
                 "  \"amount\": 85.0,\n"
                 "  \"draft_token\": \"%s\",\n"
                 "  \"status\": \"pending\"\n"
                 "}\n"
                 "```\n"
                 "请在上方卡片点击确认记账入库。",
                 saved_draft_token);

        csilk_json_free(csilk_db_query_param_json(
            pool,
            "INSERT INTO ai_messages (id, session_id, role, content) VALUES (1, 1, 'assistant', ?)",
            (const char*[]){msg_content, NULL}));

        /* Execute status update */
        ai_message_mark_action_executed(pool, user_id, saved_draft_token);

        /* Query message content and assert status was updated to executed */
        csilk_json_t* check = csilk_db_query_param_json(
            pool,
            "SELECT content FROM ai_messages WHERE id = ?",
            (const char*[]){"1", NULL});
        assert(check != NULL && csilk_json_array_size(check) > 0);
        const char* updated_content = csilk_json_get_string(csilk_json_array_get(check, 0), "content");
        assert(updated_content != NULL);

        assert(strstr(updated_content, "\"status\": \"executed\"") != NULL || strstr(updated_content, "\"status\":\"executed\"") != NULL);
        assert(strstr(updated_content, "pending") == NULL);
        assert(strstr(updated_content, "好的，已为您准备记账信息：") != NULL);
        assert(strstr(updated_content, "请在上方卡片点击确认记账入库。") != NULL);
        printf("  ✅ Message content status successfully updated to 'executed':\n%s\n", updated_content);
        char* saved_content = strdup(updated_content);
        csilk_json_free(check);

        /* Idempotency check: Calling it again does not corrupt content */
        ai_message_mark_action_executed(pool, user_id, saved_draft_token);
        csilk_json_t* check2 = csilk_db_query_param_json(
            pool,
            "SELECT content FROM ai_messages WHERE id = ?",
            (const char*[]){"1", NULL});
        assert(check2 != NULL && csilk_json_array_size(check2) > 0);
        const char* updated_content2 = csilk_json_get_string(csilk_json_array_get(check2, 0), "content");
        assert(strcmp(saved_content, updated_content2) == 0);
        free(saved_content);
        csilk_json_free(check2);
        printf("  ✅ Idempotent execution verified\n");
    }

    /* ----------------------------------------------------------------- */
    /* Test 5: Propose & Confirm Transfer with Message Persistence      */
    /* ----------------------------------------------------------------- */
    printf("[Test 5] Propose & Confirm Transfer with Message Persistence...\n");
    {
        char* prop_tf = ai_tool_dispatch(
            ctx,
            "propose_transfer",
            "{\"amount\":120.0,\"from_asset_name\":\"招商储蓄卡\",\"to_asset_name\":\"现金钱包\",\"note\":\"提现\"}");
        assert(prop_tf != NULL);
        assert(strstr(prop_tf, "draft_token") != NULL);

        csilk_json_t* tf_obj = csilk_json_parse(prop_tf);
        assert(tf_obj != NULL);
        const char* tf_token = csilk_json_get_string(tf_obj, "draft_token");
        const char* tf_date = csilk_json_get_string(tf_obj, "date");
        assert(tf_token != NULL && tf_token[0] != '\0');

        /* Insert message with transfer action card */
        char tf_msg_content[2048];
        snprintf(tf_msg_content, sizeof(tf_msg_content),
                 "```json:minefolio-action\n"
                 "{\n"
                 "  \"action_type\": \"transfer\",\n"
                 "  \"amount\": 120.0,\n"
                 "  \"draft_token\": \"%s\",\n"
                 "  \"status\": \"pending\"\n"
                 "}\n"
                 "```\n",
                 tf_token);
        csilk_json_free(csilk_db_query_param_json(
            pool,
            "INSERT INTO ai_messages (id, session_id, role, content) VALUES (2, 1, 'assistant', ?)",
            (const char*[]){tf_msg_content, NULL}));

        /* Build args */
        csilk_json_t* tf_args = csilk_json_object();
        csilk_json_add_number(tf_args, "amount", 120.0);
        csilk_json_add_number(tf_args, "from_asset_id", (double)a2);
        csilk_json_add_number(tf_args, "to_asset_id", (double)a1);
        csilk_json_add_string(tf_args, "date", tf_date ? tf_date : "2026-11-16");
        csilk_json_add_string(tf_args, "note", "提现");
        csilk_json_add_string(tf_args, "draft_token", tf_token);

        char* tf_exec = ai_tool_dispatch_parsed(ctx, "confirm_proposed_transfer", tf_args);
        assert(tf_exec != NULL);
        assert(strstr(tf_exec, "success") != NULL);
        printf("  ✅ Transfer confirm response: %s\n", tf_exec);

        /* Verify balances: a2 was 2000 - 120 = 1880, a1 was 915 + 120 = 1035 */
        csilk_json_t* a1_json = asset_get(pool, user_id, 0, a1);
        csilk_json_t* a2_json = asset_get(pool, user_id, 0, a2);
        assert(db_get_num(csilk_json_array_get(a1_json, 0), "current_value") == 1035.0);
        assert(db_get_num(csilk_json_array_get(a2_json, 0), "current_value") == 1880.0);
        csilk_json_free(a1_json);
        csilk_json_free(a2_json);
        printf("  ✅ Transfer asset balances updated successfully\n");

        /* Verify V014 paired transfer_out / transfer_in transactions linked to transfers.from_tx_id / to_tx_id */
        {
            char uid_str[32];
            snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
            csilk_json_t* tf_rows = csilk_db_query_param_json(
                pool,
                "SELECT id, from_tx_id, to_tx_id FROM transfers WHERE user_id=? ORDER BY id DESC LIMIT 1",
                (const char*[]){uid_str, NULL});
            assert(tf_rows != NULL && csilk_json_array_size(tf_rows) == 1);
            const csilk_json_t* tf_r = csilk_json_array_get(tf_rows, 0);
            int64_t from_tx_id = db_get_int(tf_r, "from_tx_id");
            int64_t to_tx_id = db_get_int(tf_r, "to_tx_id");
            assert(from_tx_id > 0 && to_tx_id > 0);
            csilk_json_free(tf_rows);

            char ftx_str[32], ttx_str[32];
            snprintf(ftx_str, sizeof(ftx_str), "%lld", (long long)from_tx_id);
            snprintf(ttx_str, sizeof(ttx_str), "%lld", (long long)to_tx_id);

            csilk_json_t* out_rows = csilk_db_query_param_json(
                pool,
                "SELECT id, asset_id, linked_asset_id, transaction_type, amount, fx_rate_to_cny "
                "FROM transactions WHERE id=?",
                (const char*[]){ftx_str, NULL});
            assert(out_rows != NULL && csilk_json_array_size(out_rows) == 1);
            const csilk_json_t* out_r = csilk_json_array_get(out_rows, 0);
            assert(strcmp(csilk_json_get_string(out_r, "transaction_type"), "transfer_out") == 0);
            assert(db_get_int(out_r, "asset_id") == a2);
            assert(db_get_int(out_r, "linked_asset_id") == a1);
            assert(db_get_num(out_r, "amount") == 120.0);
            assert(db_get_num(out_r, "fx_rate_to_cny") == 1.0);
            csilk_json_free(out_rows);

            csilk_json_t* in_rows = csilk_db_query_param_json(
                pool,
                "SELECT id, asset_id, linked_asset_id, transaction_type, parent_tx_id, amount, fx_rate_to_cny "
                "FROM transactions WHERE id=?",
                (const char*[]){ttx_str, NULL});
            assert(in_rows != NULL && csilk_json_array_size(in_rows) == 1);
            const csilk_json_t* in_r = csilk_json_array_get(in_rows, 0);
            assert(strcmp(csilk_json_get_string(in_r, "transaction_type"), "transfer_in") == 0);
            assert(db_get_int(in_r, "asset_id") == a1);
            assert(db_get_int(in_r, "linked_asset_id") == a2);
            assert(db_get_int(in_r, "parent_tx_id") == from_tx_id);
            assert(db_get_num(in_r, "amount") == 120.0);
            assert(db_get_num(in_r, "fx_rate_to_cny") == 1.0);
            csilk_json_free(in_rows);
            printf("  ✅ V014 transfer pairing (transfer_out + transfer_in + from_tx_id/to_tx_id) verified\n");
        }

        /* Update message */
        ai_message_mark_action_executed(pool, user_id, tf_token);
        csilk_json_t* tf_check = csilk_db_query_param_json(
            pool,
            "SELECT content FROM ai_messages WHERE id = ?",
            (const char*[]){"2", NULL});
        assert(tf_check != NULL && csilk_json_array_size(tf_check) > 0);
        const char* tf_upd_content = csilk_json_get_string(csilk_json_array_get(tf_check, 0), "content");
        assert(strstr(tf_upd_content, "\"status\": \"executed\"") != NULL || strstr(tf_upd_content, "\"status\":\"executed\"") != NULL);
        assert(strstr(tf_upd_content, "pending") == NULL);
        csilk_json_free(tf_check);
        printf("  ✅ Transfer message status updated to 'executed'\n");

        free(tf_exec);
        csilk_json_free(tf_args);
        csilk_json_free(tf_obj);
        free(prop_tf);
    }

    /* ----------------------------------------------------------------- */
    /* Test 6: tool_calls column update & proposed status in content    */
    /* ----------------------------------------------------------------- */
    printf("[Test 6] Verifying tool_calls column update & proposed status in content...\n");
    {
        const char* tc_token = "mf_v2.v2|1|1|confirm_proposed_expense|dummy_hash|2|1732000000|nctest6|1732000300.dummymac";

        /* 6a: draft_token in tool_calls only (natural language content without code block) */
        char tc_json[2048];
        snprintf(tc_json, sizeof(tc_json),
                 "[{\"id\":\"call_test6\",\"name\":\"propose_daily_expense\",\"result\":\"{\\\"action_type\\\":\\\"daily_expense\\\",\\\"propose_success\\\":true,\\\"amount\\\":30.0,\\\"draft_token\\\":\\\"%s\\\"}\"}]",
                 tc_token);

        csilk_json_free(csilk_db_query_param_json(
            pool,
            "INSERT INTO ai_messages (id, session_id, role, content, tool_calls) VALUES (3, 1, 'assistant', '已为您生成记账卡片，请点击确认。', ?)",
            (const char*[]){tc_json, NULL}));

        ai_message_mark_action_executed(pool, user_id, tc_token);

        csilk_json_t* check3 = csilk_db_query_param_json(
            pool,
            "SELECT tool_calls FROM ai_messages WHERE id = ?",
            (const char*[]){"3", NULL});
        assert(check3 != NULL && csilk_json_array_size(check3) > 0);
        const char* upd_tc = csilk_json_get_string(csilk_json_array_get(check3, 0), "tool_calls");
        assert(upd_tc != NULL);
        assert(strstr(upd_tc, "\\\"status\\\":\\\"executed\\\"") != NULL || strstr(upd_tc, "\\\"status\\\": \\\"executed\\\"") != NULL);
        csilk_json_free(check3);
        printf("  ✅ tool_calls column successfully updated with 'executed' status\n");

        /* 6b: content with 'proposed' status */
        const char* prop_token = "mf_v2.v2|1|1|confirm_proposed_expense|dummy_hash2|2|1732000000|nctest6b|1732000300.dummymac";
        char prop_content[1024];
        snprintf(prop_content, sizeof(prop_content),
                 "```action\n{\"action_type\":\"daily_expense\",\"amount\":20,\"status\":\"proposed\",\"draft_token\":\"%s\"}\n```",
