/* Genesis miniature: Variant E, the conventional control
 * (SHAPE-INVENTORY.md S10). A single-stream residual-MLP network,
 * width 184, 8 blocks of the same block form as the hemispheres,
 * token + position embeddings, output head. 597,760 parameters
 * (+0.34% vs the miniature's 595,712, inside the +/-5% band).
 * It has no hemispheres, workspace, or bridges. */
#include "genesis/gen_genesis.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GE_D 184
#define GE_BLOCKS 8

struct gen_model_e {
    float *E;    /* [V][GE_D] */
    float *PE;   /* [TMAX][GE_D] */
    float *W1;   /* [GE_BLOCKS][GE_D][GE_D] */
    float *b1;
    float *W2;
    float *b2;
    float *head; /* [V][GE_D] */
    float *hb;   /* [V] head bias */
};

size_t gen_e_count(void) {
    return (size_t)GEN_V * GE_D + (size_t)GEN_TMAX * GE_D
           + (size_t)GE_BLOCKS * (2 * GE_D * GE_D + 2 * GE_D)
           + (size_t)GEN_V * GE_D + GEN_V;
}

gen_model_e *gen_e_create(void) {
    if (gen_e_count() != GEN_COUNT_VARIANT_E) return NULL;
    gen_model_e *m = (gen_model_e *)calloc(1, sizeof(*m));
    if (!m) return NULL;
    size_t nb = (size_t)GE_BLOCKS * GE_D * GE_D;
    size_t nv = (size_t)GE_BLOCKS * GE_D;
    m->E = (float *)calloc((size_t)GEN_V * GE_D, sizeof(float));
    m->PE = (float *)calloc((size_t)GEN_TMAX * GE_D, sizeof(float));
    m->W1 = (float *)calloc(nb, sizeof(float));
    m->W2 = (float *)calloc(nb, sizeof(float));
    m->b1 = (float *)calloc(nv, sizeof(float));
    m->b2 = (float *)calloc(nv, sizeof(float));
    m->head = (float *)calloc((size_t)GEN_V * GE_D, sizeof(float));
    m->hb = (float *)calloc(GEN_V, sizeof(float));
    if (!m->E || !m->PE || !m->W1 || !m->W2 || !m->b1 || !m->b2
        || !m->head || !m->hb) {
        gen_e_free(m);
        return NULL;
    }
    return m;
}

void gen_e_free(gen_model_e *m) {
    if (!m) return;
    free(m->E); free(m->PE); free(m->W1); free(m->W2);
    free(m->b1); free(m->b2); free(m->head); free(m->hb);
    free(m);
}

static float xb(int fan_in, int fan_out) {
    return sqrtf(6.0f / (float)(fan_in + fan_out));
}

void gen_e_init(gen_model_e *m, gen_rng *rng) {
    float b;
    b = xb(GEN_V, GE_D);
    for (size_t i = 0; i < (size_t)GEN_V * GE_D; i++)
        m->E[i] = gen_rng_xavier(rng, b);
    b = xb(GEN_TMAX, GE_D);
    for (size_t i = 0; i < (size_t)GEN_TMAX * GE_D; i++)
        m->PE[i] = gen_rng_xavier(rng, b);
    b = xb(GE_D, GE_D);
    for (size_t i = 0; i < (size_t)GE_BLOCKS * GE_D * GE_D; i++) {
        m->W1[i] = gen_rng_xavier(rng, b);
        m->W2[i] = gen_rng_xavier(rng, b);
    }
    b = xb(GE_D, GEN_V);
    for (size_t i = 0; i < (size_t)GEN_V * GE_D; i++)
        m->head[i] = gen_rng_xavier(rng, b);
}

/* Forward through the stream; when grads are wanted, the caller
 * passes trace buffers. This reference implementation recomputes
 * activations inside the training step instead (small and exact). */
static void e_forward(const gen_model_e *m, const int32_t *seq, int T,
                      float *logits, float *pooled) {
    float h[GEN_TMAX * GE_D];
    float act[GEN_TMAX * GE_D];
    float out[GEN_TMAX * GE_D];
    for (int s = 0; s < T; s++)
        for (int i = 0; i < GE_D; i++)
            h[s * GE_D + i] = m->E[seq[s] * GE_D + i]
                              + m->PE[s * GE_D + i];
    for (int b = 0; b < GE_BLOCKS; b++) {
        const float *W1 = m->W1 + (size_t)b * GE_D * GE_D;
        const float *b1 = m->b1 + (size_t)b * GE_D;
        const float *W2 = m->W2 + (size_t)b * GE_D * GE_D;
        const float *b2 = m->b2 + (size_t)b * GE_D;
        for (int s = 0; s < T; s++)
            for (int j = 0; j < GE_D; j++) {
                float acc = b1[j];
                for (int i = 0; i < GE_D; i++)
                    acc += W1[j * GE_D + i] * h[s * GE_D + i];
                act[s * GE_D + j] = tanhf(acc);
            }
        for (int s = 0; s < T; s++)
            for (int j = 0; j < GE_D; j++) {
                float acc = h[s * GE_D + j] + b2[j];
                for (int k = 0; k < GE_D; k++)
                    acc += W2[j * GE_D + k] * act[s * GE_D + k];
                out[s * GE_D + j] = acc;
            }
        memcpy(h, out, (size_t)T * GE_D * sizeof(float));
    }
    for (int i = 0; i < GE_D; i++) {
        float acc = 0.0f;
        for (int s = 0; s < T; s++) acc += h[s * GE_D + i];
        pooled[i] = acc / (float)T;
    }
    for (int v = 0; v < GEN_V; v++) {
        float acc = m->hb[v];
        for (int i = 0; i < GE_D; i++)
            acc += m->head[v * GE_D + i] * pooled[i];
        logits[v] = acc;
    }
}

static float ce(const float *logits, int target) {
    float mx = logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (logits[v] > mx) mx = logits[v];
    float sum = 0.0f;
    for (int v = 0; v < GEN_V; v++) sum += expf(logits[v] - mx);
    return (mx + logf(sum)) - logits[target];
}

float gen_e_loss(const gen_model_e *m, const int32_t *seq, int T,
                 int target) {
    float logits[GEN_V];
    float pooled[GE_D];
    e_forward(m, seq, T, logits, pooled);
    return ce(logits, target);
}

int gen_e_predict(const gen_model_e *m, const int32_t *seq, int T) {
    float logits[GEN_V];
    float pooled[GE_D];
    e_forward(m, seq, T, logits, pooled);
    int am = 0;
    for (int v = 1; v < GEN_V; v++)
        if (logits[v] > logits[am]) am = v;
    return am;
}

void gen_e_train_step(gen_model_e *m, const int32_t *seq, int T,
                      int target, float lr) {
    /* Forward with activations kept, then an exact SGD step. */
    float h[GE_BLOCKS + 1][GEN_TMAX * GE_D];
    float act[GE_BLOCKS][GEN_TMAX * GE_D];
    float logits[GEN_V];
    float pooled[GE_D];
    for (int s = 0; s < T; s++)
        for (int i = 0; i < GE_D; i++)
            h[0][s * GE_D + i] = m->E[seq[s] * GE_D + i]
                                 + m->PE[s * GE_D + i];
    for (int b = 0; b < GE_BLOCKS; b++) {
        const float *W1 = m->W1 + (size_t)b * GE_D * GE_D;
        const float *b1 = m->b1 + (size_t)b * GE_D;
        const float *W2 = m->W2 + (size_t)b * GE_D * GE_D;
        const float *b2 = m->b2 + (size_t)b * GE_D;
        for (int s = 0; s < T; s++)
            for (int j = 0; j < GE_D; j++) {
                float acc = b1[j];
                for (int i = 0; i < GE_D; i++)
                    acc += W1[j * GE_D + i] * h[b][s * GE_D + i];
                act[b][s * GE_D + j] = tanhf(acc);
            }
        for (int s = 0; s < T; s++)
            for (int j = 0; j < GE_D; j++) {
                float acc = h[b][s * GE_D + j] + b2[j];
                for (int k = 0; k < GE_D; k++)
                    acc += W2[j * GE_D + k] * act[b][s * GE_D + k];
                h[b + 1][s * GE_D + j] = acc;
            }
    }
    for (int i = 0; i < GE_D; i++) {
        float acc = 0.0f;
        for (int s = 0; s < T; s++) acc += h[GE_BLOCKS][s * GE_D + i];
        pooled[i] = acc / (float)T;
    }
    for (int v = 0; v < GEN_V; v++) {
        float acc = m->hb[v];
        for (int i = 0; i < GE_D; i++)
            acc += m->head[v * GE_D + i] * pooled[i];
        logits[v] = acc;
    }
    float mx = logits[0];
    for (int v = 1; v < GEN_V; v++)
        if (logits[v] > mx) mx = logits[v];
    float sum = 0.0f;
    float dlog[GEN_V];
    for (int v = 0; v < GEN_V; v++) {
        dlog[v] = expf(logits[v] - mx);
        sum += dlog[v];
    }
    for (int v = 0; v < GEN_V; v++) dlog[v] /= sum;
    dlog[target] -= 1.0f;
    float dpooled[GE_D];
    for (int i = 0; i < GE_D; i++) dpooled[i] = 0.0f;
    for (int v = 0; v < GEN_V; v++) {
        m->hb[v] -= lr * dlog[v];
        for (int i = 0; i < GE_D; i++) {
            dpooled[i] += dlog[v] * m->head[v * GE_D + i];
            m->head[v * GE_D + i] -= lr * dlog[v] * pooled[i];
        }
    }
    float dh[GEN_TMAX * GE_D];
    float dact[GEN_TMAX * GE_D];
    for (int s = 0; s < T; s++)
        for (int i = 0; i < GE_D; i++)
            dh[s * GE_D + i] = dpooled[i] / (float)T;
    for (int b = GE_BLOCKS - 1; b >= 0; b--) {
        float *W1 = m->W1 + (size_t)b * GE_D * GE_D;
        float *b1 = m->b1 + (size_t)b * GE_D;
        float *W2 = m->W2 + (size_t)b * GE_D * GE_D;
        float *b2 = m->b2 + (size_t)b * GE_D;
        for (int s = 0; s < T; s++)
            for (int k = 0; k < GE_D; k++) {
                float acc = 0.0f;
                for (int j = 0; j < GE_D; j++)
                    acc += dh[s * GE_D + j] * W2[j * GE_D + k];
                dact[s * GE_D + k] = acc;
            }
        for (int j = 0; j < GE_D; j++) {
            float sb = 0.0f;
            for (int s = 0; s < T; s++) sb += dh[s * GE_D + j];
            b2[j] -= lr * sb;
            for (int k = 0; k < GE_D; k++) {
                float acc = 0.0f;
                for (int s = 0; s < T; s++)
                    acc += dh[s * GE_D + j] * act[b][s * GE_D + k];
                W2[j * GE_D + k] -= lr * acc;
            }
        }
        float dpre[GEN_TMAX * GE_D];
        for (int s = 0; s < T; s++)
            for (int k = 0; k < GE_D; k++)
                dpre[s * GE_D + k] = dact[s * GE_D + k]
                    * (1.0f - act[b][s * GE_D + k]
                       * act[b][s * GE_D + k]);
        float dhin[GEN_TMAX * GE_D];
        for (int s = 0; s < T; s++)
            for (int i = 0; i < GE_D; i++) {
                float acc = dh[s * GE_D + i];
                for (int k = 0; k < GE_D; k++)
                    acc += dpre[s * GE_D + k] * W1[k * GE_D + i];
                dhin[s * GE_D + i] = acc;
            }
        for (int k = 0; k < GE_D; k++) {
            float sb = 0.0f;
            for (int s = 0; s < T; s++) sb += dpre[s * GE_D + k];
            b1[k] -= lr * sb;
            for (int i = 0; i < GE_D; i++) {
                float acc = 0.0f;
                for (int s = 0; s < T; s++)
                    acc += dpre[s * GE_D + k] * h[b][s * GE_D + i];
                W1[k * GE_D + i] -= lr * acc;
            }
        }
        memcpy(dh, dhin, (size_t)T * GE_D * sizeof(float));
    }
    for (int s = 0; s < T; s++)
        for (int i = 0; i < GE_D; i++) {
            m->E[seq[s] * GE_D + i] -= lr * dh[s * GE_D + i];
            m->PE[s * GE_D + i] -= lr * dh[s * GE_D + i];
        }
}
