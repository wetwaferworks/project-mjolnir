/* Genesis miniature: core battery.
 * Counts and shapes (V-01), the gradient probe battery g1-g9 with the
 * exhaustive thetaW check (charter S5; G-01/G-02/G-04), workspace
 * contribution and intervention tests (V-03, V-04), ponder journaling
 * and interruption (V-05), inference independence (V-07), replay
 * determinism (V-08), the learn() state machine (G-04, G-05), and the
 * GJN1 journal chain (V-09). Training-regime evidence lives in
 * test_genesis_train.c. */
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

static float rel_err(float analytic, float fd) {
    float denom = fabsf(fd) > 1.0f ? fabsf(fd) : 1.0f;
    return fabsf(analytic - fd) / denom;
}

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

static void test_counts_and_mapping(void) {
    printf("== counts and shapes (V-01) ==\n");
    CHECK(gen_model_family_count(GEN_FAM_THETA_L) == 22016,
          "thetaL count");
    CHECK(gen_model_family_count(GEN_FAM_THETA_R) == 22016,
          "thetaR count");
    CHECK(gen_model_family_count(GEN_FAM_THETA_C) == 397312,
          "thetaC count");
    CHECK(gen_model_family_count(GEN_FAM_THETA_W) == 1536,
          "thetaW count");
    CHECK(gen_model_family_count(GEN_FAM_THETA_A) == 131136,
          "thetaA count");
    CHECK(gen_model_family_count(GEN_FAM_THETA_MCORE) == 21696,
          "thetaM_core count");
    CHECK(gen_model_total_count() == 595712, "total 595712");
    CHECK(gen_e_count() == 597760, "Variant E 597760");
    gen_model *m = gen_model_create();
    CHECK(m != NULL, "model creation verifies its own layout");
    gen_model_free(m);
    /* the mapping rule against the inventory's worked examples */
    static const int expect[6][8] = {
        {0, 0, 0, 1, 1, 2, 2, 3},          /* L_phys 4 */
        {0, 1, 2, 3, 4, 5, 6, 7},          /* 8 */
        {0, 2, 3, 5, 6, 8, 9, 11},         /* 12 */
        {1, 3, 5, 7, 9, 11, 13, 15},       /* 16 */
        {2, 5, 8, 11, 14, 17, 20, 23},     /* 24: floor((b+1)*3)-1 */
        {3, 7, 11, 15, 19, 23, 27, 31}     /* 32 */
    };
    static const int lphys[6] = {4, 8, 12, 16, 24, 32};
    for (int i = 0; i < 6; i++)
        for (int b = 0; b < 8; b++)
            CHECK(gen_logical_block_layer(lphys[i], b) == expect[i][b],
                  "mapping L_phys=%d b=%d", lphys[i], b);
}

static void test_gradient_probes(void) {
    printf("== gradient probes g1-g9 (charter S5) ==\n");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset ds;
    gen_dataset_generate(&ds, GEN_TASK_T2, GEN_SPLIT_TRAIN, 4, 12,
                         1002);
    float *grads[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        grads[f] = (float *)calloc(gen_model_family_count(f),
                                   sizeof(float));
    gen_batch_grad(m, &cfg, ds.ex, 4, grads);

    /* epsilon curve on the g4 probe, recorded before fixing eps */
    {
        float an = grads[GEN_FAM_THETA_C][0];
        float e2 = rel_err(an, gen_fd_param(m, &cfg, ds.ex, 4,
                                            GEN_FAM_THETA_C, 0, 1e-2f));
        float e3 = rel_err(an, gen_fd_param(m, &cfg, ds.ex, 4,
                                            GEN_FAM_THETA_C, 0, 1e-3f));
        float e4 = rel_err(an, gen_fd_param(m, &cfg, ds.ex, 4,
                                            GEN_FAM_THETA_C, 0, 1e-4f));
        printf("eps curve (g4): 1e-2 -> %.2e, 1e-3 -> %.2e, "
               "1e-4 -> %.2e\n", e2, e3, e4);
    }

    struct probe { const char *id; int fam; size_t idx; } probes[] = {
        { "g1 P1 W_M2[0][0]", GEN_FAM_THETA_MCORE, 13376 },
        { "g2 P2 W_A[0][0]", GEN_FAM_THETA_A, 0 },
        { "g3 P4a muL blk2 cell7", GEN_FAM_THETA_W, 2 * 192 + 64 + 7 },
        { "g4 P4b/P5a A_L[0][0][0]", GEN_FAM_THETA_C, 0 },
        { "g4 P5a G_R[3][0][0]", GEN_FAM_THETA_C,
          3 * 49664 + 24832 },
        { "g6 P6 P_WL[0][0][0]", GEN_FAM_THETA_C, 33280 },
        { "g7 P5b/P8 W1 L blk0", GEN_FAM_THETA_L, 5120 },
        { "g7 P8 W1 R blk7", GEN_FAM_THETA_R, 5120 + 7 * 2112 },
        { "g8 P8 mu0 blk0 cell5", GEN_FAM_THETA_W, 5 },
    };
    for (size_t i = 0; i < sizeof probes / sizeof probes[0]; i++) {
        float fd = gen_fd_param(m, &cfg, ds.ex, 4, probes[i].fam,
                                probes[i].idx, 1e-3f);
        float an = grads[probes[i].fam][probes[i].idx];
        float re = rel_err(an, fd);
        printf("  %-24s analytic % .6f fd % .6f rel %.2e\n",
               probes[i].id, an, fd, re);
        CHECK(re < 1e-3f, "probe %s within tolerance", probes[i].id);
    }

    /* g5 (P7, the carry path): the cycle-0 writer's gradient is
     * FD-verified at carry depths 0, 1, and 2 (cycles = 1, 2, 3).
     * Parameters are shared across cycles (A-09), so a per-cycle
     * isolation of one application's gradient is not defined; depth
     * variation is the strongest form the architecture permits. */
    for (int cyc = 1; cyc <= 3; cyc++) {
        gen_config cc = cfg;
        cc.cycles = cyc;
        float *g2[GEN_FAM_COUNT];
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            g2[f] = (f == GEN_FAM_THETA_C)
                        ? grads[f]
                        : (float *)calloc(gen_model_family_count(f),
                                          sizeof(float));
        gen_batch_grad(m, &cc, ds.ex, 4, g2);
        float fd = gen_fd_param(m, &cc, ds.ex, 4, GEN_FAM_THETA_C, 0,
                                1e-3f);
        float re = rel_err(grads[GEN_FAM_THETA_C][0], fd);
        printf("  g5 P7 carry depth %d: analytic % .6f fd % .6f "
               "rel %.2e\n", cyc - 1, grads[GEN_FAM_THETA_C][0], fd,
               re);
        CHECK(re < 1e-3f, "g5 at cycles=%d", cyc);
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            if (f != GEN_FAM_THETA_C) free(g2[f]);
    }
    /* restore the 3-cycle gradients for g9 */
    gen_batch_grad(m, &cfg, ds.ex, 4, grads);

    /* exhaustive thetaW: all 1,536 merge logits */
    {
        float maxre = 0.0f;
        size_t argmax = 0;
        for (size_t k = 0; k < GEN_COUNT_THETA_W; k++) {
            float fd = gen_fd_param(m, &cfg, ds.ex, 4,
                                    GEN_FAM_THETA_W, k, 1e-3f);
            float re = rel_err(grads[GEN_FAM_THETA_W][k], fd);
            if (re > maxre) { maxre = re; argmax = k; }
        }
        printf("  thetaW exhaustive: max rel err %.2e at index %zu\n",
               maxre, argmax);
        CHECK(maxre < 1e-3f, "thetaW exhaustive within tolerance");
    }

    /* g9: frozen is not detached. Under F1, the workspace-path
     * gradient into thetaL is nonzero and FD-matching, while the
     * optimizer holds no state for thetaM_core and its candidate is
     * bit-identical to the start. */
    {
        double nrm = 0.0;
        for (size_t k = 0; k < GEN_COUNT_THETA_L; k++)
            nrm += (double)grads[GEN_FAM_THETA_L][k]
                   * grads[GEN_FAM_THETA_L][k];
        printf("  g9: ||grad thetaL|| under F1 forward = %.4e\n",
               sqrt(nrm));
        CHECK(nrm > 0.0, "g9 workspace-path gradient is nonzero");
        float fd = gen_fd_param(m, &cfg, ds.ex, 4, GEN_FAM_THETA_L,
                                5120, 1e-3f);
        CHECK(rel_err(grads[GEN_FAM_THETA_L][5120], fd) < 1e-3f,
              "g9 thetaL gradient FD-matching under F1");
        gen_policy pol;
        memset(&pol, 0, sizeof pol);
        pol.freeze_config = GEN_CFG_F1;
        pol.external = 1;
        pol.policy_id = "test-g9";
        for (int f = 0; f < GEN_FAM_COUNT; f++) pol.lr[f] = 0.5f;
        CHECK(gen_policy_derive(&pol, &cfg) == 0, "F1 derives");
        CHECK(pol.trainable[GEN_FAM_THETA_MCORE] == 0,
              "F1 freezes thetaM_core");
        CHECK(pol.trainable[GEN_FAM_THETA_A] == 1,
              "A-21 adopted: thetaA trainable in F1");
        gen_opt opt;
        gen_opt_init(&opt, pol.trainable, pol.lr);
        CHECK(opt.has_state[GEN_FAM_THETA_MCORE] == 0,
              "g9 no optimizer state for frozen thetaM_core");
        gen_model *cand = gen_model_create();
        gen_opt_candidate(m, &opt, grads, cand);
        char d0[65], d1[65];
        gen_model_digest(m, GEN_FAM_THETA_MCORE, d0);
        gen_model_digest(cand, GEN_FAM_THETA_MCORE, d1);
        CHECK(strcmp(d0, d1) == 0,
              "g9 frozen candidate bit-identical");
        gen_model_digest(m, GEN_FAM_THETA_A, d0);
        gen_model_digest(cand, GEN_FAM_THETA_A, d1);
        CHECK(strcmp(d0, d1) != 0,
              "A-21 adopted: thetaA candidate moves in F1");
        /* the B' switch: adapter frozen too */
        gen_config cfgb = cfg;
        cfgb.adapter_trainable_in_f1 = 0;
        gen_policy polb = pol;
        CHECK(gen_policy_derive(&polb, &cfgb) == 0, "B' derives");
        CHECK(polb.trainable[GEN_FAM_THETA_A] == 0,
              "B' switch freezes thetaA");
        gen_opt optb;
        gen_opt_init(&optb, polb.trainable, polb.lr);
        gen_opt_candidate(m, &optb, grads, cand);
        gen_model_digest(m, GEN_FAM_THETA_A, d0);
        gen_model_digest(cand, GEN_FAM_THETA_A, d1);
        CHECK(strcmp(d0, d1) == 0,
              "B' thetaA candidate bit-identical");
        gen_model_free(cand);
    }
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
    gen_dataset_free(&ds);
    gen_model_free(m);
}

static double l2_diff(const float *a, const float *b, size_t n) {
    double s = 0.0;
    for (size_t i = 0; i < n; i++) {
        double d = (double)a[i] - b[i];
        s += d * d;
    }
    return sqrt(s);
}

static void test_workspace_paths(void) {
    printf("== workspace contribution and intervention (V-03, "
           "V-04) ==\n");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset ds;
    gen_dataset_generate(&ds, GEN_TASK_T2, GEN_SPLIT_TRAIN, 1, 12,
                         1002);
    const gen_example *ex = &ds.ex[0];
    float *W3a = (float *)calloc(GEN_WSIZE, sizeof(float));
    float *W3b = (float *)calloc(GEN_WSIZE, sizeof(float));
    gen_forward_result ra, rb;
    gen_forward(m, &cfg, ex, &ra, NULL, NULL, W3a);
    /* V-03: zero each side's writers in a copy; W3 and y must move */
    for (int side = 0; side < 2; side++) {
        gen_model *copy = fresh_model(42);
        float *tc = gen_model_params(copy, GEN_FAM_THETA_C);
        for (int b = 0; b < GEN_NB; b++) {
            float *blk = tc + (size_t)b * 49664;
            float *A = (side == 0) ? blk : blk + 16640;
            memset(A, 0, (size_t)GEN_D * GEN_DS * sizeof(float));
        }
        gen_forward(copy, &cfg, ex, &rb, NULL, NULL, W3b);
        double dw = l2_diff(W3a, W3b, GEN_WSIZE);
        double dy = l2_diff(ra.logits, rb.logits, GEN_V);
        printf("  V-03 zero A_%c: |dW3| = %.4f, |dy| = %.4f\n",
               side == 0 ? 'L' : 'R', dw, dy);
        CHECK(dw > 0.0 && dy > 0.0,
              "V-03 side %d contributes", side);
        gen_model_free(copy);
    }
    /* V-04: swap the committed W2 with another example's; downstream
     * must move. Under F4 the same intervention changes nothing. */
    gen_dataset ds2;
    gen_dataset_generate(&ds2, GEN_TASK_T2, GEN_SPLIT_TRAIN, 1, 12,
                         5555);
    float *W2other = (float *)calloc(GEN_WSIZE, sizeof(float));
    gen_forward_result ro;
    gen_forward(m, &cfg, &ds2.ex[0], &ro, NULL, W2other, NULL);
    gen_forward_result rs;
    gen_forward_swapped(m, &cfg, ex, 2, W2other, &rs);
    double dy = l2_diff(ra.logits, rs.logits, GEN_V);
    printf("  V-04 W2 swap: |dy| = %.4f\n", dy);
    CHECK(dy > 0.0, "V-04 swap changes the output");
    CHECK(strcmp(ra.w_digest[3], rs.w_digest[3]) != 0,
          "V-04 swap changes W3");
    gen_config cf4 = cfg;
    cf4.comm_disabled = 1;
    gen_forward_result rf0, rf1;
    gen_forward(m, &cf4, ex, &rf0, NULL, NULL, NULL);
    gen_forward_swapped(m, &cf4, ex, 2, W2other, &rf1);
    CHECK(memcmp(rf0.logits, rf1.logits, sizeof rf0.logits) == 0,
          "V-04 under F4 the intervention changes nothing");
    free(W3a); free(W3b); free(W2other);
    gen_dataset_free(&ds2);
    gen_dataset_free(&ds);
    gen_model_free(m);
}

static void test_ponder_journal(void) {
    printf("== ponder journaling and interruption (V-05, V-09) "
           "==\n");
    char path[1024];
    tmp_path(path, sizeof path, "genesis-ponder.gjn");
    remove(path);
    gen_journal *j = gen_journal_open(path);
    CHECK(j != NULL, "journal opens");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset ds;
    gen_dataset_generate(&ds, GEN_TASK_T1, GEN_SPLIT_TRAIN, 1, 12,
                         1001);
    gen_forward_result r;
    CHECK(gen_ponder(m, &cfg, &ds.ex[0], j, "ponder-1", &r) == 0,
          "ponder completes");
    CHECK(gen_journal_count(j) == 1, "one ponder record");
    /* aborted ponder: explicit status, no fabricated W3 */
    gen_config ca = cfg;
    ca.abort_after_cycle = 1;
    CHECK(gen_ponder(m, &ca, &ds.ex[0], j, "ponder-2", &r) == 1,
          "ponder aborts at the hook");
    CHECK(gen_journal_count(j) == 2, "abort is journaled");
    gen_journal_close(j);
    CHECK(gen_journal_verify_file(path) == 0, "chain verifies");
    /* inspect the records: the completed one carries W0..W3
     * digests; the aborted one says so and fabricates nothing */
    FILE *f = fopen(path, "rb");
    char line[8192];
    int lines = 0, saw_full = 0, saw_abort = 0;
    while (fgets(line, sizeof line, f)) {
        lines++;
        if (strstr(line, "|ponder|") && strstr(line, "W3="))
            saw_full = 1;
        if (strstr(line, "|aborted|")
            && strstr(line, "no later workspace fabricated"))
            saw_abort = 1;
    }
    fclose(f);
    CHECK(lines == 2 && saw_full, "completed record has W0..W3");
    CHECK(saw_abort, "aborted record is explicit");
    /* tamper: one flipped byte breaks the chain */
    tmp_path(path, sizeof path, "genesis-ponder.gjn");
    f = fopen(path, "rb");
    char content[16384];
    size_t len = fread(content, 1, sizeof content, f);
    fclose(f);
    content[len / 2] ^= 1;
    char path2[1024];
    tmp_path(path2, sizeof path2, "genesis-tampered.gjn");
    f = fopen(path2, "wb");
    fwrite(content, 1, len, f);
    fclose(f);
    CHECK(gen_journal_verify_file(path2) != 0,
          "tampered chain refuses");
    gen_dataset_free(&ds);
    gen_model_free(m);
}

static void test_inference_and_replay(void) {
    printf("== inference independence (V-07), replay (V-08) ==\n");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset ds, ds2;
    gen_dataset_generate(&ds, GEN_TASK_T1, GEN_SPLIT_TRAIN, 1, 12,
                         1001);
    gen_dataset_generate(&ds2, GEN_TASK_T2, GEN_SPLIT_TRAIN, 1, 12,
                         1002);
    float l0[GEN_V], l1[GEN_V];
    gen_infer(m, ds.ex[0].x, ds.ex[0].T, l0);
    gen_forward_result r;
    gen_forward(m, &cfg, &ds2.ex[0], &r, NULL, NULL, NULL);
    gen_infer(m, ds.ex[0].x, ds.ex[0].T, l1);
    CHECK(memcmp(l0, l1, sizeof l0) == 0,
          "V-07 inference identical after a ponder on other input");
    /* V-08: three repetitions, bit-identical digests; and the same
     * after a checkpoint save/restore round trip */
    char dig[3][65];
    for (int i = 0; i < 3; i++) {
        gen_forward(m, &cfg, &ds2.ex[0], &r, NULL, NULL, NULL);
        memcpy(dig[i], r.w_digest[3], 65);
    }
    CHECK(strcmp(dig[0], dig[1]) == 0 && strcmp(dig[1], dig[2]) == 0,
          "V-08 W3 digest bit-identical across repetitions");
    char ck[1024];
    tmp_path(ck, sizeof ck, "genesis-replay.gnck");
    CHECK(gen_checkpoint_save(m, NULL, 0, ck) == 0, "ckpt save");
    gen_model *m2 = gen_model_create();
    CHECK(gen_checkpoint_load(m2, NULL, 0, NULL, ck) == 0,
          "ckpt load");
    gen_forward(m2, &cfg, &ds2.ex[0], &r, NULL, NULL, NULL);
    CHECK(strcmp(dig[0], r.w_digest[3]) == 0,
          "V-08 digest reproduces after restore");
    gen_model_free(m2);
    gen_dataset_free(&ds);
    gen_dataset_free(&ds2);
    gen_model_free(m);
}

static void test_learn_machine(void) {
    printf("== learn() state machine (G-04, G-05) ==\n");
    char path[1024];
    tmp_path(path, sizeof path, "genesis-learn.gjn");
    remove(path);
    gen_journal *j = gen_journal_open(path);
    CHECK(j != NULL, "learn journal opens");
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset tr, va;
    gen_dataset_generate(&tr, GEN_TASK_T1, GEN_SPLIT_TRAIN, 32, 12,
                         1001);
    gen_dataset_generate(&va, GEN_TASK_T1, GEN_SPLIT_VAL, 32, 12,
                         2001);
    gen_policy pol;
    memset(&pol, 0, sizeof pol);
    pol.freeze_config = GEN_CFG_F2;
    pol.external = 1;
    pol.policy_id = "test-learn";
    pol.eps_tol = 100.0f; /* accept: the test is the machinery */
    pol.grad_norm_bound = 0.0f;
    for (int f = 0; f < GEN_FAM_COUNT; f++) pol.lr[f] = 0.5f;
    char before[65], after[65];
    gen_model_digest(m, -1, before);
    gen_learn_result res;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j, "learn-1",
                    &res) == 0, "learn runs");
    CHECK(res.final_state == GEN_LS_ACCEPTED, "transaction accepts");
    gen_model_digest(m, -1, after);
    CHECK(strcmp(before, after) != 0, "accepted update lands");
    CHECK(res.grad_validated == 1, "S7 gradient validation passed");
    /* rollback: an impossible tolerance discards the candidate and
     * the live model is bit-identical */
    gen_model_digest(m, -1, before);
    pol.eps_tol = -100.0f;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j, "learn-2",
                    &res) == 0, "learn runs (rollback case)");
    CHECK(res.final_state == GEN_LS_ROLLED_BACK, "transaction rolls "
          "back");
    gen_model_digest(m, -1, after);
    CHECK(strcmp(before, after) == 0,
          "rolled-back live model bit-identical");
    /* abort: a policy that does not originate outside the model */
    pol.eps_tol = 100.0f;
    pol.external = 0;
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j, "learn-3",
                    &res) == 0, "learn runs (abort case)");
    CHECK(res.final_state == GEN_LS_ABORTED
              && res.abort_state == GEN_LS_POLICY_VERIFIED,
          "non-external policy aborts at S2");
    /* F1 acceptance: thetaM_core bit-identical, hemispheres move */
    pol.external = 1;
    pol.freeze_config = GEN_CFG_F1;
    char mc0[65], mc1[65], lh0[65], lh1[65];
    gen_model_digest(m, GEN_FAM_THETA_MCORE, mc0);
    gen_model_digest(m, GEN_FAM_THETA_L, lh0);
    CHECK(gen_learn(m, &cfg, &pol, tr.ex, 32, va.ex, 32, j, "learn-4",
                    &res) == 0, "learn runs (F1 case)");
    CHECK(res.final_state == GEN_LS_ACCEPTED, "F1 accepts");
    gen_model_digest(m, GEN_FAM_THETA_MCORE, mc1);
    gen_model_digest(m, GEN_FAM_THETA_L, lh1);
    CHECK(strcmp(mc0, mc1) == 0, "G-04 F1 thetaM_core bit-identical");
    CHECK(strcmp(lh0, lh1) != 0, "G-04 F1 thetaL updated");
    gen_journal_close(j);
    CHECK(gen_journal_verify_file(path) == 0,
          "learn journal chain verifies (V-09)");
    gen_dataset_free(&tr);
    gen_dataset_free(&va);
    gen_model_free(m);
}

static void test_restoration(void) {
    printf("== checkpoint restoration (G-05) ==\n");
    /* Two runs with identical configuration: one uninterrupted, one
     * saved mid-training and restored into a fresh model with its
     * RNG state. The final digests must be bit-identical. */
    gen_dataset tr;
    gen_dataset_generate(&tr, GEN_TASK_T1, GEN_SPLIT_TRAIN, 256, 12,
                         1001);
    gen_config cfg;
    gen_config_init(&cfg);
    float *grads[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        grads[f] = (float *)calloc(gen_model_family_count(f),
                                   sizeof(float));
    gen_example sub[16];
    char ck[1024];
    tmp_path(ck, sizeof ck, "genesis-g05.gnck");
    char digest_a[65], digest_b[65];
    for (int run = 0; run < 2; run++) {
        gen_model *m = fresh_model(1234);
        gen_rng rng;
        gen_rng_seed(&rng, 99);
        for (int step = 0; step < 10; step++) {
            if (run == 1 && step == 5) {
                uint64_t state = rng.s;
                CHECK(gen_checkpoint_save(m, &state, sizeof state, ck)
                      == 0, "G-05 mid-training save");
                gen_model *m2 = gen_model_create();
                uint64_t restored = 0;
                size_t elen = 0;
                CHECK(gen_checkpoint_load(m2, &restored, sizeof restored,
                                          &elen, ck) == 0,
                      "G-05 restore into a fresh model");
                CHECK(elen == sizeof state && restored == state,
                      "G-05 RNG state restored");
                gen_model_free(m);
                m = m2;
                rng.s = restored;
            }
            for (int i = 0; i < 16; i++)
                sub[i] = tr.ex[gen_rng_next(&rng) % tr.n];
            gen_batch_grad(m, &cfg, sub, 16, grads);
            for (int f = 0; f < GEN_FAM_COUNT; f++) {
                float *p = gen_model_params(m, f);
                size_t cnt = gen_model_family_count(f);
                for (size_t k = 0; k < cnt; k++)
                    p[k] -= 0.05f * grads[f][k];
            }
        }
        gen_model_digest(m, -1, run == 0 ? digest_a : digest_b);
        gen_model_free(m);
    }
    CHECK(strcmp(digest_a, digest_b) == 0,
          "G-05 restored run reproduces the uninterrupted run "
          "bit-exactly");
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
    gen_dataset_free(&tr);
}

int main(void) {
    test_counts_and_mapping();
    test_gradient_probes();
    test_workspace_paths();
    test_ponder_journal();
    test_inference_and_replay();
    test_learn_machine();
    test_restoration();
    printf("test_genesis: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
