#pragma once

/**
 * @file im_bot_pending_helpers.h
 * @brief IM 待确认草案摘要构建与 App 端参数覆写校验内部辅助
 */

#include "csilk/csilk.h"
#include <stddef.h>

/** 将原始草案参数与已校验的覆写字段合并成干净 JSON 对象。 */
csilk_json_t* im_pending_merge_args_with_overrides(const csilk_json_t* orig_args,
                                                   const csilk_json_t* norm_overrides);

/** 校验并规范化 App 端传入的 overrides 对象。 */
int im_pending_validate_overrides(const char*         action_type,
                                  const csilk_json_t* overrides,
                                  csilk_json_t**      out_norm,
                                  char*               err,
                                  size_t              err_cap);
