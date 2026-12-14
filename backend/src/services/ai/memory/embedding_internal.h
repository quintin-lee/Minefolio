#pragma once

#include <stddef.h>

void ai_embedding_format_http_error(long        http_code,
                                    const char* resp_body,
                                    char*       err_buf,
                                    size_t      err_sz);
