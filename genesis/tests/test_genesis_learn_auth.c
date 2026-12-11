/* Genesis miniature: learn() authorization regression battery.
 *
 * Covers finding F-01 of Gizmo's Consolidated Technical Disposition
 * & Forward Research Directive (2026-12-11), found by Crew CG and
 * fixed by Crew GD: the acceptance rule of GENESIS-ARCHITECTURE.md
 * S5.2.4 is L_val(candidate) <= L_val(start) + eps_tol, with BOTH
 * operands on the validation batch. The pre-fix implementation used
 * the start state's TRAINING-batch loss (S5) as the baseline, so
 * its threshold differed from the contracted one by the
 * train/validation loss gap.
 *
 * This battery is written against the public API only, and every
 * case also runs against the pre-fix tree: the false-acceptance,
 * false-rejection, journal-operand, and nonfinite-candidate cases
 * FAIL there (the pre-fix rule decides them wrongly) and pass here.
 * The constructions are deterministic: fixed generator seeds, fixed
 * model seeds, and batch subsets selected by the start model's own
 * per-example losses.
 *
 * Cases:
 *   1. operands: the journal's loss_pre/loss_post are the actual
 *      acceptance operands (validation losses of start and
 *      candidate), and the notes spell out the comparison.
 *   2. false acceptance: a candidate that WORSENS validation loss
 *      beyond eps_tol must roll back. The pre-fix rule accepted it
 *      (its training-loss baseline left slack). Rollback is checked
 *      by full memcmp over every parameter family.
 *   3. false rejection: a candidate that IMPROVES validation loss
 *      within eps_tol must be accepted. The pre-fix rule rolled it
 *      back (its training-loss baseline was stricter than the
 *      validation baseline).
 *   4. nonfinite candidate metric (NaN learning rate in the
 *      external policy): must abort at S9, never accept, live model
 *      bit-identical. The pre-fix rule rolled back instead.
 *   5. nonfinite start metric (NaN-poisoned parameter): must abort,
 *      and learn() must add no change of its own.
 *   6. NaN eps_tol: the comparison can never succeed; the improving
 *      candidate of case 3 rolls back and the live model is
 *      bit-identical.
 *
 * learn() holds no persistent optimizer or RNG state across calls
 * (the optimizer is constructed per transaction from the policy;
 * no RNG is taken), so the six parameter families compared by
 * memcmp are the transaction's complete persistent state. */
#include "genesis/gen_genesis.h"
#include "genesis/gen_journal.h"
#include "genesis/gen_tasks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                   \
    do {                                                   \
        checks++;                                          \
        if (!(cond)) {                                     \
            failures++;                                    \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);    \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
        }                                                  \
    } while (0)

static void tmp_path(char *out, size_t cap, const char *name) {
    const char *tmp = getenv("MJ_TEST_TMP");
    if (!tmp) tmp = ".";
    snprintf(out, cap, "%s/%s", tmp, name);
}

static gen_model *fresh_model(uint64_t seed) {
    gen_model *m = gen_model_create();
    gen_rng rng;
    gen_rng_seed(&rng, seed);
    gen_model_init(m, &rng);
    return m;
}

/* Mean loss over a batch through the public forward: the same
 * objective learn() evaluates (gen_forward wraps the trace forward
 * whose cross-entropy batch_loss_only averages). */
static float batch_loss(const gen_model *m, const gen_config *cfg,
                        const gen_example *b, size_t n) {
    gen_forward_result r;
    float total = 0.0f;
    for (size_t i = 0; i < n; i++) {
        gen_forward(m, cfg, &b[i], &r, NULL, NULL, NULL);
        total += r.loss;
    }
    return n ? total / (float)n : 0.0f;
}

/* Full persistent-state snapshot: every parameter family. */
typedef struct snapshot {
    float *p[GEN_FAM_COUNT];
} snapshot;

static void snap_take(snapshot *s, const gen_model *m) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        size_t n = gen_model_family_count(f);
        s->p[f] = (float *)malloc(n * sizeof(float));
        memcpy(s->p[f], gen_model_params_const(m, f),
               n * sizeof(float));
    }
}

static int snap_equal(const snapshot *s, const gen_model *m) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        size_t n = gen_model_family_count(f);
        if (memcmp(s->p[f], gen_model_params_const(m, f),
                   n * sizeof(float)) != 0)
            return 0;
    }
    return 1;
}

static void snap_free(snapshot *s) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(s->p[f]);
}

/* Copy the n_sub pool examples with the highest (hardest=1) or
 * lowest (hardest=0) start-model losses into out. Deterministic:
 * sort by (loss, index). */
static void select_subset(const gen_model *m, const gen_config *cfg,
                          const gen_dataset *pool, int hardest,
                          gen_example *out, size_t n_sub) {
    size_t np = pool->n;
    int *idx = (int *)malloc(np * sizeof(int));
    float *loss = (float *)malloc(np * sizeof(float));
    gen_forward_result r;
    for (size_t i = 0; i < np; i++) {
        idx[i] = (int)i;
        gen_forward(m, cfg, &pool->ex[i], &r, NULL, NULL, NULL);
        loss[i] = r.loss;
    }
    for (size_t i = 0; i < np; i++)
        for (size_t j = i + 1; j < np; j++) {
            float a = loss[idx[i]], b = loss[idx[j]];
            int swap = hardest ? (b > a || (b == a && idx[j] < idx[i]))
                               : (b < a || (b == a && idx[j] < idx[i]));
            if (swap) {
                int t = idx[i];
                idx[i] = idx[j];
                idx[j] = t;
            }
        }
    for (size_t k = 0; k < n_sub; k++) out[k] = pool->ex[idx[k]];
    free(idx);
    free(loss);
}

/* Extract one pipe-delimited field (0-based) of the journal line
 * whose txn field matches. Returns 0 on success. */
static int journal_field(const char *path, const char *txn, int field,
                         char *out, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char line[8192];
    int rc = -1;
    while (fgets(line, sizeof line, f)) {
        /* fields: 0 GJN1, 1 seq, 2 prev, 3 txn, ... */
        char *copy = (char *)malloc(strlen(line) + 1);
        strcpy(copy, line);
        char *fields[24];
        int nf = 0;
        char *p = copy;
        fields[nf++] = p;
        while (*p && nf < 24) {
            if (*p == '|') {
                *p = '\0';
                fields[nf++] = p + 1;
            }
            p++;
        }
        if (nf > field && strcmp(fields[3], txn) == 0) {
            snprintf(out, cap, "%s", fields[field]);
            rc = 0;
            free(copy);
            break;
        }
        free(copy);
    }
    fclose(f);
    return rc;
}

static void make_policy(gen_policy *pol, float lr, float eps_tol) {
    memset(pol, 0, sizeof(*pol));
    pol->freeze_config = GEN_CFG_F2;
    pol->external = 1;
    pol->policy_id = "test-learn-auth";
    pol->eps_tol = eps_tol;
    pol->grad_norm_bound = 0.0f;
    for (int f = 0; f < GEN_FAM_COUNT; f++) pol->lr[f] = lr;
}

/* Case 1: the journal records the actual acceptance operands. */
static void test_operands(void) {
    printf("== F-01 operands: journal shows the comparison ==\n");
    char path[1024];
    tmp_path(path, sizeof path, "genesis-auth-operands.gjn");
    remove(path);
    gen_journal *j = gen_journal_open(path);
    CHECK(j != NULL, "journal opens");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, va;
    gen_dataset_generate(&tr, GEN_TASK_T1, GEN_SPLIT_TRAIN, 32, 12,
                         1001);
    gen_dataset_generate(&va, GEN_TASK_T1, GEN_SPLIT_VAL, 32, 12,
                         2001);
    float val_start = batch_loss(m, &cfg, va.ex, 32);
    float train_start = batch_loss(m, &cfg, tr.ex, 32);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f); /* accept: machinery case */
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j, "op-1",
                    &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ACCEPTED, "transaction accepts");
    float val_cand = batch_loss(m, &cfg, va.ex, 32); /* live == cand */
    char fbuf[128];
    CHECK(journal_field(path, "op-1", 12, fbuf, sizeof fbuf) == 0,
          "journal loss_pre field present");
    float j_pre = strtof(fbuf, NULL);
    CHECK(fabsf(j_pre - val_start) < 1e-3f,
          "journal loss_pre is L_val(start) (%.6f vs %.6f)", j_pre,
          val_start);
    CHECK(fabsf(j_pre - val_start) < fabsf(j_pre - train_start),
          "journal loss_pre is not the training loss (train %.6f)",
          train_start);
    CHECK(journal_field(path, "op-1", 13, fbuf, sizeof fbuf) == 0,
          "journal loss_post field present");
    float j_post = strtof(fbuf, NULL);
    CHECK(fabsf(j_post - val_cand) < 1e-3f,
          "journal loss_post is L_val(candidate) (%.6f vs %.6f)",
          j_post, val_cand);
    char notes[8192];
    CHECK(journal_field(path, "op-1", 17, notes, sizeof notes) == 0,
          "journal notes present");
    CHECK(strstr(notes, "accept_rule=L_val(cand)<=L_val(start)"
                        "+eps_tol") != NULL,
          "notes state the acceptance rule");
    CHECK(strstr(notes, "loss_val_start=") != NULL
              && strstr(notes, "loss_val_cand=") != NULL
              && strstr(notes, "eps_tol=") != NULL,
          "notes carry the operands and eps_tol");
    CHECK(journal_field(path, "op-1", 16, fbuf, sizeof fbuf) == 0
              && strcmp(fbuf, "accepted") == 0,
          "journal outcome is the verdict (accepted)");
    gen_journal_close(j);
    CHECK(gen_journal_verify_file(path) == 0, "journal verifies");
    gen_dataset_free(&tr);
    gen_dataset_free(&va);
    gen_model_free(m);
}

/* Case 2: false acceptance. T2, train on the 16 hardest pool
 * examples (start train loss 4.8836 vs validation 4.8420 measured
 * on the reference build): the lr=1.5 candidate's validation loss
 * is 4.8590, worse than L_val(start) at eps_tol = 0, so the
 * contracted rule rolls back; the pre-fix rule accepted it against
 * its 4.8836 training baseline. */
static void test_false_acceptance(void) {
    printf("== F-01 false acceptance must roll back ==\n");
    char path[1024];
    tmp_path(path, sizeof path, "genesis-auth-fa.gjn");
    remove(path);
    gen_journal *j = gen_journal_open(path);
    CHECK(j != NULL, "journal opens");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset pool, va;
    gen_dataset_generate(&pool, GEN_TASK_T2, GEN_SPLIT_TRAIN, 64, 12,
                         1002);
    gen_dataset_generate(&va, GEN_TASK_T2, GEN_SPLIT_VAL, 32, 12,
                         2002);
    gen_example sub[16];
    select_subset(m, &cfg, &pool, 1, sub, 16);
    float train_start = batch_loss(m, &cfg, sub, 16);
    float val_start = batch_loss(m, &cfg, va.ex, 32);
    CHECK(fabsf(train_start - 4.8836f) < 0.01f
              && fabsf(val_start - 4.8420f) < 0.01f,
          "construction pinned (train %.4f, val %.4f)", train_start,
          val_start);
    CHECK(train_start > val_start,
          "construction: training baseline above validation baseline");
    snapshot snap;
    snap_take(&snap, m);
    gen_policy pol;
    make_policy(&pol, 1.5f, 0.0f);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, sub, 16, va.ex, 32, j, "fa-1",
                    &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ROLLED_BACK,
          "candidate worsening validation loss rolls back "
          "(pre-fix rule accepted it)");
    CHECK(snap_equal(&snap, m),
          "rollback restores every parameter family bit-exactly");
    char fbuf[128];
    CHECK(journal_field(path, "fa-1", 16, fbuf, sizeof fbuf) == 0
              && strcmp(fbuf, "rolled-back") == 0,
          "journal outcome is rolled-back");
    gen_journal_close(j);
    CHECK(gen_journal_verify_file(path) == 0, "journal verifies");
    snap_free(&snap);
    gen_dataset_free(&pool);
    gen_dataset_free(&va);
    gen_model_free(m);
}

/* Case 3: false rejection. T1, train on the 16 easiest pool
 * examples (start train loss 4.8329 vs validation 4.8483 measured
 * on the reference build): the lr=0.2 candidate's validation loss
 * is 4.8393, an improvement at eps_tol = 0, so the contracted rule
 * accepts; the pre-fix rule rolled it back against its 4.8329
 * training baseline. */
static void test_false_rejection(void) {
    printf("== F-01 false rejection must accept ==\n");
    char path[1024];
    tmp_path(path, sizeof path, "genesis-auth-fr.gjn");
    remove(path);
    gen_journal *j = gen_journal_open(path);
    CHECK(j != NULL, "journal opens");
    gen_model *m = fresh_model(43);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset pool, va;
    gen_dataset_generate(&pool, GEN_TASK_T1, GEN_SPLIT_TRAIN, 64, 12,
                         1001);
    gen_dataset_generate(&va, GEN_TASK_T1, GEN_SPLIT_VAL, 32, 12,
                         2001);
    gen_example sub[16];
    select_subset(m, &cfg, &pool, 0, sub, 16);
    float train_start = batch_loss(m, &cfg, sub, 16);
    float val_start = batch_loss(m, &cfg, va.ex, 32);
    CHECK(fabsf(train_start - 4.8329f) < 0.01f
              && fabsf(val_start - 4.8483f) < 0.01f,
          "construction pinned (train %.4f, val %.4f)", train_start,
          val_start);
    CHECK(train_start < val_start,
          "construction: training baseline below validation baseline");
    gen_policy pol;
    make_policy(&pol, 0.2f, 0.0f);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, sub, 16, va.ex, 32, j, "fr-1",
                    &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ACCEPTED,
          "candidate improving validation loss is accepted "
          "(pre-fix rule rejected it)");
    float val_after = batch_loss(m, &cfg, va.ex, 32);
    CHECK(val_after < val_start - 0.002f,
          "accepted candidate really improved validation loss "
          "(%.4f -> %.4f)",
          val_start, val_after);
    char fbuf[128];
    CHECK(journal_field(path, "fr-1", 16, fbuf, sizeof fbuf) == 0
              && strcmp(fbuf, "accepted") == 0,
          "journal outcome is accepted");
    gen_journal_close(j);
    CHECK(gen_journal_verify_file(path) == 0, "journal verifies");
    gen_dataset_free(&pool);
    gen_dataset_free(&va);
    gen_model_free(m);
}

/* Cases 4-6 share the T1 batches of case 1. */
static void run_t1(gen_model *m, gen_dataset *tr, gen_dataset *va) {
    gen_dataset_generate(tr, GEN_TASK_T1, GEN_SPLIT_TRAIN, 32, 12,
                         1001);
    gen_dataset_generate(va, GEN_TASK_T1, GEN_SPLIT_VAL, 32, 12,
                         2001);
    (void)m;
}

/* Case 4: NaN learning rate -> NaN candidate metric -> abort at
 * S9 (POST_EVALUATED), never accept, live bit-identical. */
static void test_nonfinite_candidate(void) {
    printf("== F-01 nonfinite candidate metric aborts ==\n");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, va;
    run_t1(m, &tr, &va);
    snapshot snap;
    snap_take(&snap, m);
    gen_policy pol;
    make_policy(&pol, NAN, 0.0f);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, NULL,
                    "nf-1", &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ABORTED
              && res.abort_state == GEN_LS_POST_EVALUATED,
          "nonfinite acceptance metric aborts at S9 "
          "(pre-fix rule rolled back)");
    CHECK(snap_equal(&snap, m), "live model bit-identical");
    snap_free(&snap);
    gen_dataset_free(&tr);
    gen_dataset_free(&va);
    gen_model_free(m);
}

/* Case 5: NaN-poisoned start parameter -> nonfinite start metric
 * -> abort; learn() adds no change beyond the test's own poison. */
static void test_nonfinite_start(void) {
    printf("== F-01 nonfinite start metric aborts ==\n");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, va;
    run_t1(m, &tr, &va);
    gen_model_params(m, GEN_FAM_THETA_L)[0] = NAN;
    snapshot snap;
    snap_take(&snap, m);
    gen_policy pol;
    make_policy(&pol, 0.5f, 0.0f);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, NULL,
                    "nf-2", &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ABORTED,
          "nonfinite start metric aborts (never accepts)");
    CHECK(snap_equal(&snap, m),
          "learn() added no change to the poisoned state");
    snap_free(&snap);
    gen_dataset_free(&tr);
    gen_dataset_free(&va);
    gen_model_free(m);
}

/* Case 6: NaN eps_tol -> comparison cannot succeed -> the
 * improving candidate rolls back, live bit-identical. */
static void test_nan_eps_tol(void) {
    printf("== F-01 NaN eps_tol never accepts ==\n");
    gen_model *m = fresh_model(43);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset pool, va;
    gen_dataset_generate(&pool, GEN_TASK_T1, GEN_SPLIT_TRAIN, 64, 12,
                         1001);
    gen_dataset_generate(&va, GEN_TASK_T1, GEN_SPLIT_VAL, 32, 12,
                         2001);
    gen_example sub[16];
    select_subset(m, &cfg, &pool, 0, sub, 16);
    snapshot snap;
    snap_take(&snap, m);
    gen_policy pol;
    make_policy(&pol, 0.2f, NAN);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, sub, 16, va.ex, 32, NULL, "nf-3",
                    &res) == 0,
          "learn runs");
    CHECK(res.final_state == GEN_LS_ROLLED_BACK,
          "NaN eps_tol rolls back even an improving candidate");
    CHECK(snap_equal(&snap, m), "live model bit-identical");
    snap_free(&snap);
    gen_dataset_free(&pool);
    gen_dataset_free(&va);
    gen_model_free(m);
}

int main(void) {
    test_operands();
    test_false_acceptance();
    test_false_rejection();
    test_nonfinite_candidate();
    test_nonfinite_start();
    test_nan_eps_tol();
    printf("test_genesis_learn_auth: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
