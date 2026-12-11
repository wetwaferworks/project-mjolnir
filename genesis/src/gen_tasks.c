/* Genesis miniature: controlled task generators (charter S3),
 * version GEN_TASK_GEN_VERSION. Fixed seeded generators:
 *
 * T1 symbol continuation: a seeded order-1 Markov chain over V=128
 * (each symbol's successor distribution is a seeded sparse mix);
 * the sequence is a walk, the target is the next symbol.
 * T2 split information: shared filler from the T1 chain; positions
 * 1 and T-2 are designated. The left view carries p at position 1
 * and a mask symbol at T-2; the right view carries a mask at 1 and
 * q at T-2; the shared sequence carries the mask at both. Target =
 * (p + q) mod V. Neither view, nor the shared sequence, determines
 * the target.
 * T3 counting: position 0 is the query symbol; the remainder is
 * uniform random symbols; target = count of the query symbol in the
 * remainder (a label in 0..T-1, hence in 0..31 for T <= 32). */
#include "genesis/gen_tasks.h"
#include "gen_internal.h"

#include <stdlib.h>
#include <string.h>

#define GEN_MASK_TOKEN 0

int gen_dataset_generate(gen_dataset *ds, int task, int split,
                         size_t n, int T, uint64_t seed) {
    (void)split;
    if (!ds || T < 4 || T > GEN_TMAX || n == 0) return -1;
    /* chain tables from a fixed generator seed */
    static int32_t next1[GEN_V], next2[GEN_V];
    static int ready = 0;
    if (!ready) {
        gen_rng cr;
        gen_rng_seed(&cr, 0xC0FFEE11ull);
        int32_t perm[GEN_V];
        for (int i = 0; i < GEN_V; i++) perm[i] = i;
        for (int i = GEN_V - 1; i > 0; i--) {
            int j = (int)(gen_rng_next(&cr) % (uint64_t)(i + 1));
            int32_t tmp = perm[i];
            perm[i] = perm[j];
            perm[j] = tmp;
        }
        for (int i = 0; i < GEN_V; i++) {
            next1[i] = perm[i];
            next2[i] = (int32_t)(gen_rng_next(&cr) % GEN_V);
        }
        ready = 1;
    }
    ds->ex = (gen_example *)calloc(n, sizeof(gen_example));
    /* T2 needs three arrays per example; others one */
    size_t arrays = (task == GEN_TASK_T2) ? 3 : 1;
    ds->storage = (int32_t *)calloc(n * arrays * (size_t)T,
                                    sizeof(int32_t));
    if (!ds->ex || !ds->storage) {
        free(ds->ex);
        free(ds->storage);
        ds->ex = NULL;
        ds->storage = NULL;
        return -1;
    }
    ds->n = n;
    ds->T = T;
    gen_rng rng;
    gen_rng_seed(&rng, seed);
    for (size_t i = 0; i < n; i++) {
        int32_t *x = ds->storage + i * arrays * (size_t)T;
        gen_example *e = &ds->ex[i];
        e->x = x;
        e->T = T;
        e->xL = NULL;
        e->xR = NULL;
        if (task == GEN_TASK_T1) {
            int32_t cur = (int32_t)(gen_rng_next(&rng) % GEN_V);
            for (int s = 0; s < T; s++) {
                x[s] = cur;
                uint64_t u = gen_rng_next(&rng) % 4;
                cur = (u == 0) ? next2[cur] : next1[cur];
            }
            e->target = cur;
        } else if (task == GEN_TASK_T3) {
            int32_t q = (int32_t)(gen_rng_next(&rng) % GEN_V);
            x[0] = q;
            int count = 0;
            for (int s = 1; s < T; s++) {
                x[s] = (int32_t)(gen_rng_next(&rng) % GEN_V);
                if (x[s] == q) count++;
            }
            e->target = count; /* 0..T-1 <= 31 < GEN_V */
        } else if (task == GEN_TASK_T2) {
            int32_t *xL = x + T;
            int32_t *xR = x + 2 * T;
            int32_t cur = (int32_t)(gen_rng_next(&rng) % GEN_V);
            for (int s = 0; s < T; s++) {
                x[s] = cur;
                uint64_t u = gen_rng_next(&rng) % 4;
                cur = (u == 0) ? next2[cur] : next1[cur];
            }
            int32_t p = (int32_t)(gen_rng_next(&rng) % GEN_V);
            int32_t q = (int32_t)(gen_rng_next(&rng) % GEN_V);
            memcpy(xL, x, (size_t)T * sizeof(int32_t));
            memcpy(xR, x, (size_t)T * sizeof(int32_t));
            x[1] = GEN_MASK_TOKEN;
            x[T - 2] = GEN_MASK_TOKEN;
            xL[1] = p;
            xL[T - 2] = GEN_MASK_TOKEN;
            xR[1] = GEN_MASK_TOKEN;
            xR[T - 2] = q;
            e->xL = xL;
            e->xR = xR;
            e->target = (p + q) % GEN_V;
        } else {
            free(ds->ex);
            free(ds->storage);
            ds->ex = NULL;
            ds->storage = NULL;
            return -1;
        }
    }
    return 0;
}

void gen_dataset_free(gen_dataset *ds) {
    if (!ds) return;
    free(ds->ex);
    free(ds->storage);
    ds->ex = NULL;
    ds->storage = NULL;
    ds->n = 0;
}

void gen_dataset_eval(const gen_model *m, const gen_config *cfg,
                      const gen_dataset *ds, float *loss_out,
                      float *acc_out) {
    gen_trace *tr = gen_trace_create();
    double loss = 0.0;
    size_t correct = 0;
    for (size_t i = 0; i < ds->n; i++) {
        float l = gen_trace_forward(m, cfg, &ds->ex[i], tr);
        loss += l;
        int am = 0;
        for (int v = 1; v < GEN_V; v++)
            if (tr->logits[v] > tr->logits[am]) am = v;
        if (am == ds->ex[i].target) correct++;
    }
    gen_trace_free(tr);
    if (loss_out) *loss_out = (float)(loss / (double)ds->n);
    if (acc_out) *acc_out = (float)correct / (float)ds->n;
}

void gen_dataset_eval_e(const gen_model_e *m, const gen_dataset *ds,
                        int task, float *loss_out, float *acc_out) {
    double loss = 0.0;
    size_t correct = 0;
    for (size_t i = 0; i < ds->n; i++) {
        const gen_example *e = &ds->ex[i];
        int32_t seq[GEN_TMAX];
        int T = e->T;
        if (task == GEN_TASK_T2 && e->xL && e->xR) {
            /* the control sees both views in one stream: the first
             * half from the left view, the second from the right, so
             * both p and q are present in its single input. */
            int half = e->T / 2;
            memcpy(seq, e->xL, (size_t)half * sizeof(int32_t));
            memcpy(seq + half, e->xR + half,
                   (size_t)(e->T - half) * sizeof(int32_t));
        } else {
            memcpy(seq, e->x, (size_t)e->T * sizeof(int32_t));
        }
        loss += gen_e_loss(m, seq, T, e->target);
        if (gen_e_predict(m, seq, T) == e->target) correct++;
    }
    if (loss_out) *loss_out = (float)(loss / (double)ds->n);
    if (acc_out) *acc_out = (float)correct / (float)ds->n;
}
