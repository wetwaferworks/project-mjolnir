# Journal Mapping — Genesis `learn()` ↔ the Mjolnir Dream Cycle

Genesis's `learn()` transaction is Mjolnir's dream cycle, generalized
from weight edits to gradient learning. This document is the format
contract for that relationship: each `learn()` state is mapped to the
dream-cycle step it generalizes, and the journal fields each side
requires are listed side by side.

**Phase I/II ruling (recorded, not pre-decided beyond this phase):**
Genesis keeps **its own journal file** in the format defined in §3
below. Unification with Mjolnir's MJL1 ledger is a Phase VI decision,
taken when PCHIE learning integration is designed. Nothing in this
document changes MJL1, and nothing in Genesis writes to an MJL1 file.

Run data — journals included — is never committed. Journals live
outside the repository, SHA-named under the version-store discipline.
What is committed is this format.

## 1. State-by-state mapping

The dream cycle is `mj_dream`'s ten steps (include/mjolnir/mj_dream.h).
The `learn()` states are GENESIS-ARCHITECTURE.md §6.

| learn() state | Dream-cycle step it generalizes | What changes in the generalization |
|---|---|---|
| S0 IDLE | — (between dreams) | — |
| S1 ADMITTING | Step 2 (check the ledger chain; refuse on a broken chain) + the input side of step 6 | The batch is schema-, shape-, and provenance-validated, and digested, before anything computes. A broken Genesis journal chain refuses admission the way a broken MJL1 chain refuses a dream. |
| S2 POLICY_VERIFIED | Step 1 (refuse unless dry-run) | The dream's authorization is a mode flag; `learn()`'s is an externally verified policy: trainable set, budgets, stopping conditions, acceptance tolerance. The policy must originate outside the model. |
| S3 CHECKPOINT_ESTABLISHED | Steps 3 + 5 (load and verify the live weights named by HEAD; snapshot them as the rollback point) | The starting checkpoint is immutable for the transaction; the candidate area starts empty. Rollback = discard the candidate. |
| S4 FORWARD | Step 6 (dream: nudges on a copy) | Instead of reward-weighted nudges, the full three-cycle ponder forward runs on the batch; `W0..W3` digests are recorded. |
| S5 LOSS_EVALUATED | Step 7, first half (watch: scoring of the candidate) | The pre-update loss on the training batch is the reference the acceptance rule compares against. |
| S6 BACKWARD | — (no dream analogue) | Gradient computation per the architecture's path classes P1–P9. The dream cycle has no gradients; this state is new in the generalization. |
| S7 GRADIENT_VALIDATED | Step 8, in part (verify gates) | Finite-difference spot checks on the policy's probe subset plus policy norm bounds, before any candidate exists. |
| S8 CANDIDATE_UPDATED | Steps 6 + 9 (candidate produced on a copy; recorded in the store, never as HEAD) | The update is applied to a candidate parameter set only. The live set is never mutated before acceptance. |
| S9 POST_EVALUATED | Step 7, second half (partial-credit scoring of the candidate) | The candidate is evaluated on a validation batch disjoint from the training batch. |
| S10 JOURNALED | Step 10 (append the dream to the ledger) | The full transaction record is appended to the hash-chained Genesis journal **before** the acceptance transition, so accepted and rolled-back transactions are both on the record. |
| S11 ACCEPTED | (M1's integration: moving HEAD) | The candidate becomes the live checkpoint. Gated by the S2 policy and, where the policy requires it, recorded human authorization. |
| S11′ ROLLED_BACK | Step 8's rejection / MJL1 `rolled-back` outcome | The candidate is discarded; the starting checkpoint remains live. Same journal entry as S11, different outcome field. |
| ABORTED | MJL1 `aborted` outcome | Any failure in S1–S10: journaled with state and cause; parameters untouched; no partial cycles fabricated. |

`ponder()` transactions journal the S4 subset only: checkpoint
identity, input digest, workspace geometry, configuration identifiers,
`W0..W3` digests, the Metacognate input digest, execution status, and
determinism metadata (GENESIS-ARCHITECTURE.md §9.1).

## 2. Journal fields, side by side

MJL1 (docs/FORMATS.md) is one pipe-delimited line:
`MJL1|seq|prev|dream|when|trigger|grader|inputs|before|candidate|edit|score_before|score_after|shift_bp|gates|outcome|notes|hash`,
where `hash` is the SHA-256 of every byte before `|hash`, `prev` is the
previous line's `hash` (64 zeros on line 1), and `outcome` is one of
`integrated`, `dry-run-pass`, `rejected`, `aborted`, `rolled-back`,
`grade`.

| Concept | MJL1 field | Genesis journal field (§3) |
|---|---|---|
| Record kind / version | `MJL1` tag | `GJN1` tag |
| Sequence | `seq` | `seq` |
| Chain link | `prev` | `prev` |
| Transaction id | `dream` | `txn` |
| Timestamp (UTC) | `when` | `when` |
| Authorization | `trigger` | `policy` (policy identity + digest) |
| Judge | `grader` | `grader` (acceptance rule id; the answer key judges) |
| Inputs | `inputs` (replay ids) | `batch` (batch digest + provenance class: actual / teacher / simulated) |
| Starting point | `before` (version id) | `start` (checkpoint digest) |
| Candidate | `candidate` (version id) | `candidate` (checkpoint digest, or `-`) |
| Change description | `edit` | `update` (trainable families + optimizer id) |
| Score before | `score_before` (bp) | `loss_pre` (decimal FP32) |
| Score after | `score_after` (bp) | `loss_post` (decimal FP32, or `-`) |
| Change size | `shift_bp` | `shift` (max relative parameter change, decimal) |
| Gates | `gates` | `gates` (gradient-validation verdict + norm-bound verdict) |
| Outcome | `outcome` | `outcome`: `accepted`, `rolled-back`, `aborted`, `ponder` |
| Notes | `notes` | `notes` (incl. `W0..W3` digests for ponder/learn records, abort state+cause) |
| Integrity | `hash` | `hash` |

Genesis-only fields with no MJL1 analogue, required by
GENESIS-ARCHITECTURE.md §9.1: the trainable and frozen parameter sets
(inside `update`), per-family optimizer state digests and the RNG state
digest (inside `notes` for learn records), and the gradient-validation
probe outcomes (inside `gates`). MJL1-only fields with no Genesis
analogue: none at the concept level; `edit`'s version-id semantics are
carried by checkpoint digests instead of store version ids, because
Genesis checkpoints in Phase I/II are files under the version-store
discipline, not MJL1 store versions.

## 3. The Genesis journal format (GJN1), Phase I/II

One record per line, pipe-delimited, hash-chained exactly as MJL1:

```
GJN1|seq|prev|txn|when|kind|policy|grader|batch|start|candidate|update|loss_pre|loss_post|shift|gates|outcome|notes|hash
```

- `seq` counts from 1 per journal file. `prev` is the previous line's
  `hash` (64 zeros on line 1). `hash` is the SHA-256 (lowercase hex) of
  every byte before the final `|hash`.
- `kind` is `ponder` or `learn`. A `ponder` record carries `-` for
  `candidate`, `update`, `loss_pre`, `loss_post`, and `shift`, and
  `outcome` = `ponder`.
- `when` is UTC, `YYYY-MM-DDTHH:MM:SSZ`.
- Fields never contain `|` or a newline; digests are 64 lowercase hex
  characters; `-` means absent.
- Appends verify the existing chain first and refuse on a broken chain
  (the S1 rule). Records are append-only: never edited, reordered, or
  deleted.
- For `learn` records that reach S10, `loss_pre` and `loss_post` are
  the acceptance operands of GENESIS-ARCHITECTURE.md §5.2.4:
  `loss_pre` is L_val(start) and `loss_post` is L_val(candidate),
  both evaluated on the validation batch, and the `notes` field
  spells out the full comparison (`loss_val_start`, `loss_val_cand`,
  `eps_tol`, plus the S5 training-batch loss and the validation
  batch digest). Records written before the 2026-12-11 F-01
  correction carried the training-batch loss in `loss_pre` instead;
  the line format is unchanged, and those records remain verifiable
  exactly as written. (F-01: Gizmo's Consolidated Technical
  Disposition & Forward Research Directive, 2026-12-11, finding
  F-01, found by Crew CG's independent verification.)
- The miniature prototype implements this format in
  `genesis/src/gen_journal.c` and verifies chains in its test battery.
  The format is Genesis's own; it is **not** MJL1 and no MJL1 reader is
  expected to parse it. Whether the two unify is the Phase VI question
  this mapping exists to inform.

## 4. The companion registry journal (GREG1), Phase I/II

The validation-reuse and independent-audit protocol
(`docs/AUDIT-PROTOCOL.md`) requires records GJN1 does not carry:
dataset registrations, acceptance-set query spends, audits, holds,
releases, quarantines, publications, and access declarations. Per
AUDIT-PROTOCOL.md §5.3, until a GJN1 revision is enacted those
records live in a **companion registry journal**: its own
hash-chained append-only file, conventionally a sibling of the
GJN1 journal. GJN1 is **not** revised by this step — the line
format of §3 is unchanged and journals written before the protocol
existed verify exactly as before.

One record per line, pipe-delimited, hash-chained exactly as GJN1:

```
GREG1|seq|prev|gjn_seq|gjn_hash|kind|when|<kind fields>|impl|pver|hash
```

- `seq` counts from 1 per companion file; `prev` and `hash` follow
  the GJN1 rule (SHA-256 of every byte before the final `|hash`).
- `gjn_seq` / `gjn_hash` cross-link the record to the GJN1 chain:
  the sequence number and hash of the GJN1 record the companion
  record belongs to (`0` / `-` when there is none — registry records
  written between transactions link to the GJN1 head at that
  moment). A `spend` record links to the `learn` record whose S9
  evaluation it accounts.
- `impl` is the originating implementation identity and version
  (`genesis-miniature 1.2.0` at this writing) and `pver` the
  acceptance-policy version in force for the record (GZ-01).
  Journals written before versioned provenance existed carry
  neither, which is precisely what the classifier
  (`gen_journal_classify`) reads when it declines to grant them
  authorization validity: structural and historical validity stand,
  authorization validity is not inherited.
- Fields never contain `|` or a newline; `-` means absent.
  Appends verify the existing chain first and refuse on a broken
  chain. Records are append-only.

Kind fields, in order:

| kind | fields |
|---|---|
| `dataset` | event (`register`/`retire`/`burn`/`exhausted`/`milestone-50`/`milestone-80`), dataset id, role, status after, content hash, example-set hash, n, budget, per-example hashes (comma-separated, sorted; `-` on non-register events), detail (registration: `source;provenance`; events: the cause) |
| `spend` | lineage, ACCEPT dataset id, its content hash, queries before, queries after, acceptance ordinal (`-1` when not accepted), outcome, candidate digest, audit regime reference (`U id:U hash:last audit companion seq`), measured `s` estimate or `-` |
| `audit` | lineage, trigger, A id, A hash, U id, U hash, baseline checkpoint digest, current checkpoint digest, n_A, n_U, dA, dU, G, SE_G, z_G, z_U, dP, probe cross-check (`ok`/`suspect`), low-power flag, verdict, hold state after |
| `hold` | lineage, cause, detail |
| `release` | lineage, releasing authority, detail |
| `quarantine` | lineage, segment first ordinal, segment last ordinal, reverted-to digest, decision |
| `publish` | checkpoint parameter digest, result (`granted`/`refused`), producing acceptance ordinal, detail |
| `access` | dataset id, access kind (`query`, `audit`, `indirect-tuning`, `indirect-selection`, `indirect-early-stop`, `indirect-architecture`, `indirect-influence`), detail |

Verdicts in `audit` records are the deterministic function of
AUDIT-PROTOCOL.md §4.4 applied to the journaled inputs
(`gen_audit_verdict_fn`), so any reviewer can recompute them.
One completion of that table is recorded here for review: the cell
(2 < z_G ≤ 3, z_U > −2, G ≥ delta_min) is unnamed in §4.4; this
implementation returns WARN there (claims corrected to the audited
figure, interval halved), never FREEZE below the table's z_G > 3
bar.

The miniature prototype implements this format in
`genesis/src/gen_audit.c` and exercises it in
`genesis/tests/test_genesis_audit.c` against the properties
P-1..P-12 of AUDIT-PROTOCOL.md §9.
