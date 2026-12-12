/* Genesis miniature: the validation-reuse and independent-audit
 * protocol of genesis/docs/AUDIT-PROTOCOL.md (Crew GI's design,
 * ratified by Gizmo's Preliminary Technical Review, 2026-12-11,
 * findings F-02, GZ-01, GZ-02; implemented by Crew GK).
 *
 * The separation, made mechanical:
 *   TRAIN data optimizes parameters (inside learn(), S4-S8).
 *   ACCEPT data authorizes candidates, and is a CONSUMABLE: every
 *     S9 evaluation is one query against the set's budget, journaled.
 *   AUDIT data measures committed checkpoints only, on a cadence,
 *     with consequences (PASS / WARN / FREEZE / ESCALATE), and never
 *     feeds candidate selection.
 *
 * Records live in a COMPANION REGISTRY JOURNAL (format GREG1,
 * genesis/docs/JOURNAL-MAPPING.md S4): its own hash-chained
 * append-only file, every record cross-linked to the GJN1 chain by
 * the (seq, hash) of the GJN1 record it belongs to. GJN1 itself is
 * not revised by this implementation; pre-protocol journals verify
 * exactly as before (Crew GD's compatibility discipline, in its
 * strongest form: no format change at all). Every GREG1 record
 * carries the originating implementation version and the
 * acceptance-policy version (GZ-01); gen_journal_classify() below
 * distinguishes structural, historical, and authorization validity,
 * and authorization validity is never inherited by journals written
 * before versioned provenance existed.
 *
 * Production checkpoints: a checkpoint is PRODUCTION only if it was
 * published through gen_publish_checkpoint(), which grants
 * publication only to a candidate digest an ACCEPTED protocol
 * transaction produced (charter item: production training routes
 * through learn(); there is no other path). Every other checkpoint
 * is RESEARCH, permanently and by default.
 *
 * Miniature scope (AUDIT-PROTOCOL.md S8): one lineage per registry;
 * audit independence is procedural (committed checkpoints, counter
 * timing, aggregates only); quarantine is a journaled decision plus
 * a procedural revert (no Genesis live-pointer exists yet).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef GEN_AUDIT_H
#define GEN_AUDIT_H

#include "genesis/gen_genesis.h"
#include "genesis/gen_journal.h"
#include "genesis/gen_tasks.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Originating implementation identity (GZ-01). GREG1 records carry
 * this verbatim; a journal whose records predate versioned
 * provenance carries nothing, which is exactly what the classifier
 * reads as "authorization validity not granted". */
#define GEN_AUDIT_IMPL_ID "genesis-miniature"
#define GEN_AUDIT_IMPL_VERSION "1.2.0"
/* Default acceptance-policy version, for registry records written
 * outside a policy's lifetime. A lineage's own policy version is
 * declared in gen_audit_policy and rides on its records. */
#define GEN_AUDIT_POLICY_VERSION "audit-protocol-1"

/* ---- dataset roles and status (AUDIT-PROTOCOL.md S1) ---- */
enum gen_ds_role {
    GEN_DS_TRAIN = 0,
    GEN_DS_ACCEPT = 1,
    GEN_DS_AUDIT = 2,
    /* A set whose results have been circulated and selected against
     * (Crew CB's published test split): registered for provenance,
     * permanently ineligible as an ACCEPT or AUDIT set. */
    GEN_DS_DEVELOPMENT = 3
};

enum gen_ds_status {
    GEN_DS_ACTIVE = 0,
    GEN_DS_RETIRED = 1,
    GEN_DS_BURNED = 2,    /* contaminated; never reused in any role */
    GEN_DS_EXHAUSTED = 3  /* budget spent */
};

/* Access kinds for gen_registry_record_access(). QUERY and AUDIT
 * accesses are recorded by the machinery itself; the INDIRECT kinds
 * are how a harness declares that a set informed tuning, checkpoint
 * selection, early stopping, or an architecture choice. Indirect
 * access counts as access (GZ-02): it is journaled and counted, and
 * INDIRECT_INFLUENCE against an AUDIT set burns it (S7.1). */
enum gen_access_kind {
    GEN_ACCESS_QUERY = 0,
    GEN_ACCESS_AUDIT = 1,
    GEN_ACCESS_INDIRECT_TUNING = 2,
    GEN_ACCESS_INDIRECT_SELECTION = 3,
    GEN_ACCESS_INDIRECT_EARLY_STOP = 4,
    GEN_ACCESS_INDIRECT_ARCHITECTURE = 5,
    GEN_ACCESS_INDIRECT_INFLUENCE = 6
};

typedef struct gen_dataset_info {
    char id[128];
    int role;             /* enum gen_ds_role */
    int status;           /* enum gen_ds_status */
    char content_hash[65];/* SHA-256 over the canonical serialization */
    char exset_hash[65];  /* hash of the sorted per-example hashes */
    size_t n;
    char source[160];     /* source descriptor (S1.2) */
    char provenance[32];  /* actual | teacher-provided | simulated */
    long budget;          /* ACCEPT: query budget; AUDIT: audit
                           * budget; TRAIN/DEVELOPMENT: -1 (none) */
    long queries_used;    /* ACCEPT: S9 evaluations spent */
    long audits_used;     /* AUDIT: audits executed */
    long access_count;    /* every recorded access, incl. indirect */
    double s_estimate;    /* per-example loss-difference sd measured
                           * at first accepted use; -1 until then */
} gen_dataset_info;

/* Canonical content hash of an example array (the same serialization
 * gen_dataset_content_hash uses; a learn() batch binds to a
 * registered set by this hash). */
void gen_examples_content_hash(const gen_example *ex, size_t n,
                               char out[65]);
void gen_dataset_content_hash(const struct gen_dataset *ds,
                              char out[65]);

/* ---- budget and cadence formulas (AUDIT-PROTOCOL.md S2.2, S4.2) -- */
/* K_max = floor(B_phantom / (sigma_A * sqrt(2/pi))), sigma_A =
 * s / sqrt(n_A). Returns 0 when the inputs admit no budget. */
long gen_audit_kmax(double s, size_t n_a, double b_phantom);
/* N_acc = max(1, floor(delta_min / (sigma_A * sqrt(2/pi)))), capped
 * at cap (default 100 in the protocol; pass 0 for the default). */
long gen_audit_n_acc(double s, size_t n_a, double delta_min,
                     long cap);

/* ---- the audit verdict function (AUDIT-PROTOCOL.md S4.4) ---- */
enum gen_audit_verdict {
    GEN_AUDIT_PASS = 0,
    GEN_AUDIT_WARN = 1,
    GEN_AUDIT_FREEZE = 2,
    GEN_AUDIT_ESCALATE = 3 /* probe cross-check failed; held as FREEZE */
};

/* The deterministic verdict function over journaled inputs, so any
 * reviewer can recompute every audit record's verdict (P-8).
 * prev_warn_larger is 1 when the previous audit was a WARN and this
 * interval's G is larger (second consecutive WARN escalates).
 * Table completion, flagged for review: AUDIT-PROTOCOL.md S4.4
 * leaves the cell (2 < z_G <= 3, z_U > -2, G >= delta_min) unnamed;
 * this implementation returns WARN there (claims corrected to dU,
 * interval halved, refresh pulled forward), never FREEZE below the
 * table's z_G > 3 bar. */
int gen_audit_verdict_fn(double G, double z_G, double dU, double z_U,
                         double delta_min, int prev_warn_larger);

/* ---- the registry (companion journal + lineage state) ---- */
typedef struct gen_registry gen_registry;

/* Open (creating if needed) the companion registry journal at
 * greg_path and replay it to rebuild all registry and lineage
 * state. gjn is the lineage's GJN1 journal (borrowed; may be NULL
 * for registry-only work, in which case cross-links record "-").
 * Returns NULL on a broken companion chain or unreadable file:
 * appends refuse on a broken chain, here as in GJN1. */
gen_registry *gen_registry_open(const char *greg_path,
                                gen_journal *gjn);
void gen_registry_close(gen_registry *r);

/* Verify a companion journal file's whole chain. 0 when intact. */
int gen_registry_verify_file(const char *path);

/* Register a dataset from an example array. Registration is
 * journaled BEFORE use and verified pairwise-disjoint (exact
 * example hashes) against every other ACTIVE registration; an
 * intersecting registration is refused (-1). budget: ACCEPT takes
 * the query budget K_max, AUDIT the audit budget J_max, others -1.
 * Returns 0 on success. */
int gen_registry_register(gen_registry *r, const char *id, int role,
                          const gen_example *ex, size_t n,
                          const char *source, const char *provenance,
                          long budget);
int gen_registry_register_dataset(gen_registry *r, const char *id,
                                    int role,
                                    const struct gen_dataset *ds,
                                    const char *source,
                                    const char *provenance,
                                    long budget);

/* Look up a registered dataset. 0 on success (info filled). */
int gen_registry_dataset_info(const gen_registry *r, const char *id,
                              gen_dataset_info *info);
size_t gen_registry_dataset_count(const gen_registry *r);

/* Recompute pairwise disjointness over the stored example hashes of
 * all ACTIVE registrations (P-2). 0 when disjoint. */
int gen_registry_check_disjoint(const gen_registry *r);

/* Re-derive every dataset's query/audit/access counters from the
 * companion chain and compare with the live state (P-3). 0 when the
 * accounting is consistent end to end. */
int gen_registry_verify_accounting(const gen_registry *r);

/* Is the GJN1 learn record at (seq, hash) covered by a protocol
 * acceptance record (a journaled S9 spend naming a registered,
 * then-active ACCEPT set)? 1 yes, 0 no (P-1). */
int gen_registry_acceptance_covered(const gen_registry *r,
                                    unsigned long long gjn_seq,
                                    const char *gjn_hash);

/* Status transitions, each journaled with its cause: retirement
 * (S3.4) and burning (S7.1). Burning an AUDIT set also sets the
 * lineage hold (audits since contamination could have begun are
 * void; the lineage freezes pending review). */
int gen_registry_retire(gen_registry *r, const char *id,
                        const char *cause);
int gen_registry_burn(gen_registry *r, const char *id,
                      const char *cause);

/* Record an access against a dataset (GZ-02 accounting). The
 * machinery records QUERY/AUDIT itself; callers declare INDIRECT
 * accesses. An INDIRECT_INFLUENCE access against an AUDIT set
 * burns it and sets the hold. Returns 0 on success. */
int gen_registry_record_access(gen_registry *r, const char *id,
                               int access_kind, const char *detail);

/* ---- the protocol policy and the audited learn() ---- */
typedef struct gen_audit_policy {
    const char *lineage_id;
    const char *train_id;     /* registered TRAIN set the training
                              * batch must hash-match */
    const char *accept_id;    /* registered ACCEPT set */
    const char *audit_id;     /* registered AUDIT set */
    const char *policy_version; /* e.g. GEN_AUDIT_POLICY_VERSION */
    double delta_min;         /* S4.4: smallest actionable gap */
    long n_acc;               /* acceptance-interval cadence */
    long q_max;               /* query-interval cadence */
} gen_audit_policy;

/* 0 when no audit is currently due for the lineage; otherwise a
 * static trigger string ("acceptance-interval", "query-interval",
 * "budget-milestone"). */
const char *gen_protocol_audit_due(const gen_registry *r,
                                   const gen_audit_policy *ap);

/* learn() under the protocol (AUDIT-PROTOCOL.md S6.2): the S1/S2
 * admission checks (set validity, batch binding, hold, audit-due
 * fail-closed) run first and abort with the journaled cause and
 * parameters untouched; a transaction that reaches S9 spends one
 * query against the ACCEPT set, journaled as a spend record
 * cross-linked to the GJN1 learn record, with milestone and
 * exhaustion bookkeeping. The ACCEPT dataset supplies the
 * validation batch; the training batch must hash-match the
 * registered TRAIN set named by the policy. Same return contract
 * as gen_learn(). */
int gen_learn_audited(gen_registry *r, const gen_audit_policy *ap,
                      gen_model *live, const gen_config *cfg,
                      const gen_policy *policy,
                      const gen_example *train_batch, size_t n_train,
                      const struct gen_dataset *accept_ds,
                      const char *txn_id, gen_learn_result *res);

/* ---- the audit (AUDIT-PROTOCOL.md S4) ---- */
typedef struct gen_audit_result {
    double dA, dU, G;         /* interval changes and the gap */
    double se_g, z_g, z_u;    /* measured standard errors, z scores */
    double dP;                /* fresh-probe interval change */
    int probe_ok;             /* cross-check outcome */
    int low_power;            /* SE_G > delta_min (S2.3) */
    int verdict;              /* enum gen_audit_verdict */
} gen_audit_result;

/* Execute one audit between transactions, over COMMITTED
 * checkpoints only: baseline (theta_base, the checkpoint live at
 * the previous audit) and now (theta_now, the live checkpoint).
 * trigger is "cadence", "milestone", "promotion", or "manual"
 * (journaled verbatim). The probe set is a fresh draw used for
 * this audit only. Effects per S4.4: PASS advances the audit
 * baseline and the last-PASS digest; WARN halves the next interval;
 * FREEZE and ESCALATE set the lineage hold. The audit consumes one
 * of the AUDIT set's J_max audits. Returns 0 on execution (the
 * verdict is in *out), -1 when the audit cannot run (invalid sets);
 * a due audit that cannot run sets the fail-closed hold (S7.2). */
int gen_audit_run(gen_registry *r, const gen_audit_policy *ap,
                  const gen_model *theta_base, const gen_model *theta_now,
                  const gen_config *cfg,
                  const struct gen_dataset *accept_ds,
                  const struct gen_dataset *audit_ds,
                  const struct gen_dataset *probe_ds,
                  const char *trigger, gen_audit_result *out);

/* A promotion is satisfied only by a PASS that is not low-power
 * (S4.2 item 4). */
int gen_audit_satisfies_promotion(const gen_audit_result *res);

/* ---- hold, release, quarantine (S4.4, S4.6, S6.3) ---- */
int gen_protocol_hold(const gen_registry *r); /* 1 when held */
int gen_protocol_release(gen_registry *r, const char *authority,
                         const char *detail);
/* Journal a quarantine decision: the suspect segment is the
 * acceptance-ordinal range [seg_from, seg_to]; the live checkpoint
 * reverts (procedurally, by the caller) to reverted_digest, which
 * must be the lineage's last PASS-audit digest. Quarantined
 * checkpoints are retained and flagged non-promotable; nothing is
 * deleted. */
int gen_protocol_quarantine(gen_registry *r, long seg_from,
                            long seg_to, const char *reverted_digest,
                            const char *decision);
long gen_protocol_acceptance_ordinal(const gen_registry *r);
void gen_protocol_last_pass_digest(const gen_registry *r,
                                   char out[65]);
void gen_protocol_audit_base_digest(const gen_registry *r,
                                    char out[65]);

/* ---- the publication layer (production only through learn()) ---- */
enum gen_checkpoint_kind {
    GEN_CKPT_RESEARCH = 0,
    GEN_CKPT_PRODUCTION = 1
};

/* Publish the checkpoint at path as PRODUCTION. Granted (0) only
 * when the checkpoint's parameter digest equals the candidate
 * digest of an ACCEPTED protocol transaction recorded in this
 * registry; otherwise refused (1) and the refusal is journaled.
 * Either way the decision is a journaled publish record. */
int gen_publish_checkpoint(gen_registry *r, const char *path);
/* GEN_CKPT_PRODUCTION when a granted publish record exists for the
 * checkpoint's parameter digest, else GEN_CKPT_RESEARCH. */
int gen_checkpoint_kind(gen_registry *r, const char *path);

/* ---- journal classification (GZ-01) ---- */
typedef struct gen_journal_class {
    int structural_valid;    /* hash chains intact, format exact */
    int historical_valid;    /* records parse under their era's
                              * semantics; the record stands */
    int authorization_valid; /* every acceptance is covered by
                              * versioned protocol provenance */
    char reason[256];        /* the deciding reason, in plain words */
} gen_journal_class;

/* Classify a GJN1 journal, with its companion registry journal
 * (greg_path may be NULL). Historical journals keep structural and
 * historical validity; authorization validity is NOT inherited:
 * acceptances recorded before versioned provenance existed (the
 * pre-F-01 S9 rule era) classify as decisions made under the
 * superseded policy. Returns 0 on success. */
int gen_journal_classify(const char *gjn_path, const char *greg_path,
                         gen_journal_class *out);

#ifdef __cplusplus
}
#endif
#endif
