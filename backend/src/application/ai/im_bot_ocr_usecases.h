#pragma once
#include "common/pool_fwd.h"

/**
 * @file im_bot_ocr_usecases.h
 * @brief IM 渠道图片校验与小票 OCR 直出待确认记账草案用例
 */

#include "services/ai/tools/mask.h"
#include <stddef.h>
#include <stdint.h>

/** 最大允许解码后的图片字节数 (4 MiB)。 */
#define IM_BOT_MAX_IMAGE_BYTES (4U * 1024U * 1024U)

/**
 * @brief 校验 IM 传入的 image_data_uri（仅允许 jpeg/png/webp、<= 4 MiB 且魔数匹配）。
 * @return 0 合法，-1 非法（err 写入中文错误描述）
 */
int im_bot_validate_image_data_uri(const char* data_uri, char* err, size_t err_cap);

/**
 * @brief 执行小票 OCR 并直出每日收支待确认草案（写入 im_pending_actions, source='receipt_ocr'）。
 *
 * @return 0 成功生成回复（含只读降级提示或未识别出金额提示），-1 内部/参数致命错误
 */
int im_bot_ocr_execute(csilk_db_pool_t*             pool,
                       int64_t           user_id,
                       int64_t           session_id,
                       int64_t           ledger_id,
                       const char*       platform,
                       const char*       im_user_id,
                       const char*       capability,
                       ai_privacy_mode_t effective_mode,
                       const char*       image_data_uri,
                       const char*       caption_opt,
                       char**            out_reply,
                       char*             err,
                       size_t            err_cap);
