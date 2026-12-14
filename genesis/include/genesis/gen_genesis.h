/* Mjolnir Genesis, Phase I miniature: the three-seat system of
 * genesis/docs/GENESIS-ARCHITECTURE.md, implemented exactly as
 * contracted there and in genesis/docs/SHAPE-INVENTORY.md.
 *
 * FP32 throughout. One shared forward with two callers: gen_ponder
 * (forward only, journaled, no parameter change) and gen_learn (the
 * 13-state transaction of GENESIS-ARCHITECTURE.md section 6).
 * Detachment is prohibited at every interface: "frozen" means excluded
 * from the optimizer's update set with all graph edges intact.
 *
 * Two specification questions are OPEN (genesis/docs/AMBIGUITIES.md
 * A-19, A-21) and are configuration here, never hardcodes:
 *   - A-19: gen_config.workspace_persistent. Default 0 (stateless:
 *     every transaction starts at W0 = 0). The persistent branch is not
 *     implemented in Phase I; setting it is refused loudly.
 *   - A-21: gen_config.adapter_trainable_in_f1. Default 1 (thetaA
 *     trainable in F1; the frozen set is thetaM_core only). Setting 0
 *     gives Variant B' (adapter frozen) as a switch, not a rebuild.
 *
 * Run data (journals, checkpoints) lives outside the repository.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef GEN_GENESIS_H
#define GEN_GENESIS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- fixed geometry (JD's selections; GENESIS-ARCHITECTURE.md S0) ---- */
#define GEN_NB 8        /* logical blocks per hemisphere */
#define GEN_XW 8        /* workspace grid x */
#define GEN_YW 8        /* workspace grid y */
#define GEN_D 256       /* workspace feature depth per cell */
#define GEN_CELLS (GEN_XW * GEN_YW)
#define GEN_WSIZE (GEN_NB * GEN_CELLS * GEN_D) /* 131072 values */
#define GEN_CYCLES 3

/* ---- miniature dimensions (SHAPE-INVENTORY.md S1) ---- */
#define GEN_V 128       /* vocabulary */
#define GEN_TMAX 32     /* position table length */
#define GEN_DS 32       /* hemisphere width d_L = d_R */
#define GEN_DA 64       /* adapter output width d_A */
#define GEN_DM 48       /* stand-in Metacognate input width d_M */
#define GEN_HM 64       /* stand-in Metacognate hidden width H_M */

/* ---- parameter families (GENESIS-ARCHITECTURE.md S1) ---- */
enum gen_family {
    GEN_FAM_THETA_L = 0,
    GEN_FAM_THETA_R,
    GEN_FAM_THETA_C,
    GEN_FAM_THETA_W,
    GEN_FAM_THETA_A,      /* adapter; a subset of thetaM for policy */
    GEN_FAM_THETA_MCORE,  /* the seated Metacognate's own weights */
    GEN_FAM_COUNT
};

/* Exact miniature counts (SHAPE-INVENTORY.md S8). The implementation
 * verifies its own layout against these at model creation. */
#define GEN_COUNT_THETA_L 22016u
#define GEN_COUNT_THETA_R 22016u
#define GEN_COUNT_THETA_C 397312u
#define GEN_COUNT_THETA_W 1536u
#define GEN_COUNT_THETA_A 131136u
#define GEN_COUNT_THETA_MCORE 21696u
#define GEN_COUNT_TOTAL 595712u
/* Variant E conventional control total (SHAPE-INVENTORY.md S10). */
#define GEN_COUNT_VARIANT_E 597760u

/* ---- freeze configurations (Axis 1; GENESIS-ARCHITECTURE.md S7) ---- */
enum gen_freeze_config {
    GEN_CFG_F1 = 1, /* thetaM_core frozen */
    GEN_CFG_F2 = 2, /* nothing frozen */
    GEN_CFG_F3 = 3, /* thetaL, thetaR frozen */
    GEN_CFG_F4 = 4  /* communication disabled: W identically 0 */
};

/* ---- deterministic RNG (splitmix64; state is journaled) ---- */
typedef struct gen_rng {
    uint64_t s;
} gen_rng;

void gen_rng_seed(gen_rng *r, uint64_t seed);
uint64_t gen_rng_next(gen_rng *r);
float gen_rng_uniform(gen_rng *r);            /* [0,1) */
float gen_rng_xavier(gen_rng *r, float bound); /* U(-bound, bound) */

/* ---- configuration ---- */
typedef struct gen_config {
    int workspace_persistent;    /* A-19: 0 = stateless (adopted). 1 is
                                  * refused in Phase I, loudly. */
    int adapter_trainable_in_f1; /* A-21: 1 = adopted recommendation
                                  * (thetaA trainable in F1); 0 = B'. */
    int cycles;                  /* GEN_CYCLES for the architecture;
                                  * 0..2 only for ablation controls. */
    int comm_disabled;           /* F4 semantics when nonzero. */
    int abort_after_cycle;       /* test hook, -1 = never: abort a
                                  * ponder after this many cycles with
                                  * an explicit ABORTED journal record
                                  * and no fabricated later workspace
                                  * (VCC-SLM S8; test V-05). */
    int adapter_bound_diag;      /* Crew GH diagnostic switch, default
                                  * 0 (off): 1 bounds the adapter
                                  * output elementwise, a := tanh(a),
                                  * in the shared forward, with the
                                  * matching (1 - a^2) factor in the
                                  * backward; 2 instead normalizes
                                  * it, a := a / rms(a) whenever
                                  * rms(a) > 1 (a non-saturating
                                  * bound), with the matching
                                  * projection Jacobian in the
                                  * backward. A labeled Phase II
                                  * diagnostic for the
                                  * adapter-saturation mechanism
                                  * (Crew GG), NOT an adopted
                                  * architecture change. With the
                                  * flag off every result is
                                  * bit-identical to the pinned
                                  * baseline. */
} gen_config;

void gen_config_init(gen_config *c);

/* The logical block mapping rule (SHAPE-INVENTORY.md S3):
 * logical block b exposes physical layer
 * clamp(floor((b+1)*L_phys/8) - 1, 0, L_phys-1). */
int gen_logical_block_layer(int l_phys, int b);

/* ---- the model ---- */
typedef struct gen_model gen_model;

/* Allocate a zeroed model. Fails (NULL) if the internal layout does
 * not reproduce the inventory counts exactly. */
gen_model *gen_model_create(void);
void gen_model_free(gen_model *m);

/* Parameter access. family arrays are contiguous float blocks. */
float *gen_model_params(gen_model *m, int family);
const float *gen_model_params_const(const gen_model *m, int family);
size_t gen_model_family_count(int family);
size_t gen_model_total_count(void);

/* Xavier/Glorot uniform initialization per PROTOTYPE-CHARTER.md S2,
 * driven by rng (its state advances; journal it if the run matters). */
void gen_model_init(gen_model *m, gen_rng *rng);

/* SHA-256 hex digest (65 bytes incl. NUL) of one family's bytes, or of
 * the whole parameter vector when family < 0. */
void gen_model_digest(const gen_model *m, int family, char out[65]);

/* Checkpoint save/restore: all families, in family order, plus the
 * caller's optimizer/RNG state blob appended verbatim. Binary format
 * "GNCK1". Returns 0 on success. */
int gen_checkpoint_save(const gen_model *m, const void *extra,
                        size_t extra_len, const char *path);
int gen_checkpoint_load(gen_model *m, void *extra, size_t extra_cap,
                        size_t *extra_len, const char *path);
void gen_model_digest_file(const char *path, char out[65]);

/* ---- forward (the one shared computation) ---- */
typedef struct gen_example {
    const int32_t *x;  /* the source sequence (length T) */
    int T;
    const int32_t *xL; /* left view; NULL means x */
    const int32_t *xR; /* right view; NULL means x */
    int target;        /* class label in [0, GEN_V) */
} gen_example;

/* Workspace snapshot digests and the Metacognate input, from one
 * forward. W1..W3 point into caller storage of GEN_WSIZE floats when
 * non-NULL (the full states, for intervention tests). */
typedef struct gen_forward_result {
    float logits[GEN_V];
    float loss;                 /* cross-entropy vs example.target */
    char w_digest[GEN_CYCLES + 1][65]; /* W0..W3 */
    char a_digest[65];          /* digest of a = A_M(W3) */
    float a[GEN_DA];
} gen_forward_result;

/* The shared forward. cfg selects cycles/comm for ablations; the
 * architecture is cycles=3, comm on. Deterministic: identical model,
 * example, and cfg give bit-identical results. */
void gen_forward(const gen_model *m, const gen_config *cfg,
                 const gen_example *ex, gen_forward_result *out,
                 float *W1, float *W2, float *W3);

/* Counterfactual fork (VCC-SLM S13): run the forward, but replace
 * the committed workspace W_{swap_cycle} (1..cycles) with W_swap
 * before that cycle's reads. Hemisphere block outputs from that
 * cycle onward, and the output, reflect the intervention. With
 * comm_disabled set, the intervention changes nothing. */
void gen_forward_swapped(const gen_model *m, const gen_config *cfg,
                         const gen_example *ex, int swap_cycle,
                         const float *W_swap, gen_forward_result *out);

/* Normal inference: bridges inactive, no workspace created or
 * consulted (VCC-SLM S9). Uses the Metacognate's direct input path
 * with a = A_M(0). */
void gen_infer(const gen_model *m, const int32_t *x, int T,
               float logits[GEN_V]);

/* Full analytic gradient of the loss for one example, per family
 * (arrays of the family counts). Gradients are computed for ALL
 * families in every configuration (frozen families are inspect-only).
 * grads[fam] may be NULL to skip storing that family. */
void gen_backward(const gen_model *m, const gen_config *cfg,
                  const gen_example *ex, float *grads[GEN_FAM_COUNT]);

/* Mean loss and mean gradient over a batch (the learn() S4-S6 core).
 * grads_out[fam] must be caller arrays of the family counts (or NULL
 * per family to skip). Returns the mean loss. */
float gen_batch_grad(const gen_model *m, const gen_config *cfg,
                     const gen_example *batch, size_t n,
                     float *grads_out[GEN_FAM_COUNT]);

/* ---- optimizer: plain SGD with per-family learning rates ----
 * Optimizer state exists ONLY for families in the trainable set
 * (GENESIS-ARCHITECTURE.md S5.1: a frozen family holds no state). */
typedef struct gen_opt {
    float lr[GEN_FAM_COUNT];
    int has_state[GEN_FAM_COUNT]; /* 1 where the family is trainable */
} gen_opt;

void gen_opt_init(gen_opt *o, const int trainable[GEN_FAM_COUNT],
                  const float lr[GEN_FAM_COUNT]);
/* candidate[fam] = start[fam] - lr * grad, for trainable families;
 * candidate == start (bit-exact copy) for frozen families. */
void gen_opt_candidate(const gen_model *start, const gen_opt *o,
                       float *const grads[GEN_FAM_COUNT],
                       gen_model *candidate);

/* ---- learn(): the 13-state transaction (S0..S11/S11'/ABORTED) ---- */
enum gen_learn_state {
    GEN_LS_IDLE = 0,
    GEN_LS_ADMITTING,
    GEN_LS_POLICY_VERIFIED,
    GEN_LS_CHECKPOINT_ESTABLISHED,
    GEN_LS_FORWARD,
    GEN_LS_LOSS_EVALUATED,
    GEN_LS_BACKWARD,
    GEN_LS_GRADIENT_VALIDATED,
    GEN_LS_CANDIDATE_UPDATED,
    GEN_LS_POST_EVALUATED,
    GEN_LS_JOURNALED,
    GEN_LS_ACCEPTED,
    GEN_LS_ROLLED_BACK,
    GEN_LS_ABORTED
};

typedef struct gen_policy {
    int freeze_config;               /* enum gen_freeze_config */
    int trainable[GEN_FAM_COUNT];    /* derived by gen_policy_derive */
    float lr[GEN_FAM_COUNT];
    float eps_tol;                   /* acceptance tolerance (S5.2.4) */
    float grad_norm_bound;           /* S7 policy norm bound */
    const char *policy_id;           /* external identity, e.g. "ext-1" */
    int external;                    /* must be 1: the policy must
                                      * originate outside the model */
} gen_policy;

/* Derive the trainable set from the freeze configuration and the
 * A-21 configuration switch. Returns 0 on success. */
int gen_policy_derive(gen_policy *p, const gen_config *cfg);

typedef struct gen_learn_result {
    int final_state;        /* ACCEPTED, ROLLED_BACK, or ABORTED */
    int abort_state;        /* state in which an abort occurred */
    float loss_pre;         /* S5 loss of the start state on the
                             * TRAINING batch (diagnostic; not an
                             * acceptance operand) */
    float loss_val_start;   /* S9 loss of the start state on the
                             * VALIDATION batch: the acceptance
                             * baseline of S5.2.4. -1 when never
                             * evaluated */
    float loss_post;        /* S9 loss of the candidate on the
                             * VALIDATION batch; -1 when never
                             * evaluated */
    int grad_validated;     /* S7 verdict */
    char start_digest[65];
    char candidate_digest[65];
} gen_learn_result;

struct gen_journal; /* gen_journal.h */

/* One learn() transaction against the journal at j (may be NULL for a
 * dry, unjournaled run; S10 then records into the result only).
 * On ACCEPTED, *live is replaced by the candidate. On ROLLED_BACK or
 * ABORTED, *live is bit-identical to its state on entry. */
int gen_learn(gen_model *live, const gen_config *cfg,
              const gen_policy *policy,
              const gen_example *train_batch, size_t n_train,
              const gen_example *val_batch, size_t n_val,
              struct gen_journal *j, const char *txn_id,
              gen_learn_result *res);

/* One ponder() transaction: forward only, journaled, no parameter
 * change. Fills res (digests) when non-NULL. */
int gen_ponder(const gen_model *m, const gen_config *cfg,
               const gen_example *ex, struct gen_journal *j,
               const char *txn_id, gen_forward_result *res);

/* ---- finite differences (the charter S5 checker) ---- */
/* Central difference of the batch-mean loss w.r.t. one scalar
 * parameter. Perturbs and restores the parameter bit-exactly. */
float gen_fd_param(gen_model *m, const gen_config *cfg,
                   const gen_example *batch, size_t n,
                   int family, size_t index, float eps);

/* ---- Variant E conventional control (SHAPE-INVENTORY.md S10) ---- */
typedef struct gen_model_e gen_model_e;
gen_model_e *gen_e_create(void);
void gen_e_free(gen_model_e *m);
size_t gen_e_count(void);
void gen_e_init(gen_model_e *m, gen_rng *rng);
/* Single next-token example: full sequence x, target = next symbol.
 * For T2 the label is (p+q) mod V and the input is the concatenation
 * of both views (the control sees everything in one stream; that is
 * what makes it the conventional comparison). */
float gen_e_loss(const gen_model_e *m, const int32_t *seq, int T,
                 int target);
int gen_e_predict(const gen_model_e *m, const int32_t *seq, int T);
void gen_e_train_step(gen_model_e *m, const int32_t *seq, int T,
                      int target, float lr);

#ifdef __cplusplus
}
#endif
#endif
