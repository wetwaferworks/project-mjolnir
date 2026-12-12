/* Genesis miniature: analytic backward per GENESIS-ARCHITECTURE.md
 * section 5 (path classes P1-P9), batch gradients, the finite-
 * difference checker, the optimizer candidate rule, and policy
 * derivation. Gradients are computed for every family in every
 * configuration; freezing suppresses application, never computation
 * (section 5.1: frozen is not detached). */
#include "genesis/gen_genesis.h"
#include "gen_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct gen_bwd_ws {
    gen_trace *tr;
    float *dh;   /* [cycles][2][NB][TMAX*DS] block-output gradients */
    float *dctx; /* [cycles][2][NB][DS] context gradients */
    float *dW;   /* dW_{t+1} entering the current merge, then dW_t */
    float *dWp;  /* dW_t under construction */
} gen_bwd_ws;

static gen_bwd_ws *ws_create(void) {
    gen_bwd_ws *ws = (gen_bwd_ws *)calloc(1, sizeof(*ws));
    if (!ws) return NULL;
    ws->tr = gen_trace_create();
    ws->dh = (float *)calloc((size_t)GEN_CYCLES * 2 * GEN_NB
                             * GEN_TMAX * GEN_DS, sizeof(float));
    ws->dctx = (float *)calloc((size_t)GEN_CYCLES * 2 * GEN_NB
                               * GEN_DS, sizeof(float));
    ws->dW = (float *)calloc(GEN_WSIZE, sizeof(float));
    ws->dWp = (float *)calloc(GEN_WSIZE, sizeof(float));
    if (!ws->tr || !ws->dh || !ws->dctx || !ws->dW || !ws->dWp) {
        gen_trace_free(ws->tr);
        free(ws->dh); free(ws->dctx); free(ws->dW); free(ws->dWp);
        free(ws);
        return NULL;
    }
    return ws;
}

static void ws_free(gen_bwd_ws *ws) {
    if (!ws) return;
    gen_trace_free(ws->tr);
    free(ws->dh); free(ws->dctx); free(ws->dW); free(ws->dWp);
    free(ws);
}

#define DH(ws, t, s, b) \
    ((ws)->dh + (((size_t)(t) * 2 + (s)) * GEN_NB + (b)) \
     * (GEN_TMAX * GEN_DS))
#define DCTX(ws, t, s, b) \
    ((ws)->dctx + (((size_t)(t) * 2 + (s)) * GEN_NB + (b)) * GEN_DS)

/* Hemisphere backward for one cycle and side: consumes the block
 * output gradients dh[t][side][*] (filled by the writer path),
 * produces block/embedding parameter gradients and the context
 * gradients dctx[t][side][*]. */
static void hemi_backward(const float *fam, const gen_trace *tr,
                          gen_bwd_ws *ws, int t, int side,
                          float *gFam) {
    const int d = GEN_DS;
    const int T = tr->T[side];
    float dhin[GEN_TMAX * GEN_DS];
    float dact[GEN_TMAX * GEN_DS];
    float hin[GEN_TMAX * GEN_DS];
    float act[GEN_TMAX * GEN_DS];
    const int32_t *x = NULL; /* set below from trace inputs */
    (void)x;
    for (int b = GEN_NB - 1; b >= 0; b--) {
        const float *blk = GEN_HEMI_BLK(fam, b);
        const float *W1 = GEN_BLK_W1(blk);
        const float *W2 = GEN_BLK_W2(blk);
        float *gblk = GEN_HEMI_BLK(gFam, b);
        float *gW1 = GEN_BLK_W1(gblk);
        float *gb1 = GEN_BLK_B1(gblk);
        float *gW2 = GEN_BLK_W2(gblk);
        float *gb2 = GEN_BLK_B2(gblk);
        const float *hprev = (b == 0) ? tr->emb[side]
                                      : tr->h[t][side][b - 1];
        const float *ctxv = tr->ctx[t][side][b];
        const float *dhout = DH(ws, t, side, b);
        /* rebuild hin and act exactly as the forward computed them */
        for (int s = 0; s < T; s++)
            for (int i = 0; i < d; i++) {
                float hv = hprev[s * d + i];
                if (t >= 1 && tr->comm) hv += ctxv[i];
                hin[s * d + i] = hv;
            }
        for (int s = 0; s < T; s++)
            for (int j = 0; j < d; j++) {
                float acc = GEN_BLK_B1(blk)[j];
                for (int i = 0; i < d; i++)
                    acc += W1[j * d + i] * hin[s * d + i];
                act[s * d + j] = tanhf(acc);
            }
        /* out = hin + W2.act + b2 */
        for (int s = 0; s < T; s++)
            for (int k = 0; k < d; k++) {
                float acc = 0.0f;
                for (int j = 0; j < d; j++)
                    acc += dhout[s * d + j] * W2[j * d + k];
                dact[s * d + k] = acc;
            }
        for (int j = 0; j < d; j++) {
            float sb = 0.0f;
            for (int s = 0; s < T; s++) sb += dhout[s * d + j];
            gb2[j] += sb;
            for (int k = 0; k < d; k++) {
                float acc = 0.0f;
                for (int s = 0; s < T; s++)
                    acc += dhout[s * d + j] * act[s * d + k];
                gW2[j * d + k] += acc;
            }
        }
        /* through tanh: dpre[s][k], computed once */
        float dpre[GEN_TMAX * GEN_DS];
        for (int s = 0; s < T; s++)
            for (int k = 0; k < d; k++)
                dpre[s * d + k] = dact[s * d + k]
                                  * (1.0f - act[s * d + k]
                                     * act[s * d + k]);
        for (int s = 0; s < T; s++)
            for (int i = 0; i < d; i++) {
                float acc = dhout[s * d + i];
                for (int k = 0; k < d; k++)
                    acc += dpre[s * d + k] * W1[k * d + i];
                dhin[s * d + i] = acc;
            }
        for (int k = 0; k < d; k++) {
            float sb = 0.0f;
            for (int s = 0; s < T; s++) sb += dpre[s * d + k];
            gb1[k] += sb;
            for (int i = 0; i < d; i++) {
                float acc = 0.0f;
                for (int s = 0; s < T; s++)
                    acc += dpre[s * d + k] * hin[s * d + i];
                gW1[k * d + i] += acc;
            }
        }
        /* context branch: the context was added at every position */
        if (t >= 1 && tr->comm) {
            float *dc = DCTX(ws, t, side, b);
            for (int i = 0; i < d; i++) {
                float acc = 0.0f;
                for (int s = 0; s < T; s++) acc += dhin[s * d + i];
                dc[i] = acc;
            }
        }
        /* hand dhin to the block below, or to the embeddings */
        if (b > 0) {
            float *below = DH(ws, t, side, b - 1);
            for (int i = 0; i < T * d; i++) below[i] += dhin[i];
        } else {
            float *gE = GEN_HEMI_E(gFam);
            float *gPE = GEN_HEMI_PE(gFam);
            /* token ids are needed for the embedding rows; the trace
             * does not carry them, so gen_backward_ws passes them via
             * the trace's example copy (see below). */
            const int32_t *xs = (side == 0) ? ws->tr->xL : ws->tr->xR;
            for (int s = 0; s < T; s++)
                for (int i = 0; i < d; i++) {
                    gE[xs[s] * d + i] += dhin[s * d + i];
                    gPE[s * d + i] += dhin[s * d + i];
                }
        }
    }
}

/* Full backward for one example. grads[f] are complete family arrays;
 * they are zeroed here and filled. Returns the loss. */
static float backward_ws(const gen_model *m, const gen_config *cfg,
                         const gen_example *ex,
                         float *grads[GEN_FAM_COUNT], gen_bwd_ws *ws) {
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        memset(grads[f], 0, gen_model_family_count(f) * sizeof(float));
    memset(ws->dh, 0, (size_t)GEN_CYCLES * 2 * GEN_NB * GEN_TMAX
                      * GEN_DS * sizeof(float));
    memset(ws->dctx, 0, (size_t)GEN_CYCLES * 2 * GEN_NB * GEN_DS
                        * sizeof(float));
    memset(ws->dW, 0, GEN_WSIZE * sizeof(float));
    gen_trace *tr = ws->tr;
    float loss = gen_trace_forward(m, cfg, ex, tr);
    tr->xL = ex->xL ? ex->xL : ex->x;
    tr->xR = ex->xR ? ex->xR : ex->x;

    const float *tC = gen_model_params_const(m, GEN_FAM_THETA_C);
    const float *tW = gen_model_params_const(m, GEN_FAM_THETA_W);
    const float *tA = gen_model_params_const(m, GEN_FAM_THETA_A);
    const float *tM = gen_model_params_const(m, GEN_FAM_THETA_MCORE);
    float *gC = grads[GEN_FAM_THETA_C];
    float *gW = grads[GEN_FAM_THETA_W];
    float *gA = grads[GEN_FAM_THETA_A];
    float *gM = grads[GEN_FAM_THETA_MCORE];

    /* ---- Metacognate (P1, P2, P3) ---- */
    float mx = tr->logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (tr->logits[v] > mx) mx = tr->logits[v];
    float sum = 0.0f;
    float dlog[GEN_V];
    for (int v = 0; v < GEN_V; v++) {
        dlog[v] = expf(tr->logits[v] - mx);
        sum += dlog[v];
    }
    for (int v = 0; v < GEN_V; v++) dlog[v] /= sum;
    dlog[tr->target] -= 1.0f;

    const float *W2 = GEN_MC_W2(tM);
    const float *W1 = GEN_MC_W1(tM);
    float dhid[GEN_HM];
    for (int o = 0; o < GEN_HM; o++) dhid[o] = 0.0f;
    for (int v = 0; v < GEN_V; v++) {
        float *gw2 = GEN_MC_W2(gM) + (size_t)v * GEN_HM;
        for (int o = 0; o < GEN_HM; o++) {
            gw2[o] += dlog[v] * tr->hid[o];
            dhid[o] += dlog[v] * W2[v * GEN_HM + o];
        }
        GEN_MC_B2(gM)[v] += dlog[v];
    }
    float da[GEN_DA];
    for (int o = 0; o < GEN_DA; o++) da[o] = 0.0f;
    {
        float *gw1 = GEN_MC_W1(gM);
        float *gb1 = GEN_MC_B1(gM);
        float *gem = GEN_MC_EM(gM);
        const int T = tr->T[0];
        for (int o = 0; o < GEN_HM; o++) {
            float dpre = dhid[o] * (1.0f - tr->hid[o] * tr->hid[o]);
            gb1[o] += dpre;
            for (int k = 0; k < GEN_DM; k++)
                gw1[o * (GEN_DM + GEN_DA) + k] += dpre * tr->pM[k];
            for (int k = 0; k < GEN_DA; k++) {
                gw1[o * (GEN_DM + GEN_DA) + GEN_DM + k]
                    += dpre * tr->a[k];
                da[k] += dpre * W1[o * (GEN_DM + GEN_DA) + GEN_DM + k];
            }
            for (int k = 0; k < GEN_DM; k++) {
                float dp = dpre * W1[o * (GEN_DM + GEN_DA) + k];
                for (int s = 0; s < T; s++)
                    gem[ex->x[s] * GEN_DM + k] += dp / (float)T;
            }
        }
    }
    /* Crew GH bounded-adapter diagnostic: da currently holds
     * dL/d(a_bounded); chain through the bound so it becomes
     * dL/d(a_pre) before the adapter gradients are formed.
     * Mode 1 (tanh): multiply by (1 - a^2). Mode 2 (rms norm,
     * active branch): da := s * (da - a * (a . da) / GEN_DA),
     * the transpose of the forward Jacobian s * (I - a a^T / D)
     * (the Jacobian is symmetric). */
    if (tr->abound == 1) {
        for (int k = 0; k < GEN_DA; k++)
            da[k] *= 1.0f - tr->a[k] * tr->a[k];
    } else if (tr->abound == 2 && tr->anorm_active) {
        float adot = 0.0f;
        for (int k = 0; k < GEN_DA; k++) adot += tr->a[k] * da[k];
        float coef = adot / (float)GEN_DA;
        for (int k = 0; k < GEN_DA; k++)
            da[k] = tr->anorm_scale * (da[k] - tr->a[k] * coef);
    }
    /* adapter (P2) and into the final workspace (P3) */
    {
        float *gwa = GEN_ADA_WA(gA);
        float *gba = GEN_ADA_BA(gA);
        const float *WA = GEN_ADA_WA(tA);
        for (int o = 0; o < GEN_DA; o++) {
            gba[o] += da[o];
            for (int k = 0; k < GEN_NB * GEN_D; k++)
                gwa[o * (GEN_NB * GEN_D) + k] += da[o] * tr->cm[k];
        }
        if (tr->cycles > 0 && tr->comm) {
            for (int b = 0; b < GEN_NB; b++)
                for (int k = 0; k < GEN_D; k++) {
                    float dcm = 0.0f;
                    for (int o = 0; o < GEN_DA; o++)
                        dcm += da[o] * WA[o * (GEN_NB * GEN_D)
                                          + b * GEN_D + k];
                    float per = dcm / (float)GEN_CELLS;
                    for (int c = 0; c < GEN_CELLS; c++)
                        ws->dW[(b * GEN_CELLS + c) * GEN_D + k] += per;
                }
        }
    }

    /* ---- cycles, descending (P4-P8) ---- */
    for (int t = tr->cycles - 1; t >= 0; t--) {
        memset(ws->dWp, 0, GEN_WSIZE * sizeof(float));
        if (tr->comm) {
            /* merge backward at t (P4, P7) and writers (P5) */
            for (int b = 0; b < GEN_NB; b++) {
                const float *mu = GEN_MU_BLK(tW, b);
                float dAv[2][GEN_D];
                memset(dAv, 0, sizeof dAv);
                /* the staged contributions do not depend on the
                 * cell; compute them once per block */
                float alc[GEN_D], arc[GEN_D];
                for (int k = 0; k < GEN_D; k++) {
                    alc[k] = tr->g[t][0][b][k] * tr->v[t][0][b][k];
                    arc[k] = tr->g[t][1][b][k] * tr->v[t][1][b][k];
                }
                for (int c = 0; c < GEN_CELLS; c++) {
                    float m0 = mu[c], mL = mu[64 + c], mR = mu[128 + c];
                    float mm = m0;
                    if (mL > mm) mm = mL;
                    if (mR > mm) mm = mR;
                    float e0 = expf(m0 - mm), eL = expf(mL - mm),
                          eR = expf(mR - mm);
                    float ssum = (e0 + eL) + eR;
                    float w0 = e0 / ssum, wL = eL / ssum,
                          wR = eR / ssum;
                    const float *dout =
                        ws->dW + (b * GEN_CELLS + c) * GEN_D;
                    const float *wsrc =
                        tr->W[t] + (b * GEN_CELLS + c) * GEN_D;
                    float *dprev =
                        ws->dWp + (b * GEN_CELLS + c) * GEN_D;
                    float dw0 = 0.0f, dwL = 0.0f, dwR = 0.0f;
                    for (int k = 0; k < GEN_D; k++) {
                        dw0 += dout[k] * wsrc[k];
                        dwL += dout[k] * alc[k];
                        dwR += dout[k] * arc[k];
                        dprev[k] += w0 * dout[k];
                        dAv[0][k] += wL * dout[k];
                        dAv[1][k] += wR * dout[k];
                    }
                    float tot = w0 * dw0 + wL * dwL + wR * dwR;
                    float *gmu = GEN_MU_BLK(gW, b);
                    gmu[c] += w0 * (dw0 - tot);
                    gmu[64 + c] += wL * (dwL - tot);
                    gmu[128 + c] += wR * (dwR - tot);
                }
                /* writers at cycle t, both sides (P5) */
                for (int side = 0; side < 2; side++) {
                    const float *vcc = GEN_VCC_BLK(tC, b);
                    const float *A = (side == 0) ? GEN_VCC_AL(vcc)
                                                 : GEN_VCC_AR(vcc);
                    const float *G = (side == 0) ? GEN_VCC_GL(vcc)
                                                 : GEN_VCC_GR(vcc);
                    float *gvcc = GEN_VCC_BLK(gC, b);
                    float *gA_ = (side == 0) ? GEN_VCC_AL(gvcc)
                                             : GEN_VCC_AR(gvcc);
                    float *gG_ = (side == 0) ? GEN_VCC_GL(gvcc)
                                             : GEN_VCC_GR(gvcc);
                    float *gg0 = (side == 0) ? GEN_VCC_G0L(gvcc)
                                             : GEN_VCC_G0R(gvcc);
                    const float *hb = tr->hbar[t][side][b];
                    const int T = tr->T[side];
                    float dhbar[GEN_DS];
                    for (int i = 0; i < GEN_DS; i++) dhbar[i] = 0.0f;
                    for (int k = 0; k < GEN_D; k++) {
                        float dv = dAv[side][k] * tr->g[t][side][b][k];
                        float dgp = dAv[side][k] * tr->v[t][side][b][k]
                                    * tr->g[t][side][b][k]
                                    * (1.0f - tr->g[t][side][b][k]);
                        gg0[k] += dgp;
                        for (int i = 0; i < GEN_DS; i++) {
                            gA_[k * GEN_DS + i] += dv * hb[i];
                            gG_[k * GEN_DS + i] += dgp * hb[i];
                            dhbar[i] += dv * A[k * GEN_DS + i]
                                        + dgp * G[k * GEN_DS + i];
                        }
                    }
                    float *dhb = DH(ws, t, side, b);
                    for (int s = 0; s < T; s++)
                        for (int i = 0; i < GEN_DS; i++)
                            dhb[s * GEN_DS + i] += dhbar[i] / (float)T;
                }
            }
        }
        /* hemisphere backward at cycle t (P5b, P6 sources, P9) */
        hemi_backward(gen_model_params_const(m, GEN_FAM_THETA_L),
                      tr, ws, t, 0, grads[GEN_FAM_THETA_L]);
        hemi_backward(gen_model_params_const(m, GEN_FAM_THETA_R),
                      tr, ws, t, 1, grads[GEN_FAM_THETA_R]);
        /* readers (P6): context gradients at cycle t flow into W_t */
        if (tr->comm && t >= 1) {
            for (int side = 0; side < 2; side++) {
                for (int b = 0; b < GEN_NB; b++) {
                    const float *vcc = GEN_VCC_BLK(tC, b);
                    const float *P = (side == 0) ? GEN_VCC_PWL(vcc)
                                                 : GEN_VCC_PWR(vcc);
                    float *gvcc = GEN_VCC_BLK(gC, b);
                    float *gP = (side == 0) ? GEN_VCC_PWL(gvcc)
                                            : GEN_VCC_PWR(gvcc);
                    const float *dc = DCTX(ws, t, side, b);
                    float mean[GEN_D];
                    for (int k = 0; k < GEN_D; k++) {
                        float acc = 0.0f;
                        for (int c = 0; c < GEN_CELLS; c++)
                            acc += tr->W[t][(b * GEN_CELLS + c) * GEN_D
                                            + k];
                        mean[k] = acc / (float)GEN_CELLS;
                    }
                    for (int i = 0; i < GEN_DS; i++) {
                        for (int k = 0; k < GEN_D; k++)
                            gP[i * GEN_D + k] += dc[i] * mean[k];
                    }
                    for (int k = 0; k < GEN_D; k++) {
                        float dm = 0.0f;
                        for (int i = 0; i < GEN_DS; i++)
                            dm += dc[i] * P[i * GEN_D + k];
                        float per = dm / (float)GEN_CELLS;
                        for (int c = 0; c < GEN_CELLS; c++)
                            ws->dWp[(b * GEN_CELLS + c) * GEN_D + k]
                                += per;
                    }
                }
            }
        }
        /* dWp is now the complete dW_t; it becomes the next dW */
        float *tmp = ws->dW;
        ws->dW = ws->dWp;
        ws->dWp = tmp;
    }
    return loss;
}

void gen_backward(const gen_model *m, const gen_config *cfg,
                  const gen_example *ex,
                  float *grads[GEN_FAM_COUNT]) {
    float *tmp[GEN_FAM_COUNT];
    float *own[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        own[f] = NULL;
        if (grads[f]) {
            tmp[f] = grads[f];
        } else {
            own[f] = (float *)calloc(gen_model_family_count(f),
                                     sizeof(float));
            tmp[f] = own[f];
        }
    }
    gen_bwd_ws *ws = ws_create();
    if (ws) {
        backward_ws(m, cfg, ex, tmp, ws);
        ws_free(ws);
    }
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(own[f]);
}

float gen_batch_grad(const gen_model *m, const gen_config *cfg,
                     const gen_example *batch, size_t n,
                     float *grads_out[GEN_FAM_COUNT]) {
    float *acc[GEN_FAM_COUNT];
    float *one[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        acc[f] = (float *)calloc(gen_model_family_count(f),
                                 sizeof(float));
        one[f] = (float *)calloc(gen_model_family_count(f),
                                 sizeof(float));
    }
    gen_bwd_ws *ws = ws_create();
    float total = 0.0f;
    if (ws) {
        for (size_t i = 0; i < n; i++) {
            total += backward_ws(m, cfg, &batch[i], one, ws);
            for (int f = 0; f < GEN_FAM_COUNT; f++) {
                size_t cnt = gen_model_family_count(f);
                for (size_t k = 0; k < cnt; k++) acc[f][k] += one[f][k];
            }
        }
        ws_free(ws);
    }
    if (n > 0) {
        for (int f = 0; f < GEN_FAM_COUNT; f++) {
            size_t cnt = gen_model_family_count(f);
            if (grads_out[f])
                for (size_t k = 0; k < cnt; k++)
                    grads_out[f][k] = acc[f][k] / (float)n;
        }
        total /= (float)n;
    }
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        free(acc[f]);
        free(one[f]);
    }
    return total;
}

/* ---------------- finite differences ---------------- */

static float batch_loss(gen_model *m, const gen_config *cfg,
                        const gen_example *batch, size_t n,
                        gen_trace *tr) {
    float total = 0.0f;
    for (size_t i = 0; i < n; i++)
        total += gen_trace_forward(m, cfg, &batch[i], tr);
    return n ? total / (float)n : 0.0f;
}

float gen_fd_param(gen_model *m, const gen_config *cfg,
                   const gen_example *batch, size_t n,
                   int family, size_t index, float eps) {
    float *p = gen_model_params(m, family);
    float orig = p[index];
    gen_trace *tr = gen_trace_create();
    p[index] = orig + eps;
    float lp = batch_loss(m, cfg, batch, n, tr);
    p[index] = orig - eps;
    float lm = batch_loss(m, cfg, batch, n, tr);
    p[index] = orig; /* restored bit-exactly */
    gen_trace_free(tr);
    return (lp - lm) / (2.0f * eps);
}

/* ---------------- optimizer and policy ---------------- */

void gen_opt_init(gen_opt *o, const int trainable[GEN_FAM_COUNT],
                  const float lr[GEN_FAM_COUNT]) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        o->lr[f] = lr[f];
        o->has_state[f] = trainable[f] ? 1 : 0;
    }
}

void gen_opt_candidate(const gen_model *start, const gen_opt *o,
                       float *const grads[GEN_FAM_COUNT],
                       gen_model *candidate) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        const float *s = gen_model_params_const(start, f);
        float *c = gen_model_params(candidate, f);
        size_t cnt = gen_model_family_count(f);
        if (o->has_state[f]) {
            float lr = o->lr[f];
            for (size_t k = 0; k < cnt; k++)
                c[k] = s[k] - lr * grads[f][k];
        } else {
            memcpy(c, s, cnt * sizeof(float)); /* frozen: identity */
        }
    }
}

int gen_policy_derive(gen_policy *p, const gen_config *cfg) {
    for (int f = 0; f < GEN_FAM_COUNT; f++) p->trainable[f] = 1;
    switch (p->freeze_config) {
    case GEN_CFG_F1:
        p->trainable[GEN_FAM_THETA_MCORE] = 0;
        /* A-21: the adapter's place in F1 is configuration. */
        p->trainable[GEN_FAM_THETA_A] =
            cfg->adapter_trainable_in_f1 ? 1 : 0;
        break;
    case GEN_CFG_F2:
        break;
    case GEN_CFG_F3:
        p->trainable[GEN_FAM_THETA_L] = 0;
        p->trainable[GEN_FAM_THETA_R] = 0;
        break;
    case GEN_CFG_F4:
        /* communication disabled; trainable set is the policy's own
         * choice among the remaining families (all, by default). */
        break;
    default:
        return -1;
    }
    return 0;
}
