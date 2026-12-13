# Validation-Reuse and Independent-Audit Protocol — Genesis / Mjolnir Learning Authorization

**Crew:** GI — Validation Reuse and Independent Audit Design
**Date:** December 11, 2026
**Authority:** Gizmo, *Consolidated Technical Disposition & Forward Research
Directive* (2026-12-11), Finding F-02 and §10 row GI, authorized in full
by JD Dec 11, 2026.
**Status:** Design. This document changes no code. It specifies the
protocol that a future implementation crew builds and that Crew GJ
verifies against (§9 of this document).
**Builds on:** GENESIS-ARCHITECTURE.md §§5.2, 6, 9 (the `learn()`
transaction, its acceptance rule, and its journaling requirements);
JOURNAL-MAPPING.md (the GJN1 format); Crew GD's F-01 correction (both
acceptance operands evaluated on the same validation set, operands
journaled). Where this protocol and GD's correction meet, the corrected
design is assumed: `loss_pre` and `loss_post` are both acceptance-set
losses.

---

## 0. The problem, stated precisely

F-01 was a defect: the acceptance comparison used two different data
sets on its two sides. F-02 is not a defect in any single comparison.
It is a property of the *loop*:

> Every acceptance decision is a query against a finite acceptance
> set. Accepting only candidates that do not worsen the measured loss
> on that set selects, in part, for candidates whose errors happen to
> flatter that set. Repeated over many candidates, the committed
> lineage accumulates acceptance-set-specific noise as apparent
> progress, even if no candidate ever trains on the set and even if
> every individual comparison is computed correctly.

This is selection overfitting (adaptive overfitting at the
authorization gate). Three properties make it dangerous here:

1. **It is silent.** Every journal record is accurate; every operand
   is honestly computed. The corruption is in what the operands
   *mean* after hundreds of selection rounds.
2. **It compounds.** Under the null (no true improvement available),
   each acceptance banks on average
   `sigma_A * sqrt(2/pi)` nats of phantom improvement, where
   `sigma_A = s / sqrt(n_A)` is the standard error of one acceptance
   comparison, `s` the per-example loss-difference standard
   deviation, and `n_A` the acceptance-set size. The phantom total
   grows linearly in accepted candidates.
3. **It is aimed at exactly the regime Mjolnir is building toward:**
   recurrent learning with repeated candidate evaluation (directive
   F-02). A single miniature campaign barely queries its validation
   set; a dream-mediated production loop would query it thousands of
   times.

**Toy-model evidence** (Crew GI, `selection_overfit_sim.py`, a
deliberately simplified model — Gaussian per-example loss differences,
one candidate per query, `eps_tol = 0`, `s = 1.5` nats; not a
measurement of any real system): at the miniature's validation size
(`n_A = 256`), a lineage with *no true improvement available* reports
a claimed improvement of **−1.75 nats after 25 acceptances** and
**−7.99 nats after 100**, while an independent audit set reports
−0.03 and −0.11 respectively (truth: −0.07 and −0.20). The observed
phantom rate per acceptance matches the theoretical
`sigma_A * sqrt(2/pi)` to three digits at `n_A` = 64, 256, and 1024
(0.1485 vs 0.1496; 0.0752 vs 0.0748; 0.0374 vs 0.0374). In a
real-learning regime (every candidate truly improves by 0.02), the
audit set tracks the truth (−0.50 measured vs −0.54 true at 25
acceptances) while the acceptance set overstates the improvement
roughly fourfold (−2.81 claimed). Selection therefore inflates
*claims* even when learning is real; the gap defined in §4 isolates
the phantom component in both regimes.

The protocol's answer is Gizmo's separation, made mechanical:

- **Training data** optimizes parameters.
- **Acceptance data** authorizes candidates — and is a *consumable*,
  spent by queries and retired on a budget.
- **Audit data** measures generalization — independently, on a
  cadence, with consequences (warn, freeze, quarantine), and never
  feeds candidate selection.

---

## 1. Dataset roles and the registry

### 1.1 Roles

| Role | Used for | Read by | Never |
|---|---|---|---|
| TRAIN (T) | gradient computation inside `learn()` (S4–S8) | the learning loop | used as an acceptance or audit operand |
| ACCEPT (A) | the S9/S11 acceptance comparison, both operands (post-F-01) | `learn()` at S9; the auditor | used for gradients, early stopping, or candidate generation |
| AUDIT (U) | periodic generalization measurement of committed states | the audit process only | read by the learning loop; used in any acceptance decision; used for training |

One data set holds exactly one role for a given lineage at a time.
Roles are per-lineage: the same examples may serve a *different*
lineage in a different role only under the recycling rules of §3.4.

### 1.2 Identity and registration

Every set in any role is a **registered dataset**: an immutable,
versioned artifact identified by

```
dataset_id = <role>-<lineage-or-task>-<name>-v<version>
```

and a **content hash**: SHA-256 over the canonical serialization of
its examples (for synthetic data, over the generator's example-id
stream; see §1.3). Registration is a journal event (§5) and records:

- `dataset_id`, role, content hash, size `n`;
- **source descriptor**: for synthetic data, generator identity and
  version plus the seed range or partition rule (the miniature's
  generator already draws splits from disjoint seed ranges —
  1000+/2000+/3000+ per task in Crew CB's campaign; registration
  makes that discipline explicit and checkable); for real data, the
  source and collection rule;
- **provenance class** (Genesis §10: actual / teacher-provided /
  simulated), recorded distinctly, as batches already are;
- **budget**: for A, the query budget `K_max` (§2.2); for U, the
  audit budget `J_max` (§3.5); for T, none;
- **status**: `active`, `retired`, or `burned` (§3.4, §7.1);
- the registering authority (the same external authority class that
  issues learning policies at S2).

A set that is not registered does not exist, protocol-wise: `learn()`
admission (S1/S2) refuses a transaction whose policy names an
unregistered, retired, burned, or exhausted set in the A role
(§6.2).

### 1.3 Disjointness

T, A, and U for one lineage must be pairwise disjoint at the example
level. Disjointness is established **by construction** (disjoint seed
ranges or disjoint partitions of a master stream, as the miniature's
generator already does) and **verified at registration** by
example-hash intersection: the registration record carries the hash
of the sorted example-id set, and the registrar checks pairwise
intersections against every other active registration for the
lineage. A registration that intersects an active set in another
role is refused. For real data, near-duplicates (same underlying
item, different surface form) are the operator's declared
responsibility at registration; the protocol enforces exact-hash
disjointness and records the dedup rule used.

### 1.4 One role per task family

Datasets are registered per task family. A single A spanning several
task families invites cross-task masking (selection gains on one
family hiding overfitting on another). Audits report per-family
figures when a lineage spans families (§4.3).

---

## 2. Sizing and budgets

### 2.1 The noise scale of one comparison

A single acceptance comparison on A has standard error
`sigma_A = s / sqrt(n_A)`, where `s` is the per-example
loss-*difference* standard deviation (candidate vs start, per
example). `s` is estimated from data, not assumed: at A's first use,
and re-estimated at each refresh, the harness computes per-example
loss differences for a small number of real candidate evaluations
and journals the estimate in the registration's first-use record.
Budgets computed from a wrong `s` are wrong in proportion; the audit
mechanism of §4 does not depend on the registration estimate (its
standard errors are computed from audit-time measurements, §4.3),
so a bad estimate degrades planning, never detection.

### 2.2 The acceptance budget `K_max`

Under sequential single-candidate acceptance (the `learn()` shape),
the expected phantom improvement after `K` accepted candidates is
approximately `K * sigma_A * sqrt(2/pi)` at `eps_tol = 0`. (If a
harness ever evaluates several candidates per step and takes the
best, the per-step rate rises toward
`sigma_A * sqrt(2 ln m)` for `m` candidates; the budget formula
below uses the sequential rate, and §3.1 counts *queries*, so a
best-of-m harness spends its budget m times faster and stays inside
the same accounting.)

The policy declares a **phantom budget** `B_phantom`: the largest
total phantom improvement the lineage may accumulate on one
acceptance set before that set must be retired — sensibly set at or
below the smallest improvement the lineage is allowed to *claim*
from acceptance records. Then

```
K_max = floor( B_phantom / ( sigma_A * sqrt(2/pi) ) )
```

is A's budget in **accepted candidates**, and the query budget
(§3.1) is derived from it by the policy's expected acceptance rate,
or set directly. Worked miniature numbers (`s = 1.5`, `n_A = 256`,
so `sigma_A ≈ 0.094` and the phantom rate ≈ 0.075 nats/acceptance):
a phantom budget of 0.5 nats yields `K_max ≈ 6` acceptances. That is
small, and it is honest: at `n_A = 256` an acceptance set is a
*nearly single-use* instrument for authorizing a learning lineage,
which is precisely why §4's audits — not the budget alone — carry
the protocol, and why production regimes need larger acceptance
sets (at `n_A = 65536`, `sigma_A ≈ 0.0059`, the same phantom budget
permits ≈ 107 acceptances, and audits at the §4.2 cadence keep the
*interval* phantom far below `B_phantom` in any case).

### 2.3 Audit-set sizing

The audit compares improvements measured on A and on U (§4.3); its
precision is governed by both sets. Guidance:

- `n_U >= n_A` is the floor. `n_U >= 4 * n_A` is recommended: U's
  contribution to the gap's standard error then inflates it by at
  most ~12% over the A-only floor, so audit precision is governed
  by A's noise, as it should be — A is the instrument under
  suspicion.
- U must be large enough that the audit can detect a gap of
  `delta_min` (§4.4) over one audit interval at the interval's
  acceptance count; the implementation computes this from measured
  per-example differences at audit time and journals the achieved
  standard error with every audit record. An audit whose standard
  error exceeds `delta_min` is recorded as **low-power** and does
  not count as a passing audit for promotion purposes (§4.2).

---

## 3. Lifecycle: draw, spend, refresh, retire

### 3.1 Queries are the currency

Every S9 evaluation of a candidate against A is one **query**,
whether the candidate is accepted, rolled back, or the transaction
later aborts. Selection acts on evaluated candidates, not only on
accepted ones, so the budget accounting counts queries. Each
`learn()` journal record carries A's query counters before and
after the transaction (§5.2), making cumulative exposure
reconstructible from the chain alone.

### 3.2 Milestones

Against A's declared budgets, the harness journals a milestone
record at **50%** and **80%** of the query budget (each also
triggers an audit, §4.2), and at **100%** the set is **exhausted**:
any subsequent `learn()` naming it aborts at S1/S2 with cause
`acceptance-set-exhausted` (§6.2). There is no grace allowance and
no silent fallback to another set; continuing the lineage requires
a policy naming a fresh registered A.

### 3.3 Refresh

A refresh is a **new draw**: examples that have never served this
lineage in any role. Reshuffling, re-splitting, or re-seeding the
*same* example pool is not a refresh — the lineage has already
adapted to those examples through selection, and re-presenting them
under a new partition restores nothing. A refreshed A gets a new
`dataset_id` version, a new registration, and a fresh budget; the
old set is retired (§3.4) in the same journal sequence, so the
chain shows an unbroken succession of authorizing sets.

### 3.4 Retirement and recycling

A is retired when any of: budget exhausted; an audit freeze names
it; contamination is suspected (§7.1); the policy declares a
distribution change (§7.4). Retirement is journaled with its cause.
A retired A:

- is never again an acceptance or audit set for this lineage;
- **may** be recycled into TRAIN for this lineage, but only after
  the lineage's next audit passes on the successor A/U pair, and
  the recycling is journaled (training on a set the lineage was
  selected against is legitimate training data use; doing it before
  the next audit would confound that audit's baseline);
- is never recycled into U for this lineage, under any
  circumstances. A set the selection loop has touched cannot later
  certify that loop.

U retirement and refresh follow the same new-draw rule (§3.5).

### 3.5 The audit set is also consumed — slowly

U never selects anything, so it does not overfit by selection. It
is consumed by two weaker channels: verdict feedback (§4.5 bounds
this to a few categorical bits per audit) and repeated
freeze/quarantine decisions taken against it. U therefore carries
an **audit budget** `J_max` (default 50 audits, policy-declared),
after which it is retired and refreshed by a new draw. A lineage
whose U is exhausted and not yet refreshed is in the fail-closed
state of §7.2 the moment an audit falls due.

---

## 4. The audit mechanism

### 4.1 Independence

The audit is executed by a component **outside the
candidate-generation loop**:

- It reads only **committed** checkpoints (the live checkpoint and
  the audit-baseline checkpoint, §4.3). It never evaluates an
  unaccepted candidate: reacting to an audit of a candidate *is*
  selection on U, and is prohibited by construction, not by
  discipline.
- Its timing is determined by counters fixed in policy (§4.2),
  never by the content of recent candidates ("audit when things
  look good" is selection on U through the timing channel).
- The learning loop cannot read U, cannot read per-example audit
  losses (none are ever recorded; §5.3), and receives from the
  audit only the verdict channel of §4.5.
- At miniature scale this independence is *procedural* — a separate
  program invocation over committed checkpoints, with U held in
  storage the `learn()` code path never opens (§8). At production
  scale it must additionally be *organizational*: a separate
  process and role, so that no code path in candidate generation
  can name U's location. The protocol's requirements are written
  for the production property; §8 states which parts bind now.

### 4.2 Cadence and triggers

An audit is **due** at the earliest of:

1. **Acceptance interval**: every `N_acc` accepted candidates since
   the last audit, where
   `N_acc = max(1, floor( delta_min / ( sigma_A * sqrt(2/pi) ) ))`,
   capped by a policy maximum (default cap 100). The formula keeps
   the *expected phantom per interval* at or below `delta_min`:
   at the miniature's `n_A = 256` this yields `N_acc = 1` (audit
   effectively every acceptance — cheap and correct at that scale);
   at `n_A = 65536` it yields ≈ 21.
2. **Query interval**: every `Q_max` S9 queries since the last
   audit (policy-declared; default `10 * N_acc`), covering
   high-rejection regimes where selection pressure accumulates
   without acceptances.
3. **Budget milestones**: A crossing 50% or 80% of its query
   budget (§3.2).
4. **Promotion**: before any event that promotes a lineage's
   state — a pin bump, a phase gate, a merge ratification, a
   checkpoint becoming another system's starting point — a
   **promotion audit** is mandatory and must return PASS
   (§4.4). A low-power audit (§2.3) does not satisfy a promotion.
5. **Manual**: the policy authority may trigger an audit at any
   time; the trigger and authority are journaled.

An audit that is due and not executed blocks further acceptances
exactly as a freeze does (§7.2): the cadence is part of the
authorization, not a reporting nicety.

### 4.3 What an audit measures

Let `theta_base` be the checkpoint that was live at the previous
audit (or the lineage's starting checkpoint), and `theta_now` the
currently live checkpoint. The auditor evaluates, on the *same*
committed states:

```
dA = L_A(theta_now) - L_A(theta_base)     (claimed interval change)
dU = L_U(theta_now) - L_U(theta_base)     (audited interval change)
G  = dU - dA                              (generalization gap)
```

Negative `dA`/`dU` are improvements. `G > 0` means the acceptance
set overstates the interval's progress by `G` nats; `G` is the
phantom component of the interval's claim. The auditor also
computes `G` and `dU` **cumulatively** since lineage start and
journals both; verdicts (§4.4) act on the interval figures, and the
cumulative figures are the quarantine review's evidence (§4.6).

Standard errors are computed at audit time from the measured
per-example loss differences on each set (never from the
registration estimate of `s`):

```
SE_G = sqrt( Var_A(diff)/n_A + Var_U(diff)/n_U )   (accumulated over
       the interval's accepted lineage segment; the implementation
       journals its exact estimator)
z_G  = G / SE_G ;  z_U = dU / SE_U
```

**Fresh-probe cross-check.** At each audit the auditor also draws a
small **probe set** P — fresh examples from the same distribution,
size at least `n_A`, drawn at audit time, used for this audit only —
and evaluates `dP` for `theta_now` vs `theta_base`. If
`|dU - dP|` exceeds 3 standard errors of their difference, U itself
is suspect (contamination, §7.1, or distribution shift, §7.4) and
the audit verdict is ESCALATE (a review trigger, journaled; the
lineage is held as under §4.4 FREEZE until review). After use, P
may be folded into TRAIN only; it never joins A or U.

### 4.4 Verdicts and their teeth

The verdict is a deterministic function of journaled inputs
(`G`, `z_G`, `dU`, `z_U`, `delta_min`, counters), so any reviewer
can recompute it (§5.4). `delta_min` is the policy-declared
smallest gap worth acting on (a loss-scale quantity; suggested
default 0.1 nats for cross-entropy at miniature scale). Gaps below
`delta_min` are not actionable regardless of `z` — with enough
data, trivially small gaps become statistically crisp, and the
protocol does not freeze lineages over trivia.

| Verdict | Condition | Effect |
|---|---|---|
| **PASS** | `z_G <= 2` or `G < delta_min` | Interval's claims stand (reportable figure: `dU`, §4.5). Counters reset; `theta_now` becomes the new audit baseline. |
| **WARN** | `z_G > 2`, `G >= delta_min`, and `z_U <= -2` (audited improvement is real) | Learning is real but its *claims* are inflated. The interval's reportable improvement is `dU`, not `dA`. Next audit interval is halved. A's refresh is pulled forward to the next refresh point. No freeze. A second consecutive WARN with a larger `G` escalates to FREEZE. |
| **FREEZE** | `z_G > 3`, `G >= delta_min`, and `z_U > -2` (no confirmed real improvement while claims are material); or ESCALATE unresolved; or an audit due with no valid U (§7.2) | `audit_hold` is set for the lineage (§6.3): no new `learn()` passes S2. In-flight transactions follow §6.4. The hold is cleared only by a journaled **release** from the policy authority, or superseded by a **quarantine** decision (§4.6). |
| **QUARANTINE** | Decided at freeze review; automatic if the first audit after a release again meets FREEZE conditions | §4.6. |

Worked check against the toy model (§0): null regime, first audit
at 25 acceptances — `G = 1.72`, `z_G = 3.56`, `dU = -0.03`
(`z_U ≈ -0.3`): **FREEZE**, at the first audit. Real-learning
regime, first audit — `G = 2.31`, `z_G = 4.78`, `dU = -0.50`
(`z_U ≈ -4.3`): **WARN**, not freeze: the learning is real, the
claim is corrected to the audited figure, and the lineage
continues under a tightened cadence. The distinction between these
two outcomes is the whole design: the audit judges *claims*, and
only unsupported claims stop the line.

### 4.5 The verdict channel is deliberately narrow

The learning loop and its operators receive from an audit exactly:
the verdict, the hold state, the cadence adjustment, and the
aggregate figures `dA`, `dU`, `G` (the journaled audit record,
§5.3). Per-example audit losses are never computed into any record
the loop can read — in fact the auditor journals aggregates only.
Two honest boundaries:

- The channel leaks a few bits per audit by design; that is the
  price of having consequences at all, and §3.5's audit budget
  bounds the total.
- The protocol defends against the *automated* selection loop and
  against *unrecorded* adaptation. A human operator who reads
  audit aggregates and hand-tunes the candidate generator is
  adapting through the audit channel — but every such change is a
  policy or configuration change, which S2 journals with its
  identity. Adaptation through U is therefore never *invisible*;
  making it impossible is beyond any protocol that reports
  anything, and this one does not pretend otherwise.

### 4.6 Quarantine

Quarantine disposes of a lineage segment, never of evidence:

- The **suspect segment** is every acceptance since the last PASS
  audit (including any `post_hold_acceptance` records, §6.4).
- The live checkpoint **reverts** to the last PASS-audit
  checkpoint — the last state whose generalization was
  independently confirmed. The reversion is a harness-level
  live-pointer move, journaled as a `quarantine` record naming the
  segment range (lineage id + acceptance ordinals), the reverted
  head digest, and the authorizing decision.
- Quarantined checkpoints are **retained**, flagged
  non-promotable, and their journal records are untouched
  (append-only is absolute; the threefold rule — do not delete
  anything — applies to disgraced checkpoints exactly as to good
  ones). Re-adopting any quarantined state requires a fresh
  policy, a fresh A, and a passing promotion audit; it is a new
  authorization, not an un-quarantine.
- Nothing in quarantine reaches backward past the last PASS: the
  protocol's cadence exists so that the maximum loss from a
  fully-phantom segment is one audit interval of acceptances.

---

## 5. Journaling and provenance

### 5.1 Principle

The journal must let a later reviewer — Crew GJ, or any reader with
the chain and the registry — reconstruct, **for every accepted
candidate**: which acceptance set authorized it (id + hash), what
the operands were, what the set's cumulative query exposure stood
at, which audit regime was in force, and which audit verdicts
bracket it. This extends GD's F-01 item 7 (journal the actual
comparison operands and decision) from the single transaction to
the lineage, and it matches the PCHIE authorization architecture's
standing requirement (directive §9): for every learning-state
change, the record establishes **what was authorized, what changed,
and whether it committed or rolled back**. When Genesis learning
integrates with PCHIE, each protocol event below maps to a bolt
event-ledger entry under a code allocated in bolt first (the
standing allocation rule); the GJN1 records are designed so that
mapping is field-for-field.

### 5.2 The `learn` record — required content

GJN1's existing fields stand (`policy`, `batch`, `start`,
`candidate`, `loss_pre`, `loss_post`, `gates`, `outcome`, ...).
Under this protocol, a conforming `learn` record additionally
carries, as named content:

- **`accept`**: the A dataset id + content hash against which
  `loss_pre`/`loss_post` were computed. (Post-F-01 both operands
  are on A; binding the set's identity *adjacent to the operands*
  is what prevents the reader-confusion mode of CG's Finding 1
  from recurring in the opposite direction.)
- **`q`**: A's query counters (before, after) for this
  transaction. Normally (q, q+1); a harness evaluating multiple
  candidates per transaction records the true count.
- **`lineage`**: lineage id + acceptance ordinal (ordinal present
  iff `outcome = accepted`; rolled-back and aborted records carry
  the lineage id and `-`).
- **`audit_ref`**: the U dataset id + hash in force under the
  active policy, and the journal seq of the lineage's most recent
  audit record (or `-`). Every acceptance thus names the audit
  regime that brackets it without U ever entering the decision.
- The **policy record** verified at S2 must itself name: all three
  role bindings (T source descriptor; A id + hash + budgets; U id
  + hash + audit budget), `eps_tol`, `delta_min`, the cadence
  parameters (`N_acc`, `Q_max`), and the lineage's hold state at
  verification time.

### 5.3 New record kinds

The protocol requires four record kinds beyond `ponder`/`learn`,
all in the same hash chain, all append-only under the existing
chain rules (appends refuse on a broken chain):

| Kind | When | Carries (minimum) |
|---|---|---|
| `dataset` | registration, refresh, retirement, burn | §1.2 fields + cause for retirement/burn + supersedes pointer |
| `audit` | each executed audit | trigger (cadence / milestone / promotion / manual + authority), baseline and current checkpoint digests, A and U ids + hashes, `n_A`, `n_U`, `dA`, `dU`, `G`, `SE_G`, `z_G`, `z_U`, cumulative figures, probe result `dP` and cross-check outcome, counters (queries/acceptances since last audit), verdict, resulting hold state, low-power flag (§2.3) |
| `hold` / `release` | freeze set; authority clears it | lineage, cause (audit seq or fail-closed trigger), authorizing identity for release, the review summary for a release-after-freeze |
| `quarantine` | §4.6 decision | lineage, segment ordinal range, reverted head digest, authorizing decision, disposition of the segment |

**Format consequence, stated plainly:** GJN1 as implemented
(`gen_journal.c`) knows `kind ∈ {ponder, learn}` and a fixed field
list. This protocol's records require a **GJN1 revision** — new
kind values and the §5.2 fields — executed the way this repository
executes format changes (C first, JOURNAL-MAPPING.md updated in
the same change, verifier extended). Until that revision lands, an
implementation may keep registrations and audit records in a
**companion registry journal** — its own hash-chained append-only
file, each record cross-linked to the GJN1 chain by (seq, hash) of
the nearest GJN1 record — and that interim is conforming *only*
if the cross-links make the §5.4 reconstruction possible from the
two files together. Stuffing operands or dataset bindings into
GJN1's free-text `notes` is **not** conforming: authorization
evidence gets named fields, not prose.

### 5.4 The reconstruction property

From the journal (plus the interim companion file, if used) alone,
a reviewer must be able to recompute: (a) every acceptance's
authorizing set and operands; (b) cumulative query exposure of
every A at every point in the chain; (c) every audit's verdict from
its journaled inputs via §4.4's function; (d) the exact lineage
segment any quarantine disposed of; (e) that no acceptance exists
whose bracketing audit regime cannot be named. §9 turns each of
these into a checkable test.

---

## 6. Interaction with the `learn()` state machine

### 6.1 The audit is not a state

The audit does not sit inside the transaction — in particular it
never sits between S9 and S11. An audit consulted by an acceptance
decision would make U an acceptance input, which is the bypass
F-02 exists to prevent, and would also violate the architecture's
authorization boundary (GENESIS-ARCHITECTURE.md §6: S8 and S11 are
the only parameter-changing transitions, gated by the S2 policy).
Audits happen **between** transactions, over committed states.

### 6.2 Admission hooks (S1/S2)

Two checks join the existing admission/policy verification:

- **Set validity**: the policy's named A must be registered,
  `active`, and unexhausted; the named U must be registered and
  `active`. Failure aborts at S1/S2 with the journaled cause
  (`acceptance-set-exhausted`, `acceptance-set-retired`,
  `audit-set-invalid`) and parameters untouched — mechanically the
  same shape as the existing S2 abort for a non-external policy.
- **Hold check**: if the lineage is under `audit_hold`, S2 refuses
  with cause `audit-hold`. A transaction under a hold does not
  compute a forward pass "to be ready"; it aborts, and the abort
  is journaled like any other.

### 6.3 The hold is harness state, set by journal records

`audit_hold` is a per-lineage flag held by the harness (the same
ontological class as Mjolnir's HEAD pointer: mutable operational
state whose every change is journaled). It is set by an `audit`
record with verdict FREEZE (or by the fail-closed rule, §7.2,
which journals a `hold` record naming the trigger) and cleared
only by a `release` record from the policy authority. Because S2
checks the flag, the chain order gives the semantics: **no
transaction whose S2 verification follows the freeze record's
append may proceed.**

### 6.4 In-flight transactions

A transaction that passed S2 *before* the hold was set completes
its S3–S11 path under the policy it verified — the protocol does
not reach inside a running transaction (the transaction contract's
determinism is worth more than the one-transaction race window,
and the window is bounded and visible). If such a transaction
accepts after the freeze record, its `learn` record is flagged
`post_hold_acceptance`, and the acceptance belongs to the suspect
segment by default in any later quarantine (§4.6); a quarantine
review may exclude it only by naming it and saying why.

### 6.5 Rollback interplay

Per-transaction rollback (S11′) is untouched: it is the candidate's
disposal, inside the authorization boundary. Quarantine (§4.6) is
a different operation at a different level — disposal of a
*committed segment* by the harness, on audit evidence, journaled
as its own record. The two never substitute for each other: a
lineage cannot "roll back" its way out of a freeze, and an audit
never rewrites a past transaction's outcome.

---

## 7. Failure and edge cases

### 7.1 Contamination

If examples from U are found in T or A (registration intersection
check, §1.3, or any later discovery), or U is shown to have
influenced any decision: U is **burned** — retired with cause
`contaminated`, journaled, never reused for this lineage in any
role. Every audit verdict since the earliest point contamination
could have begun is void; the lineage reverts to its last
pre-contamination PASS state or, if that cannot be established,
freezes pending review. The same applies, mutatis mutandis, to A
contamination (A examples in the candidate generator's inputs):
the set is burned, its acceptances since the earliest possible
contamination point are a suspect segment under §4.6. Detection is
by the registration hash-intersection checks re-run whenever any
set is registered or refreshed, plus the §4.3 probe cross-check as
the runtime tripwire.

### 7.2 No valid audit set — fail closed

If an audit is due and no valid U exists (exhausted, burned, never
drawn), the lineage enters `audit_hold` automatically, with a
`hold` record naming the trigger. The protocol's answer to "we
cannot measure generalization right now" is **stop accepting**, in
the same spirit as the journal's refuse-on-broken-chain rule.
Borrowing A as its own audit is prohibited in terms: A is
selection-exposed by construction, so an A-audit would measure a
gap near zero and certify nothing.

### 7.3 Small samples and low power

When `n_A` or `n_U` is small, `SE_G` is large and most gaps are
not significant: audits return PASS-by-insignificance. This is
honest but weak, so: (a) the low-power flag (§2.3) marks audits
whose `SE_G > delta_min`, and low-power audits never satisfy a
promotion; (b) `delta_min`'s floor means significance alone never
freezes; (c) at the miniature's sizes the *budget* rules (§2.2,
§3) do most of the protective work, because they do not depend on
statistical power at all. The protocol does not manufacture
certainty from small samples; it says what each mechanism can and
cannot see.

### 7.4 Distribution shift

If the task distribution changes (new task family, new generator
version, new data source), all three roles go stale together and
gap measurements across the shift boundary are meaningless. The
policy must declare a **lineage break**: new registrations for all
roles, a new baseline checkpoint, journaled as such. Audits never
compare across a break. The probe cross-check (§4.3) is the
tripwire that catches *undeclared* shift.

### 7.5 `eps_tol` interplay

Audits measure raw losses; tolerances never enter `G`. A lineage
that spends its full `eps_tol` at every step (accepting bounded
worsening on A by design) shows `dA ≈ 0` and `dU > 0` (true
worsening), hence `G > 0` — the audit catches tolerance-spending
exactly as it catches noise-banking. Policies that intend
tolerance-spending (deliberate exploration) should expect WARN/
FREEZE verdicts and say so in the policy, so the review record
shows the intent preceded the evidence.

### 7.6 Rejected-candidate pressure

A generator that retries rejected candidates with new seeds until
one passes is running best-of-m selection against A. The protocol
sees this correctly without special cases: every retry is a query
(§3.1), the query-interval trigger (§4.2) fires, and the budget
drains at the true rate. What the protocol cannot see is a
generator that adapts *within* a single transaction's candidate
construction using A's measured losses (e.g., line-searching on
A). That would make A a training input — a role violation, not a
protocol gap — and it is detectable in principle by the audit
(gap grows faster than the query accounting predicts) and
prohibited by §1.1's role table.

---

## 8. Applicability: what binds at miniature scale, what arms at scale

F-02 is, in Gizmo's own classification, a prospective architectural
risk, not a demonstrated defect in the current implementation. The
miniature has no recurrent acceptance loop: Crew CB's campaign
training ran as batch steps in a test harness, and `learn()` was
exercised as a transaction, not as a production loop. The protocol
is therefore phased:

**Binds now (miniature scale):**

- Three-role registration for any `learn()` campaign: disjoint
  T/A/U with journaled registrations (§1). The miniature's splits
  already satisfy disjointness by seed construction; registration
  makes it evidence.
- The §5.2 journal content for `learn` records (rides with the
  GJN1 revision, §5.3; interim companion registry permitted).
- Audit record kind, verdict function, and hold semantics
  **specified and exercised in test batteries** against the
  miniature's own `learn()` calls, so the machinery is verified
  before the loop it guards exists.
- Fail-closed (§7.2) and the S1/S2 set-validity and hold checks
  (§6.2) as specified behavior, testable per §9.
- One naming correction with immediate effect: the miniature
  campaign's published "test" split (seed 3000+task) has been
  reported against extensively in crew reports that the whole
  consortium reads. It is a fine *test* set; it is **not a pristine
  audit set**, and no future U may be a set whose numbers have
  been circulated. At miniature scale this costs nothing (draw a
  fresh seed range); it is recorded here so the habit forms before
  the data is real.

**Arms at scale (recurrent production regime):**

- Numeric enforcement of budgets, milestones, and cadence as
  defaults (the formulas bind whenever they are computed; their
  *consequences* matter when query volume is real).
- Quarantine-revert as a mechanical live-pointer operation
  (requires the live-checkpoint pointer of §10, tension 2).
- Organizational audit independence (§4.1), per-family
  stratification (§1.4), probe cross-checks as routine, audit
  budgets on U (§3.5).
- Integration with the PCHIE authorization architecture (§5.1)
  when Genesis learning joins the harness (Phase VI territory).

---

## 9. Acceptance criteria for this protocol (for Crew GJ)

Each property is checkable against an implementation claiming
conformance. "Journal" means the GJN1 chain plus, in the interim,
the §5.3 companion registry.

- **P-1 (registration precedes use).** For every `learn` record,
  the `accept` id + hash resolves to a `dataset` registration that
  precedes it in the chain, with status `active` at that point;
  likewise the `audit_ref` U id + hash. *Check:* chain scan.
- **P-2 (disjointness).** The registered example-hash sets of T,
  A, U for a lineage are pairwise disjoint at every point in the
  chain. *Check:* recompute intersections from registration
  records.
- **P-3 (query accounting).** For each A, the journaled `q`
  counters are monotone, increment exactly by the number of S9
  evaluations per transaction, and cumulative exposure is
  reconstructible end-to-end. *Check:* chain scan + a driven test
  campaign counting evaluations independently.
- **P-4 (cadence fires).** In a driven campaign crossing each
  §4.2 trigger, an `audit` record appears before the next
  acceptance after the trigger. *Check:* synthetic campaign per
  trigger class.
- **P-5 (the discriminator test).** A stub lineage whose candidate
  generator produces null candidates (no true improvement) against
  a small A must reach FREEZE within the first two audits, and a
  stub lineage with real improvement must reach WARN-or-PASS, not
  FREEZE, at its first audit. *Check:* fault-injection campaign
  in the style of CG's g9 injection, using the §0 toy parameters
  as the reference regime. A protocol implementation that cannot
  distinguish these two stub lineages fails, however elegant its
  records.
- **P-6 (hold has teeth).** With `audit_hold` set, a `learn()`
  invocation aborts at S2 with cause `audit-hold`, parameters
  bit-identical before and after (the same evidentiary shape as
  CG's `external = 0` check). *Check:* driven test.
- **P-7 (exhaustion has teeth).** A `learn()` naming an exhausted
  or retired A aborts at S1/S2 with the named cause; no fallback
  set is silently substituted. *Check:* driven test.
- **P-8 (verdict recompute).** Every `audit` record's verdict
  equals §4.4's function applied to its journaled inputs.
  *Check:* recompute over a real or synthetic chain.
- **P-9 (U is never read by the loop).** In an instrumented run,
  the candidate-generation and acceptance code paths open no
  storage belonging to U; no per-example U loss appears in any
  record. *Check:* instrumentation / code-path audit.
- **P-10 (quarantine drill).** After a driven FREEZE + quarantine,
  the live checkpoint digest equals the last PASS-audit baseline
  digest; quarantined checkpoints still exist and verify; the
  chain verifies end-to-end; no record was edited. *Check:*
  driven drill + chain verification.
- **P-11 (fail closed).** With an audit due and U invalid,
  acceptances stop (hold set, cause journaled) until a valid U is
  registered and the audit executes. *Check:* driven test.
- **P-12 (no silent policy change).** Every change to role
  bindings, budgets, thresholds, or cadence appears as a new S2
  policy identity in the chain; no acceptance exists under a
  policy the chain cannot produce. *Check:* chain scan.

---

## 10. Open tensions (named, not papered over)

1. **GJN1 needs a revision this protocol cannot enact.** The
   implemented format knows two record kinds and a fixed field
   list; §5.2–§5.3 require more. The revision is small and follows
   the repository's format-change discipline, but it is real work
   for an implementation crew, and GD's F-01 charter does not
   include it. Until it lands, conformance runs through the
   interim companion registry (§5.3), with its cross-link
   discipline as a genuine obligation, not a formality.
2. **Genesis has no lineage HEAD to revert.** Quarantine (§4.6)
   presumes a live-checkpoint pointer that can move. Mjolnir's
   version store has HEAD semantics for dream-cycle weights;
   Genesis checkpoints are GNCK1 files under a file discipline,
   and JOURNAL-MAPPING.md defers store unification to Phase VI.
   Until a Genesis live-pointer exists, quarantine is a journaled
   decision plus a procedural revert — verifiable after the fact
   (P-10 checks digests), not mechanically enforced at the moment
   of decision.
3. **The protocol guards `learn()`; the miniature's real training
   did not go through `learn()`.** Crew CB's regime training ran
   as repeated batch-gradient steps in a test harness. No
   acceptance records exist for it, and this protocol would have
   seen almost none of it. That is correct scope for an
   authorization protocol — but it means F-02 controls apply
   exactly when production training is *routed through* `learn()`,
   and any future recurrent training path that bypasses `learn()`
   bypasses this protocol entirely. Routing is an architectural
   commitment the consortium must make explicitly; this document
   cannot make it by itself.
4. **Audit independence at miniature scale is procedural.** The
   same operator runs the loop and the audit. The protocol's
   construction rules (committed states only, counter-driven
   timing, aggregates only) are all satisfiable by one careful
   operator, and §9's checks verify the construction — but the
   organizational independence §4.1 describes for production does
   not exist yet and should not be claimed.
5. **Thresholds are defaults, not findings.** `z` cutoffs of 2 and
   3, the `delta_min` default, `J_max = 50`, the cadence cap of
   100 — these are engineering defaults chosen for stated reasons,
   open to policy revision with evidence. The toy model (§0)
   supports the *shape* of the verdict function (gap significance
   plus audited-improvement significance), not the immortality of
   its constants.

---

## Appendix A — Toy model (evidence artifact)

`selection_overfit_sim.py` (Crew GI workspace,
`~/workspace/bench-tmp/genesis-gi-2026-12-11/`, SHA-256 of the
script and its output recorded in the crew report). Stdlib-only
Python, fixed seed 20261211, runs in under a second. It models
per-example loss differences as Gaussian with std `s = 1.5`,
candidates as true-delta draws (null regime: mean 0; real-learning
regime: mean −0.02), acceptance iff measured change on a fixed A
(`n_A ∈ {64, 256, 1024}`) is ≤ 0, audits every 25 acceptances
against `n_U = 4096`. Headline rows (null regime, `n_A = 256`):
25 acceptances → claimed −1.7533, audited −0.0314, gap 1.7218,
z = 3.56; 100 acceptances → claimed −7.9940, audited −0.1146, gap
7.8794, z = 8.15. Real-learning regime (`n_A = 256`): 25
acceptances → claimed −2.8127, true −0.5356, audited −0.5022, gap
2.3104, z = 4.78. The model is a justification aid for the
protocol's shape; every number it produces is labeled toy output,
and no claim in §§1–9 rests on it beyond the existence and
approximate rate of the selection effect, which the theory line
(`sigma_A * sqrt(2/pi)` per acceptance) states independently.

*End of AUDIT-PROTOCOL.md.*
