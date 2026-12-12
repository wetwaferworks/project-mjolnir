/* Genesis miniature: the shared forward (GENESIS-ARCHITECTURE.md
 * sections 2-4), the public forward with digests, and normal
 * inference. Operation order is fixed and sequential: L then R,
 * blocks ascending, cells ascending; no parallel reductions. */
#include "genesis/gen_genesis.h"
#include "gen_internal.h"

#include "mjolnir/mj_hash.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

gen_trace *gen_trace_create(void) {
    return (gen_trace *)calloc(1, sizeof(gen_trace));
}

void gen_trace_free(gen_trace *tr) { free(tr); }

static float sigmoidf_(float x) { return 1.0f / (1.0f + expf(-x)); }

/* One hemisphere's cycle: blocks ascending, context injected at each
 * block input (cycle >= 1), outputs and pooled states recorded. */
static void hemi_cycle(const float *fam, const float *tc, int side,
                       const int32_t *x, int T, int t, gen_trace *tr) {
    const int d = GEN_DS;
    float hin[GEN_TMAX * GEN_DS];
    float act[GEN_TMAX * GEN_DS];
    float out[GEN_TMAX * GEN_DS];
    const float *E = GEN_HEMI_E(fam);
    const float *PE = GEN_HEMI_PE(fam);
    /* embedding (same in every cycle; recorded once per side) */
    if (t == 0) {
        for (int s = 0; s < T; s++)
            for (int i = 0; i < d; i++)
                tr->emb[side][s * d + i] =
                    E[x[s] * d + i] + PE[s * d + i];
    }
    const float *hprev = tr->emb[side];
    for (int b = 0; b < GEN_NB; b++) {
        const float *blk = GEN_HEMI_BLK(fam, b);
        const float *W1 = GEN_BLK_W1(blk);
        const float *b1 = GEN_BLK_B1(blk);
        const float *W2 = GEN_BLK_W2(blk);
        const float *b2 = GEN_BLK_B2(blk);
        const float *ctxv = tr->ctx[t][side][b];
        for (int s = 0; s < T; s++) {
            for (int i = 0; i < d; i++) {
                float hv = hprev[s * d + i];
                if (t >= 1 && tr->comm) hv += ctxv[i];
                hin[s * d + i] = hv;
            }
        }
        for (int s = 0; s < T; s++) {
            for (int j = 0; j < d; j++) {
                float acc = b1[j];
                for (int i = 0; i < d; i++)
                    acc += W1[j * d + i] * hin[s * d + i];
                act[s * d + j] = tanhf(acc);
            }
        }
        for (int s = 0; s < T; s++) {
            for (int j = 0; j < d; j++) {
                float acc = hin[s * d + j] + b2[j];
                for (int k = 0; k < d; k++)
                    acc += W2[j * d + k] * act[s * d + k];
                out[s * d + j] = acc;
            }
        }
        memcpy(tr->h[t][side][b], out, (size_t)T * d * sizeof(float));
        /* writers consume the pooled block output */
        float *hb = tr->hbar[t][side][b];
        for (int i = 0; i < d; i++) {
            float acc = 0.0f;
            for (int s = 0; s < T; s++) acc += out[s * d + i];
            hb[i] = acc / (float)T;
        }
        if (tr->comm) {
            const float *vcc = GEN_VCC_BLK(tc, b);
            const float *A = (side == 0) ? GEN_VCC_AL(vcc)
                                         : GEN_VCC_AR(vcc);
            const float *G = (side == 0) ? GEN_VCC_GL(vcc)
                                         : GEN_VCC_GR(vcc);
            const float *g0 = (side == 0) ? GEN_VCC_G0L(vcc)
                                          : GEN_VCC_G0R(vcc);
            float *vv = tr->v[t][side][b];
            float *gg = tr->g[t][side][b];
            for (int k = 0; k < GEN_D; k++) {
                float av = 0.0f, gv = g0[k];
                for (int i = 0; i < d; i++) {
                    av += A[k * d + i] * hb[i];
                    gv += G[k * d + i] * hb[i];
                }
                vv[k] = av;
                gg[k] = sigmoidf_(gv);
            }
        }
        hprev = tr->h[t][side][b];
    }
}

/* Merge one cycle: W_{t+1} from W_t and the staged contributions, in
 * the fixed order (w0*W + wL*AL) + wR*AR (architecture S3.3). */
static void merge_cycle(const float *tw, const gen_trace *tr, int t) {
    float *Wn = (float *)tr->W[t + 1];
    const float *Wt = tr->W[t];
    if (!tr->comm) {
        memset(Wn, 0, GEN_WSIZE * sizeof(float));
        return;
    }
    for (int b = 0; b < GEN_NB; b++) {
        const float *mu = GEN_MU_BLK(tw, b);
        const float *mu0 = mu, *muL = mu + 64, *muR = mu + 128;
        for (int c = 0; c < GEN_CELLS; c++) {
            float m0 = mu0[c], mL = muL[c], mR = muR[c];
            float mx = m0;
            if (mL > mx) mx = mL;
            if (mR > mx) mx = mR;
            float e0 = expf(m0 - mx), eL = expf(mL - mx),
                  eR = expf(mR - mx);
            float sum = (e0 + eL) + eR;
            float w0 = e0 / sum, wL = eL / sum, wR = eR / sum;
            const float *wsrc = Wt + (b * GEN_CELLS + c) * GEN_D;
            float *dst = Wn + (b * GEN_CELLS + c) * GEN_D;
            const float *vL = tr->v[t][0][b];
            const float *gL = tr->g[t][0][b];
            const float *vR = tr->v[t][1][b];
            const float *gR = tr->g[t][1][b];
            for (int k = 0; k < GEN_D; k++) {
                float al = gL[k] * vL[k];
                float ar = gR[k] * vR[k];
                dst[k] = (w0 * wsrc[k] + wL * al) + wR * ar;
            }
        }
    }
}

/* Readers: contexts for cycle t+1 from W_{t+1}. */
static void read_cycle(const float *tc, gen_trace *tr, int t) {
    if (!tr->comm || t + 1 >= GEN_CYCLES) return;
    const float *Wn = tr->W[t + 1];
    for (int side = 0; side < 2; side++) {
        for (int b = 0; b < GEN_NB; b++) {
            const float *vcc = GEN_VCC_BLK(tc, b);
            const float *P = (side == 0) ? GEN_VCC_PWL(vcc)
                                         : GEN_VCC_PWR(vcc);
            float mean[GEN_D];
            for (int k = 0; k < GEN_D; k++) {
                float acc = 0.0f;
                for (int c = 0; c < GEN_CELLS; c++)
                    acc += Wn[(b * GEN_CELLS + c) * GEN_D + k];
                mean[k] = acc / (float)GEN_CELLS;
            }
            float *ctxv = tr->ctx[t + 1][side][b];
            for (int i = 0; i < GEN_DS; i++) {
                float acc = 0.0f;
                for (int k = 0; k < GEN_D; k++)
                    acc += P[i * GEN_D + k] * mean[k];
                ctxv[i] = acc;
            }
        }
    }
}

/* The Metacognate on (original input, a): stand-in form of
 * SHAPE-INVENTORY.md S7. */
static void metacognate(const float *tm, const float *ta,
                        const int32_t *x, int T, const float *Wfin,
                        gen_trace *tr) {
    const float *EM = GEN_MC_EM(tm);
    for (int i = 0; i < GEN_DM; i++) {
        float acc = 0.0f;
        for (int s = 0; s < T; s++) acc += EM[x[s] * GEN_DM + i];
        tr->pM[i] = acc / (float)T;
    }
    /* adapter: cell mean of the final workspace, flatten, linear */
    for (int b = 0; b < GEN_NB; b++) {
        for (int k = 0; k < GEN_D; k++) {
            float acc = 0.0f;
            for (int c = 0; c < GEN_CELLS; c++)
                acc += Wfin[(b * GEN_CELLS + c) * GEN_D + k];
            tr->cm[b * GEN_D + k] = acc / (float)GEN_CELLS;
        }
    }
    const float *WA = GEN_ADA_WA(ta);
    const float *bA = GEN_ADA_BA(ta);
    for (int o = 0; o < GEN_DA; o++) {
        float acc = bA[o];
        for (int k = 0; k < GEN_NB * GEN_D; k++)
            acc += WA[o * (GEN_NB * GEN_D) + k] * tr->cm[k];
        tr->a[o] = acc;
    }
    if (tr->abound == 1) {
        /* Crew GH bounded-adapter diagnostic, mode 1: keep the
         * adapter output inside the downstream tanh's live range
         * with an elementwise tanh. The backward applies the
         * matching (1 - a^2) factor. */
        for (int o = 0; o < GEN_DA; o++) tr->a[o] = tanhf(tr->a[o]);
    } else if (tr->abound == 2) {
        /* Crew GH diagnostic, mode 2: non-saturating bound. Scale
         * the adapter output so its rms is at most 1; direction is
         * preserved and the Jacobian (applied in the backward) is
         * s * (I - a a^T / GEN_DA) with s = 1/rms(a_pre), which is
         * nonzero whenever the branch is active. */
        float ss = 0.0f;
        for (int o = 0; o < GEN_DA; o++) ss += tr->a[o] * tr->a[o];
        float rms = sqrtf(ss / (float)GEN_DA);
        tr->anorm_active = (rms > 1.0f);
        tr->anorm_scale = tr->anorm_active ? 1.0f / rms : 1.0f;
        if (tr->anorm_active)
            for (int o = 0; o < GEN_DA; o++)
                tr->a[o] *= tr->anorm_scale;
    }
    const float *W1 = GEN_MC_W1(tm);
    const float *b1 = GEN_MC_B1(tm);
    const float *W2 = GEN_MC_W2(tm);
    const float *b2 = GEN_MC_B2(tm);
    for (int o = 0; o < GEN_HM; o++) {
        float acc = b1[o];
        for (int k = 0; k < GEN_DM; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + k] * tr->pM[k];
        for (int k = 0; k < GEN_DA; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + GEN_DM + k] * tr->a[k];
        tr->hid[o] = tanhf(acc);
    }
    for (int v = 0; v < GEN_V; v++) {
        float acc = b2[v];
        for (int o = 0; o < GEN_HM; o++)
            acc += W2[v * GEN_HM + o] * tr->hid[o];
        tr->logits[v] = acc;
    }
}

float gen_trace_forward(const gen_model *m, const gen_config *cfg,
                        const gen_example *ex, gen_trace *tr) {
    return gen_trace_forward_swap(m, cfg, ex, tr, 0, NULL);
}

float gen_trace_forward_swap(const gen_model *m, const gen_config *cfg,
                             const gen_example *ex, gen_trace *tr,
                             int swap_cycle, const float *W_swap) {
    const float *tL = gen_model_params_const(m, GEN_FAM_THETA_L);
    const float *tR = gen_model_params_const(m, GEN_FAM_THETA_R);
    const float *tC = gen_model_params_const(m, GEN_FAM_THETA_C);
    const float *tW = gen_model_params_const(m, GEN_FAM_THETA_W);
    const float *tA = gen_model_params_const(m, GEN_FAM_THETA_A);
    const float *tM = gen_model_params_const(m, GEN_FAM_THETA_MCORE);
    const int32_t *xL = ex->xL ? ex->xL : ex->x;
    const int32_t *xR = ex->xR ? ex->xR : ex->x;
    memset(tr, 0, sizeof(*tr));
    tr->xL = xL;
    tr->xR = xR;
    tr->T[0] = ex->T;
    tr->T[1] = ex->T;
    tr->target = ex->target;
    tr->cycles = cfg->cycles;
    tr->comm = cfg->comm_disabled ? 0 : 1;
    tr->abound = cfg->adapter_bound_diag;
    /* W0 = 0 (already, from the memset): stateless per transaction,
     * A-19's adopted recommendation, exposed in gen_config. */
    for (int t = 0; t < cfg->cycles; t++) {
        hemi_cycle(tL, tC, 0, xL, ex->T, t, tr);
        hemi_cycle(tR, tC, 1, xR, ex->T, t, tr);
        merge_cycle(tW, tr, t);
        if (W_swap && swap_cycle == t + 1) {
            /* Counterfactual fork (VCC-SLM S13): the intervention
             * lands at the phase boundary; the committed W_{t+1} is
             * replaced before the next cycle's reads, and the
             * contexts below are computed from the swapped state. */
            memcpy(tr->W[t + 1], W_swap, GEN_WSIZE * sizeof(float));
        }
        read_cycle(tC, tr, t);
    }
    metacognate(tM, tA, ex->x, ex->T, tr->W[cfg->cycles], tr);
    /* stable cross-entropy */
    float mx = tr->logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (tr->logits[v] > mx) mx = tr->logits[v];
    float sum = 0.0f;
    for (int v = 0; v < GEN_V; v++) sum += expf(tr->logits[v] - mx);
    return (mx + logf(sum)) - tr->logits[ex->target];
}

void gen_forward(const gen_model *m, const gen_config *cfg,
                 const gen_example *ex, gen_forward_result *out,
                 float *W1, float *W2, float *W3) {
    gen_trace *tr = gen_trace_create();
    float loss = gen_trace_forward(m, cfg, ex, tr);
    memcpy(out->logits, tr->logits, sizeof out->logits);
    memcpy(out->a, tr->a, sizeof out->a);
    out->loss = loss;
    static const float zero_w[GEN_WSIZE]; /* an unexecuted cycle has
                                           * no workspace; its digest
                                           * is the zero digest */
    for (int t = 0; t <= GEN_CYCLES; t++) {
        if (t <= cfg->cycles)
            mj_sha256_hex(tr->W[t], GEN_WSIZE * sizeof(float),
                          out->w_digest[t]);
        else
            mj_sha256_hex(zero_w, GEN_WSIZE * sizeof(float),
                          out->w_digest[t]);
    }
    mj_sha256_hex(tr->a, sizeof tr->a, out->a_digest);
    if (W1 && cfg->cycles >= 1)
        memcpy(W1, tr->W[1], GEN_WSIZE * sizeof(float));
    if (W2 && cfg->cycles >= 2)
        memcpy(W2, tr->W[2], GEN_WSIZE * sizeof(float));
    if (W3 && cfg->cycles >= 3)
        memcpy(W3, tr->W[3], GEN_WSIZE * sizeof(float));
    gen_trace_free(tr);
}

void gen_forward_swapped(const gen_model *m, const gen_config *cfg,
                         const gen_example *ex, int swap_cycle,
                         const float *W_swap,
                         gen_forward_result *out) {
    gen_trace *tr = gen_trace_create();
    float loss = gen_trace_forward_swap(m, cfg, ex, tr, swap_cycle,
                                        W_swap);
    memcpy(out->logits, tr->logits, sizeof out->logits);
    memcpy(out->a, tr->a, sizeof out->a);
    out->loss = loss;
    for (int t = 0; t <= GEN_CYCLES; t++)
        mj_sha256_hex(tr->W[t], GEN_WSIZE * sizeof(float),
                      out->w_digest[t]);
    mj_sha256_hex(tr->a, sizeof tr->a, out->a_digest);
    gen_trace_free(tr);
}

void gen_infer(const gen_model *m, const int32_t *x, int T,
               float logits[GEN_V]) {
    /* Bridges inactive: no workspace is created or consulted, and
     * a = A_M(0) = b_A. The result cannot depend on any ponder. */
    const float *tA = gen_model_params_const(m, GEN_FAM_THETA_A);
    const float *tM = gen_model_params_const(m, GEN_FAM_THETA_MCORE);
    gen_trace *tr = gen_trace_create();
    memset(tr, 0, sizeof(*tr));
    const float *bA = GEN_ADA_BA(tA);
    memcpy(tr->a, bA, sizeof tr->a);
    const float *EM = GEN_MC_EM(tM);
    for (int i = 0; i < GEN_DM; i++) {
        float acc = 0.0f;
        for (int s = 0; s < T; s++) acc += EM[x[s] * GEN_DM + i];
        tr->pM[i] = acc / (float)T;
    }
    const float *W1 = GEN_MC_W1(tM);
    const float *b1 = GEN_MC_B1(tM);
    const float *W2 = GEN_MC_W2(tM);
    const float *b2 = GEN_MC_B2(tM);
    for (int o = 0; o < GEN_HM; o++) {
        float acc = b1[o];
        for (int k = 0; k < GEN_DM; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + k] * tr->pM[k];
        for (int k = 0; k < GEN_DA; k++)
            acc += W1[o * (GEN_DM + GEN_DA) + GEN_DM + k] * tr->a[k];
        tr->hid[o] = tanhf(acc);
    }
    for (int v = 0; v < GEN_V; v++) {
        float acc = b2[v];
        for (int o = 0; o < GEN_HM; o++)
            acc += W2[v * GEN_HM + o] * tr->hid[o];
        logits[v] = acc;
    }
    gen_trace_free(tr);
}
