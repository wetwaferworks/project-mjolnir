/* Genesis miniature: private parameter-layout offsets.
 * The layout is the one counted in genesis/docs/SHAPE-INVENTORY.md;
 * gen_model_create verifies the totals against the header constants. */
#ifndef GEN_INTERNAL_H
#define GEN_INTERNAL_H

#include "genesis/gen_genesis.h"

/* Hemisphere family layout (thetaL and thetaR share the form):
 *   E  [V][d]            at 0
 *   PE [TMAX][d]         at V*d
 *   block b (2112 each)  at V*d + TMAX*d + b*2112:
 *     W1 [d][d] +0, b1 [d] +1024, W2 [d][d] +1056, b2 [d] +2080 */
#define GEN_HEMI_E(fam) (fam)
#define GEN_HEMI_PE(fam) ((fam) + GEN_V * GEN_DS)
#define GEN_HEMI_BLK(fam, b) \
    ((fam) + GEN_V * GEN_DS + GEN_TMAX * GEN_DS + (b) * 2112)
#define GEN_BLK_W1(blk) (blk)
#define GEN_BLK_B1(blk) ((blk) + 1024)
#define GEN_BLK_W2(blk) ((blk) + 1056)
#define GEN_BLK_B2(blk) ((blk) + 2080)

/* thetaC layout, per block b (49664 each):
 *   A_L [D][d] +0, G_L [D][d] +8192, g0_L [D] +16384,
 *   A_R +16640, G_R +24832, g0_R +33024,
 *   P_WL [d][D] +33280, P_WR [d][D] +41472 */
#define GEN_VCC_BLK(fam, b) ((fam) + (b) * 49664)
#define GEN_VCC_AL(blk) (blk)
#define GEN_VCC_GL(blk) ((blk) + 8192)
#define GEN_VCC_G0L(blk) ((blk) + 16384)
#define GEN_VCC_AR(blk) ((blk) + 16640)
#define GEN_VCC_GR(blk) ((blk) + 24832)
#define GEN_VCC_G0R(blk) ((blk) + 33024)
#define GEN_VCC_PWL(blk) ((blk) + 33280)
#define GEN_VCC_PWR(blk) ((blk) + 41472)

/* thetaW layout, per block b (192 each): mu0 +0, muL +64, muR +128. */
#define GEN_MU_BLK(fam, b) ((fam) + (b) * 192)

/* thetaA layout: W_A [d_A][NB*D] at 0 (row o at o*(NB*D)), b_A at
 * d_A*NB*D. */
#define GEN_ADA_WA(fam) (fam)
#define GEN_ADA_BA(fam) ((fam) + GEN_DA * (GEN_NB * GEN_D))

/* thetaM_core layout:
 *   E_M [V][d_M] +0, W_M1 [H_M][d_M+d_A] +6144, b_M1 +13312,
 *   W_M2 [V][H_M] +13376, b_M2 +21568. */
#define GEN_MC_EM(fam) (fam)
#define GEN_MC_W1(fam) ((fam) + 6144)
#define GEN_MC_B1(fam) ((fam) + 13312)
#define GEN_MC_W2(fam) ((fam) + 13376)
#define GEN_MC_B2(fam) ((fam) + 21568)

/* ---- forward trace: everything the backward pass needs ---- */
typedef struct gen_trace {
    const int32_t *xL; /* views used (borrowed pointers) */
    const int32_t *xR;
    int T[2];
    int target;
    int cycles;
    int comm; /* 0 when comm_disabled (F4 semantics) */
    int abound; /* adapter_bound_diag mode: 0 off, 1 tanh, 2 rms-norm */
    float anorm_scale; /* mode 2: 1/rms(a_pre) when active, else 1 */
    int anorm_active;  /* mode 2: normalization branch taken */
    float emb[2][GEN_TMAX * GEN_DS];
    float h[GEN_CYCLES][2][GEN_NB][GEN_TMAX * GEN_DS];
    float ctx[GEN_CYCLES][2][GEN_NB][GEN_DS]; /* injected in cycle t */
    float hbar[GEN_CYCLES][2][GEN_NB][GEN_DS];
    float v[GEN_CYCLES][2][GEN_NB][GEN_D];
    float g[GEN_CYCLES][2][GEN_NB][GEN_D];
    float W[GEN_CYCLES + 1][GEN_WSIZE];
    float cm[GEN_NB * GEN_D]; /* cell mean of the final workspace */
    float a[GEN_DA];
    float pM[GEN_DM];
    float hid[GEN_HM];
    float logits[GEN_V];
} gen_trace;

gen_trace *gen_trace_create(void);
void gen_trace_free(gen_trace *tr);
/* The shared forward, recording the trace. Returns cross-entropy. */
float gen_trace_forward(const gen_model *m, const gen_config *cfg,
                        const gen_example *ex, gen_trace *tr);
/* As above, with W_{swap_cycle} replaced by W_swap (NULL = none). */
float gen_trace_forward_swap(const gen_model *m, const gen_config *cfg,
                             const gen_example *ex, gen_trace *tr,
                             int swap_cycle, const float *W_swap);

#endif
