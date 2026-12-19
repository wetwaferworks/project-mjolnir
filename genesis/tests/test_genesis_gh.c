/* Genesis miniature: Crew GH bounded-adapter diagnostic battery.
 *
 * Covers the diagnostic switch gen_config.adapter_bound_diag added
 * by Crew GH (Phase II diagnostics D5/D7 follow-up to Crew GG's
 * adapter-saturation finding): mode 1 bounds the adapter output
 * elementwise, a := tanh(a), with the matching (1 - a^2) factor in
 * the backward; mode 2 normalizes, a := a / rms(a) when rms(a) > 1,
 * with the matching projection Jacobian. The switch is a labeled
 * diagnostic, NOT an adopted architecture change.
 *
 * Cases:
 *   1. the flag defaults to 0 in gen_config_init.
 *   2. flag OFF bit-identity: model seed 42, default config; the W3
 *      and adapter digests of fixed test examples equal the values
 *      recorded on the pinned pre-GH baseline (Crew GD's tip
 *      c67711c, before this switch existed). Any drift in the
 *      default path fails here.
 *   3. flag ON: every adapter output lies in [-1, 1], the loss is
 *      finite, and the adapter digest differs from the flag-off
 *      digest (the bound actually engages).
 *   4. flag ON gradient verification: central finite differences
 *      (eps 1e-3, the charter S5 checker) against the analytic batch
 *      gradient on a batch of 4 T2 training examples, one probe in
 *      each of the six families, acceptance |analytic - fd| /
 *      max(1, |fd|) < 1e-3 (the charter tolerance, CB's formula). */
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
            printf("FAIL: ");                              \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
        }                                                  \
    } while (0)

/* Digests recorded on the pinned baseline c67711c (Crew GD tip),
 * model seed 42, default config, before the diagnostic switch
 * existed (Crew GH scratch witness, 2026-12-11).
 *
 * Pin provenance and floating-point regime (added 2026-12-18,
 * GH pin review): the values below are the digests the baseline
 * produces under the repository's canonical build, in which the
 * Genesis library is compiled with floating-point contraction
 * OFF (the top-level CMakeLists adds -ffp-contract=off for the
 * genesis target on non-MSVC compilers; MSVC's default
 * /fp:precise likewise does not contract). Recording
 * environment: Linux x86-64, gcc, CMake Release build of
 * c67711c, 2026-12-11; re-verified bit-identical at eb1f360
 * under the same regime on 2026-12-18 (gcc 13.3, Release,
 * Debug and unoptimized CMake builds all agree).
 *
 * These are bit-identity pins, so they are only meaningful in
 * that FP regime. A build that lets the compiler fuse
 * multiply-adds into FMAs (for example a hand-rolled gcc build
 * with -march=native or -mfma, where the default -std=gnu*
 * dialect sets -ffp-contract=fast) computes slightly different
 * floats and fails exactly the five digest checks in this file
 * (case 2's four and case 5's mode-2-inactive check) on
 * unmodified baseline and HEAD code alike; verified
 * 2026-12-18. There is no single "FMA-regime" digest set to
 * pin instead: gcc's FMA-contracted builds agree with each
 * other here, but clang's contracted build produces a third
 * set of digests, so per-regime pinning would chase every
 * compiler's code generation. If the five digest checks fail
 * together while everything else passes, suspect the build's
 * FP regime before suspecting the code: rebuild through the
 * repository's CMake, which pins the regime. */
static const char *BASE_T2_EX0_W3 =
    "17e9501053b04b2ddfce58524cf6ebe14ec7b1c899dd9f1ed814aa1eed3f7e96";
static const char *BASE_T2_EX0_A =
    "5aa019e32991c9a73a4f0822b7acb2875fe02d6c0b2fa1fc877eda39d345f6da";
static const char *BASE_T2_EX5_W3 =
    "3b6c50fce3d662bb6bd1f58b210b40538c51dd64d9ae7547cc8841023c0d02ee";
static const char *BASE_T3_EX0_W3 =
    "a0c594bcd663d880f2b3a178dc24505c5cdb6360b9508f013c14c1707c2e9b7a";

static gen_model *fresh42(void) {
    gen_model *m = gen_model_create();
    gen_rng rng;
    gen_rng_seed(&rng, 42);
    gen_model_init(m, &rng);
    return m;
}

int main(void) {
    /* case 1: default off */
    {
        gen_config cfg;
        gen_config_init(&cfg);
        CHECK(cfg.adapter_bound_diag == 0,
              "adapter_bound_diag must default to 0");
    }

    gen_dataset te2, te3;
    gen_dataset_generate(&te2, GEN_TASK_T2, GEN_SPLIT_TEST, 256, 12,
                         3000 + (uint64_t)GEN_TASK_T2);
    gen_dataset_generate(&te3, GEN_TASK_T3, GEN_SPLIT_TEST, 256, 12,
                         3000 + (uint64_t)GEN_TASK_T3);

    /* case 2: flag-off bit-identity against the pinned baseline */
    {
        gen_config cfg;
        gen_config_init(&cfg);
        gen_model *m = fresh42();
        gen_forward_result r;
        gen_forward(m, &cfg, &te2.ex[0], &r, NULL, NULL, NULL);
        CHECK(strcmp(r.w_digest[3], BASE_T2_EX0_W3) == 0,
              "T2 ex0 W3 digest drifted from the pinned baseline "
              "(if all five digest checks fail together, check "
              "the build's FP regime first: see the pin "
              "provenance note above)");
        CHECK(strcmp(r.a_digest, BASE_T2_EX0_A) == 0,
              "T2 ex0 adapter digest drifted from the pinned "
              "baseline (FP-regime note above)");
        gen_forward(m, &cfg, &te2.ex[5], &r, NULL, NULL, NULL);
        CHECK(strcmp(r.w_digest[3], BASE_T2_EX5_W3) == 0,
              "T2 ex5 W3 digest drifted from the pinned baseline");
        gen_forward(m, &cfg, &te3.ex[0], &r, NULL, NULL, NULL);
        CHECK(strcmp(r.w_digest[3], BASE_T3_EX0_W3) == 0,
              "T3 ex0 W3 digest drifted from the pinned baseline");
        gen_model_free(m);
    }

    /* case 3: flag on bounds the adapter output and engages */
    {
        gen_config cfg;
        gen_config_init(&cfg);
        cfg.adapter_bound_diag = 1;
        gen_model *m = fresh42();
        gen_forward_result r;
        gen_forward(m, &cfg, &te2.ex[0], &r, NULL, NULL, NULL);
        int bounded = 1;
        for (int o = 0; o < GEN_DA; o++)
            if (!(r.a[o] >= -1.0f && r.a[o] <= 1.0f)) bounded = 0;
        CHECK(bounded, "flag on: adapter output outside [-1, 1]");
        CHECK(isfinite(r.loss), "flag on: loss not finite");
        CHECK(strcmp(r.a_digest, BASE_T2_EX0_A) != 0,
              "flag on: adapter digest unchanged; bound did not engage");
        gen_model_free(m);
    }

    /* case 4: flag-on FD gradient verification, one probe per family */
    {
        gen_config cfg;
        gen_config_init(&cfg);
        cfg.adapter_bound_diag = 1;
        gen_dataset tr2;
        gen_dataset_generate(&tr2, GEN_TASK_T2, GEN_SPLIT_TRAIN, 1024,
                             12, 1000 + (uint64_t)GEN_TASK_T2);
        gen_model *m = fresh42();
        float *grads[GEN_FAM_COUNT];
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            grads[f] = (float *)calloc(gen_model_family_count(f),
                                       sizeof(float));
        gen_batch_grad(m, &cfg, tr2.ex, 4, grads);
        /* family, index: thetaL W1 block0 [0][0]; thetaR same;
         * thetaC A_L[0][0][0]; thetaW merge logit 1472 (CB's
         * exhaustive-check maximum); thetaA W_A[0][0];
         * thetaM_core W_M2[0][0] (offset 13376 in the family). */
        static const struct { int fam; size_t idx; } probes[] = {
            {GEN_FAM_THETA_L, 5120},     {GEN_FAM_THETA_R, 5120},
            {GEN_FAM_THETA_C, 0},        {GEN_FAM_THETA_W, 1472},
            {GEN_FAM_THETA_A, 0},        {GEN_FAM_THETA_MCORE, 13376},
        };
        for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]);
             i++) {
            int fam = probes[i].fam;
            size_t idx = probes[i].idx;
            float fd = gen_fd_param(m, &cfg, tr2.ex, 4, fam, idx,
                                    1e-3f);
            float an = grads[fam][idx];
            float denom = fabsf(fd) > 1.0f ? fabsf(fd) : 1.0f;
            float rel = fabsf(an - fd) / denom;
            CHECK(rel < 1e-3f,
                  "flag on FD: family %d idx %zu analytic %.6g fd "
                  "%.6g rel %.3g",
                  fam, idx, an, fd, rel);
        }
        for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
        gen_model_free(m);
        gen_dataset_free(&tr2);
    }

    /* case 5: mode 2 (rms normalization). At init the branch is
     * inactive (rms(a) ~ 0.007 < 1) and the forward must be the
     * identity on a. On a thetaA-amplified model the branch is
     * active: rms(a) <= 1, and the analytic gradient must match
     * central FD through the projection Jacobian. */
    {
        gen_config cfg;
        gen_config_init(&cfg);
        cfg.adapter_bound_diag = 2;
        gen_model *m = fresh42();
        gen_forward_result r;
        gen_forward(m, &cfg, &te2.ex[0], &r, NULL, NULL, NULL);
        CHECK(strcmp(r.a_digest, BASE_T2_EX0_A) == 0,
              "mode 2 inactive branch changed the adapter output");
        float *ta = gen_model_params(m, GEN_FAM_THETA_A);
        size_t na = gen_model_family_count(GEN_FAM_THETA_A);
        for (size_t j = 0; j < na; j++) ta[j] *= 300.0f;
        gen_forward(m, &cfg, &te2.ex[0], &r, NULL, NULL, NULL);
        double ss = 0.0;
        for (int o = 0; o < GEN_DA; o++)
            ss += (double)r.a[o] * r.a[o];
        double rms = sqrt(ss / GEN_DA);
        CHECK(rms <= 1.0 + 1e-6,
              "mode 2: adapter rms %.6f exceeds 1 in active branch",
              rms);
        CHECK(isfinite(r.loss), "mode 2: loss not finite");
        gen_dataset tr2;
        gen_dataset_generate(&tr2, GEN_TASK_T2, GEN_SPLIT_TRAIN, 1024,
                             12, 1000 + (uint64_t)GEN_TASK_T2);
        float *grads[GEN_FAM_COUNT];
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            grads[f] = (float *)calloc(gen_model_family_count(f),
                                       sizeof(float));
        gen_batch_grad(m, &cfg, tr2.ex, 4, grads);
        static const struct { int fam; size_t idx; } probes2[] = {
            {GEN_FAM_THETA_L, 5120},     {GEN_FAM_THETA_R, 5120},
            {GEN_FAM_THETA_C, 0},        {GEN_FAM_THETA_W, 1472},
            {GEN_FAM_THETA_A, 0},        {GEN_FAM_THETA_MCORE, 13376},
        };
        for (size_t i = 0; i < sizeof(probes2) / sizeof(probes2[0]);
             i++) {
            int fam = probes2[i].fam;
            size_t idx = probes2[i].idx;
            float fd = gen_fd_param(m, &cfg, tr2.ex, 4, fam, idx,
                                    1e-3f);
            float an = grads[fam][idx];
            float denom = fabsf(fd) > 1.0f ? fabsf(fd) : 1.0f;
            float rel = fabsf(an - fd) / denom;
            CHECK(rel < 1e-3f,
                  "mode 2 FD: family %d idx %zu analytic %.6g fd "
                  "%.6g rel %.3g",
                  fam, idx, an, fd, rel);
        }
        for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
        gen_dataset_free(&tr2);
        gen_model_free(m);
    }

    gen_dataset_free(&te2);
    gen_dataset_free(&te3);
    printf("test_genesis_gh: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
