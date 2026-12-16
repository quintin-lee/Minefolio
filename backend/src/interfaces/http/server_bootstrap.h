#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct minefolio_server_s minefolio_server_t;

typedef struct minefolio_server_options_s {
    int         port;
    int         workers;
    const char* static_dir;
    bool        loopback_only;
    bool        enable_spa_fallback;
} minefolio_server_options_t;

int  minefolio_server_create(const minefolio_server_options_t* opts,
                             minefolio_server_t**              out_srv,
                             char*                             err_buf,
                             size_t                            err_cap);
int  minefolio_server_run(minefolio_server_t* srv);
void minefolio_server_stop(minefolio_server_t* srv);
void minefolio_server_destroy(minefolio_server_t* srv);
bool minefolio_is_loopback_ip(const char* ip);
unsigned int minefolio_server_resolve_read_timeout_ms(const char* env_val);
unsigned int minefolio_server_read_timeout_ms(const minefolio_server_t* srv);
