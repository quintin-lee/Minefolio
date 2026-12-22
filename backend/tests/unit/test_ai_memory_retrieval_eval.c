#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_ranker.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/memory/vector_store.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory_retrieval_eval.db";

static csilk_db_pool_t*
setup_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_retrieval_eval_32");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

typedef struct {
    const char* key;
    const char* kind;
    int64_t     ledger_id;
    const char* title;
    const char* content;
    int64_t     id;
} seed_mem_t;

static seed_mem_t s_corpus[] = {
    {"rule_pos_cap", "rule", 1, "单只股票仓位红线", "单只股票或行业ETF仓位不超过总金融资产15%", 0},
    {"rule_dca_nasdaq", "rule", 1, "纳指定投纪律", "每周三定投纳斯达克100 ETF 1500元，跌超10%加倍", 0},
    {"rule_stop_loss", "rule", 1, "个股止损规则", "个股回撤超过12%强制止损复盘", 0},
    {"rule_rebalance", "rule", 0, "股债再平衡周期", "每年一月和七月检查股债60/40比例并再平衡", 0},
    {"rule_travel_cap", "rule", 2, "旅行单日限额", "日本旅行期间每日餐饮与交通预算不超过800元", 0},
    {"pref_food_card", "preference", 1, "餐饮支付账户", "日常外卖与餐饮消费优先使用招行信用卡支付", 0},
    {"pref_coffee", "preference", 0, "咖啡消费偏好", "工作日早上通常买美式黑咖啡，归入餐饮分类", 0},
    {"pref_commute", "preference", 1, "通勤交通方式", "平时地铁通勤，使用微信乘车码扣款", 0},
    {"pref_tax_deduct", "preference", 0, "个税专项扣除", "已填报房贷利息与赡养老人专项附加扣除", 0},
    {"pref_fx_usd", "preference", 0, "美元换汇偏好", "换汇优先比较中行与招行现汇卖出价，分批购汇", 0},
    {"prof_risk", "profile", 0, "风险承受画像", "稳健偏平衡型投资者，追求长期复利而非短期暴利", 0},
    {"prof_family", "profile", 0, "家庭财务结构", "已婚双职工家庭，目前有一套自住房在还商业按揭", 0},
    {"prof_fire_goal", "profile", 0, "FIRE提前退休目标", "计划45岁积累足够被动现金流覆盖家庭刚性支出", 0},
    {"fact_mortgage", "fact", 1, "商业房贷参数", "商业房贷剩余本金120万，LPR挂钩利率3.35%，每月10号扣款", 0},
    {"fact_emergency", "fact", 0, "家庭备用金储备", "保留6个月刚性支出作为应急备用金，存放在货币基金", 0},
    {"fact_credit_bill", "fact", 1, "信用卡账单日", "招行信用卡每月5日出账单，23日为最后还款日", 0},
    {"fact_insurance", "fact", 0, "家庭重疾医疗险", "已配置百万医疗险与重疾险，每年九月续保缴费", 0},
    {"fact_salary_day", "fact", 1, "工资发薪日", "每月15日发放税后工资并自动转入工资储蓄卡", 0},
    {"fact_gold_alloc", "fact", 0, "黄金避险配置", "黄金ETF作为避险底仓维持在总资产5%左右", 0},
    {"fact_bond_ladder", "fact", 0, "国债逆回购习惯", "月末季末闲置现金做7天国债逆回购增强收益", 0},
    {"fact_pet_cat", "fact", 0, "宠物日常开销", "家里养了两只英短，猫粮猫砂归入宠物消费", 0},
    {"fact_photo_hobby", "fact", 0, "摄影器材爱好", "偶尔购买微单镜头，属于非必要可选消费", 0},
};

static const size_t kCorpusN = sizeof(s_corpus) / sizeof(s_corpus[0]);

static void
seed_corpus(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (1, 'alice', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                               "(1, '主账本', 1, 'CNY', 1), (2, '日本行', 1, 'CNY', 0)") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                               "(1, 1, 'owner'), (2, 1, 'owner')") == 0);

    for (size_t i = 0; i < kCorpusN; i++) {
        assert(mf_ai_memory_repo_upsert(pool,
                                        1,
                                        s_corpus[i].ledger_id,
                                        s_corpus[i].kind,
                                        s_corpus[i].key,
                                        s_corpus[i].title,
                                        s_corpus[i].content,
                                        "user",
                                        0,
                                        1,
                                        &s_corpus[i].id) == 0);
        assert(s_corpus[i].id > 0);
    }
}

static int s_embed_calls = 0;
static int64_t s_mock_hit_id = 0;
static float   s_mock_hit_score = 0.0f;

static int
mock_embed(const char* text, float** out_vec, size_t* out_dim, void* ud)
{
    (void)text;
    (void)ud;
    s_embed_calls++;
    float* v = (float*)calloc(4, sizeof(float));
    v[0] = 1.0f;
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

static int
mock_vec_search(const ai_vector_config_t* cfg,
                const float*              vec,
                size_t                    dim,
                int64_t                   uid,
                int64_t                   lid,
                int                       limit,
                float                     min_score,
                mf_vector_hit_t*          out_hits,
                size_t                    max_hits,
                size_t*                   out_cnt,
                char*                     err,
                size_t                    sz)
{
    (void)cfg;
    (void)vec;
    (void)dim;
    (void)uid;
    (void)lid;
    (void)limit;
    (void)min_score;
    (void)err;
    (void)sz;
    *out_cnt = 0;
    if (s_mock_hit_id > 0 && max_hits >= 1) {
        memset(&out_hits[0], 0, sizeof(out_hits[0]));
        out_hits[0].id = s_mock_hit_id;
        out_hits[0].score = s_mock_hit_score;
        *out_cnt = 1;
    }
    return 0;
}

static const mf_vector_store_ops_t s_mock_ops = {
    .search_filtered = mock_vec_search,
};

static int64_t
find_id_by_key(const char* key)
{
    for (size_t i = 0; i < kCorpusN; i++) {
        if (strcmp(s_corpus[i].key, key) == 0) {
            return s_corpus[i].id;
        }
    }
    return 0;
}

static void
test_tokenize_trigram_and_stems(void)
{
    printf("Testing short-query CJK trigram fallback & finance stems...\n");
    mem_query_token_t toks[MEM_MAX_QUERY_TOKENS];
    size_t           cnt = 0;

    /* 1) 短复合词查询：bigram + trigram + stem
     * （注意 "基金" 命中停用词表被过滤，属既有行为） */
    ai_memory_tokenize("公积金提取", toks, &cnt);
    static const char* const kWant1[] = {"公积", "公积金", "金提取", "金", "积金提"};
    for (size_t w = 0; w < sizeof(kWant1) / sizeof(kWant1[0]); w++) {
        bool found = false;
        for (size_t i = 0; i < cnt; i++) {
            if (strcmp(toks[i].tok, kWant1[w]) == 0) {
                found = true;
                break;
            }
        }
        assert(found);
    }

    /* 2) 长查询（>18 字节）：trigram/stem 关闭，仅 bigram */
    cnt = 0;
    ai_memory_tokenize("帮我看看上个月的公积金提取和房贷利率变化", toks, &cnt);
    static const char* const kAbsent[] = {"公积金", "金"};
    for (size_t a = 0; a < sizeof(kAbsent) / sizeof(kAbsent[0]); a++) {
        for (size_t i = 0; i < cnt; i++) {
            assert(strcmp(toks[i].tok, kAbsent[a]) != 0);
        }
    }
    bool has_big = false;
    for (size_t i = 0; i < cnt; i++) {
        if (strcmp(toks[i].tok, "公积") == 0) {
            has_big = true;
        }
    }
    assert(has_big);

    /* 3) 扩展 stem：贷/息/币 对短查询生效 */
    cnt = 0;
    ai_memory_tokenize("房贷利息", toks, &cnt);
    static const char* const kWant3[] = {"房贷", "利息", "房", "贷", "息"};
    for (size_t w = 0; w < sizeof(kWant3) / sizeof(kWant3[0]); w++) {
        bool found = false;
        for (size_t i = 0; i < cnt; i++) {
            if (strcmp(toks[i].tok, kWant3[w]) == 0) {
                found = true;
                break;
            }
        }
        assert(found);
    }
    cnt = 0;
    ai_memory_tokenize("币价", toks, &cnt);
    static const char* const kWant4[] = {"币价", "币"};
    for (size_t w = 0; w < sizeof(kWant4) / sizeof(kWant4[0]); w++) {
        bool found = false;
        for (size_t i = 0; i < cnt; i++) {
            if (strcmp(toks[i].tok, kWant4[w]) == 0) {
                found = true;
                break;
            }
        }
        assert(found);
    }

    /* 4) trigram 提升复合词词法得分（修复前仅 3 个 bigram 命中 = 36 分；
     * 新增 trigram 公积金/积金提 后 4 命中 = 48 分） */
    cnt = 0;
    ai_memory_tokenize("公积金提取", toks, &cnt);
    bool lex_hit = false;
    int  score = ai_memory_score_lexical(NULL, NULL, "公积金余额 3200 元", toks, NULL, cnt, &lex_hit);
    assert(lex_hit && score >= 40);

    printf("PASS: test_tokenize_trigram_and_stems\n");
}

static void
test_weak_vector_vs_strong_lexical_and_short_acronyms(csilk_db_pool_t* pool)
{
    printf("Testing weak vector vs strong lexical rule & short acronyms...\n");
    assert(ai_memory_should_skip_vector("ETF", 22, 12) == false);
    assert(ai_memory_should_skip_vector("DCA", 22, 12) == false);
    assert(ai_memory_should_skip_vector("LPR", 22, 12) == false);
    assert(ai_memory_should_skip_vector("你好", 22, 12) == true);
    assert(ai_memory_should_skip_vector("嗯嗯", 22, 12) == true);
    assert(ai_memory_should_skip_vector("...", 22, 12) == true);
    assert(ai_memory_should_skip_vector("a", 22, 12) == true);

    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed, NULL);
    mf_vector_store_set_mock(&s_mock_ops);

    /* Weak vector (0.33) on unrelated hobby must NOT beat strong lexical same-ledger rule */
    s_embed_calls = 0;
    s_mock_hit_id = find_id_by_key("fact_photo_hobby");
    s_mock_hit_score = 0.33f;

    char          buf[4096] = {0};
    csilk_json_t* refs = NULL;
    size_t        len = ai_user_memory_retrieve_prompt(
        pool, 1, 1, "ETF", NULL, AI_PRIVACY_FULL, 5, buf, sizeof(buf), &refs);
    assert(len > 0 && s_embed_calls == 1);
    assert(refs && csilk_json_array_size(refs) >= 2);
    const char* top_key = csilk_json_get_string(csilk_json_array_get(refs, 0), "memory_key");
    assert(top_key && (strcmp(top_key, "rule_pos_cap") == 0 || strcmp(top_key, "rule_dca_nasdaq") == 0));
    csilk_json_free(refs);

    /* Strong vector (0.95) promotes semantic match into top-2 */
    s_mock_hit_id = find_id_by_key("fact_gold_alloc");
    s_mock_hit_score = 0.95f;
    refs = NULL;
    len = ai_user_memory_retrieve_prompt(
        pool, 1, 1, "近期地缘冲突怎么配置避险资产", NULL, AI_PRIVACY_FULL, 5, buf, sizeof(buf), &refs);
    assert(len > 0 && refs != NULL);
    bool gold_in_top2 = false;
    for (size_t i = 0; i < 2 && i < csilk_json_array_size(refs); i++) {
        const char* mk = csilk_json_get_string(csilk_json_array_get(refs, i), "memory_key");
        if (mk && strcmp(mk, "fact_gold_alloc") == 0) {
            gold_in_top2 = true;
        }
    }
    assert(gold_in_top2);
    csilk_json_free(refs);

    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] weak/strong vector calibration & short acronyms passed\n");
}

static void
test_multiturn_query_and_layered_injection(csilk_db_pool_t* pool)
{
    printf("Testing multi-turn reference query & layered compact injection...\n");
    csilk_json_t* hist = csilk_json_array();
    csilk_json_t* u1 = csilk_json_object();
    csilk_json_add_string(u1, "role", "user");
    csilk_json_add_string(u1, "content", "我想调整一下纳斯达克100定投计划");
    csilk_json_t* a1 = csilk_json_object();
    csilk_json_add_string(a1, "role", "assistant");
    csilk_json_add_string(a1, "content", "好的，请说明您的具体需求。");
    csilk_json_array_append(hist, u1);
    csilk_json_array_append(hist, a1);

    char mquery[512] = {0};
    ai_user_memory_build_multiturn_query(hist, "按之前的规则算一下", mquery, sizeof(mquery));
    csilk_json_free(hist);
    assert(strstr(mquery, "纳斯达克100定投") != NULL);

    char          buf[4096] = {0};
    csilk_json_t* refs = NULL;
    assert(ai_user_memory_retrieve_prompt(
               pool, 1, 1, mquery, NULL, AI_PRIVACY_FULL, 5, buf, sizeof(buf), &refs) > 0);
    assert(strstr(buf, "每周三定投纳斯达克100") != NULL);
    csilk_json_free(refs);

    /* Tight buffer triggers layered fallback to compact index line */
    char tight[440] = {0};
    assert(ai_user_memory_retrieve_prompt(
               pool, 1, 1, "纳指 定投 ETF 仓位", NULL, AI_PRIVACY_FULL, 6, tight, sizeof(tight), NULL) >
           0);
    assert(strstr(tight, "list_user_memories") != NULL);
    printf("  [OK] multi-turn query & layered injection passed\n");
}

static void
test_stale_demotion_and_notice(csilk_db_pool_t* pool)
{
    printf("Testing stale entity demotion & prompt warning...\n");
    int64_t fresh_id = 0, stale_id = 0;
    assert(mf_ai_memory_repo_upsert(pool, 1, 1, "preference", "card_fresh_dining",
                                    "当前餐饮常用卡", "餐饮刷工商银行信用卡返现", "user", 0, 1,
                                    &fresh_id) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 1, "preference", "card_stale_dining",
                                    "旧餐饮常用卡", "餐饮刷广发银行储蓄卡", "user", 0, 1,
                                    &stale_id) == 0);
    assert(mf_ai_memory_repo_update_link_stale(
               pool, 1, stale_id, true, "account", 999, true, "关联账户 #999 已归档") == 0);

    char          buf[4096] = {0};
    csilk_json_t* refs = NULL;
    assert(ai_user_memory_retrieve_prompt(
               pool, 1, 1, "餐饮刷什么银行卡", NULL, AI_PRIVACY_FULL, 8, buf, sizeof(buf), &refs) >
           0);
    assert(strstr(buf, "[关联实体已变更，使用前请核实]") != NULL);

    int fresh_pos = -1, stale_pos = -1;
    bool stale_flag = false;
    for (size_t i = 0; refs && i < csilk_json_array_size(refs); i++) {
        const csilk_json_t* r = csilk_json_array_get(refs, i);
        const char*         mk = csilk_json_get_string(r, "memory_key");
        if (mk && strcmp(mk, "card_fresh_dining") == 0) {
            fresh_pos = (int)i;
        } else if (mk && strcmp(mk, "card_stale_dining") == 0) {
            stale_pos = (int)i;
            stale_flag = csilk_json_get_bool(r, "stale");
        }
    }
    assert(fresh_pos >= 0 && stale_pos > fresh_pos && stale_flag);
    csilk_json_free(refs);
    assert(mf_ai_memory_repo_delete(pool, 1, fresh_id) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, stale_id) == 0);
    printf("  [OK] stale entity demotion & notice passed\n");
}

static void
test_benchmark_recall_and_mrr(csilk_db_pool_t* pool)
{
    printf("Running 20-query financial retrieval benchmark (Recall@5 & MRR)...\n");
    typedef struct {
        int64_t     ledger_id;
        const char* query;
        const char* page_hint;
        const char* expected_key;
    } eval_case_t;

    static const eval_case_t kCases[] = {
        {1, "这只半导体ETF仓位能买到25%吗", "/portfolio", "rule_pos_cap"},
        {1, "纳斯达克100跌了12%怎么投", "/dca", "rule_dca_nasdaq"},
        {1, "持仓亏损15%要卖吗", "/holdings", "rule_stop_loss"},
        {1, "什么时候做一次资产再平衡", NULL, "rule_rebalance"},
        {2, "今天在京都吃拉面花了多少钱合适", "/expenses", "rule_travel_cap"},
        {1, "午饭吃麻辣烫记到哪个账户", "/expenses", "pref_food_card"},
        {1, "早上买了一杯冰美式", "/expenses", "pref_coffee"},
        {1, "早高峰坐地铁通勤怎么扣款", NULL, "pref_commute"},
        {1, "报个税有什么专项扣除", NULL, "pref_tax_deduct"},
        {1, "最近想换点美元怎么买划算", NULL, "pref_fx_usd"},
        {1, "我是哪种风险偏好", NULL, "prof_risk"},
        {1, "家里几口人有没有房贷", NULL, "prof_family"},
        {1, "打算多少岁财务自由退休", NULL, "prof_fire_goal"},
        {1, "房贷LPR利率是多少每月几号还", NULL, "fact_mortgage"},
        {1, "应急备用金要留多少个月", NULL, "fact_emergency"},
        {1, "招行信用卡几号出账单还款", NULL, "fact_credit_bill"},
        {1, "重疾险和医疗险几月份续保", NULL, "fact_insurance"},
        {1, "几号发工资入账", NULL, "fact_salary_day"},
        {1, "黄金配置占总资产多少", NULL, "fact_gold_alloc"},
        {1, "月底闲置现金买什么短期理财", NULL, "fact_bond_ladder"},
    };

    size_t n_cases = sizeof(kCases) / sizeof(kCases[0]);
    size_t hits_at_5 = 0;
    double mrr_sum = 0.0;

    for (size_t i = 0; i < n_cases; i++) {
        char          buf[4096] = {0};
        csilk_json_t* refs = NULL;
        size_t        len = ai_user_memory_retrieve_prompt(pool,
                                                   1,
                                                   kCases[i].ledger_id,
                                                   kCases[i].query,
                                                   kCases[i].page_hint,
                                                   AI_PRIVACY_FULL,
                                                   5,
                                                   buf,
                                                   sizeof(buf),
                                                   &refs);
        assert(len > 0 && refs != NULL);
        int found_rank = -1;
        for (size_t r = 0; r < csilk_json_array_size(refs) && r < 5; r++) {
            const char* mk = csilk_json_get_string(csilk_json_array_get(refs, r), "memory_key");
            if (mk && strcmp(mk, kCases[i].expected_key) == 0) {
                found_rank = (int)r + 1;
                break;
            }
        }
        csilk_json_free(refs);
        if (found_rank > 0) {
            hits_at_5++;
            mrr_sum += 1.0 / (double)found_rank;
        } else {
            printf("  [MISS] case %zu (%s) expected %s\n", i, kCases[i].query, kCases[i].expected_key);
        }
    }

    double recall5 = (double)hits_at_5 / (double)n_cases;
    double mrr = mrr_sum / (double)n_cases;
    printf("  Benchmark metrics: Recall@5=%.3f (%zu/%zu), MRR=%.3f\n",
           recall5,
           hits_at_5,
           n_cases,
           mrr);
    assert(recall5 >= 0.85);
    assert(mrr >= 0.70);
}

int
main(void)
{
    csilk_db_pool_t* pool = setup_db();
    seed_corpus(pool);

    test_tokenize_trigram_and_stems();
    test_weak_vector_vs_strong_lexical_and_short_acronyms(pool);
    test_multiturn_query_and_layered_injection(pool);
    test_stale_demotion_and_notice(pool);
    test_benchmark_recall_and_mrr(pool);

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("All test_ai_memory_retrieval_eval assertions passed!\n");
    return 0;
}
