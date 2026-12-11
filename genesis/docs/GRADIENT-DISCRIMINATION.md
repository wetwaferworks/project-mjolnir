# Gradient discrimination: what actually proves frozen is not detached

**Status:** verification note, Genesis Phase I. Written by Crew GE,
December 11, 2026, under Gizmo's Consolidated Technical Disposition
finding F-03, on the evidence of Crew CG's independent verification.
It corrects the explanation of the g9 discriminator given in
PROTOTYPE-CHARTER.md §5 and in Crew CB's report §2. The original
texts are not rewritten; the charter carries this correction as an
appended errata, and this document is the full statement.

## The correction

The charter's g9 row describes the freeze-semantics test as:
"∇θL via the workspace path is nonzero and finite-difference-matching
(§5.1's discriminating test)". Read plainly, that credits the
finite-difference (FD) match as a co-discriminator between a frozen
Metacognate (gradients flow, updates suppressed) and a detached one
(no gradient through the workspace at all).

Crew CG tested that reading by injecting a real detachment: the
gradient into W3 zeroed at exactly the point path P3 fills it, a
stop-gradient at `a = A_M(W_3)`. The battery caught the fault — but
not through the FD probes. Under the fault:

- every workspace-path analytic gradient was exactly 0;
- the FD values were 0 or ±2.38e-04;
- the per-scalar relative errors were therefore ≤ 2.38e-04, **inside**
  the charter tolerance of 1e-3, so probes g3–g8 and even the
  exhaustive θW check "passed" against a fully detached backward;
- the two failures were the aggregate assertion `‖∇θL‖ > 0`
  (the norm collapsed from 2.6175e-02 to exactly 0) and the
  downstream check that θL actually updates under F1 in `learn()`.

The reason is arithmetic, not subtlety. The charter tolerance is
`|analytic − fd| / max(1, |fd|) < 1e-3`. At miniature scale the
workspace-path gradients are ~1e-4, so the denominator is 1 and the
test is an *absolute* tolerance of 1e-3 against quantities an order
of magnitude smaller: a gradient of exactly zero passes against any
true gradient below 1e-3. FD matching at this tolerance, on these
magnitudes, cannot distinguish detached from correct. The
discriminating weight sits in the **aggregate nonzero-norm
assertion** and the **F1 update check** — and, since GE, in the
strengthened battery described below.

A related phrasing in CB's report §2 says the gradient was verified
"under the F1 forward". Gradients in this implementation do not
depend on the freeze configuration (freezing is optimizer-side,
architecture §5.1); the battery computes them under the default
configuration and checks F1 through policy derivation and the
optimizer. The substance was correct; the phrase was loose.

## The FD resolution floor

Central differences at ε = 1e-3 in FP32 return values quantized in
steps of ~2.38e-04 (one FP32 ulp of a loss near 4.85, divided by
2ε). No per-scalar FD statement finer than that step is available at
this ε, whatever the tolerance written beside it. Consequences the
verification record should carry explicitly:

- Per-scalar FD is a *correctness* check only where the gradient is
  comfortably larger than the step (≳ 2e-3). There it is strong:
  on the correct implementation the largest-gradient probe of each
  family agrees with FD to at most 2.8e-04 absolute.
- θW's gradients (max 1.8e-05) sit an order of magnitude *below* the
  FD step. The exhaustive θW comparison in the charter battery is
  retained, but its evidentiary weight is weak for the same reason
  as g3–g8's; θW discrimination rests on the per-block norm floors
  below.

## The strengthened battery (test_genesis_grad)

Four layers, each aimed at a different failure shape. Configuration
throughout: model seed 42, T2 train batch of 4, T = 12, seed 1002,
cycles = 3 unless a control says otherwise. The configuration is
deterministic, so floors set at or below half the measured value
carry no false-positive margin problem; a detached path reads
exactly 0 and fails by the full floor.

1. **Per-path norm floors** (path classes of architecture §5).
   Family floors: ‖∇θL‖, ‖∇θR‖ ≥ 1e-2 (measured 2.62e-02, 3.56e-02 —
   these gradients exist *only* through the workspace chain, per the
   architecture's non-paths, so the floors are g9's assertion
   strengthened and applied to both hemispheres); ‖∇θC‖ ≥ 1e-2;
   ‖∇θW‖ ≥ 1e-4; ‖∇θA‖, ‖∇θM_core‖ ≥ 3e-1. Per VCC block and side:
   writer A_L/A_R ≥ 1e-3, G_L/G_R ≥ 3e-5, g0_L/g0_R ≥ 5e-5, reader
   P_WL/P_WR ≥ 5e-4, θW block ≥ 1e-5 (measured minima: 3.3e-3,
   7.9e-5, 1.6e-4, 1.7e-3, 3.1e-5 respectively). A single block's or
   side's detached route now fails by name, where the aggregate
   family norm would not notice it.
2. **Exact-zero controls.** Configurations where a path is closed
   by construction must read exactly 0.0 on the closed side and
   nonzero on the open side: cycles = 0 and comm_disabled (whole
   workspace chain zero; P1 and P2 alive); cycles = 1 (readers
   exactly zero — P6 has no cycle-0 path — while writers already
   carry gradient), cycles = 2 (readers nonzero); W_A = 0 in a copy
   (the whole chain exactly zero while θM_core and b_A stay nonzero —
   the constructive proof that P3 is the sole entry of the learning
   signal into the workspace pathway).
3. **An exact identity with provable sign (P1).**
   ∂L/∂b_M2[v] = softmax(logits)[v] − 1[v = target] by construction.
   All 128 entries are compared against the forward's own logits,
   value and sign: negative at the target, positive elsewhere.
   Measured worst deviation on the correct implementation:
   2.6e-08. This is a proof-grade check, not a tolerance-grade one.
4. **Scale-aware FD.** On the largest-gradient probe of each family
   (each probe first asserts its own magnitude, so the probe set
   cannot silently weaken), agreement requires **both**
   |analytic − fd| ≤ 1e-3 (absolute; > 3× the worst measured error
   on the correct implementation, 2.8e-04) **and**
   |analytic − fd| / max(|fd|, family RMS gradient) ≤ 0.25
   (> 2× the worst measured scaled error, 0.106; an analytic zero
   against a resolved FD value scores 1.0). The relative term never
   divides by a near-zero scale, so smallness cannot launder a
   detached gradient into a pass, and the absolute term catches
   magnitude errors (e.g. a halved gradient) that pure norm checks
   cannot see.

## The negative controls (permanent)

`genesis/tests/faults/` holds five scripted faults against
`gen_backward.c`; `genesis/tests/run_negative_controls.sh` applies
each to a sacrificial copy, rebuilds, and runs both batteries. The
control passes only when the strengthened battery fails on every
fault with its named discriminating check among the failures. The
charter battery's verdicts are recorded for the record.

Results, Crew GE run of December 11, 2026 (script exit 0; the
unfaulted tree passes both batteries first):

| Fault | What it breaks | Charter battery | GE battery | Caught by |
|---|---|---|---|---|
| A | complete detachment at the adapter boundary (CG's fault) | fails, 2 failures | fails, 84 failures | ‖∇θL‖ floor and every per-path floor below it |
| B | block 3's writer route only | **passes (not caught)** | fails, 7 failures | per-block writer floors for block 3 |
| C | the P6 reader return (context gradients discarded) | **passes (not caught)** | fails, 20 failures | per-block reader floors |
| D | adapter gradient halved; nothing detached | **passes (not caught)** | fails, 6 failures | scale-aware FD only — every norm floor still passes |
| E | the right side's writer route only | **passes (not caught)** | fails, 37 failures | ‖∇θR‖ floor and the right-side per-block floors |

Fault D is the instructive one: nothing is detached, every norm
floor still passes, and only the scale-aware FD layer sees that the
workspace chain's magnitudes are wrong by 2×. That is why the layers
are plural.

## Honest limits

- Norm floors are configuration-specific evidence, not universal
  constants; they certify this miniature in this configuration.
  A different task, seed, or scale re-measures before it re-floors.
- The aggregate-norm weakness F-03 names is mitigated, not
  abolished: per-block floors still aggregate within a block. A
  fault that detached one *cell* of one block's merge, leaving the
  block norm above its floor, would need the FD layer or a finer
  floor to catch; no such fault is in the control set, and the gap
  is named here rather than papered over.
- FD at ε = 1e-3 cannot resolve gradients below ~2.4e-04 per
  scalar; families whose gradients live there (θW) are discriminated
  by norms and controls, not by FD, and their FD checks should not
  be cited as if they were.
