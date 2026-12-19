/* Genesis miniature: Crew GF experiments D1 (oracle workspace) and
 * D3 (direct operand control) of Gizmo's Consolidated Technical
 * Disposition & Forward Research Directive (2026-12-11), S5.
 *
 * Question (F-05): T2 (split information) did not learn in any arm
 * of the Phase I campaign, including the conventional control. D1
 * and D3 localize the failure: can the DOWNSTREAM architecture
 * (adapter + Metacognate route) solve T2 when it is supplied the
 * information, and can it solve T2 when the operands are handed to
 * its direct input, bypassing the workspace entirely?
 *
 * Method. The only consumers of the final workspace W3 are the
 * adapter (which reads the per-block cell means cm of W3) and, via
 * a = A_M(W3), the Metacognate. This battery implements that
 * downstream segment (cell means -> adapter -> Metacognate MLP ->
 * logits) directly, replicating gen_forward.c's metacognate()
 * operation order, and VALIDATES it before use:
 *   SEG-EQ: segment logits vs gen_forward / gen_forward_swapped
 *           logits on identical inputs (learned W3 and oracle W3);
 *   SEG-FD: segment gradients vs central finite differences of the
 *           segment loss, charter tolerance.
 * Training of the segment arms uses the campaign harness's Adam
 * exactly (b1 0.9, b2 0.999, eps 1e-8, lr 0.01, batch 16 sampled by
 * rng seed 777, 200 steps, train n=1024 seed 1002, test n=256 seed
 * 3002, model init seed 42). Headline evaluations are ALSO computed
 * through the real forward path (gen_forward_swapped for the oracle
 * arms, comm_disabled forward for the direct arm) and cross-checked
 * against the segment evaluations.
 *
 * The oracle (D1): W3 built from the task definition. A perfect
 * writer pair would write its own operand; neither side can know
 * the sum, so the oracle encodes the pair (p, q) separately:
 * features 0..127 carry one-hot(p), features 128..255 carry
 * one-hot(q), constant across cells, replicated in all 8 blocks.
 * The downstream must compute (p+q) mod 128 itself. A labeled
 * diagnostic (ORACLE-C) encodes one-hot((p+q) mod 128) instead:
 * it tests readout only, and no real writer could produce it.
 *
 * Arms (all T2):
 *   ORACLE-A    D1 primary: pair oracle, train thetaA+thetaM_core.
 *   ORACLE-A-XL diagnostic: ORACLE-A at 2000 steps (budget probe).
 *   ORACLE-C    diagnostic: sum oracle, train thetaA+thetaM_core.
 *   ORACLE-SHUF D3 arm: pair oracle of a DIFFERENT example
 *               (deterministic rotation), train thetaA+thetaM_core;
 *               must stay at chance (asserted control).
 *   DIRECT      D3: operands in the Metacognate's direct input
 *               (unmasked sequence), cm = 0 (workspace bypassed),
 *               train thetaM_core only (a = b_A at init).
 *   LEARNED     reproduction of Regime A/T2 through gen_batch_grad
 *               (the existing record's learned-workspace cell).
 * Existing-baseline cells (F4, Variant E) are cited from the CB
 * record in the crew report, not re-executed here.
 *
 * Criterion verdicts live in the crew report, not in this battery;
 * the battery asserts its instruments and its controls. */
#include "genesis/gen_genesis.h"
#include "genesis/gen_tasks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                \
    do {                                                \
        checks++;                                       \
        if (!(cond)) {                                  \
            failures++;                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

#define STEPS 200
#define BATCH 16
#define ADAM_LR 0.01f
#define TASK GEN_TASK_T2

/* ---------------- the downstream segment ----------------
 * Replicates metacognate() in gen_forward.c: same loops, same
 * accumulation order. Parameters are read from (and gradients
 * accumulated against) the model's own thetaA / thetaM_core
 * arrays, using the layout of gen_internal.h (re-stated here as
 * offsets, as test_genesis_train.c's V-06(i) does for thetaA). */
#define MC_EM_OFF 0
#define MC_W1_OFF 6144
#define MC_B1_OFF 13312
#define MC_W2_OFF 13376
#define MC_B2_OFF 21568
#define ADA_BA_OFF (GEN_DA * (GEN_NB * GEN_D))

typedef struct seg_ws {
    float pM[GEN_DM];
    float a[GEN_DA];
    float hid[GEN_HM];
    float logits[GEN_V];
} seg_ws;

/* cm of a workspace state, exactly as the forward computes it. */
static void seg_cm(const float *W, float cm[GEN_NB * GEN_D]) {
    for (int b = 0; b < GEN_NB; b++)
        for (int k = 0; k < GEN_D; k++) {
            float acc = 0.0f;
            for (int c = 0; c < GEN_CELLS; c++)
                acc += W[(b * GEN_CELLS + c) * GEN_D + k];
            cm[b * GEN_D + k] = acc / (float)GEN_CELLS;
        }
}

/* Segment forward. seq supplies the Metacognate's direct input
 * (pM path); cm supplies the adapter input. Returns CE loss. */
static float seg_forward(const float *ta, const float *tm,
                         const int32_t *seq, int T,
                         const float cm[GEN_NB * GEN_D], int target,
                         seg_ws *ws) {
    const float *EM = tm + MC_EM_OFF;
    for (int i = 0; i < GEN_DM; i++) {
        float acc = 0.0f;
        for (int s = 0; s < T; s++) acc += EM[seq[s] * GEN_DM + i];
        ws->pM[i] = acc / (float)T;
    }
    const float *WA = ta;
    const float *bA = ta + ADA_BA_OFF;
    for (int o = 0; o < GEN_DA; o++) {
        float acc = bA[o];
        for (int k = 0; k < GEN_NB * GEN_D; k++)
            acc += WA[o * (GEN_NB * GEN_D) + k] * cm[k];
        ws->a[o] = acc;
    }
    const float *W1 = tm + MC_W1_OFF;
    const float *b1 = tm + MC_B1_OFF;
    const float *W2 = tm + MC_W2_OFF;
    const float *b2 = tm + MC_B2_OFF;
    for (int o = 0; o < GEN_HM; o++) {
        float acc = b1[o];
        for (int k = 0; k < GEN_DM; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + k] * ws->pM[k];
        for (int k = 0; k < GEN_DA; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + GEN_DM + k] * ws->a[k];
        ws->hid[o] = tanhf(acc);
    }
    for (int v = 0; v < GEN_V; v++) {
        float acc = b2[v];
        for (int o = 0; o < GEN_HM; o++)
            acc += W2[v * GEN_HM + o] * ws->hid[o];
        ws->logits[v] = acc;
    }
    float mx = ws->logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (ws->logits[v] > mx) mx = ws->logits[v];
    float sum = 0.0f;
    for (int v = 0; v < GEN_V; v++) sum += expf(ws->logits[v] - mx);
    return (mx + logf(sum)) - ws->logits[target];
}

/* Segment backward: accumulates d loss / d thetaA into gA and
 * d loss / d thetaM_core into gM (caller zeroes). ws must hold the
 * matching seg_forward state. */
static void seg_backward(const float *ta, const float *tm,
                         const int32_t *seq, int T,
                         const float cm[GEN_NB * GEN_D], int target,
                         const seg_ws *ws, float *gA, float *gM) {
    float dl[GEN_V];
    float mx = ws->logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (ws->logits[v] > mx) mx = ws->logits[v];
    float sum = 0.0f;
    for (int v = 0; v < GEN_V; v++) sum += expf(ws->logits[v] - mx);
    for (int v = 0; v < GEN_V; v++)
        dl[v] = expf(ws->logits[v] - mx) / sum;
    dl[target] -= 1.0f;
    const float *W1 = tm + MC_W1_OFF;
    const float *W2 = tm + MC_W2_OFF;
    float *gW2 = gM + MC_W2_OFF;
    float *gb2 = gM + MC_B2_OFF;
    float dhid[GEN_HM];
    for (int o = 0; o < GEN_HM; o++) dhid[o] = 0.0f;
    for (int v = 0; v < GEN_V; v++) {
        gb2[v] += dl[v];
        for (int o = 0; o < GEN_HM; o++) {
            gW2[v * GEN_HM + o] += dl[v] * ws->hid[o];
            dhid[o] += dl[v] * W2[v * GEN_HM + o];
        }
    }
    float *gW1 = gM + MC_W1_OFF;
    float *gb1 = gM + MC_B1_OFF;
    float dpM[GEN_DM];
    float da[GEN_DA];
    for (int i = 0; i < GEN_DM; i++) dpM[i] = 0.0f;
    for (int k = 0; k < GEN_DA; k++) da[k] = 0.0f;
    for (int o = 0; o < GEN_HM; o++) {
        float dpre = dhid[o] * (1.0f - ws->hid[o] * ws->hid[o]);
        gb1[o] += dpre;
        for (int k = 0; k < GEN_DM; k++) {
            gW1[o * (GEN_DM + GEN_DA) + k] += dpre * ws->pM[k];
            dpM[k] += dpre * W1[o * (GEN_DM + GEN_DA) + k];
        }
        for (int k = 0; k < GEN_DA; k++) {
            gW1[o * (GEN_DM + GEN_DA) + GEN_DM + k] += dpre * ws->a[k];
            da[k] += dpre * W1[o * (GEN_DM + GEN_DA) + GEN_DM + k];
        }
    }
    float *gWA = gA;
    float *gbA = gA + ADA_BA_OFF;
    for (int o = 0; o < GEN_DA; o++) {
        gbA[o] += da[o];
        for (int k = 0; k < GEN_NB * GEN_D; k++)
            gWA[o * (GEN_NB * GEN_D) + k] += da[o] * cm[k];
    }
    float *gEM = gM + MC_EM_OFF;
    for (int s = 0; s < T; s++)
        for (int i = 0; i < GEN_DM; i++)
            gEM[seq[s] * GEN_DM + i] += dpM[i] / (float)T;
    (void)ta;
}

/* ---------------- oracle construction ---------------- */
static void oracle_operands(const gen_example *e, int *p, int *q) {
    *p = e->xL[1];
    *q = e->xR[e->T - 2];
}

/* W3, constant across cells: mode 0 = pair one-hots (p in features
 * 0..127, q in 128..255, every block); mode 1 = sum one-hot in
 * features 0..127, rest zero. */
static void oracle_W3(int p, int q, int mode, float *W) {
    memset(W, 0, GEN_WSIZE * sizeof(float));
    for (int b = 0; b < GEN_NB; b++)
        for (int c = 0; c < GEN_CELLS; c++) {
            float *cell = W + (b * GEN_CELLS + c) * GEN_D;
            if (mode == 0) {
                cell[p] = 1.0f;
                cell[GEN_V + q] = 1.0f;
            } else {
                cell[(p + q) % GEN_V] = 1.0f;
            }
        }
}

/* cm of an oracle W3 (built via the real W3 so the layout, not a
 * shortcut, defines the input). */
static void oracle_cm(int p, int q, int mode,
                      float cm[GEN_NB * GEN_D], float *Wscratch) {
    oracle_W3(p, q, mode, Wscratch);
    seg_cm(Wscratch, cm);
}

/* The unmasked sequence for DIRECT: shared filler with p at
 * position 1 and q at position T-2 restored. */
static void direct_seq(const gen_example *e, int32_t *out) {
    int p, q;
    oracle_operands(e, &p, &q);
    memcpy(out, e->x, (size_t)e->T * sizeof(int32_t));
    out[1] = p;
    out[e->T - 2] = q;
}

/* ---------------- segment-arm training ---------------- */
enum arm_kind { ARM_PAIR, ARM_SUM, ARM_SHUF, ARM_DIRECT };

typedef struct arm_result {
    float l0, a0, l1, a1;
} arm_result;

/* Train one segment arm on T2 and evaluate on the test split
 * through the segment. mode selects the input construction;
 * train_A/train_M select the trainable families. */
static void run_segment_arm(enum arm_kind kind, int steps,
                            int train_A, int train_M,
                            gen_model **trained_out,
                            arm_result *res) {
    gen_dataset tr, te;
    gen_dataset_generate(&tr, TASK, GEN_SPLIT_TRAIN, 1024, 12,
                         1000 + TASK);
    gen_dataset_generate(&te, TASK, GEN_SPLIT_TEST, 256, 12,
                         3000 + TASK);
    gen_model *m = gen_model_create();
    gen_rng irng;
    gen_rng_seed(&irng, 42);
    gen_model_init(m, &irng);
    float *W = (float *)malloc(GEN_WSIZE * sizeof(float));
    /* per-example input construction */
    /* (cm and seq are rebuilt per example inside the loops) */
    seg_ws ws;
    /* eval lambda-as-loop, before */
    {
        double loss = 0.0;
        size_t correct = 0;
        for (size_t i = 0; i < te.n; i++) {
            const gen_example *e = &te.ex[i];
            float cm[GEN_NB * GEN_D];
            int32_t xs[GEN_TMAX];
            const int32_t *seq = e->x;
            if (kind == ARM_DIRECT) {
                memset(cm, 0, sizeof cm);
                direct_seq(e, xs);
                seq = xs;
            } else {
                int p, q;
                const gen_example *src = e;
                if (kind == ARM_SHUF)
                    src = &te.ex[(i + 1) % te.n];
                oracle_operands(src, &p, &q);
                oracle_cm(p, q, kind == ARM_SUM ? 1 : 0, cm, W);
            }
            float l = seg_forward(
                gen_model_params_const(m, GEN_FAM_THETA_A),
                gen_model_params_const(m, GEN_FAM_THETA_MCORE), seq,
                e->T, cm, e->target, &ws);
            loss += l;
            int am = 0;
            for (int v = 1; v < GEN_V; v++)
                if (ws.logits[v] > ws.logits[am]) am = v;
            if (am == e->target) correct++;
        }
        res->l0 = (float)(loss / (double)te.n);
        res->a0 = (float)correct / (float)te.n;
    }
    /* Adam state for thetaA and thetaM_core only */
    float *gA = (float *)calloc(GEN_COUNT_THETA_A, sizeof(float));
    float *gM = (float *)calloc(GEN_COUNT_THETA_MCORE, sizeof(float));
    float *mA = (float *)calloc(GEN_COUNT_THETA_A, sizeof(float));
    float *vA = (float *)calloc(GEN_COUNT_THETA_A, sizeof(float));
    float *mM = (float *)calloc(GEN_COUNT_THETA_MCORE, sizeof(float));
    float *vM = (float *)calloc(GEN_COUNT_THETA_MCORE, sizeof(float));
    gen_rng rng;
    gen_rng_seed(&rng, 777);
    int t = 0;
    for (int s = 1; s <= steps; s++) {
        memset(gA, 0, GEN_COUNT_THETA_A * sizeof(float));
        memset(gM, 0, GEN_COUNT_THETA_MCORE * sizeof(float));
        for (int i = 0; i < BATCH; i++) {
            const gen_example *e =
                &tr.ex[gen_rng_next(&rng) % tr.n];
            float cm[GEN_NB * GEN_D];
            int32_t xs[GEN_TMAX];
            const int32_t *seq = e->x;
            if (kind == ARM_DIRECT) {
                memset(cm, 0, sizeof cm);
                direct_seq(e, xs);
                seq = xs;
            } else {
                int p, q;
                const gen_example *src = e;
                if (kind == ARM_SHUF) {
                    /* the oracle of the NEXT example in the pool:
                     * a fixed wrong pairing for this target */
                    size_t idx = (size_t)(e - tr.ex);
                    src = &tr.ex[(idx + 1) % tr.n];
                }
                oracle_operands(src, &p, &q);
                oracle_cm(p, q, kind == ARM_SUM ? 1 : 0, cm, W);
            }
            seg_forward(gen_model_params_const(m, GEN_FAM_THETA_A),
                        gen_model_params_const(m, GEN_FAM_THETA_MCORE),
                        seq, e->T, cm, e->target, &ws);
            seg_backward(gen_model_params_const(m, GEN_FAM_THETA_A),
                         gen_model_params_const(m, GEN_FAM_THETA_MCORE),
                         seq, e->T, cm, e->target, &ws, gA, gM);
        }
        for (size_t k = 0; k < GEN_COUNT_THETA_A; k++)
            gA[k] /= (float)BATCH;
        for (size_t k = 0; k < GEN_COUNT_THETA_MCORE; k++)
            gM[k] /= (float)BATCH;
        t++;
        float bc1 = 1.0f - powf(0.9f, (float)t);
        float bc2 = 1.0f - powf(0.999f, (float)t);
        if (train_A) {
            float *p = gen_model_params(m, GEN_FAM_THETA_A);
            for (size_t k = 0; k < GEN_COUNT_THETA_A; k++) {
                float g = gA[k];
                mA[k] = 0.9f * mA[k] + 0.1f * g;
                vA[k] = 0.999f * vA[k] + 0.001f * g * g;
                p[k] -= ADAM_LR * (mA[k] / bc1) /
                        (sqrtf(vA[k] / bc2) + 1e-8f);
            }
        }
        if (train_M) {
            float *p = gen_model_params(m, GEN_FAM_THETA_MCORE);
            for (size_t k = 0; k < GEN_COUNT_THETA_MCORE; k++) {
                float g = gM[k];
                mM[k] = 0.9f * mM[k] + 0.1f * g;
                vM[k] = 0.999f * vM[k] + 0.001f * g * g;
                p[k] -= ADAM_LR * (mM[k] / bc1) /
                        (sqrtf(vM[k] / bc2) + 1e-8f);
            }
        }
    }
    /* eval after, same construction as before */
    {
        double loss = 0.0;
        size_t correct = 0;
        for (size_t i = 0; i < te.n; i++) {
            const gen_example *e = &te.ex[i];
            float cm[GEN_NB * GEN_D];
            int32_t xs[GEN_TMAX];
            const int32_t *seq = e->x;
            if (kind == ARM_DIRECT) {
                memset(cm, 0, sizeof cm);
                direct_seq(e, xs);
                seq = xs;
            } else {
                int p, q;
                const gen_example *src = e;
                if (kind == ARM_SHUF)
                    src = &te.ex[(i + 1) % te.n];
                oracle_operands(src, &p, &q);
                oracle_cm(p, q, kind == ARM_SUM ? 1 : 0, cm, W);
            }
            float l = seg_forward(
                gen_model_params_const(m, GEN_FAM_THETA_A),
                gen_model_params_const(m, GEN_FAM_THETA_MCORE), seq,
                e->T, cm, e->target, &ws);
            loss += l;
            int am = 0;
            for (int v = 1; v < GEN_V; v++)
                if (ws.logits[v] > ws.logits[am]) am = v;
            if (am == e->target) correct++;
        }
        res->l1 = (float)(loss / (double)te.n);
        res->a1 = (float)correct / (float)te.n;
    }
    free(gA);
    free(gM);
    free(mA);
    free(vA);
    free(mM);
    free(vM);
    free(W);
    gen_dataset_free(&tr);
    gen_dataset_free(&te);
    if (trained_out)
        *trained_out = m;
    else
        gen_model_free(m);
}

/* Real-path evaluation of an oracle arm: gen_forward_swapped with
 * swap_cycle = 3 (W3 replaced after the final merge, before the
 * Metacognate reads it). */
static void eval_oracle_realpath(const gen_model *m, enum arm_kind kind,
                                 float *loss_out, float *acc_out) {
    gen_dataset te;
    gen_dataset_generate(&te, TASK, GEN_SPLIT_TEST, 256, 12,
                         3000 + TASK);
    gen_config cfg;
    gen_config_init(&cfg);
    float *W = (float *)malloc(GEN_WSIZE * sizeof(float));
    double loss = 0.0;
    size_t correct = 0;
    for (size_t i = 0; i < te.n; i++) {
        const gen_example *e = &te.ex[i];
        int p, q;
        const gen_example *src = e;
        if (kind == ARM_SHUF) src = &te.ex[(i + 1) % te.n];
        oracle_operands(src, &p, &q);
        oracle_W3(p, q, kind == ARM_SUM ? 1 : 0, W);
        gen_forward_result r;
        gen_forward_swapped(m, &cfg, e, 3, W, &r);
        loss += r.loss;
        int am = 0;
        for (int v = 1; v < GEN_V; v++)
            if (r.logits[v] > r.logits[am]) am = v;
        if (am == e->target) correct++;
    }
    *loss_out = (float)(loss / (double)te.n);
    *acc_out = (float)correct / (float)te.n;
    free(W);
    gen_dataset_free(&te);
}

/* Real-path evaluation of DIRECT: comm_disabled forward over the
 * unmasked sequences (the gen_infer semantics inside the shared
 * forward: a = b_A, pM from the given sequence). */
static void eval_direct_realpath(const gen_model *m, float *loss_out,
                                 float *acc_out) {
    gen_dataset te;
    gen_dataset_generate(&te, TASK, GEN_SPLIT_TEST, 256, 12,
                         3000 + TASK);
    gen_config cfg;
    gen_config_init(&cfg);
    cfg.comm_disabled = 1;
    gen_example *ex = (gen_example *)calloc(te.n, sizeof(gen_example));
    int32_t *xs = (int32_t *)calloc(te.n * GEN_TMAX, sizeof(int32_t));
    gen_dataset mod = te;
    for (size_t i = 0; i < te.n; i++) {
        ex[i] = te.ex[i];
        direct_seq(&te.ex[i], xs + i * GEN_TMAX);
        ex[i].x = xs + i * GEN_TMAX;
        ex[i].xL = NULL;
        ex[i].xR = NULL;
    }
    mod.ex = ex;
    gen_dataset_eval(m, &cfg, &mod, loss_out, acc_out);
    free(ex);
    free(xs);
    gen_dataset_free(&te);
}

/* ---------------- instrument validation ---------------- */
static void validate_segment(void) {
    printf("== SEG-EQ / SEG-FD: segment instrument validation ==\n");
    gen_model *m = gen_model_create();
    gen_rng rng;
    gen_rng_seed(&rng, 42);
    gen_model_init(m, &rng);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_dataset te;
    gen_dataset_generate(&te, TASK, GEN_SPLIT_TEST, 256, 12,
                         3000 + TASK);
    float *W3 = (float *)malloc(GEN_WSIZE * sizeof(float));
    seg_ws ws;
    /* SEG-EQ (i): learned W3 from the real forward */
    {
        float maxd = 0.0f;
        for (int i = 0; i < 4; i++) {
            gen_forward_result r;
            gen_forward(m, &cfg, &te.ex[i], &r, NULL, NULL, W3);
            float cm[GEN_NB * GEN_D];
            seg_cm(W3, cm);
            seg_forward(gen_model_params_const(m, GEN_FAM_THETA_A),
                        gen_model_params_const(m, GEN_FAM_THETA_MCORE),
                        te.ex[i].x, te.ex[i].T, cm, te.ex[i].target,
                        &ws);
            for (int v = 0; v < GEN_V; v++) {
                float d = fabsf(ws.logits[v] - r.logits[v]);
                if (d > maxd) maxd = d;
            }
        }
        printf("  SEG-EQ(i) learned W3: max |segment - forward| "
               "logit diff %.3e\n", maxd);
        CHECK(maxd < 1e-5f, "SEG-EQ(i) segment reproduces forward");
    }
    /* SEG-EQ (ii): oracle W3 through gen_forward_swapped */
    {
        float maxd = 0.0f;
        for (int i = 0; i < 4; i++) {
            int p, q;
            oracle_operands(&te.ex[i], &p, &q);
            oracle_W3(p, q, 0, W3);
            gen_forward_result r;
            gen_forward_swapped(m, &cfg, &te.ex[i], 3, W3, &r);
            float cm[GEN_NB * GEN_D];
            seg_cm(W3, cm);
            seg_forward(gen_model_params_const(m, GEN_FAM_THETA_A),
                        gen_model_params_const(m, GEN_FAM_THETA_MCORE),
                        te.ex[i].x, te.ex[i].T, cm, te.ex[i].target,
                        &ws);
            for (int v = 0; v < GEN_V; v++) {
                float d = fabsf(ws.logits[v] - r.logits[v]);
                if (d > maxd) maxd = d;
            }
        }
        printf("  SEG-EQ(ii) oracle W3: max |segment - swapped| "
               "logit diff %.3e\n", maxd);
        CHECK(maxd < 1e-5f, "SEG-EQ(ii) segment reproduces swapped");
    }
    /* SEG-FD: gradient spot checks on a 4-example oracle batch */
    {
        float *gA = (float *)calloc(GEN_COUNT_THETA_A, sizeof(float));
        float *gM =
            (float *)calloc(GEN_COUNT_THETA_MCORE, sizeof(float));
        float *bA_ = (float *)calloc(GEN_COUNT_THETA_A, sizeof(float));
        float *bM_ =
            (float *)calloc(GEN_COUNT_THETA_MCORE, sizeof(float));
        const float *ta =
            gen_model_params_const(m, GEN_FAM_THETA_A);
        const float *tm =
            gen_model_params_const(m, GEN_FAM_THETA_MCORE);
        memcpy(bA_, ta, GEN_COUNT_THETA_A * sizeof(float));
        memcpy(bM_, tm, GEN_COUNT_THETA_MCORE * sizeof(float));
        float cms[4][GEN_NB * GEN_D];
        for (int i = 0; i < 4; i++) {
            int p, q;
            oracle_operands(&te.ex[i], &p, &q);
            oracle_cm(p, q, 0, cms[i], W3);
            seg_forward(ta, tm, te.ex[i].x, te.ex[i].T, cms[i],
                        te.ex[i].target, &ws);
            seg_backward(ta, tm, te.ex[i].x, te.ex[i].T, cms[i],
                         te.ex[i].target, &ws, gA, gM);
        }
        /* probes: family, index */
        static const struct {
            int fam;
            size_t idx;
            const char *name;
        } probes[] = {
            {GEN_FAM_THETA_A, 0, "W_A[0][0]"},
            {GEN_FAM_THETA_A, 12345, "W_A[6][57]"},
            {GEN_FAM_THETA_A, ADA_BA_OFF + 3, "b_A[3]"},
            {GEN_FAM_THETA_MCORE, 5 * GEN_DM + 3, "E_M[5][3]"},
            {GEN_FAM_THETA_MCORE, MC_W1_OFF + 0, "W_M1[0][0]"},
            {GEN_FAM_THETA_MCORE, MC_W1_OFF + 100, "W_M1[0][100]"},
            {GEN_FAM_THETA_MCORE, MC_B1_OFF + 7, "b_M1[7]"},
            {GEN_FAM_THETA_MCORE, MC_W2_OFF + 999, "W_M2[15][39]"},
            {GEN_FAM_THETA_MCORE, MC_B2_OFF + 42, "b_M2[42]"},
        };
        const float eps = 1e-3f;
        for (size_t pi = 0; pi < sizeof probes / sizeof probes[0];
             pi++) {
            int fam = probes[pi].fam;
            size_t idx = probes[pi].idx;
            float ana = (fam == GEN_FAM_THETA_A ? gA[idx] : gM[idx]) /
                        4.0f;
            float *base = (fam == GEN_FAM_THETA_A) ? bA_ : bM_;
            float save = base[idx];
            float lp, lm;
            base[idx] = save + eps;
            {
                double tot = 0.0;
                for (int i = 0; i < 4; i++)
                    tot += seg_forward(
                        fam == GEN_FAM_THETA_A ? base : bA_,
                        fam == GEN_FAM_THETA_MCORE ? base : bM_,
                        te.ex[i].x, te.ex[i].T, cms[i],
                        te.ex[i].target, &ws);
                lp = (float)(tot / 4.0);
            }
            base[idx] = save - eps;
            {
                double tot = 0.0;
                for (int i = 0; i < 4; i++)
                    tot += seg_forward(
                        fam == GEN_FAM_THETA_A ? base : bA_,
                        fam == GEN_FAM_THETA_MCORE ? base : bM_,
                        te.ex[i].x, te.ex[i].T, cms[i],
                        te.ex[i].target, &ws);
                lm = (float)(tot / 4.0);
            }
            base[idx] = save;
            float fd = (lp - lm) / (2.0f * eps);
            float rel = fabsf(ana - fd) / fmaxf(1.0f, fabsf(fd));
            printf("  SEG-FD %-12s analytic % .6f fd % .6f rel "
                   "%.2e\n", probes[pi].name, ana, fd, rel);
            CHECK(rel < 1e-3f, "SEG-FD %s rel err %.2e",
                  probes[pi].name, rel);
        }
        free(gA);
        free(gM);
        free(bA_);
        free(bM_);
    }
    free(W3);
    gen_dataset_free(&te);
    gen_model_free(m);
}

/* ---------------- learned-workspace reproduction ---------------- */
/* The campaign harness's Adam run over the full model (mirrors
 * test_genesis_train.c's train_run) for the A/T2 cell. */
static void learned_reproduction(arm_result *res) {
    gen_dataset tr, te;
    gen_dataset_generate(&tr, TASK, GEN_SPLIT_TRAIN, 1024, 12,
                         1000 + TASK);
    gen_dataset_generate(&te, TASK, GEN_SPLIT_TEST, 256, 12,
                         3000 + TASK);
    gen_config cfg;
    gen_config_init(&cfg);
    gen_model *m = gen_model_create();
    gen_rng irng;
    gen_rng_seed(&irng, 42);
    gen_model_init(m, &irng);
    gen_dataset_eval(m, &cfg, &te, &res->l0, &res->a0);
    float *grads[GEN_FAM_COUNT];
    float *mm[GEN_FAM_COUNT];
    float *vv[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        grads[f] = (float *)calloc(gen_model_family_count(f),
                                   sizeof(float));
        mm[f] = (float *)calloc(gen_model_family_count(f),
                                sizeof(float));
        vv[f] = (float *)calloc(gen_model_family_count(f),
                                sizeof(float));
    }
    gen_rng rng;
    gen_rng_seed(&rng, 777);
    gen_example sub[BATCH];
    for (int s = 1; s <= STEPS; s++) {
        for (int i = 0; i < BATCH; i++)
            sub[i] = tr.ex[gen_rng_next(&rng) % tr.n];
        gen_batch_grad(m, &cfg, sub, BATCH, grads);
        float bc1 = 1.0f - powf(0.9f, (float)s);
        float bc2 = 1.0f - powf(0.999f, (float)s);
        for (int f = 0; f < GEN_FAM_COUNT; f++) {
            float *p = gen_model_params(m, f);
            size_t cnt = gen_model_family_count(f);
            for (size_t k = 0; k < cnt; k++) {
                float g = grads[f][k];
                mm[f][k] = 0.9f * mm[f][k] + 0.1f * g;
                vv[f][k] = 0.999f * vv[f][k] + 0.001f * g * g;
                float mh = mm[f][k] / bc1;
                float vh = vv[f][k] / bc2;
                p[k] -= ADAM_LR * mh / (sqrtf(vh) + 1e-8f);
            }
        }
    }
    gen_dataset_eval(m, &cfg, &te, &res->l1, &res->a1);
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        free(grads[f]);
        free(mm[f]);
        free(vv[f]);
    }
    gen_dataset_free(&tr);
    gen_dataset_free(&te);
    gen_model_free(m);
}

int main(void) {
    validate_segment();

    arm_result r;
    gen_model *trained = NULL;
    float rl, ra;

    printf("== D1: ORACLE-A (pair oracle, 200 steps) ==\n");
    run_segment_arm(ARM_PAIR, STEPS, 1, 1, &trained, &r);
    printf("  ORACLE-A segment: loss %.4f -> %.4f, acc %.4f -> "
           "%.4f\n", r.l0, r.l1, r.a0, r.a1);
    eval_oracle_realpath(trained, ARM_PAIR, &rl, &ra);
    printf("  ORACLE-A realpath: loss %.4f, acc %.4f\n", rl, ra);
    CHECK(fabsf(rl - r.l1) < 0.01f && fabsf(ra - r.a1) < 0.01f,
          "ORACLE-A segment/realpath evals agree");
    gen_model_free(trained);

    printf("== D1 diagnostic: ORACLE-A-XL (2000 steps) ==\n");
    run_segment_arm(ARM_PAIR, 2000, 1, 1, &trained, &r);
    printf("  ORACLE-A-XL segment: loss %.4f -> %.4f, acc %.4f -> "
           "%.4f\n", r.l0, r.l1, r.a0, r.a1);
    eval_oracle_realpath(trained, ARM_PAIR, &rl, &ra);
    printf("  ORACLE-A-XL realpath: loss %.4f, acc %.4f\n", rl, ra);
    gen_model_free(trained);

    printf("== D1 diagnostic: ORACLE-C (sum oracle, readout only) "
           "==\n");
    run_segment_arm(ARM_SUM, STEPS, 1, 1, &trained, &r);
    printf("  ORACLE-C segment: loss %.4f -> %.4f, acc %.4f -> "
           "%.4f\n", r.l0, r.l1, r.a0, r.a1);
    eval_oracle_realpath(trained, ARM_SUM, &rl, &ra);
    printf("  ORACLE-C realpath: loss %.4f, acc %.4f\n", rl, ra);
    gen_model_free(trained);

    printf("== D3: ORACLE-SHUF (shuffled workspace control) ==\n");
    run_segment_arm(ARM_SHUF, STEPS, 1, 1, &trained, &r);
    printf("  ORACLE-SHUF segment: loss %.4f -> %.4f, acc %.4f -> "
           "%.4f\n", r.l0, r.l1, r.a0, r.a1);
    eval_oracle_realpath(trained, ARM_SHUF, &rl, &ra);
    printf("  ORACLE-SHUF realpath: loss %.4f, acc %.4f\n", rl, ra);
    CHECK(r.a1 < 0.05f, "shuffled oracle stays at chance (acc %.4f)",
          r.a1);
    gen_model_free(trained);

    printf("== D3: DIRECT (operands in the direct input, no "
           "workspace) ==\n");
    run_segment_arm(ARM_DIRECT, STEPS, 0, 1, &trained, &r);
    printf("  DIRECT segment: loss %.4f -> %.4f, acc %.4f -> %.4f\n",
           r.l0, r.l1, r.a0, r.a1);
    eval_direct_realpath(trained, &rl, &ra);
    printf("  DIRECT realpath: loss %.4f, acc %.4f\n", rl, ra);
    CHECK(fabsf(rl - r.l1) < 0.01f && fabsf(ra - r.a1) < 0.01f,
          "DIRECT segment/realpath evals agree");
    gen_model_free(trained);

    printf("== D3: LEARNED (Regime A/T2 reproduction) ==\n");
    learned_reproduction(&r);
    printf("  LEARNED A/T2: loss %.4f -> %.4f, acc %.4f -> %.4f\n",
           r.l0, r.l1, r.a0, r.a1);

    printf("test_genesis_oracle: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
