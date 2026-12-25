#pragma once

#include "desktop_config.h"

/** Caller must free() the returned string. */
char* mf_desktop_html_escape(const char* text);

/** Caller must free() the returned HTML document. */
char* mf_desktop_render_setup_html(mf_desktop_mode_t current_mode,
                                   const char*       current_url,
                                   const char*       notice);
char* mf_desktop_render_setup_html_with_nonce(mf_desktop_mode_t current_mode,
                                              const char*       current_url,
                                              const char*       notice,
                                              const char*       ipc_nonce);

/** Caller must free() the returned HTML document. */
char* mf_desktop_render_offline_html(const char*       failed_url,
                                     const char*       reason,
                                     mf_desktop_mode_t mode);
char* mf_desktop_render_offline_html_with_nonce(const char*       failed_url,
                                                const char*       reason,
                                                mf_desktop_mode_t mode,
                                                const char*       ipc_nonce);
