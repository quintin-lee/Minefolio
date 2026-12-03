/**
 * @file embedding_client.h
 * @brief OpenAI 兼容 /embeddings 客户端（支持本地 Ollama/TEI 与云端 API，含隐私护栏与单测钩子）
 */
#pragma once

#include "common/ai_config.h"
#include "services/ai/tools/mask.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char base_url[512];
    char api_key[512];
    char model[128];
    char provider_id[64];
    bool is_local;
    bool configured;
} ai_embedding_endpoint_t;

typedef int (*ai_embedding_test_fn_t)(const char* text,
                                      float**     out_vec,
                                      size_t*     out_dim,
                                      void*       user_data);

/**
 * @brief 注册/清除测试用 Embedding 钩子（传 NULL 恢复真实 HTTP 请求）
 */
void ai_embedding_set_test_fn(ai_embedding_test_fn_t fn, void* user_data);

/**
 * @brief 判断给定 Embedding 端点是否属于本地/内网可信环境
 */
bool ai_embedding_is_local_endpoint(const char* base_url, const char* provider_id);

/**
 * @brief 解析生效的 Embedding 端点配置（环境变量 > vector 配置 > provider 回退）
 */
void ai_embedding_resolve_endpoint(const ai_config_t*        cfg,
                                   const ai_vector_config_t* vcfg,
                                   ai_embedding_endpoint_t*  out);

/**
 * @brief 隐私模式校验：RATIO_ONLY 模式下禁止将未脱敏原文发往非本地云端 Embedding 服务
 */
bool ai_embedding_allowed_for_privacy(ai_privacy_mode_t              mode,
                                      const ai_embedding_endpoint_t* ep);

/**
 * @brief 生成单段文本的向量表示（调用方负责 free(*out_vec)）
 * @return 0 成功，-1 失败（err_buf 写入原因）
 */
int ai_embedding_generate(const ai_embedding_endpoint_t* ep,
                          const char*                    text,
                          int                            timeout_ms,
                          float**                        out_vec,
                          size_t*                        out_dim,
                          char*                          err_buf,
                          size_t                         err_sz);

/**
 * @brief 清理 ai_embedding_endpoint_t 中的敏感密钥
 */
void ai_embedding_endpoint_clear(ai_embedding_endpoint_t* ep);

#ifdef __cplusplus
}
#endif
