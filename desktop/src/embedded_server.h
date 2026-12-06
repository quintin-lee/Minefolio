#pragma once

#include "interfaces/http/server_bootstrap.h"

#include <stddef.h>

typedef struct mf_embedded_server_s mf_embedded_server_t;

int  mf_embedded_server_start(const minefolio_server_options_t* opts,
                              mf_embedded_server_t**            out,
                              char*                             err_buf,
                              size_t                            err_cap);
void mf_embedded_server_stop(mf_embedded_server_t* es);
int  mf_embedded_server_port(const mf_embedded_server_t* es);
