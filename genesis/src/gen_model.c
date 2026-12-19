/* Genesis miniature: RNG, model storage, initialization, digests,
 * checkpoints. See gen_genesis.h and genesis/docs/SHAPE-INVENTORY.md. */
#include "genesis/gen_genesis.h"
#include "gen_internal.h"

#include "mjolnir/mj_hash.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- RNG: splitmix64 ---------------- */

void gen_rng_seed(gen_rng *r, uint64_t seed) { r->s = seed; }

uint64_t gen_rng_next(gen_rng *r) {
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

float gen_rng_uniform(gen_rng *r) {
    /* top 24 bits -> [0,1), exactly representable steps in FP32 */
    return (float)(gen_rng_next(r) >> 40) * (1.0f / 16777216.0f);
}

float gen_rng_xavier(gen_rng *r, float bound) {
    return (2.0f * gen_rng_uniform(r) - 1.0f) * bound;
}

/* ---------------- config ---------------- */

void gen_config_init(gen_config *c) {
    c->workspace_persistent = 0;    /* A-19: stateless (adopted) */
    c->adapter_trainable_in_f1 = 1; /* A-21: thetaA trainable (adopted) */
    c->cycles = GEN_CYCLES;
    c->comm_disabled = 0;
    c->abort_after_cycle = -1;
    c->adapter_bound_diag = 0; /* Crew GH diagnostic; off by default */
}

int gen_logical_block_layer(int l_phys, int b) {
    if (l_phys < 1 || b < 0 || b >= GEN_NB) return -1;
    int e = ((b + 1) * l_phys) / GEN_NB - 1;
    if (e < 0) e = 0;
    if (e > l_phys - 1) e = l_phys - 1;
    return e;
}

/* ---------------- model storage ---------------- */

struct gen_model {
    float *fam[GEN_FAM_COUNT];
};

static const size_t gen_counts[GEN_FAM_COUNT] = {
    GEN_COUNT_THETA_L, GEN_COUNT_THETA_R, GEN_COUNT_THETA_C,
    GEN_COUNT_THETA_W, GEN_COUNT_THETA_A, GEN_COUNT_THETA_MCORE
};

size_t gen_model_family_count(int family) {
    if (family < 0 || family >= GEN_FAM_COUNT) return 0;
    return gen_counts[family];
}

size_t gen_model_total_count(void) {
    size_t t = 0;
    for (int f = 0; f < GEN_FAM_COUNT; f++) t += gen_counts[f];
    return t;
}

gen_model *gen_model_create(void) {
    /* The layout must reproduce the inventory exactly (595,712). */
    if (gen_model_total_count() != GEN_COUNT_TOTAL) return NULL;
    if (GEN_V * GEN_DS + GEN_TMAX * GEN_DS + GEN_NB * 2112
        != GEN_COUNT_THETA_L) return NULL;
    if (GEN_NB * 49664 != GEN_COUNT_THETA_C) return NULL;
    if (GEN_NB * 192 != GEN_COUNT_THETA_W) return NULL;
    if (GEN_DA * (GEN_NB * GEN_D) + GEN_DA != GEN_COUNT_THETA_A)
        return NULL;
    if (GEN_V * GEN_DM + GEN_HM * (GEN_DM + GEN_DA) + GEN_HM
        + GEN_V * GEN_HM + GEN_V != GEN_COUNT_THETA_MCORE) return NULL;
    gen_model *m = (gen_model *)calloc(1, sizeof(*m));
    if (!m) return NULL;
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        m->fam[f] = (float *)calloc(gen_counts[f], sizeof(float));
        if (!m->fam[f]) {
            gen_model_free(m);
            return NULL;
        }
    }
    return m;
}

void gen_model_free(gen_model *m) {
    if (!m) return;
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(m->fam[f]);
    free(m);
}

float *gen_model_params(gen_model *m, int family) {
    if (!m || family < 0 || family >= GEN_FAM_COUNT) return NULL;
    return m->fam[family];
}

const float *gen_model_params_const(const gen_model *m, int family) {
    if (!m || family < 0 || family >= GEN_FAM_COUNT) return NULL;
    return m->fam[family];
}

/* ---------------- initialization (charter S2) ---------------- */

static float xavier_bound(int fan_in, int fan_out) {
    return sqrtf(6.0f / (float)(fan_in + fan_out));
}

static void fill_xavier(gen_rng *r, float *p, size_t n, float bound) {
    for (size_t i = 0; i < n; i++) p[i] = gen_rng_xavier(r, bound);
}

static void init_hemi(gen_rng *r, float *fam) {
    const int d = GEN_DS;
    fill_xavier(r, GEN_HEMI_E(fam), (size_t)GEN_V * d,
                xavier_bound(GEN_V, d));
    fill_xavier(r, GEN_HEMI_PE(fam), (size_t)GEN_TMAX * d,
                xavier_bound(GEN_TMAX, d));
    for (int b = 0; b < GEN_NB; b++) {
        float *blk = GEN_HEMI_BLK(fam, b);
        float bd = xavier_bound(d, d);
        fill_xavier(r, GEN_BLK_W1(blk), (size_t)d * d, bd);
        fill_xavier(r, GEN_BLK_W2(blk), (size_t)d * d, bd);
        /* b1, b2 stay zero (calloc) */
    }
}

void gen_model_init(gen_model *m, gen_rng *rng) {
    init_hemi(rng, m->fam[GEN_FAM_THETA_L]);
    init_hemi(rng, m->fam[GEN_FAM_THETA_R]);
    float *tc = m->fam[GEN_FAM_THETA_C];
    for (int b = 0; b < GEN_NB; b++) {
        float *blk = GEN_VCC_BLK(tc, b);
        float bw = xavier_bound(GEN_D, GEN_DS);
        fill_xavier(rng, GEN_VCC_AL(blk), (size_t)GEN_D * GEN_DS, bw);
        fill_xavier(rng, GEN_VCC_AR(blk), (size_t)GEN_D * GEN_DS, bw);
        /* gates: Xavier scaled by 0.1, biases zero (charter S2) */
        fill_xavier(rng, GEN_VCC_GL(blk), (size_t)GEN_D * GEN_DS,
                    0.1f * bw);
        fill_xavier(rng, GEN_VCC_GR(blk), (size_t)GEN_D * GEN_DS,
                    0.1f * bw);
        float br = xavier_bound(GEN_DS, GEN_D);
        fill_xavier(rng, GEN_VCC_PWL(blk), (size_t)GEN_DS * GEN_D, br);
        fill_xavier(rng, GEN_VCC_PWR(blk), (size_t)GEN_DS * GEN_D, br);
    }
    /* thetaW merge logits stay zero: initial merge is exactly
     * (1/3, 1/3, 1/3) per cell (charter S2). */
    float *ta = m->fam[GEN_FAM_THETA_A];
    fill_xavier(rng, GEN_ADA_WA(ta), (size_t)GEN_DA * (GEN_NB * GEN_D),
                0.1f * xavier_bound(GEN_NB * GEN_D, GEN_DA));
    /* b_A stays zero. */
    float *tm = m->fam[GEN_FAM_THETA_MCORE];
    fill_xavier(rng, GEN_MC_EM(tm), (size_t)GEN_V * GEN_DM,
                xavier_bound(GEN_V, GEN_DM));
    fill_xavier(rng, GEN_MC_W1(tm), (size_t)GEN_HM * (GEN_DM + GEN_DA),
                xavier_bound(GEN_DM + GEN_DA, GEN_HM));
    fill_xavier(rng, GEN_MC_W2(tm), (size_t)GEN_V * GEN_HM,
                xavier_bound(GEN_HM, GEN_V));
    /* b_M1, b_M2 stay zero. */
}

/* ---------------- digests ---------------- */

void gen_model_digest(const gen_model *m, int family, char out[65]) {
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    if (family >= 0) {
        mj_sha256_update(&c, m->fam[family],
                         gen_counts[family] * sizeof(float));
    } else {
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            mj_sha256_update(&c, m->fam[f],
                             gen_counts[f] * sizeof(float));
    }
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[dig[i] >> 4];
        out[2 * i + 1] = hexd[dig[i] & 15];
    }
    out[64] = '\0';
}

void gen_model_digest_file(const char *path, char out[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        out[0] = '\0';
        return;
    }
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    uint8_t buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        mj_sha256_update(&c, buf, n);
    fclose(f);
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[dig[i] >> 4];
        out[2 * i + 1] = hexd[dig[i] & 15];
    }
    out[64] = '\0';
}

/* ---------------- checkpoints ("GNCK1") ---------------- */

#define GEN_CKPT_MAGIC "GNCK1"
#define GEN_CKPT_VERSION 1u

int gen_checkpoint_save(const gen_model *m, const void *extra,
                        size_t extra_len, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int rc = -1;
    uint32_t ver = GEN_CKPT_VERSION;
    uint64_t elen = (uint64_t)extra_len;
    if (fwrite(GEN_CKPT_MAGIC, 1, 5, f) != 5) goto done;
    if (fwrite(&ver, sizeof ver, 1, f) != 1) goto done;
    for (int fam = 0; fam < GEN_FAM_COUNT; fam++) {
        uint64_t cnt = (uint64_t)gen_counts[fam];
        if (fwrite(&cnt, sizeof cnt, 1, f) != 1) goto done;
        if (fwrite(m->fam[fam], sizeof(float), gen_counts[fam], f)
            != gen_counts[fam]) goto done;
    }
    if (fwrite(&elen, sizeof elen, 1, f) != 1) goto done;
    if (elen > 0 && fwrite(extra, 1, (size_t)elen, f) != (size_t)elen)
        goto done;
    {
        int cres = fclose(f);
        f = NULL;
        if (cres == 0) rc = 0;
    }
done:
    if (f) fclose(f);
    return rc;
}

int gen_checkpoint_load(gen_model *m, void *extra, size_t extra_cap,
                        size_t *extra_len, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int rc = -1;
    char magic[5];
    uint32_t ver = 0;
    if (fread(magic, 1, 5, f) != 5) goto done;
    if (memcmp(magic, GEN_CKPT_MAGIC, 5) != 0) goto done;
    if (fread(&ver, sizeof ver, 1, f) != 1) goto done;
    if (ver != GEN_CKPT_VERSION) goto done;
    for (int fam = 0; fam < GEN_FAM_COUNT; fam++) {
        uint64_t cnt = 0;
        if (fread(&cnt, sizeof cnt, 1, f) != 1) goto done;
        if (cnt != (uint64_t)gen_counts[fam]) goto done;
        if (fread(m->fam[fam], sizeof(float), gen_counts[fam], f)
            != gen_counts[fam]) goto done;
    }
    {
        uint64_t elen = 0;
        if (fread(&elen, sizeof elen, 1, f) != 1) goto done;
        if (elen > (uint64_t)extra_cap) goto done;
        if (elen > 0 && fread(extra, 1, (size_t)elen, f) != (size_t)elen)
            goto done;
        if (extra_len) *extra_len = (size_t)elen;
    }
    rc = 0;
done:
    fclose(f);
    return rc;
}
