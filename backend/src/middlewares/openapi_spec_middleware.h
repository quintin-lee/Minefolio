#pragma once

/**
 * @file openapi_spec_middleware.h
 * @brief Serve the canonical OpenAPI 3.1 JSON document at GET /openapi.json
 *
 * csilk registers its own built-in /openapi.json route that serves an
 * auto-generated OpenAPI 3.0 document. Router duplicate registration is
 * ignored, so Minefolio overrides the response with a global middleware that
 * short-circuits this one path. The document comes from
 * docs/openapi/openapi.json (generated from the canonical 3.1 YAML spec).
 */

#include "csilk/csilk.h"

/**
 * @brief Load the canonical spec once at startup.
 *
 * @param[in] enabled  Non-zero when ENABLE_OPENAPI is true. When zero, the
 *                     middleware stays inactive and csilk's original 3.0.3
 *                     endpoint behaviour is unchanged.
 *
 * Resolution order: MINEFOLIO_OPENAPI_SPEC_FILE env var, /app/share/openapi.json
 * (container image), docs/openapi/openapi.json, ../docs/openapi/openapi.json.
 * A missing/unreadable file only logs a warning and leaves the middleware
 * inactive (falls back to csilk's built-in document).
 */
void mf_openapi_spec_init(int enabled);

/**
 * @brief Global middleware: respond with the 3.1 spec for GET /openapi.json.
 *
 * Registered via csilk_app_use() after the security headers middleware.
 * All other requests pass through untouched with csilk_next().
 */
void mf_openapi_spec_middleware(csilk_ctx_t* c);
