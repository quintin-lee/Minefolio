#include "services/ai/memory/memory_sync.h"
#include "application/ai/config_provider.h"
#include "common/ai_config.h"
#include "common/db.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/memory/vector_store.h"
#include "services/ai/tools/mask.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SYNC_QUEUE_CAP 256
#define SYNC_COMPLETION_CAP 256
#define SYNC_INFLIGHT_CAP 256

typedef struct {
    int64_t                 outbox_id;
    int64_t                 user_id;
    int64_t                 memory_id;
    char                    op[24];
    char*                   payload_json;
    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
} sync_task_t;

typedef struct {
    bool    used;
    int64_t outbox_id;
    int64_t memory_id;
    char    op[24];
    bool    success;
    char    model[128];
    int     dim;
    char    error_msg[256];
} sync_completion_t;

typedef struct {
    sync_task_t*    queue[SYNC_QUEUE_CAP];
    size_t          head;
    size_t          tail;
    size_t          count;
    pthread_mutex_t lock;
    pthread_cond_t  not_empty;
    bool            shutdown;
    bool            initialized;
    pthread_t       worker;
    bool            worker_started;
} sync_pool_t;

static sync_pool_t       s_pool = {.lock = PTHREAD_MUTEX_INITIALIZER,
                                   .not_empty = PTHREAD_COND_INITIALIZER,
                                   .initialized = false,
                                   .shutdown = false};
static sync_completion_t s_completions[SYNC_COMPLETION_CAP];
static pthread_mutex_t   s_comp_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t           s_inflight_ids[SYNC_INFLIGHT_CAP];
static pthread_mutex_t   s_inflight_lock = PTHREAD_MUTEX_INITIALIZER;

static void
task_destroy(sync_task_t* t)
{
    if (!t) {
        return;
    }
    explicit_bzero(&t->vcfg, sizeof(t->vcfg));
    ai_embedding_endpoint_clear(&t->ep);
    free(t->payload_json);
    free(t);
}

static bool
inflight_try_acquire(int64_t outbox_id)
{
    if (outbox_id <= 0) {
        return false;
    }
    pthread_mutex_lock(&s_inflight_lock);
    ssize_t free_idx = -1;
    for (size_t i = 0; i < SYNC_INFLIGHT_CAP; i++) {
        if (s_inflight_ids[i] == outbox_id) {
            pthread_mutex_unlock(&s_inflight_lock);
            return false;
        }
        if (s_inflight_ids[i] == 0 && free_idx < 0) {
            free_idx = (ssize_t)i;
        }
    }
    if (free_idx >= 0) {
        s_inflight_ids[free_idx] = outbox_id;
        pthread_mutex_unlock(&s_inflight_lock);
        return true;
    }
    pthread_mutex_unlock(&s_inflight_lock);
    return false;
}

static void
inflight_release(int64_t outbox_id)
{
    pthread_mutex_lock(&s_inflight_lock);
    for (size_t i = 0; i < SYNC_INFLIGHT_CAP; i++) {
        if (s_inflight_ids[i] == outbox_id) {
            s_inflight_ids[i] = 0;
            break;
        }
    }
    pthread_mutex_unlock(&s_inflight_lock);
}

static void
stage_completion(const sync_completion_t* c)
{
    pthread_mutex_lock(&s_comp_lock);
    size_t slot = SYNC_COMPLETION_CAP;
    for (size_t i = 0; i < SYNC_COMPLETION_CAP; i++) {
        if (s_completions[i].used && s_completions[i].outbox_id == c->outbox_id) {
            slot = i;
            break;
        }
        if (!s_completions[i].used && slot == SYNC_COMPLETION_CAP) {
            slot = i;
        }
    }
    if (slot < SYNC_COMPLETION_CAP) {
        s_completions[slot] = *c;
        s_completions[slot].used = true;
    }
    pthread_mutex_unlock(&s_comp_lock);
}

static void
execute_task_http_only(const sync_task_t* t, sync_completion_t* out_comp)
{
    memset(out_comp, 0, sizeof(*out_comp));
    out_comp->outbox_id = t->outbox_id;
    out_comp->memory_id = t->memory_id;
    snprintf(out_comp->op, sizeof(out_comp->op), "%s", t->op);

    char err[256] = {0};
    if (strcmp(t->op, "delete") == 0) {
        if (mf_vector_store_delete_point(&t->vcfg, t->memory_id, err, sizeof(err)) == 0) {
            out_comp->success = true;
        } else {
            out_comp->success = false;
            snprintf(out_comp->error_msg, sizeof(out_comp->error_msg), "%s", err);
        }
        return;
    }

    if (strcmp(t->op, "purge_user") == 0) {
        if (mf_vector_store_delete_by_user(&t->vcfg, t->user_id, err, sizeof(err)) == 0) {
            out_comp->success = true;
        } else {
            out_comp->success = false;
            snprintf(out_comp->error_msg, sizeof(out_comp->error_msg), "%s", err);
        }
        return;
    }

    /* upsert */
    csilk_json_t* pjson =
        (t->payload_json && t->payload_json[0]) ? csilk_json_parse(t->payload_json) : NULL;
    if (!pjson || !csilk_json_is_object(pjson)) {
        if (pjson) {
            csilk_json_free(pjson);
        }
        snprintf(out_comp->error_msg, sizeof(out_comp->error_msg), "invalid outbox payload");
        return;
    }

    const char* raw_title = csilk_json_get_string(pjson, "title");
    const char* raw_content = csilk_json_get_string(pjson, "content");
    const char* kind = csilk_json_get_string(pjson, "kind");
    char        safe_title[128], safe_content[512];
    ai_user_memory_sanitize_text(raw_title ? raw_title : "", safe_title, sizeof(safe_title));
    ai_user_memory_sanitize_text(
        raw_content ? raw_content : "", safe_content, sizeof(safe_content));
    if (!safe_content[0]) {
        csilk_json_free(pjson);
        snprintf(out_comp->error_msg, sizeof(out_comp->error_msg), "empty memory content");
        return;
    }

    char embed_text[768];
    if (safe_title[0]) {
        snprintf(embed_text,
                 sizeof(embed_text),
                 "[%s] %s: %s",
                 kind ? kind : "fact",
                 safe_title,
                 safe_content);
    } else {
        snprintf(embed_text, sizeof(embed_text), "[%s] %s", kind ? kind : "fact", safe_content);
    }

    float* vec = NULL;
    size_t dim = 0;
    if (ai_embedding_generate(&t->ep, embed_text, 15000, &vec, &dim, err, sizeof(err)) != 0 ||
        !vec || dim == 0) {
        free(vec);
        csilk_json_free(pjson);
        snprintf(out_comp->error_msg,
                 sizeof(out_comp->error_msg),
                 "%s",
                 err[0] ? err : "embedding failed");
        return;
    }

    int urc = mf_vector_store_upsert_point(
        &t->vcfg, t->memory_id, vec, dim, pjson, err, sizeof(err));
    free(vec);
    csilk_json_free(pjson);

    if (urc == 0) {
        out_comp->success = true;
        snprintf(out_comp->model, sizeof(out_comp->model), "%s", t->ep.model);
        out_comp->dim = (int)dim;
    } else {
        out_comp->success = false;
        snprintf(out_comp->error_msg,
                 sizeof(out_comp->error_msg),
                 "%s",
                 err[0] ? err : "vector upsert failed");
    }
}

static void*
sync_worker_entry(void* arg)
{
    (void)arg;
    while (1) {
        pthread_mutex_lock(&s_pool.lock);
        while (!s_pool.shutdown && s_pool.count == 0) {
            pthread_cond_wait(&s_pool.not_empty, &s_pool.lock);
        }
        if (s_pool.shutdown) {
            pthread_mutex_unlock(&s_pool.lock);
            break;
        }
        sync_task_t* t = s_pool.queue[s_pool.head];
        s_pool.head = (s_pool.head + 1) % SYNC_QUEUE_CAP;
        s_pool.count--;
        pthread_mutex_unlock(&s_pool.lock);

        if (t) {
            sync_completion_t comp;
            execute_task_http_only(t, &comp);
            stage_completion(&comp);
            inflight_release(t->outbox_id);
            task_destroy(t);
        }
    }
    return NULL;
}

void
ai_memory_sync_init(void)
{
    pthread_mutex_lock(&s_pool.lock);
    if (s_pool.initialized) {
        pthread_mutex_unlock(&s_pool.lock);
        return;
    }
    s_pool.shutdown = false;
    s_pool.head = 0;
    s_pool.tail = 0;
    s_pool.count = 0;
    s_pool.worker_started = (pthread_create(&s_pool.worker, NULL, sync_worker_entry, NULL) == 0);
    s_pool.initialized = s_pool.worker_started;
    pthread_mutex_unlock(&s_pool.lock);
}

void
ai_memory_sync_shutdown(void)
{
    pthread_mutex_lock(&s_pool.lock);
    if (!s_pool.initialized) {
        pthread_mutex_unlock(&s_pool.lock);
        return;
    }
    s_pool.shutdown = true;
    bool join_w = s_pool.worker_started;
    s_pool.worker_started = false;
    pthread_cond_broadcast(&s_pool.not_empty);
    pthread_mutex_unlock(&s_pool.lock);

    if (join_w) {
        pthread_join(s_pool.worker, NULL);
    }

    pthread_mutex_lock(&s_pool.lock);
    while (s_pool.count > 0) {
        sync_task_t* t = s_pool.queue[s_pool.head];
        s_pool.head = (s_pool.head + 1) % SYNC_QUEUE_CAP;
        s_pool.count--;
        if (t) {
            inflight_release(t->outbox_id);
            task_destroy(t);
        }
    }
    s_pool.initialized = false;
    pthread_mutex_unlock(&s_pool.lock);

    pthread_mutex_lock(&s_comp_lock);
    memset(s_completions, 0, sizeof(s_completions));
    pthread_mutex_unlock(&s_comp_lock);
}

static void
apply_completion_to_db(void* pool, const sync_completion_t* c)
{
    if (c->success) {
        mf_ai_memory_outbox_delete(pool, c->outbox_id);
        if (strcmp(c->op, "upsert") == 0 && c->memory_id > 0 && c->dim > 0) {
            mf_ai_memory_repo_mark_embedded(pool, c->memory_id, c->model, c->dim);
        }
    } else {
        mf_ai_memory_outbox_mark_failed(pool, c->outbox_id, c->error_msg);
    }
}

void
ai_memory_sync_flush_completions(void* pool)
{
    if (!pool) {
        return;
    }
    sync_completion_t local[SYNC_COMPLETION_CAP];
    size_t            cnt = 0;

    pthread_mutex_lock(&s_comp_lock);
    for (size_t i = 0; i < SYNC_COMPLETION_CAP; i++) {
        if (s_completions[i].used) {
            local[cnt++] = s_completions[i];
            s_completions[i].used = false;
        }
    }
    pthread_mutex_unlock(&s_comp_lock);

    for (size_t i = 0; i < cnt; i++) {
        apply_completion_to_db(pool, &local[i]);
    }
}

static bool
resolve_sync_snapshot(ai_vector_config_t*      out_vcfg,
                      ai_embedding_endpoint_t* out_ep,
                      ai_privacy_mode_t*       out_pm)
{
    memset(out_vcfg, 0, sizeof(*out_vcfg));
    memset(out_ep, 0, sizeof(*out_ep));
    *out_pm = AI_PRIVACY_FULL;

    ai_config_t* cfg = ai_config_acquire();
    ai_vector_config_resolve_effective(cfg ? &cfg->vector : NULL, out_vcfg);
    ai_embedding_resolve_endpoint(cfg, out_vcfg, out_ep);
    *out_pm = ai_privacy_mode_effective(ai_privacy_mode_from_env(),
                                        ai_privacy_mode_parse(cfg ? cfg->privacy_mode : NULL),
                                        AI_PRIVACY_FULL);
    if (cfg) {
        ai_config_release(cfg);
    }
    return mf_vector_store_is_enabled(out_vcfg);
}

static sync_task_t*
build_task_from_row(const csilk_json_t*            row,
                    const ai_vector_config_t*      vcfg,
                    const ai_embedding_endpoint_t* ep,
                    ai_privacy_mode_t              pm)
{
    int64_t     oid = db_get_int(row, "id");
    int64_t     uid = db_get_int(row, "user_id");
    int64_t     mid = db_get_int(row, "memory_id");
    const char* op = csilk_json_get_string(row, "op");
    const char* pl = csilk_json_get_string(row, "payload_json");
    if (oid <= 0 || uid <= 0 || !op || !op[0]) {
        return NULL;
    }
    if (strcmp(op, "upsert") == 0 && !ai_embedding_allowed_for_privacy(pm, ep)) {
        return NULL;
    }

    sync_task_t* t = (sync_task_t*)calloc(1, sizeof(sync_task_t));
    if (!t) {
        return NULL;
    }
    t->outbox_id = oid;
    t->user_id = uid;
    t->memory_id = mid;
    snprintf(t->op, sizeof(t->op), "%s", op);
    t->payload_json = strdup(pl ? pl : "");
    t->vcfg = *vcfg;
    t->ep = *ep;
    return t;
}

static bool
outbox_backoff_ready(int64_t attempts, const char* updated_at)
{
    if (attempts <= 0) {
        return true;
    }
    if (!updated_at || strlen(updated_at) < 19) {
        return true;
    }
    int y = 0, m = 0, d = 0, H = 0, M = 0, S = 0;
    if (sscanf(updated_at, "%d-%d-%d %d:%d:%d", &y, &m, &d, &H, &M, &S) != 6) {
        return true;
    }
    struct tm tmv = {0};
    tmv.tm_year = y - 1900;
    tmv.tm_mon = m - 1;
    tmv.tm_mday = d;
    tmv.tm_hour = H;
    tmv.tm_min = M;
    tmv.tm_sec = S;
    time_t ts = timegm(&tmv);
    if (ts <= 0) {
        return true;
    }
    static const int kDelays[] = {0, 10, 60, 300, 900};
    int              delay = (attempts < 5) ? kDelays[attempts] : 900;
    return (time(NULL) - ts) >= delay;
}

void
ai_memory_sync_kick(void* pool)
{
    if (!pool) {
        return;
    }
    ai_memory_sync_flush_completions(pool);

    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_privacy_mode_t       pm;
    if (!resolve_sync_snapshot(&vcfg, &ep, &pm)) {
        explicit_bzero(&vcfg, sizeof(vcfg));
        ai_embedding_endpoint_clear(&ep);
        return;
    }

    csilk_json_t* rows = mf_ai_memory_outbox_fetch_pending(pool, 128);
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        explicit_bzero(&vcfg, sizeof(vcfg));
        ai_embedding_endpoint_clear(&ep);
        return;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* row = csilk_json_array_get(rows, i);
        int64_t             oid = row ? db_get_int(row, "id") : 0;
        int64_t             attempts = row ? db_get_int(row, "attempts") : 0;
        const char*         upd = row ? csilk_json_get_string(row, "updated_at") : NULL;
        if (oid <= 0 || !outbox_backoff_ready(attempts, upd) || !inflight_try_acquire(oid)) {
            continue;
        }
        sync_task_t* t = build_task_from_row(row, &vcfg, &ep, pm);
        if (!t) {
            inflight_release(oid);
            continue;
        }

        pthread_mutex_lock(&s_pool.lock);
        if (!s_pool.initialized || s_pool.shutdown || s_pool.count >= SYNC_QUEUE_CAP) {
            pthread_mutex_unlock(&s_pool.lock);
            inflight_release(oid);
            task_destroy(t);
            continue;
        }
        s_pool.queue[s_pool.tail] = t;
        s_pool.tail = (s_pool.tail + 1) % SYNC_QUEUE_CAP;
        s_pool.count++;
        pthread_cond_signal(&s_pool.not_empty);
        pthread_mutex_unlock(&s_pool.lock);
    }

    csilk_json_free(rows);
    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);
}

int
ai_memory_sync_process_pending_sync(void* pool)
{
    if (!pool) {
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_privacy_mode_t       pm;
    if (!resolve_sync_snapshot(&vcfg, &ep, &pm)) {
        explicit_bzero(&vcfg, sizeof(vcfg));
        ai_embedding_endpoint_clear(&ep);
        return 0;
    }

    int total_processed = 0;
    for (int batch = 0; batch < 8; batch++) {
        csilk_json_t* rows = mf_ai_memory_outbox_fetch_pending(pool, 64);
        if (!rows || !csilk_json_is_array(rows)) {
            if (rows) {
                csilk_json_free(rows);
            }
            if (batch == 0) {
                explicit_bzero(&vcfg, sizeof(vcfg));
                ai_embedding_endpoint_clear(&ep);
                return -1;
            }
            break;
        }
        size_t n = csilk_json_array_size(rows);
        if (n == 0) {
            csilk_json_free(rows);
            break;
        }
        int batch_ok = 0;
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* row = csilk_json_array_get(rows, i);
            sync_task_t*        t = row ? build_task_from_row(row, &vcfg, &ep, pm) : NULL;
            if (!t) {
                continue;
            }
            sync_completion_t comp;
            execute_task_http_only(t, &comp);
            apply_completion_to_db(pool, &comp);
            if (comp.success) {
                batch_ok++;
                total_processed++;
            }
            task_destroy(t);
        }
        csilk_json_free(rows);
        if (batch_ok == 0 || n < 64) {
            break;
        }
    }

    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);
    return total_processed;
}

int
ai_memory_sync_maintenance(void* pool)
{
    if (!pool) {
        return -1;
    }
    ai_memory_distill_flush_pending(pool);
    ai_memory_sync_flush_completions(pool);
    int64_t uids[64] = {0};
    int64_t mids[64] = {0};
    size_t  archived = 0;
    if (mf_ai_memory_repo_archive_expired(pool, uids, mids, 64, &archived) == 0 && archived > 0) {
        for (size_t i = 0; i < archived; i++) {
            (void)mf_ai_memory_outbox_enqueue(pool, uids[i], mids[i], "delete", "{}");
        }
    }
    ai_memory_sync_kick(pool);
    return (int)archived;
}

void
ai_memory_sync_on_user_purged(int64_t user_id)
{
    if (user_id <= 0) {
        return;
    }
    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_privacy_mode_t       pm;
    if (resolve_sync_snapshot(&vcfg, &ep, &pm)) {
        char err[256] = {0};
        (void)mf_vector_store_delete_by_user(&vcfg, user_id, err, sizeof(err));
    }
    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);
}
