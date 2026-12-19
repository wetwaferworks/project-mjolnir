/* Genesis miniature: ponder() and the learn() transaction
 * (GENESIS-ARCHITECTURE.md S6). The only transitions that change
 * persistent parameters are S8 (candidate creation, reversible) and
 * S11 (acceptance); both are gated by the externally verified policy
 * of S2. An inference process cannot invoke learn(), cannot supply or
 * amend a policy, and cannot accept its own candidate: the policy
 * must arrive with external = 1 from outside the model. */
#define _POSIX_C_SOURCE 200809L /* gmtime_r */
#include "genesis/gen_genesis.h"
#include "genesis/gen_journal.h"
#include "gen_internal.h"

#include "mjolnir/mj_hash.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void now_utc(char out[21]) {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, 21, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

static void batch_digest(const gen_example *batch, size_t n,
                         const char *provenance, char out[80]) {
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    for (size_t i = 0; i < n; i++) {
        mj_sha256_update(&c, batch[i].x,
                         (size_t)batch[i].T * sizeof(int32_t));
        if (batch[i].xL)
            mj_sha256_update(&c, batch[i].xL,
                             (size_t)batch[i].T * sizeof(int32_t));
        if (batch[i].xR)
            mj_sha256_update(&c, batch[i].xR,
                             (size_t)batch[i].T * sizeof(int32_t));
        mj_sha256_update(&c, &batch[i].target, sizeof(int32_t));
    }
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[dig[i] >> 4];
        out[2 * i + 1] = hexd[dig[i] & 15];
    }
    out[64] = '-';
    size_t pl = strlen(provenance);
    memcpy(out + 65, provenance, pl + 1);
}

static float batch_loss_only(const gen_model *m, const gen_config *cfg,
                             const gen_example *batch, size_t n) {
    gen_trace *tr = gen_trace_create();
    float total = 0.0f;
    for (size_t i = 0; i < n; i++)
        total += gen_trace_forward(m, cfg, &batch[i], tr);
    gen_trace_free(tr);
    return n ? total / (float)n : 0.0f;
}

/* ---------------- ponder() ---------------- */

int gen_ponder(const gen_model *m, const gen_config *cfg,
               const gen_example *ex, gen_journal *j,
               const char *txn_id, gen_forward_result *res) {
    if (cfg->workspace_persistent) return -1; /* A-19: the persistent
        branch is not implemented in Phase I; refused loudly. */
    char when[21];
    now_utc(when);
    char bdig[80];
    batch_digest(ex, 1, "actual", bdig);
    char startd[65];
    gen_model_digest(m, -1, startd);
    gen_config c2 = *cfg;
    int aborted = 0;
    if (cfg->abort_after_cycle >= 0
        && cfg->abort_after_cycle < cfg->cycles) {
        c2.cycles = cfg->abort_after_cycle;
        aborted = 1;
    }
    gen_forward_result r;
    gen_forward(m, &c2, ex, &r, NULL, NULL, NULL);
    if (res) *res = r;
    if (j) {
        char notes[1200];
        if (aborted) {
            snprintf(notes, sizeof notes,
                     "aborted after cycle %d; digests W0=%s W1=%s "
                     "W2=%s; no later workspace fabricated",
                     c2.cycles, r.w_digest[0],
                     c2.cycles >= 1 ? r.w_digest[1] : "-",
                     c2.cycles >= 2 ? r.w_digest[2] : "-");
        } else {
            snprintf(notes, sizeof notes,
                     "W0=%s;W1=%s;W2=%s;W3=%s;a=%s",
                     r.w_digest[0], r.w_digest[1], r.w_digest[2],
                     r.w_digest[3], r.a_digest);
        }
        gen_journal_record rec;
        rec.txn = txn_id;
        rec.when = when;
        rec.kind = "ponder";
        rec.policy = "-";
        rec.grader = "-";
        rec.batch = bdig;
        rec.start = startd;
        rec.candidate = "-";
        rec.update = "-";
        rec.loss_pre = "-";
        rec.loss_post = "-";
        rec.shift = "-";
        rec.gates = "-";
        rec.outcome = aborted ? "aborted" : "ponder";
        rec.notes = notes;
        if (gen_journal_append(j, &rec) != 0) return -1;
    }
    return aborted ? 1 : 0;
}

/* ---------------- learn() ---------------- */

static void journal_abort(gen_journal *j, const char *txn_id,
                          const char *when, const char *policy_id,
                          const char *bdig, const char *startd,
                          int state, const char *cause) {
    if (!j) return;
    char notes[512];
    snprintf(notes, sizeof notes, "aborted at state S%d; cause %s",
             state, cause);
    gen_journal_record rec;
    rec.txn = txn_id;
    rec.when = when;
    rec.kind = "learn";
    rec.policy = policy_id ? policy_id : "-";
    rec.grader = "acceptance-rule";
    rec.batch = bdig;
    rec.start = startd;
    rec.candidate = "-";
    rec.update = "-";
    rec.loss_pre = "-";
    rec.loss_post = "-";
    rec.shift = "-";
    rec.gates = "-";
    rec.outcome = "aborted";
    rec.notes = notes;
    gen_journal_append(j, &rec);
}

int gen_learn(gen_model *live, const gen_config *cfg_in,
              const gen_policy *policy,
              const gen_example *train_batch, size_t n_train,
              const gen_example *val_batch, size_t n_val,
              gen_journal *j, const char *txn_id,
              gen_learn_result *res) {
    if (!live || !policy || !train_batch || !val_batch || !res)
        return -1;
    memset(res, 0, sizeof(*res));
    res->loss_val_start = -1.0f;
    res->loss_post = -1.0f;
    char when[21];
    now_utc(when);
    char bdig[80];
    batch_digest(train_batch, n_train, "actual", bdig);
    char startd[65];
    gen_model_digest(live, -1, startd);
    memcpy(res->start_digest, startd, 65);

    gen_config cfg = *cfg_in;
    if (policy->freeze_config == GEN_CFG_F4) cfg.comm_disabled = 1;

    /* S1 ADMITTING */
    int state = GEN_LS_ADMITTING;
    if (cfg.workspace_persistent) {
        res->final_state = GEN_LS_ABORTED;
        res->abort_state = state;
        journal_abort(j, txn_id, when, policy->policy_id, bdig, startd,
                      state, "workspace persistence not implemented "
                      "(A-19 open)");
        return 0;
    }
    for (size_t i = 0; i < n_train + n_val; i++) {
        const gen_example *e =
            (i < n_train) ? &train_batch[i] : &val_batch[i - n_train];
        if (!e->x || e->T < 1 || e->T > GEN_TMAX || e->target < 0
            || e->target >= GEN_V) {
            res->final_state = GEN_LS_ABORTED;
            res->abort_state = state;
            journal_abort(j, txn_id, when, policy->policy_id, bdig,
                          startd, state, "batch schema violation");
            return 0;
        }
        for (int s = 0; s < e->T; s++) {
            if (e->x[s] < 0 || e->x[s] >= GEN_V) {
                res->final_state = GEN_LS_ABORTED;
                res->abort_state = state;
                journal_abort(j, txn_id, when, policy->policy_id, bdig,
                              startd, state, "token out of range");
                return 0;
            }
        }
    }
    if (n_train == 0 || n_val == 0) {
        res->final_state = GEN_LS_ABORTED;
        res->abort_state = state;
        journal_abort(j, txn_id, when, policy->policy_id, bdig, startd,
                      state, "empty batch");
        return 0;
    }

    /* S2 POLICY_VERIFIED: the policy must originate outside the
     * model (Genesis S6, S16). */
    state = GEN_LS_POLICY_VERIFIED;
    gen_policy pol = *policy;
    if (!pol.external || !pol.policy_id
        || gen_policy_derive(&pol, &cfg) != 0) {
        res->final_state = GEN_LS_ABORTED;
        res->abort_state = state;
        journal_abort(j, txn_id, when, policy->policy_id, bdig, startd,
                      state, "policy not externally verified");
        return 0;
    }

    /* S3 CHECKPOINT_ESTABLISHED: the live model is the immutable
     * starting point; the candidate area starts empty. */

    /* S4 FORWARD + S5 LOSS_EVALUATED: the start state's loss on
     * the TRAINING batch. Diagnostic only; the acceptance baseline
     * is L_val(start), evaluated at S9 (S5.2.4). */
    state = GEN_LS_FORWARD;
    res->loss_pre = batch_loss_only(live, &cfg, train_batch, n_train);

    /* S6 BACKWARD */
    state = GEN_LS_BACKWARD;
    float *grads[GEN_FAM_COUNT];
    for (int f = 0; f < GEN_FAM_COUNT; f++)
        grads[f] = (float *)calloc(gen_model_family_count(f),
                                   sizeof(float));
    gen_batch_grad(live, &cfg, train_batch, n_train, grads);

    /* S7 GRADIENT_VALIDATED: finite-difference spot checks on a
     * fixed probe subset spanning the families, plus the policy
     * norm bound. */
    state = GEN_LS_GRADIENT_VALIDATED;
    int validated = 1;
    {
        size_t sub = n_train < 4 ? n_train : 4;
        static const struct { int fam; size_t idx; } probes[] = {
            { GEN_FAM_THETA_L, 0 }, { GEN_FAM_THETA_R, 5 },
            { GEN_FAM_THETA_C, 100 }, { GEN_FAM_THETA_W, 64 },
            { GEN_FAM_THETA_A, 1000 }, { GEN_FAM_THETA_MCORE, 0 }
        };
        for (size_t pi = 0; pi < sizeof probes / sizeof probes[0];
             pi++) {
            int fam = probes[pi].fam;
            size_t idx = probes[pi].idx;
            float fd = gen_fd_param(live, &cfg, train_batch, sub, fam,
                                    idx, 1e-3f);
            float an = grads[fam][idx];
            /* batch_grad averaged over n_train; the FD subset mean
             * differs, so compare against the subset's own analytic
             * gradient instead. */
            float *one[GEN_FAM_COUNT];
            for (int f = 0; f < GEN_FAM_COUNT; f++)
                one[f] = (f == fam) ? (float *)calloc(
                                          gen_model_family_count(f),
                                          sizeof(float))
                                    : NULL;
            gen_batch_grad(live, &cfg, train_batch, sub, one);
            an = one[fam][idx];
            free(one[fam]);
            float denom = fabsf(fd) > 1.0f ? fabsf(fd) : 1.0f;
            if (fabsf(an - fd) / denom >= 1e-2f) validated = 0;
        }
        if (pol.grad_norm_bound > 0.0f) {
            double ss = 0.0;
            for (int f = 0; f < GEN_FAM_COUNT; f++) {
                size_t cnt = gen_model_family_count(f);
                for (size_t k = 0; k < cnt; k++)
                    ss += (double)grads[f][k] * grads[f][k];
            }
            if (sqrt(ss) > (double)pol.grad_norm_bound) validated = 0;
        }
    }
    res->grad_validated = validated;
    if (!validated) {
        res->final_state = GEN_LS_ABORTED;
        res->abort_state = state;
        journal_abort(j, txn_id, when, pol.policy_id, bdig, startd,
                      state, "gradient validation failed");
        for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
        return 0;
    }

    /* S8 CANDIDATE_UPDATED: candidate only; live untouched. */
    state = GEN_LS_CANDIDATE_UPDATED;
    gen_opt opt;
    gen_opt_init(&opt, pol.trainable, pol.lr);
    gen_model *cand = gen_model_create();
    gen_opt_candidate(live, &opt, grads, cand);
    char candd[65];
    gen_model_digest(cand, -1, candd);
    memcpy(res->candidate_digest, candd, 65);
    double maxshift = 0.0;
    for (int f = 0; f < GEN_FAM_COUNT; f++) {
        if (!pol.trainable[f]) continue;
        const float *s = gen_model_params_const(live, f);
        const float *c = gen_model_params_const(cand, f);
        size_t cnt = gen_model_family_count(f);
        for (size_t k = 0; k < cnt; k++) {
            double denom = fabs((double)s[k]) + 1e-6;
            double rel = fabs((double)c[k] - s[k]) / denom;
            if (rel > maxshift) maxshift = rel;
        }
    }

    /* S9 POST_EVALUATED on the disjoint validation batch.
     * The acceptance rule (GENESIS-ARCHITECTURE.md S5.2.4) compares
     * L_val(candidate) against L_val(start): BOTH operands are
     * evaluated here, on the same validation batch, through the
     * same evaluation path and configuration, so the comparison is
     * like with like. (F-01 correction, 2026-12-11: the baseline
     * was previously res->loss_pre, the S5 TRAINING-batch loss,
     * which made the threshold differ from the contracted one by
     * the train/validation loss gap.) */
    state = GEN_LS_POST_EVALUATED;
    res->loss_val_start = batch_loss_only(live, &cfg, val_batch,
                                          n_val);
    res->loss_post = batch_loss_only(cand, &cfg, val_batch, n_val);

    /* A nonfinite acceptance operand is a validation failure
     * (S5.2.4: any validation failure retains the starting
     * checkpoint): abort with the candidate discarded and the live
     * model untouched, never accept. */
    if (!isfinite(res->loss_val_start) || !isfinite(res->loss_post)) {
        res->final_state = GEN_LS_ABORTED;
        res->abort_state = state;
        journal_abort(j, txn_id, when, pol.policy_id, bdig, startd,
                      state, "nonfinite acceptance metric");
        gen_model_free(cand);
        for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
        return 0;
    }

    /* S10 JOURNALED, then S11 ACCEPTED or S11' ROLLED_BACK */
    state = GEN_LS_JOURNALED;
    int accepted =
        (res->loss_post <= res->loss_val_start + pol.eps_tol) ? 1 : 0;
    if (j) {
        char upd[32];
        const char letters[GEN_FAM_COUNT + 1] = "LRCWAM";
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            upd[f] = pol.trainable[f] ? letters[f] : '-';
        upd[GEN_FAM_COUNT] = '\0';
        char updbuf[48];
        snprintf(updbuf, sizeof updbuf, "fams=%s;opt=sgd", upd);
        char lpre[32], lpost[32], sh[32];
        /* For learn records the loss_pre/loss_post fields carry the
         * acceptance operands themselves: L_val(start) and
         * L_val(candidate), both on the validation batch (F-01
         * correction). The notes spell the comparison out in full,
         * including eps_tol and the S5 training loss, so the record
         * shows exactly what was compared and decided. */
        snprintf(lpre, sizeof lpre, "%.6f",
                 (double)res->loss_val_start);
        snprintf(lpost, sizeof lpost, "%.6f", (double)res->loss_post);
        snprintf(sh, sizeof sh, "%.6g", maxshift);
        char vdig[80];
        batch_digest(val_batch, n_val, "actual", vdig);
        char notes[1200];
        snprintf(notes, sizeof notes,
                 "freeze=F%d;adapter_trainable=%d;start=%s;"
                 "accept_rule=L_val(cand)<=L_val(start)+eps_tol;"
                 "loss_val_start=%.6f;loss_val_cand=%.6f;"
                 "eps_tol=%.6g;loss_train_start=%.6f;val_batch=%s",
                 pol.freeze_config, cfg.adapter_trainable_in_f1,
                 startd, (double)res->loss_val_start,
                 (double)res->loss_post, (double)pol.eps_tol,
                 (double)res->loss_pre, vdig);
        gen_journal_record rec;
        rec.txn = txn_id;
        rec.when = when;
        rec.kind = "learn";
        rec.policy = pol.policy_id;
        rec.grader = "acceptance-rule";
        rec.batch = bdig;
        rec.start = startd;
        rec.candidate = candd;
        rec.update = updbuf;
        rec.loss_pre = lpre;
        rec.loss_post = lpost;
        rec.shift = sh;
        rec.gates = "fd=pass;norm=pass";
        rec.outcome = accepted ? "accepted" : "rolled-back";
        rec.notes = notes;
        gen_journal_append(j, &rec);
    }
    if (accepted) {
        for (int f = 0; f < GEN_FAM_COUNT; f++)
            memcpy(gen_model_params(live, f),
                   gen_model_params_const(cand, f),
                   gen_model_family_count(f) * sizeof(float));
        res->final_state = GEN_LS_ACCEPTED;
    } else {
        res->final_state = GEN_LS_ROLLED_BACK;
    }
    gen_model_free(cand);
    for (int f = 0; f < GEN_FAM_COUNT; f++) free(grads[f]);
    return 0;
}
