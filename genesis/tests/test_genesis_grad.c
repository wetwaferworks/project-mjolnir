/* Genesis miniature: strengthened gradient discrimination battery
 * (Crew GE, 2026-12-11; Gizmo Consolidated Disposition F-03).
 *
 * Why this battery exists. Crew CG's fault injection showed that the
 * charter S5 per-scalar finite-difference check, rel err
 * |analytic - fd| / max(1, |fd|) < 1e-3, cannot by itself distinguish
 * a correct backward from a fully detached one at miniature gradient
 * magnitudes: under a complete detachment of the workspace chain the
 * analytic gradients were exactly 0, the FD values were ~1e-4, and
 * every per-scalar probe still "passed" (rel err <= 2.38e-04),
 * because the tolerance divides by max(1, |fd|) and so measures
 * absolute error against a floor of 1. What caught the fault was the
 * aggregate nonzero-norm assertion on grad thetaL and the downstream
 * F1 update check in test_genesis.c. This battery makes that
 * discrimination systematic:
 *
 *   1. Per-path norm floors: every architecturally required gradient
 *      route of GENESIS-ARCHITECTURE.md S5 (path classes P1-P9) has a
 *      norm assertion with a floor set from measured values in this
 *      fixed configuration, per family, per VCC block, per side.
 *   2. Exact-zero controls: configurations in which a path is the
 *      only route, or is closed by construction (cycles=0, cycles=1
 *      for the P6 readers, comm_disabled, W_A = 0 for the P3 entry),
 *      must give exactly 0.0 on the closed side and nonzero on the
 *      open side. These prove both directions: the path carries the
 *      gradient, and nothing else does.
 *   3. An exact identity with provable sign (P1): dL/db_M2[v] equals
 *      softmax(logits)[v] - 1[v = target] by construction; all 128
 *      entries are compared against the forward's own logits.
 *   4. Scale-aware FD: on probes whose gradients are large enough
 *      for FP32 finite differences to resolve (the FD step at
 *      eps = 1e-3 is ~2.4e-04, one loss ulp over 2*eps), agreement is
 *      required in absolute error (<= 1e-3) AND in error relative to
 *      the larger of |fd| and the family's RMS gradient (<= 0.25),
 *      so an exactly-zero analytic gradient cannot pass by smallness.
 *
 * Floors below are configuration-specific (model seed 42, T2 train
 * batch of 4, T = 12, seed 1002, cycles = 3): the measured values are
 * recorded beside each floor. The configuration is deterministic, so
 * a floor at half the measured value or less has no false-positive
 * margin problem; a detached path reads exactly 0 and fails by the
 * full floor. See genesis/docs/GRADIENT-DISCRIMINATION.md. */
#include "genesis/gen_genesis.h"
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

/* thetaC per-block layout offsets (SHAPE-INVENTORY.md; the same
 * layout gen_internal.h verifies at model creation). */
#define BLK 49664
#define OFF_AL 0
#define OFF_GL 8192
#define OFF_G0L 16384
#define OFF_AR 16640
#define OFF_GR 24832
#define OFF_G0R 33024
#define OFF_PWL 33280
#define OFF_PWR 41472
#define SZ_MAT 8192 /* D*d entries: A, G, P sub-blocks */
#define SZ_G0 256   /* D entries: g0 sub-blocks */

static gen_model *fresh_model(uint64_t seed) {
    gen_model *m = gen_model_create();
    gen_rng rng;
    gen_rng_seed(&rng, seed);
    gen_model_init(m, &rng);
    return m;
}

static float **alloc_grads(void) {
    float **g = (float **)calloc(GEN_FAM_COUNT, sizeof(float *));
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        g[f] = (float *)calloc(gen_model_family_count(f), sizeof(float));
    return g;
}

static void free_grads(float **g) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(g[f]);
    free(g);
}

static double norm_range(const float *p, size_t lo, size_t hi) {
    double s = 0.0;
    for (size_t i = lo; i < hi; i++) s += (double)p[i] * p[i];
    return sqrt(s);
}

static double fam_norm(float **g, int f) {
    return norm_range(g[f], 0, gen_model_family_count(f));
}

static double fam_rms(float **g, int f) {
    return fam_norm(g, f) / sqrt((double)gen_model_family_count(f));
}

/* ---- 1 + 4: per-path norm floors and scale-aware FD, standard
 * configuration ---- */
static void test_paths_and_scale(gen_model *m, const gen_config *cfg,
                                 const gen_dataset *ds) {
    printf("== GE per-path norm floors (standard configuration) ==\n");
    float **g = alloc_grads();
    gen_batch_grad(m, cfg, ds->ex, 4, g);

    /* Family floors. Measured (this configuration): thetaL 2.62e-02,
     * thetaR 3.56e-02, thetaC 3.03e-02, thetaW 2.84e-04,
     * thetaA 7.56e-01, thetaM_core 6.38e-01. Floors are at or below
     * half the measured value. thetaL/thetaR gradients exist ONLY
     * through the workspace chain (architecture S5, non-paths), so
     * these two floors are the strengthened form of probe g9's
     * nonzero assertion, now applied to both hemispheres. */
    printf("  |grad thetaL| %.4e  |grad thetaR| %.4e  "
           "|grad thetaC| %.4e\n", fam_norm(g, GEN_FAM_THETA_L),
           fam_norm(g, GEN_FAM_THETA_R), fam_norm(g, GEN_FAM_THETA_C));
    printf("  |grad thetaW| %.4e  |grad thetaA| %.4e  "
           "|grad thetaM| %.4e\n", fam_norm(g, GEN_FAM_THETA_W),
           fam_norm(g, GEN_FAM_THETA_A), fam_norm(g, GEN_FAM_THETA_MCORE));
    CHECK(fam_norm(g, GEN_FAM_THETA_L) >= 1e-02,
          "GE P5b/P9 grad thetaL norm floor (workspace chain, left)");
    CHECK(fam_norm(g, GEN_FAM_THETA_R) >= 1e-02,
          "GE P5b/P9 grad thetaR norm floor (workspace chain, right)");
    CHECK(fam_norm(g, GEN_FAM_THETA_C) >= 1e-02,
          "GE P5/P6 grad thetaC norm floor");
    CHECK(fam_norm(g, GEN_FAM_THETA_W) >= 1e-04,
          "GE P4/P7 grad thetaW norm floor");
    CHECK(fam_norm(g, GEN_FAM_THETA_A) >= 3e-01,
          "GE P2 grad thetaA norm floor");
    CHECK(fam_norm(g, GEN_FAM_THETA_MCORE) >= 3e-01,
          "GE P1 grad thetaM_core norm floor");

    /* Per-block, per-side VCC floors (P5 writers, P6 readers, P4/P7
     * merge logits). Measured minima over blocks in this
     * configuration: A_L/A_R 3.3e-03 (blk0 A_R), G_L/G_R 7.9e-05
     * (blk0 G_R), g0 1.6e-04 (blk0 g0_R), P_WL/P_WR 1.7e-03 (blk7
     * P_WR), thetaW block 3.1e-05 (blk5). */
    const float *gC = g[GEN_FAM_THETA_C];
    const float *gW = g[GEN_FAM_THETA_W];
    for (int b = 0; b < GEN_NB; b++) {
        const float *blk = gC + (size_t)b * BLK;
        double al = norm_range(blk, OFF_AL, OFF_AL + SZ_MAT);
        double ar = norm_range(blk, OFF_AR, OFF_AR + SZ_MAT);
        double gl = norm_range(blk, OFF_GL, OFF_GL + SZ_MAT);
        double gr = norm_range(blk, OFF_GR, OFF_GR + SZ_MAT);
        double g0l = norm_range(blk, OFF_G0L, OFF_G0L + SZ_G0);
        double g0r = norm_range(blk, OFF_G0R, OFF_G0R + SZ_G0);
        double pwl = norm_range(blk, OFF_PWL, OFF_PWL + SZ_MAT);
        double pwr = norm_range(blk, OFF_PWR, OFF_PWR + SZ_MAT);
        double tw = norm_range(gW, (size_t)b * 192, (size_t)(b + 1) * 192);
        printf("  blk%d: A_L %.3e A_R %.3e G_L %.3e G_R %.3e "
               "g0L %.3e g0R %.3e P_WL %.3e P_WR %.3e thetaW %.3e\n",
               b, al, ar, gl, gr, g0l, g0r, pwl, pwr, tw);
        CHECK(al >= 1e-03, "GE P5 writer A_L block %d norm floor", b);
        CHECK(ar >= 1e-03, "GE P5 writer A_R block %d norm floor", b);
        CHECK(gl >= 3e-05, "GE P5 writer G_L block %d norm floor", b);
        CHECK(gr >= 3e-05, "GE P5 writer G_R block %d norm floor", b);
        CHECK(g0l >= 5e-05, "GE P5 writer g0_L block %d norm floor", b);
        CHECK(g0r >= 5e-05, "GE P5 writer g0_R block %d norm floor", b);
        CHECK(pwl >= 5e-04, "GE P6 reader P_WL block %d norm floor", b);
        CHECK(pwr >= 5e-04, "GE P6 reader P_WR block %d norm floor", b);
        CHECK(tw >= 1e-05, "GE P4/P7 thetaW block %d norm floor", b);
    }

    /* Scale-aware FD on the largest-gradient probe of each family
     * (indices are the argmax in this fixed configuration; each
     * probe first asserts its own analytic magnitude so the probe
     * set cannot silently weaken). Measured on the correct
     * implementation: max abs err 2.8e-04 (thetaM b_M2[42]), max
     * scaled err 0.106 (thetaC argmax, whose gradient is only
     * 7.9e-04). Thresholds: abs 1e-3 (>3x the worst measured),
     * scaled 0.25 (>2x the worst measured; a detached analytic 0
     * scores exactly 1.0). */
    printf("== GE scale-aware FD probes ==\n");
    struct probe { const char *id; int fam; size_t idx; float min_abs; }
    probes[] = {
        { "thetaA b_A argmax", GEN_FAM_THETA_A, 131085, 2e-02f },
        { "thetaA W_A argmax", GEN_FAM_THETA_A, 28469, 5e-03f },
        { "thetaM b_M2 argmax", GEN_FAM_THETA_MCORE, 21642, 5e-02f },
        { "thetaM b_M2[42]", GEN_FAM_THETA_MCORE, 21610, 2e-03f },
        { "thetaL argmax", GEN_FAM_THETA_L, 7219, 1e-03f },
        { "thetaR argmax", GEN_FAM_THETA_R, 7227, 2e-03f },
        { "thetaC argmax", GEN_FAM_THETA_C, 353188, 5e-04f },
    };
    for (size_t i = 0; i < sizeof probes / sizeof probes[0]; i++) {
        float an = g[probes[i].fam][probes[i].idx];
        float fd = gen_fd_param(m, cfg, ds->ex, 4,
                                probes[i].fam, probes[i].idx, 1e-3f);
        double aerr = fabs((double)an - fd);
        double scale = fabs((double)fd);
        double rms = fam_rms(g, probes[i].fam);
        if (rms > scale) scale = rms;
        double serr = aerr / scale;
        printf("  %-20s analytic % .6e fd % .6e abs %.3e scaled %.3e\n",
               probes[i].id, an, fd, aerr, serr);
        CHECK(fabsf(an) >= probes[i].min_abs,
              "GE scale-aware probe %s keeps its magnitude",
              probes[i].id);
        CHECK(aerr <= 1e-3 && serr <= 0.25,
              "GE scale-aware FD %s", probes[i].id);
    }
    free_grads(g);
}

/* ---- 2: exact-zero controls ---- */
static void test_zero_controls(gen_model *m, const gen_config *cfg,
                               const gen_dataset *ds) {
    printf("== GE exact-zero controls ==\n");
    /* cycles = 0 and comm_disabled: no workspace is ever written, so
     * every workspace-chain family must be exactly zero while the
     * direct paths P1 (thetaM_core) and P2 (thetaA, through b_A)
     * stay nonzero. Measured: thetaA 2.79e-01, thetaM 6.37e-01 in
     * both configurations. */
    for (int mode = 0; mode < 2; mode++) {
        gen_config cc = *cfg;
        if (mode == 0) cc.cycles = 0; else cc.comm_disabled = 1;
        float **g = alloc_grads();
        gen_batch_grad(m, &cc, ds->ex, 4, g);
        const char *what = (mode == 0) ? "cycles=0" : "comm_disabled";
        printf("  %s: |gL| %.3e |gR| %.3e |gC| %.3e |gW| %.3e "
               "|gA| %.3e |gM| %.3e\n", what,
               fam_norm(g, GEN_FAM_THETA_L), fam_norm(g, GEN_FAM_THETA_R),
               fam_norm(g, GEN_FAM_THETA_C), fam_norm(g, GEN_FAM_THETA_W),
               fam_norm(g, GEN_FAM_THETA_A),
               fam_norm(g, GEN_FAM_THETA_MCORE));
        CHECK(fam_norm(g, GEN_FAM_THETA_L) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_R) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_C) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_W) == 0.0,
              "GE control %s: workspace chain exactly zero", what);
        CHECK(fam_norm(g, GEN_FAM_THETA_A) > 0.0
                  && fam_norm(g, GEN_FAM_THETA_MCORE) > 0.0,
              "GE control %s: direct paths P1/P2 stay nonzero", what);
        free_grads(g);
    }
    /* P6 has no cycle-0 path (architecture S5): with cycles = 1 the
     * readers have received no context gradient and must be exactly
     * zero, while the writers already carry gradient; with
     * cycles = 2 the readers are nonzero. */
    for (int cyc = 1; cyc <= 2; cyc++) {
        gen_config cc = *cfg;
        cc.cycles = cyc;
        float **g = alloc_grads();
        gen_batch_grad(m, &cc, ds->ex, 4, g);
        const float *gC = g[GEN_FAM_THETA_C];
        double pwl = 0.0, pwr = 0.0, al0 = 0.0;
        for (int b = 0; b < GEN_NB; b++) {
            const float *blk = gC + (size_t)b * BLK;
            pwl += norm_range(blk, OFF_PWL, OFF_PWL + SZ_MAT);
            pwr += norm_range(blk, OFF_PWR, OFF_PWR + SZ_MAT);
        }
        al0 = norm_range(gC, OFF_AL, OFF_AL + SZ_MAT);
        printf("  cycles=%d: sum P_WL %.3e sum P_WR %.3e A_L blk0 %.3e\n",
               cyc, pwl, pwr, al0);
        if (cyc == 1) {
            CHECK(pwl == 0.0 && pwr == 0.0,
                  "GE P6 control cycles=1: readers exactly zero "
                  "(no cycle-0 reader path)");
            CHECK(al0 > 0.0,
                  "GE P5 control cycles=1: writers already nonzero");
        } else {
            CHECK(pwl > 0.0 && pwr > 0.0,
                  "GE P6 cycles=2: readers nonzero once context flows");
        }
        free_grads(g);
    }
    /* P3 is the sole entry of the learning signal into the workspace
     * pathway (architecture S5): with W_A = 0 the adapter output is
     * the constant b_A, no gradient can enter W3, and the whole
     * workspace chain must be exactly zero while P1 and the b_A part
     * of P2 stay nonzero. Measured: thetaM 6.37e-01, |grad b_A|
     * 2.79e-01. */
    {
        gen_model *copy = fresh_model(42);
        float *wa = gen_model_params(copy, GEN_FAM_THETA_A);
        memset(wa, 0, (size_t)GEN_DA * GEN_NB * GEN_D * sizeof(float));
        float **g = alloc_grads();
        gen_batch_grad(copy, cfg, ds->ex, 4, g);
        double ba = norm_range(g[GEN_FAM_THETA_A], GEN_DA * GEN_NB * GEN_D,
                               GEN_COUNT_THETA_A);
        printf("  W_A=0: |gL| %.3e |gR| %.3e |gC| %.3e |gW| %.3e "
               "|g b_A| %.3e |gM| %.3e\n",
               fam_norm(g, GEN_FAM_THETA_L), fam_norm(g, GEN_FAM_THETA_R),
               fam_norm(g, GEN_FAM_THETA_C), fam_norm(g, GEN_FAM_THETA_W),
               ba, fam_norm(g, GEN_FAM_THETA_MCORE));
        CHECK(fam_norm(g, GEN_FAM_THETA_L) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_R) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_C) == 0.0
                  && fam_norm(g, GEN_FAM_THETA_W) == 0.0,
              "GE P3 sole-entry: W_A=0 closes the whole workspace chain");
        CHECK(ba > 0.0 && fam_norm(g, GEN_FAM_THETA_MCORE) >= 3e-01,
              "GE P3 sole-entry: P1 and b_A stay nonzero with W_A=0");
        free_grads(g);
        gen_model_free(copy);
    }
}

/* ---- 3: the P1 exact identity ---- */
static void test_p1_identity(gen_model *m, const gen_config *cfg,
                             const gen_dataset *ds) {
    printf("== GE P1 exact identity (provable sign and value) ==\n");
    float **g = alloc_grads();
    gen_backward(m, cfg, &ds->ex[0], g);
    gen_forward_result r;
    gen_forward(m, cfg, &ds->ex[0], &r, NULL, NULL, NULL);
    double mx = r.logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (r.logits[v] > mx) mx = r.logits[v];
    double sum = 0.0;
    for (int v = 0; v < GEN_V; v++) sum += exp(r.logits[v] - mx);
    int tgt = ds->ex[0].target;
    double worst = 0.0;
    for (int v = 0; v < GEN_V; v++) {
        double expect = exp(r.logits[v] - mx) / sum
                        - (v == tgt ? 1.0 : 0.0);
        double got = g[GEN_FAM_THETA_MCORE][21568 + v];
        double d = fabs(got - expect);
        if (d > worst) worst = d;
        CHECK(d <= 1e-05,
              "GE P1 identity b_M2[%d] equals softmax - onehot", v);
        CHECK((v == tgt) ? (got < 0.0) : (got > 0.0),
              "GE P1 identity b_M2[%d] has the provable sign", v);
    }
    printf("  target %d; worst |analytic - (softmax - onehot)| "
           "over all 128 entries: %.3e\n", tgt, worst);
    free_grads(g);
}

int main(void) {
    gen_model *m = fresh_model(42);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset ds;
    gen_dataset_generate(&ds, GEN_TASK_T2, GEN_SPLIT_TRAIN, 4, 12, 1002);
    test_paths_and_scale(m, &cfg, &ds);
    test_zero_controls(m, &cfg, &ds);
    test_p1_identity(m, &cfg, &ds);
    gen_dataset_free(&ds);
    gen_model_free(m);
    printf("test_genesis_grad: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
