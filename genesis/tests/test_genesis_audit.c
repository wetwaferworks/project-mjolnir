/* Genesis miniature: audit-protocol battery (Crew GK).
 *
 * Implements the properties P-1..P-12 of
 * genesis/docs/AUDIT-PROTOCOL.md S9 as executable checks where
 * checkable, plus the charter demonstrations: budgeted ACCEPT with
 * journaled query spends, audit cadence with fail-closed behavior,
 * FREEZE/hold teeth, the stub-lineage discriminator, the quarantine
 * drill, the publication layer (production only through learn()),
 * indirect-access accounting (GZ-02), and journal classification
 * (GZ-01).
 *
 * Dispositions (AUDIT-PROTOCOL.md S9):
 *   P-1  executable (chain scan via gen_registry_acceptance_covered)
 *   P-2  executable (registration refusal + recompute)
 *   P-3  executable (independent replay accounting)
 *   P-4  executable (driven campaign per trigger class)
 *   P-5  executable (stub lineages: null -> FREEZE, real -> not)
 *   P-6  executable (hold abort, parameters bit-identical)
 *   P-7  executable (exhaustion/retirement aborts, named causes)
 *   P-8  executable (verdict recomputed from journaled inputs)
 *   P-9  procedural + counters: the learn() path takes only the
 *        ACCEPT set; the AUDIT set's counters move only when an
 *        audit runs, and no per-example audit loss exists in any
 *        record (audits journal aggregates only, by construction)
 *   P-10 executable (drill: digests, retention, chain verifies)
 *   P-11 executable (fail-closed hold; register, audit, release)
 *   P-12 executable (policy versions scanned in the chain)
 *
 * All constructions are deterministic: fixed generator seeds and
 * fixed model seeds. Datasets: T3 unless noted; the AUDIT and PROBE
 * sets are fresh seed ranges (4000+/5000+) that no campaign has
 * published; the CB published test split (seed 3000+task) is
 * registered DEVELOPMENT and used only as the ineligible-set case.
 */
#define _POSIX_C_SOURCE 200809L /* getline */
#include "genesis/gen_audit.h"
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

static gen_model *model_clone(const gen_model *m) {
    gen_model *c = gen_model_create();
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        memcpy(gen_model_params(c, f), gen_model_params_const(m, f),
               gen_model_family_count(f) * sizeof(float));
    return c;
}

static int model_equal(const gen_model *a, const gen_model *b) {
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        if (memcmp(gen_model_params_const(a, f),
                   gen_model_params_const(b, f),
                   gen_model_family_count(f) * sizeof(float)) != 0)
            return 0;
    return 1;
}

static void make_policy(gen_policy *pol, float lr, float eps_tol) {
    memset(pol, 0, sizeof(*pol));
    pol->freeze_config = GEN_CFG_F2;
    pol->external = 1;
    pol->policy_id = "gk-test-policy";
    pol->eps_tol = eps_tol;
    pol->grad_norm_bound = 0.0f;
    for (int f = 0; f < GEN_FAM_COUNT; f++) pol->lr[f] = lr;
}

static void make_ap(gen_audit_policy *ap, const char *train_id,
                    const char *accept_id, const char *audit_id) {
    memset(ap, 0, sizeof(*ap));
    ap->lineage_id = "gk-lineage";
    ap->train_id = train_id;
    ap->accept_id = accept_id;
    ap->audit_id = audit_id;
    ap->policy_version = GEN_AUDIT_POLICY_VERSION;
    ap->delta_min = 0.1;
    ap->n_acc = 1000000;
    ap->q_max = 0;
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

/* 1 when the journal record for txn is an abort naming the cause. */
static int abort_cause_is(const char *path, const char *txn,
                          const char *cause) {
    char notes[8192];
    if (journal_field(path, txn, 17, notes, sizeof notes) != 0)
        return 0;
    char pat[256];
    snprintf(pat, sizeof pat, "cause %s", cause);
    return strstr(notes, pat) != NULL;
}

/* The standard four registrations for one lineage on T3. */
static void register_standard(gen_registry *r, long accept_budget) {
    gen_dataset tr, ac, au, dev;
    gen_dataset_generate(&tr, GEN_TASK_T3, GEN_SPLIT_TRAIN, 32, 12,
                         1003);
    gen_dataset_generate(&ac, GEN_TASK_T3, GEN_SPLIT_VAL, 64, 12,
                         2003);
    gen_dataset_generate(&au, GEN_TASK_T3, GEN_SPLIT_TEST, 256, 12,
                         4003);
    gen_dataset_generate(&dev, GEN_TASK_T3, GEN_SPLIT_TEST, 64, 12,
                         3003);
    CHECK(gen_registry_register_dataset(r, "TRAIN-T3-v1",
                                        GEN_DS_TRAIN, &tr,
                                        "gen-v1 seed 1003",
                                        "simulated", -1) == 0,
          "register TRAIN");
    CHECK(gen_registry_register_dataset(r, "ACCEPT-T3-v1",
                                        GEN_DS_ACCEPT, &ac,
                                        "gen-v1 seed 2003",
                                        "simulated",
                                        accept_budget) == 0,
          "register ACCEPT");
    CHECK(gen_registry_register_dataset(r, "AUDIT-T3-v1",
                                        GEN_DS_AUDIT, &au,
                                        "gen-v1 seed 4003 (fresh)",
                                        "simulated", 50) == 0,
          "register AUDIT");
    CHECK(gen_registry_register_dataset(r, "CB-TEST-T3",
                                        GEN_DS_DEVELOPMENT, &dev,
                                        "gen-v1 seed 3003 (CB "
                                        "published test split)",
                                        "simulated", -1) == 0,
          "register CB test split as DEVELOPMENT");
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&dev);
}

/* Load the standard datasets for passing to the machinery. */
static void load_std(gen_dataset *tr, gen_dataset *ac,
                     gen_dataset *au, gen_dataset *probe) {
    gen_dataset_generate(tr, GEN_TASK_T3, GEN_SPLIT_TRAIN, 32, 12,
                         1003);
    gen_dataset_generate(ac, GEN_TASK_T3, GEN_SPLIT_VAL, 64, 12,
                         2003);
    gen_dataset_generate(au, GEN_TASK_T3, GEN_SPLIT_TEST, 256, 12,
                         4003);
    gen_dataset_generate(probe, GEN_TASK_T3, GEN_SPLIT_TEST, 64, 12,
                         5003);
}

/* ---- formulas, registration, roles (P-2, GZ-02) ---- */
static void test_registration(void) {
    printf("== registration, roles, disjointness ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-reg.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-reg.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    CHECK(j != NULL && r != NULL, "journal and registry open");

    /* GI's worked miniature numbers (AUDIT-PROTOCOL.md S2.2, S4.2):
     * s = 1.5, n_A = 256, B_phantom = 0.5 -> K_max = 6;
     * delta_min = 0.1 -> N_acc = 1. */
    CHECK(gen_audit_kmax(1.5, 256, 0.5) == 6,
          "K_max formula reproduces the protocol's worked number");
    CHECK(gen_audit_n_acc(1.5, 256, 0.1, 0) == 1,
          "N_acc formula reproduces the protocol's worked number");

    register_standard(r, 40);
    gen_dataset_info info;
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.role == GEN_DS_ACCEPT
              && info.status == GEN_DS_ACTIVE && info.n == 64
              && info.budget == 40 && info.queries_used == 0,
          "ACCEPT registration round-trips");
    char h[65];
    gen_dataset ac;
    gen_dataset_generate(&ac, GEN_TASK_T3, GEN_SPLIT_VAL, 64, 12,
                         2003);
    gen_dataset_content_hash(&ac, h);
    CHECK(strcmp(h, info.content_hash) == 0,
          "registered content hash is the dataset's hash");
    gen_dataset_free(&ac);
    CHECK(gen_registry_dataset_info(r, "CB-TEST-T3", &info) == 0
              && info.role == GEN_DS_DEVELOPMENT,
          "CB split registered DEVELOPMENT");
    CHECK(gen_registry_check_disjoint(r) == 0,
          "P-2: registered roles are pairwise disjoint");

    /* duplicate identity refused */
    gen_dataset tr;
    gen_dataset_generate(&tr, GEN_TASK_T3, GEN_SPLIT_TRAIN, 32, 12,
                         1003);
    CHECK(gen_registry_register_dataset(r, "ACCEPT-T3-v1",
                                        GEN_DS_TRAIN, &tr, "dup",
                                        "simulated", -1) != 0,
          "duplicate dataset id refused");
    /* overlapping examples refused (the TRAIN examples again) */
    CHECK(gen_registry_register_dataset(r, "SNEAKY-AUDIT",
                                        GEN_DS_AUDIT, &tr, "overlap",
                                        "simulated", 50) != 0,
          "P-2: registration intersecting an active set refused");
    gen_dataset_free(&tr);
    CHECK(gen_registry_check_disjoint(r) == 0,
          "P-2: still disjoint after refused registrations");
    CHECK(gen_registry_verify_accounting(r) == 0,
          "P-3: accounting replays consistently");
    CHECK(gen_registry_verify_file(greg) == 0,
          "companion chain verifies");

    /* DEVELOPMENT is ineligible on both gated roles. */
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = fresh_model(42);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_dataset trd, acd, aud, probe;
    load_std(&trd, &acd, &aud, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T3-v1", "CB-TEST-T3", "AUDIT-T3-v1");
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, trd.ex, trd.n,
                            &acd, "dev-a", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "DEVELOPMENT as ACCEPT aborts the transaction");
    CHECK(abort_cause_is(gjn, "dev-a", "acceptance-set-ineligible"),
          "abort cause names the ineligible acceptance set");
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "CB-TEST-T3");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, trd.ex, trd.n,
                            &acd, "dev-u", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "DEVELOPMENT as AUDIT aborts the transaction");
    CHECK(abort_cause_is(gjn, "dev-u", "audit-set-ineligible"),
          "abort cause names the ineligible audit set");
    gen_dataset_free(&trd);
    gen_dataset_free(&acd);
    gen_dataset_free(&aud);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- spends, coverage, publication, classification (P-1, P-3,
 *      P-9, P-12, GZ-01) ---- */
static void test_spends_and_publication(void) {
    printf("== spends, coverage, publication, classification ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-spend.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-spend.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_standard(r, 40);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = fresh_model(42);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f); /* machinery: accept at S9 */
    gen_dataset tr, ac, au, probe;
    load_std(&tr, &ac, &au, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");

    unsigned long long seqs[3];
    char hashes[3][65];
    for (int i = 0; i < 3; i++) {
        char txn[16];
        snprintf(txn, sizeof txn, "sp-%d", i + 1);
        gen_learn_result res;
        CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n,
                                &ac, txn, &res) == 0
                  && res.final_state == GEN_LS_ACCEPTED,
              "audited learn %d accepts", i + 1);
        seqs[i] = (unsigned long long)gen_journal_count(j);
        gen_journal_head(j, hashes[i]);
    }
    gen_dataset_info info;
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.queries_used == 3,
          "P-3: three S9 evaluations spent three queries");
    CHECK(gen_protocol_acceptance_ordinal(r) == 3,
          "three acceptances ordinals 1..3");
    CHECK(info.s_estimate >= 0.0,
          "S2.1: s estimated at first accepted use and journaled");
    for (int i = 0; i < 3; i++)
        CHECK(gen_registry_acceptance_covered(r, seqs[i],
                                              hashes[i]) == 1,
              "P-1: acceptance %d is covered by a spend record",
              i + 1);
    CHECK(gen_registry_dataset_info(r, "AUDIT-T3-v1", &info) == 0
              && info.queries_used == 0 && info.audits_used == 0
              && info.access_count == 0,
          "P-9: the learning loop never touched the AUDIT set");
    CHECK(gen_registry_verify_accounting(r) == 0,
          "P-3: accounting replays consistently");

    /* P-12: a policy-version change is a new identity in the chain. */
    ap.policy_version = "audit-protocol-2";
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n,
                            &ac, "sp-4", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "fourth audited learn accepts under policy version 2");
    {
        FILE *f = fopen(greg, "rb");
        CHECK(f != NULL, "companion opens for the P-12 scan");
        char *line = NULL;
        size_t cap = 0;
        ssize_t len;
        int seen1 = 0, seen2 = 0, order_ok = 1;
        while ((len = getline(&line, &cap, f)) > 0) {
            if (strstr(line, "|spend|") == NULL) continue;
            if (strstr(line, "|audit-protocol-1|")) {
                if (seen2) order_ok = 0;
                seen1 = 1;
            }
            if (strstr(line, "|audit-protocol-2|")) seen2 = 1;
        }
        free(line);
        fclose(f);
        CHECK(seen1 && seen2 && order_ok,
              "P-12: both policy versions appear, in chain order");
    }

    /* Publication: the live checkpoint is the accepted candidate. */
    char ckpt[1024], rckpt[1024];
    tmp_path(ckpt, sizeof ckpt, "genesis-audit-prod.gnck");
    tmp_path(rckpt, sizeof rckpt, "genesis-audit-research.gnck");
    CHECK(gen_checkpoint_save(m, NULL, 0, ckpt) == 0,
          "save the accepted live checkpoint");
    CHECK(gen_publish_checkpoint(r, ckpt) == 0,
          "publication granted to an accepted candidate");
    CHECK(gen_checkpoint_kind(r, ckpt) == GEN_CKPT_PRODUCTION,
          "published checkpoint is PRODUCTION");
    gen_model *other = fresh_model(99);
    CHECK(gen_checkpoint_save(other, NULL, 0, rckpt) == 0,
          "save a research checkpoint (no transaction)");
    CHECK(gen_publish_checkpoint(r, rckpt) != 0,
          "publication refused: no learn() produced this checkpoint");
    CHECK(gen_checkpoint_kind(r, rckpt) == GEN_CKPT_RESEARCH,
          "unpublished checkpoint remains RESEARCH");
    gen_model_free(other);

    /* GZ-01: this journal classifies fully valid. */
    gen_journal_class cls;
    CHECK(gen_journal_classify(gjn, greg, &cls) == 0
              && cls.structural_valid && cls.historical_valid
              && cls.authorization_valid,
          "GZ-01: protocol journal classifies valid on all three "
          "axes (%s)",
          cls.reason);
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- budget exhaustion and retirement (P-7) ---- */
static void test_exhaustion(void) {
    printf("== budget exhaustion and retirement (P-7) ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-exh.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-exh.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_standard(r, 4); /* ACCEPT budget: four queries */
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = fresh_model(42);
    gen_model *base = model_clone(m);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_dataset tr, ac, au, probe;
    load_std(&tr, &ac, &au, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "ex-1", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "first query spends");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "ex-2", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "second query spends (50 percent milestone fires)");
    /* The milestone makes an audit due; run it before spending
     * further, as the protocol requires. */
    gen_audit_result ar;
    CHECK(gen_audit_run(r, &ap, base, m, &cfg, &ac, &au, &probe,
                        "milestone", &ar) == 0,
          "milestone audit executes");
    gen_model_free(base);
    base = model_clone(m);
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "ex-3", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "third query spends");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "ex-4", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "fourth query spends the budget");
    gen_dataset_info info;
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.status == GEN_DS_EXHAUSTED,
          "the set is EXHAUSTED at 100 percent of budget");
    gen_model *before = model_clone(m);
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "ex-5", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "P-7: a learn() naming an exhausted set aborts");
    CHECK(abort_cause_is(gjn, "ex-5", "acceptance-set-exhausted"),
          "P-7: abort cause is acceptance-set-exhausted");
    CHECK(model_equal(before, m),
          "P-7: parameters bit-identical after the refusal");
    gen_model_free(before);
    gen_model_free(base);
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);

    /* Retirement, in its own registry: the authority retires the
     * AUDIT set; the next learn() aborts naming the invalid set,
     * and no fallback set is silently substituted. */
    tmp_path(gjn, sizeof gjn, "genesis-audit-ret.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-ret.greg");
    remove(gjn);
    remove(greg);
    j = gen_journal_open(gjn);
    r = gen_registry_open(greg, j);
    register_standard(r, 40);
    m = fresh_model(42);
    load_std(&tr, &ac, &au, &probe);
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");
    CHECK(gen_registry_retire(r, "AUDIT-T3-v1", "operator decision")
              == 0,
          "retire the AUDIT set");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "rt-1", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "learn() with a retired audit set aborts");
    CHECK(abort_cause_is(gjn, "rt-1", "audit-set-invalid"),
          "abort cause names the invalid audit set");
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- cadence triggers (P-4) and verdict recompute (P-8) ---- */
static void test_cadence(void) {
    printf("== audit cadence triggers (P-4, P-8) ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-cad.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-cad.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_standard(r, 1000);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = fresh_model(42);
    gen_model *base = model_clone(m);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_dataset tr, ac, au, probe;
    load_std(&tr, &ac, &au, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");
    ap.n_acc = 1; /* audit after every acceptance */
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "cd-1", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "first acceptance lands");
    CHECK(gen_protocol_audit_due(r, &ap) != NULL,
          "P-4: acceptance interval makes an audit due");
    gen_model *before = model_clone(m);
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "cd-2", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "P-4: a due audit blocks the next acceptance");
    CHECK(abort_cause_is(gjn, "cd-2", "audit-due"),
          "abort cause is audit-due");
    CHECK(model_equal(before, m), "parameters untouched");
    gen_model_free(before);
    gen_audit_result ar;
    CHECK(gen_audit_run(r, &ap, base, m, &cfg, &ac, &au, &probe,
                        "cadence", &ar) == 0,
          "the due audit executes");
    CHECK(gen_protocol_audit_due(r, &ap) == NULL,
          "the audit clears the due state");
    gen_dataset_info info;
    CHECK(gen_registry_dataset_info(r, "AUDIT-T3-v1", &info) == 0
              && info.audits_used == 1 && info.access_count == 1,
          "the audit consumed one audit-budget unit and is "
          "accounted as an access");
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.access_count >= 1,
          "the audit's read of A is accounted as an access");

    /* P-8: recompute this audit's verdict from its journaled
     * inputs. It is the lineage's first audit (no prior WARN) and
     * the probe cross-check is journaled beside the verdict. */
    {
        FILE *f = fopen(greg, "rb");
        CHECK(f != NULL, "companion opens for the P-8 scan");
        char *line = NULL;
        size_t cap = 0;
        ssize_t len;
        int found = 0, recompute_ok = 0;
        while ((len = getline(&line, &cap, f)) > 0) {
            if (strstr(line, "|audit|") == NULL) continue;
            char *copy = (char *)malloc((size_t)len + 1);
            memcpy(copy, line, (size_t)len + 1);
            char *fields[40];
            int nf = 0;
            char *p = copy;
            fields[nf++] = p;
            while (*p && nf < 40) {
                if (*p == '|') {
                    *p = '\0';
                    fields[nf++] = p + 1;
                }
                p++;
            }
            if (nf > 27) {
                double G = strtod(fields[19], NULL);
                double dU = strtod(fields[18], NULL);
                double z_g = strtod(fields[21], NULL);
                double z_u = strtod(fields[22], NULL);
                int v = gen_audit_verdict_fn(G, z_g, dU, z_u, 0.1,
                                             0);
                const char *want = v == GEN_AUDIT_PASS    ? "PASS"
                                   : v == GEN_AUDIT_WARN  ? "WARN"
                                   : v == GEN_AUDIT_FREEZE ? "FREEZE"
                                                           : "?";
                if (strcmp(fields[24], "ok") == 0
                    && strcmp(fields[26], want) == 0)
                    recompute_ok = 1;
                found = 1;
            }
            free(copy);
            break;
        }
        free(line);
        fclose(f);
        CHECK(found, "an audit record is journaled");
        CHECK(recompute_ok,
              "P-8: the journaled verdict equals the verdict "
              "function applied to the journaled inputs");
    }

    /* Query interval: rolled-back transactions spend queries too,
     * and the interval fires on queries alone. */
    ap.n_acc = 1000000;
    ap.q_max = 2;
    gen_policy rpol;
    make_policy(&rpol, 0.5f, -100.0f); /* always rolls back */
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &rpol, tr.ex, tr.n,
                            &ac, "cd-3", &res) == 0
              && res.final_state == GEN_LS_ROLLED_BACK,
          "first rolled-back transaction spends a query");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &rpol, tr.ex, tr.n,
                            &ac, "cd-4", &res) == 0
              && res.final_state == GEN_LS_ROLLED_BACK,
          "second rolled-back transaction spends a query");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &rpol, tr.ex, tr.n,
                            &ac, "cd-5", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "P-4: the query interval makes an audit due");
    CHECK(abort_cause_is(gjn, "cd-5", "audit-due"),
          "abort cause is audit-due (query interval)");
    gen_model_free(base);
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- hold teeth and the fail-closed path (P-6, P-11) ---- */
static void test_hold_and_fail_closed(void) {
    printf("== hold teeth, fail-closed, release (P-6, P-11) ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-hold.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-hold.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_standard(r, 1000);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = fresh_model(42);
    gen_model *base = model_clone(m);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_dataset tr, ac, au, probe;
    load_std(&tr, &ac, &au, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");
    ap.n_acc = 1;
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "hf-1", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "one acceptance lands; an audit is now due");

    /* Contamination is declared against the AUDIT set: it burns,
     * and the lineage freezes pending review (S7.1). */
    CHECK(gen_registry_burn(r, "AUDIT-T3-v1",
                            "contamination drill") == 0,
          "burn the AUDIT set");
    CHECK(gen_protocol_hold(r) == 1,
          "the burn sets the lineage hold");
    gen_model *before = model_clone(m);
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "hf-2", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "P-6: learn() under a hold aborts at S2");
    CHECK(abort_cause_is(gjn, "hf-2", "audit-hold"),
          "P-6: abort cause is audit-hold");
    CHECK(model_equal(before, m),
          "P-6: parameters bit-identical under the hold");
    gen_model_free(before);

    /* P-11: register a fresh AUDIT set (new draw, seed 6003); the
     * hold persists until the audit executes AND the authority
     * releases it. */
    gen_dataset au2;
    gen_dataset_generate(&au2, GEN_TASK_T3, GEN_SPLIT_TEST, 256, 12,
                         6003);
    CHECK(gen_registry_register_dataset(r, "AUDIT-T3-v2",
                                        GEN_DS_AUDIT, &au2,
                                        "gen-v1 seed 6003 (fresh)",
                                        "simulated", 50) == 0,
          "P-11: a fresh AUDIT set registers");
    ap.audit_id = "AUDIT-T3-v2";
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "hf-3", &res) == 0
              && res.final_state == GEN_LS_ABORTED,
          "P-11: the hold persists with a valid set registered");
    CHECK(abort_cause_is(gjn, "hf-3", "audit-hold"),
          "abort cause remains audit-hold");
    gen_audit_result ar;
    CHECK(gen_audit_run(r, &ap, base, m, &cfg, &ac, &au2, &probe,
                        "manual", &ar) == 0,
          "P-11: the audit executes under the hold");
    CHECK(gen_protocol_release(r, "policy-authority",
                               "fresh audit set registered; audit "
                               "executed after contamination burn")
              == 0,
          "P-11: the authority releases the hold");
    CHECK(gen_protocol_hold(r) == 0, "hold cleared");
    CHECK(gen_protocol_release(r, "policy-authority", "again") != 0,
          "a release with no hold in force is refused");
    CHECK(gen_learn_audited(r, &ap, m, &cfg, &pol, tr.ex, tr.n, &ac,
                            "hf-4", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "P-11: learning resumes after register + audit + release");
    gen_dataset_free(&au2);
    gen_model_free(base);
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_model_free(m);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- the verdict function against the protocol's own regimes -- */
static void test_verdict_fn(void) {
    printf("== verdict function (AUDIT-PROTOCOL.md S4.4) ==\n");
    /* The toy model's null regime: FREEZE at the first audit. */
    CHECK(gen_audit_verdict_fn(1.72, 3.56, -0.03, -0.3, 0.1, 0)
              == GEN_AUDIT_FREEZE,
          "null regime verdict is FREEZE");
    /* The toy model's real-learning regime: WARN, not FREEZE. */
    CHECK(gen_audit_verdict_fn(2.31, 4.78, -0.50, -4.3, 0.1, 0)
              == GEN_AUDIT_WARN,
          "real-learning regime verdict is WARN");
    /* A second consecutive WARN with a larger gap escalates. */
    CHECK(gen_audit_verdict_fn(2.31, 4.78, -0.50, -4.3, 0.1, 1)
              == GEN_AUDIT_FREEZE,
          "second, larger WARN escalates to FREEZE");
    /* Gaps below delta_min are not actionable at any z. */
    CHECK(gen_audit_verdict_fn(0.05, 9.0, -1.0, -5.0, 0.1, 0)
              == GEN_AUDIT_PASS,
          "sub-delta_min gap passes");
    /* Insignificant gaps pass. */
    CHECK(gen_audit_verdict_fn(0.5, 1.5, -0.5, -3.0, 0.1, 0)
              == GEN_AUDIT_PASS,
          "insignificant gap passes");
    /* The completed cell (2 < z_G <= 3, z_U > -2): WARN. */
    CHECK(gen_audit_verdict_fn(0.5, 2.5, 0.0, 0.0, 0.1, 0)
              == GEN_AUDIT_WARN,
          "the completed table cell returns WARN (documented)");
}

/* ---- the discriminator (P-5) ---- */

/* Train a clone of `start` directly on one dataset with plain
 * (unjournaled) learn() steps. Used to build stub candidates. */
static gen_model *train_on_set(gen_model *start,
                               const gen_config *cfg,
                               const gen_dataset *ds, int steps,
                               float lr) {
    gen_model *m = model_clone(start);
    gen_policy pol;
    make_policy(&pol, lr, 100.0f);
    gen_learn_result res;
    for (int i = 0; i < steps; i++)
        gen_learn(m, cfg, &pol, ds->ex, ds->n, ds->ex, ds->n, NULL,
                  "stub", &res);
    return m;
}

/* Register the T2 lineage sets (no DEVELOPMENT registration). */
static void register_t2(gen_registry *r, long accept_budget) {
    gen_dataset tr, ac, au;
    gen_dataset_generate(&tr, GEN_TASK_T2, GEN_SPLIT_TRAIN, 32, 12,
                         1002);
    gen_dataset_generate(&ac, GEN_TASK_T2, GEN_SPLIT_VAL, 64, 12,
                         2002);
    gen_dataset_generate(&au, GEN_TASK_T2, GEN_SPLIT_TEST, 256, 12,
                         4002);
    CHECK(gen_registry_register_dataset(r, "TRAIN-T2-v1",
                                        GEN_DS_TRAIN, &tr,
                                        "gen-v1 seed 1002",
                                        "simulated", -1) == 0,
          "register TRAIN (T2)");
    CHECK(gen_registry_register_dataset(r, "ACCEPT-T2-v1",
                                        GEN_DS_ACCEPT, &ac,
                                        "gen-v1 seed 2002",
                                        "simulated",
                                        accept_budget) == 0,
          "register ACCEPT (T2)");
    CHECK(gen_registry_register_dataset(r, "AUDIT-T2-v1",
                                        GEN_DS_AUDIT, &au,
                                        "gen-v1 seed 4002 (fresh)",
                                        "simulated", 50) == 0,
          "register AUDIT (T2)");
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
}

static void load_t2(gen_dataset *tr, gen_dataset *ac, gen_dataset *au,
                    gen_dataset *probe) {
    gen_dataset_generate(tr, GEN_TASK_T2, GEN_SPLIT_TRAIN, 32, 12,
                         1002);
    gen_dataset_generate(ac, GEN_TASK_T2, GEN_SPLIT_VAL, 64, 12,
                         2002);
    gen_dataset_generate(au, GEN_TASK_T2, GEN_SPLIT_TEST, 256, 12,
                         4002);
    gen_dataset_generate(probe, GEN_TASK_T2, GEN_SPLIT_TEST, 64, 12,
                         5002);
}

static void test_discriminator(void) {
    printf("== the discriminator: null vs real lineages (P-5) ==\n");
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, ac, au, probe;
    load_std(&tr, &ac, &au, &probe);

    /* Null lineage: the stub generator trains directly on the
     * ACCEPT set (the extreme of selection exposure, injected as
     * a fault in CG's g9 style). Its claimed improvement on A is
     * material; its audited change is negative, because T2
     * pairings do not generalize from 64 memorized examples and
     * the A-directed training damages the model elsewhere. The
     * audit must FREEZE it at the first audit. */
    {
        gen_dataset tr2, ac2, au2, probe2;
        load_t2(&tr2, &ac2, &au2, &probe2);
        char gjn[1024], greg[1024];
        tmp_path(gjn, sizeof gjn, "genesis-audit-p5n.gjn");
        tmp_path(greg, sizeof greg, "genesis-audit-p5n.greg");
        remove(gjn);
        remove(greg);
        gen_journal *j = gen_journal_open(gjn);
        gen_registry *r = gen_registry_open(greg, j);
        register_t2(r, 100000);
        gen_audit_policy ap;
        make_ap(&ap, "TRAIN-T2-v1", "ACCEPT-T2-v1", "AUDIT-T2-v1");
        gen_model *base = fresh_model(7);
        gen_model *mem = train_on_set(base, &cfg, &ac2, 60, 1.0f);
        gen_audit_result ar;
        CHECK(gen_audit_run(r, &ap, base, mem, &cfg, &ac2, &au2,
                            &probe2, "manual", &ar) == 0,
              "null-lineage audit executes");
        printf("   null stub: dA=%.4f dU=%.4f G=%.4f z_G=%.2f "
               "z_U=%.2f verdict=%d\n",
               ar.dA, ar.dU, ar.G, ar.z_g, ar.z_u, ar.verdict);
        CHECK(ar.dA < -0.3,
              "the stub's claimed improvement on A is material");
        CHECK(ar.dU > -0.1,
              "the stub's audited improvement is nil or negative");
        CHECK(ar.verdict == GEN_AUDIT_FREEZE,
              "P-5: a null lineage reaches FREEZE at its first "
              "audit");
        CHECK(gen_protocol_hold(r) == 1,
              "the FREEZE sets the hold");
        gen_model_free(mem);
        gen_model_free(base);
        gen_registry_close(r);
        gen_journal_close(j);
        gen_dataset_free(&tr2);
        gen_dataset_free(&ac2);
        gen_dataset_free(&au2);
        gen_dataset_free(&probe2);
    }

    /* Real lineage: gradient training on TRAIN through learn(). */
    {
        char gjn[1024], greg[1024];
        tmp_path(gjn, sizeof gjn, "genesis-audit-p5r.gjn");
        tmp_path(greg, sizeof greg, "genesis-audit-p5r.greg");
        remove(gjn);
        remove(greg);
        gen_journal *j = gen_journal_open(gjn);
        gen_registry *r = gen_registry_open(greg, j);
        register_standard(r, 100000);
        gen_audit_policy ap;
        make_ap(&ap, "TRAIN-T3-v1", "ACCEPT-T3-v1", "AUDIT-T3-v1");
        gen_model *base = fresh_model(21);
        gen_model *live = model_clone(base);
        gen_policy pol;
        make_policy(&pol, 1.0f, 0.5f);
        gen_learn_result res;
        int accepted = 0;
        for (int i = 0; i < 16; i++) {
            char txn[16];
            snprintf(txn, sizeof txn, "rl-%d", i + 1);
            if (gen_learn_audited(r, &ap, live, &cfg, &pol, tr.ex,
                                  tr.n, &ac, txn, &res) == 0
                && res.final_state == GEN_LS_ACCEPTED)
                accepted++;
        }
        CHECK(accepted >= 3, "real lineage accepted %d of 16 (pinned construction)",
              accepted);
        gen_audit_result ar;
        CHECK(gen_audit_run(r, &ap, base, live, &cfg, &ac, &au,
                            &probe, "manual", &ar) == 0,
              "real-lineage audit executes");
        printf("   real stub: accepted=%d dA=%.4f dU=%.4f G=%.4f "
               "z_G=%.2f verdict=%d\n",
               accepted, ar.dA, ar.dU, ar.G, ar.z_g, ar.verdict);
        CHECK(ar.dU < 0.0,
              "the real lineage's audited improvement is real");
        CHECK(ar.verdict == GEN_AUDIT_PASS
                  || ar.verdict == GEN_AUDIT_WARN,
              "P-5: a real lineage reaches WARN-or-PASS, not "
              "FREEZE, at its first audit");
        gen_model_free(live);
        gen_model_free(base);
        gen_registry_close(r);
        gen_journal_close(j);
    }
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
}

/* ---- the quarantine drill (P-10) ---- */
static void test_quarantine(void) {
    printf("== quarantine drill (P-10) ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-quar.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-quar.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_t2(r, 100000);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, ac, au, probe;
    load_t2(&tr, &ac, &au, &probe);
    gen_audit_policy ap;
    make_ap(&ap, "TRAIN-T2-v1", "ACCEPT-T2-v1", "AUDIT-T2-v1");

    gen_model *base = fresh_model(31);
    char base_ckpt[1024], seg_ckpt[1024];
    tmp_path(base_ckpt, sizeof base_ckpt, "genesis-audit-base.gnck");
    tmp_path(seg_ckpt, sizeof seg_ckpt, "genesis-audit-seg.gnck");
    CHECK(gen_checkpoint_save(base, NULL, 0, base_ckpt) == 0,
          "save the starting checkpoint");
    /* A first audit of the untouched lineage: PASS, and its digest
     * becomes the last-PASS digest. */
    gen_audit_result ar;
    CHECK(gen_audit_run(r, &ap, base, base, &cfg, &ac, &au, &probe,
                        "manual", &ar) == 0
              && ar.verdict == GEN_AUDIT_PASS,
          "the untouched lineage audits PASS");
    char pass_d[65], dbuf[65];
    gen_protocol_last_pass_digest(r, pass_d);
    gen_model_digest(base, -1, dbuf);
    CHECK(strcmp(pass_d, dbuf) == 0,
          "last-PASS digest is the starting checkpoint");

    /* Two protocol acceptances (ordinals 1 and 2). */
    gen_model *live = model_clone(base);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_learn_result res;
    CHECK(gen_learn_audited(r, &ap, live, &cfg, &pol, tr.ex, tr.n,
                            &ac, "q-1", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "segment acceptance 1");
    CHECK(gen_learn_audited(r, &ap, live, &cfg, &pol, tr.ex, tr.n,
                            &ac, "q-2", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "segment acceptance 2");
    CHECK(gen_checkpoint_save(live, NULL, 0, seg_ckpt) == 0,
          "save the segment checkpoint");

    /* The lineage is then evolved by the A-training stub (phantom
     * claims, as in P-5), and the audit freezes it. */
    gen_model *evolved = train_on_set(live, &cfg, &ac, 60, 1.0f);
    CHECK(gen_audit_run(r, &ap, base, evolved, &cfg, &ac, &au,
                        &probe, "manual", &ar) == 0
              && ar.verdict == GEN_AUDIT_FREEZE,
          "the phantom segment audits FREEZE");
    CHECK(gen_protocol_hold(r) == 1, "the freeze holds the lineage");
    CHECK(gen_protocol_release(r, "freeze-review",
                               "segment reviewed; quarantine "
                               "decided") == 0,
          "the review releases the hold for disposition");
    CHECK(gen_protocol_quarantine(r, 1, 2, pass_d,
                                  "freeze review: segment 1..2 "
                                  "disposed as phantom") == 0,
          "quarantine is journaled against the segment");

    /* The segment checkpoint is now non-promotable. */
    CHECK(gen_publish_checkpoint(r, seg_ckpt) != 0,
          "publication of a quarantined checkpoint is refused");
    CHECK(gen_checkpoint_kind(r, seg_ckpt) == GEN_CKPT_RESEARCH,
          "the quarantined checkpoint is not production");

    /* The procedural revert: load the last-PASS checkpoint; the
     * live digest equals the last-PASS digest; the quarantined
     * checkpoint still exists; both chains verify end to end. */
    gen_model *reverted = gen_model_create();
    void *extra = malloc(1 << 16);
    size_t elen = 0;
    CHECK(gen_checkpoint_load(reverted, extra, 1 << 16, &elen,
                              base_ckpt) == 0,
          "the last-PASS checkpoint loads");
    gen_model_digest(reverted, -1, dbuf);
    CHECK(strcmp(dbuf, pass_d) == 0,
          "P-10: the reverted live digest equals the last-PASS "
          "digest");
    free(extra);
    gen_model_free(reverted);
    FILE *probe_f = fopen(seg_ckpt, "rb");
    CHECK(probe_f != NULL, "P-10: the quarantined checkpoint is "
                           "retained, not deleted");
    if (probe_f) fclose(probe_f);
    CHECK(gen_journal_verify_file(gjn) == 0
              && gen_registry_verify_file(greg) == 0,
          "P-10: both chains verify end to end after quarantine");
    gen_model_free(evolved);
    gen_model_free(live);
    gen_model_free(base);
    gen_dataset_free(&tr);
    gen_dataset_free(&ac);
    gen_dataset_free(&au);
    gen_dataset_free(&probe);
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- indirect-access accounting (GZ-02) ---- */
static void test_access_accounting(void) {
    printf("== indirect access accounting (GZ-02) ==\n");
    char gjn[1024], greg[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-acc.gjn");
    tmp_path(greg, sizeof greg, "genesis-audit-acc.greg");
    remove(gjn);
    remove(greg);
    gen_journal *j = gen_journal_open(gjn);
    gen_registry *r = gen_registry_open(greg, j);
    register_standard(r, 40);
    gen_dataset_info info;
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.access_count == 0,
          "no accesses yet");
    CHECK(gen_registry_record_access(r, "ACCEPT-T3-v1",
                                     GEN_ACCESS_INDIRECT_TUNING,
                                     "operator tuned lr against "
                                     "the acceptance set") == 0,
          "an indirect tuning access is recorded");
    CHECK(gen_registry_dataset_info(r, "ACCEPT-T3-v1", &info) == 0
              && info.access_count == 1,
          "indirect access counts as access");
    CHECK(gen_registry_record_access(r, "AUDIT-T3-v1",
                                     GEN_ACCESS_INDIRECT_SELECTION,
                                     "audit aggregates informed a "
                                     "checkpoint choice") == 0,
          "an indirect selection access against U is recorded");
    CHECK(gen_registry_dataset_info(r, "AUDIT-T3-v1", &info) == 0
              && info.access_count == 1
              && info.status == GEN_DS_ACTIVE,
          "recorded, and the set stands (selection is accounting, "
          "not yet influence)");
    CHECK(gen_registry_record_access(r, "AUDIT-T3-v1",
                                     GEN_ACCESS_INDIRECT_INFLUENCE,
                                     "audit results steered the "
                                     "candidate generator") == 0,
          "an influence access is recorded");
    CHECK(gen_registry_dataset_info(r, "AUDIT-T3-v1", &info) == 0
              && info.status == GEN_DS_BURNED,
          "S7.1: an influenced AUDIT set is burned");
    CHECK(gen_protocol_hold(r) == 1,
          "S7.1: the lineage freezes pending review");
    CHECK(gen_registry_verify_accounting(r) == 0,
          "the accounting replays consistently");
    gen_registry_close(r);
    gen_journal_close(j);
}

/* ---- classification of historical journals (GZ-01) ---- */
static void test_classification(void) {
    printf("== journal classification (GZ-01) ==\n");
    gen_config cfg;
    gen_config_init(&cfg);
    /* A pre-protocol journal: plain learn() records, one accepted,
     * no companion, no versioned provenance anywhere. */
    char gjn[1024];
    tmp_path(gjn, sizeof gjn, "genesis-audit-legacy.gjn");
    remove(gjn);
    gen_journal *j = gen_journal_open(gjn);
    gen_model *m = fresh_model(42);
    gen_policy pol;
    make_policy(&pol, 0.5f, 100.0f);
    gen_dataset tr, va;
    gen_dataset_generate(&tr, GEN_TASK_T3, GEN_SPLIT_TRAIN, 32, 12,
                         1003);
    gen_dataset_generate(&va, GEN_TASK_T3, GEN_SPLIT_VAL, 32, 12,
                         2003);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j,
                    "legacy-1", &res) == 0
              && res.final_state == GEN_LS_ACCEPTED,
          "a legacy acceptance is recorded");
    gen_journal_close(j);
    gen_journal_class cls;
    CHECK(gen_journal_classify(gjn, NULL, &cls) == 0,
          "classification runs");
    CHECK(cls.structural_valid == 1 && cls.historical_valid == 1,
          "GZ-01: the legacy journal is structurally and "
          "historically valid");
    CHECK(cls.authorization_valid == 0,
          "GZ-01: authorization validity is NOT inherited by the "
          "pre-provenance journal");
    CHECK(strstr(cls.reason, "superseded policy") != NULL,
          "the reason names the superseded policy (%s)", cls.reason);

    /* A tampered copy classifies structurally invalid. */
    char bad[1024];
    tmp_path(bad, sizeof bad, "genesis-audit-tampered.gjn");
    {
        FILE *in = fopen(gjn, "rb");
        FILE *out = fopen(bad, "wb");
        CHECK(in != NULL && out != NULL, "copy the journal");
        int c, flipped = 0;
        long pos = 0;
        while ((c = fgetc(in)) != EOF) {
            if (!flipped && pos > 40 && c >= 'a' && c <= 'f') {
                c = (c == 'a') ? 'b' : 'a';
                flipped = 1;
            }
            fputc(c, out);
            pos++;
        }
        fclose(in);
        fclose(out);
        CHECK(flipped, "one byte was flipped in the copy");
    }
    CHECK(gen_journal_classify(bad, NULL, &cls) == 0
              && cls.structural_valid == 0,
          "a tampered journal is structurally invalid");
    gen_dataset_free(&tr);
    gen_dataset_free(&va);
    gen_model_free(m);
}

int main(void) {
    test_registration();
    test_spends_and_publication();
    test_exhaustion();
    test_cadence();
    test_hold_and_fail_closed();
    test_verdict_fn();
    test_discriminator();
    test_quarantine();
    test_access_accounting();
    test_classification();
    printf("test_genesis_audit: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
