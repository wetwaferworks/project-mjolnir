# Mjolnir Genesis — Formal Architecture and Computation Contracts

**Crew:** CA — Formal Architecture (Phase I, paper work only)
**Date:** December 11, 2026
**Authority:** Gizmo, Mjolnir Genesis directive (complete, §§17–20 restored) and VCC-SLM companion specification; Morning Technical Disposition §C items 16–21, authorized in full by JD, Dec 11, 2026.
**Status:** Specification. No implementation exists yet. Every dimensional or definitional choice made in this document is logged in AMBIGUITIES.md; nothing was decided silently.
**Language discipline:** feasibility language only. Nothing in this document claims superiority, novelty, or awareness for the architecture.

---

## 0. Reading guide and notation

This document is the contract from which Crew CB builds the miniature prototype. Where a symbol appears, its shape appears with it. Shapes are written `[dim, dim, ...]`; a scalar is `[]`. All arithmetic in the reference design is **FP32** (Genesis §13; Disposition C24). Quantized storage (U16 binary32) is a separate later evaluation and appears nowhere in the reference computation.

Fixed geometry (JD's selections, VCC-SLM §2 items 3–7; Disposition C17–C19 — inputs, not variables):

| Symbol | Meaning | Value |
|---|---|---|
| `NB` | logical layer blocks per hemisphere | 8 |
| `XW`, `YW` | workspace grid coordinates | 8, 8 |
| `D` | workspace feature depth per cell | 256 |
| cycles | recurrent pondering cycles | exactly 3, `W0 → W1 → W2 → W3` |

Variable dimensions (bound per checkpoint; concrete miniature values in SHAPE-INVENTORY.md):

| Symbol | Meaning |
|---|---|
| `V` | token vocabulary size |
| `T_L`, `T_R` | input sequence lengths for the two hemispheres (independent, each ≥ 1) |
| `d_L`, `d_R` | hemisphere hidden widths (independent; need not be equal) |
| `d_A` | Metacognate adapter output width (a property of the seated Metacognate checkpoint; see §7) |
| `d_M` | Metacognate stand-in input-representation width (stand-in only) |
| `C_out` | output width of ŷ (task-defined) |

**Key invariant.** Every interface shape in this architecture — writers, workspace, merge, readers, adapter — is independent of `T_L` and `T_R`. Sequence length exists only inside the hemispheres and inside the Metacognate's own input handling. This is what makes the contracts below closable without knowing any future checkpoint's sequence behavior.

Cycle indexing: equations use `t ∈ {0, 1, 2}` for the three cycles; cycle `t` consumes committed workspace `W_t` and produces `W_{t+1}`. In the VCC-SLM §8 prose these are "Cycle 1, 2, 3" respectively.

---

## 1. The three seats and five parameter families

The system has three computational seats (Genesis §2): left hemisphere `H_L`, right hemisphere `H_R`, Metacognate `M`. Parameters partition into five families (VCC-SLM §11), with one bookkeeping refinement (AMBIGUITIES A-10):

| Family | Contents | Seat |
|---|---|---|
| `θL` | left hemisphere: token embedding, position embedding, all block weights | `H_L` |
| `θR` | right hemisphere: same structure, independent values | `H_R` |
| `θC` | Virtual Corpus Callosum: per block `b`, writers `A_L[b], G_L[b], g0_L[b], A_R[b], G_R[b], g0_R[b]` and readers `P_WL[b], P_WR[b]` | VCC |
| `θW` | workspace merge parameters: per block `b`, fields `μ0[b], μL[b], μR[b]` | workspace |
| `θM` | Metacognate: `θM = θA ∪ θM_core`, where `θA` is the workspace adapter `A_M` and `θM_core` is the seated Metacognate network's own weights | `M` |

The VCC does not merge the hemispheric parameter sets (VCC-SLM §5): `θL`, `θR`, `θC`, `θW`, `θM` are disjoint, independently inspectable, and independently freezable (Genesis §2 inspectability list).

**Recurrent parameter sharing.** The same hemisphere networks, bridges, and merge parameters are applied in all three cycles. The unrolled graph has three *applications* of each parameter, not three copies. Gradients with respect to a shared parameter are the sum of the gradients over its applications (§5, path P8). (AMBIGUITIES A-09.)

---

## 2. Forward contract — hemisphere computation within one cycle

Inputs to a pondering forward pass: token sequences `x_L` (`[T_L]`, token ids in `[0, V)`) and `x_R` (`[T_R]`). The contract permits `x_L ≠ x_R` (AMBIGUITIES A-12); which tasks use shared vs. split inputs is a curriculum decision, not an architectural one.

Embedding (per hemisphere `S ∈ {L, R}`, width `d_S`):

```
e_S[0, s, :] = E_S[x_S[s]] + PE_S[s]        e_S[0] : [T_S, d_S]
```

`E_S : [V, d_S]` token embedding, `PE_S : [T_max, d_S]` learned position embedding (both in `θS`).

Blocks. Hemisphere `S` has `L_phys(S)` physical blocks; logical block `b` reads the output of physical layer `e_b(S)` given by the mapping rule of SHAPE-INVENTORY.md §3 (identity in the miniature, where `L_phys = 8`). A physical block is a per-token residual MLP (miniature reference form; the block's internal form is a hemisphere-internal choice for later checkpoints, but its interface is fixed):

```
Block(h)[s, :] = h[s, :] + W2 · tanh(W1 · h[s, :] + b1) + b2
    W1, W2 : [d_S, d_S];  b1, b2 : [d_S];  h : [T_S, d_S]
```

Context injection (the read side of the VCC, §4): at the input of logical block `b` in cycle `t ≥ 1`, the context vector `C_S[t, b] : [d_S]` is added to every token position:

```
h_in[s, :] = h[s, :] + C_S[t, b]      for all s
```

In cycle 0, `C_S[0, b] = 0` exactly (see §4: readers are bias-free and `W_0 = 0`), so Cycle 1 is context-free by construction, matching VCC-SLM §8's description of Cycle 1 as initial representation from "the initial input and committed workspace" (the committed initial workspace is the zero workspace).

Block outputs. `hS[t, b] : [T_S, d_S]` denotes the output of logical block `b` in cycle `t` (i.e., after physical layer `e_b(S)`), *including* that cycle's context injection at that block's input. These are the tensors the writers consume.

Final hemisphere states `hS[t, NB-1]` are internal to the hemisphere in this architecture: the Metacognate does **not** receive them directly. The only cross-seat pathway is the workspace (VCC-SLM §10: the Metacognate receives `W3` and the original input). This is a deliberate reading of the two specifications together (Genesis §3's `ŷ = M(h_L, h_R; θ_M)` is the pre-VCC form; VCC-SLM §10's `output = M(original_input, A_M(W3))` is the architect-selected refinement and governs). Logged as AMBIGUITIES A-17.

---

## 3. Forward contract — the workspace and the Virtual Corpus Callosum

### 3.1 Workspace state

`W_t : [NB, XW, YW, D]` for `t = 0..3`; the per-block slice is `W_t[b] : [XW, YW, D]` = `[8, 8, 256]` (16,384 values; full workspace 131,072 values, 512 KiB in FP32). `W_0 := 0` (AMBIGUITIES A-06).

Double buffering (VCC-SLM §7): during cycle `t`, all reads see the committed snapshot `W_t` (`W_read`); all contributions accumulate in staging; `W_{t+1}` (`W_write`) becomes visible atomically at the phase boundary, after merge, validation, commit, and journaling (§8 schedule). Neither hemisphere ever observes a partially updated workspace.

### 3.2 Writers (hemisphere → workspace)

Sequence pooling (token-sequence → grid pathway, part 1):

```
h̄S[t, b] = (1/T_S) · Σ_s hS[t, b][s, :]        h̄S[t, b] : [d_S]
```

Content projection and gate (per block `b`, per side `S`):

```
vS[t, b] = A_S[b] · h̄S[t, b]                          vS : [D]     A_S[b] : [D, d_S]
gS[t, b] = σ(G_S[b] · h̄S[t, b] + g0_S[b])             gS : [D]     G_S[b] : [D, d_S], g0_S[b] : [D]
```

Contribution (token-sequence → grid pathway, part 2 — broadcast over cells):

```
AS[t, b][x, y, :] = gS[t, b] ⊙ vS[t, b]     for all (x, y)     AS[t, b] : [XW, YW, D]
```

This is VCC-SLM §6's `AL[t,b] = GL(hL[t,b]) ⊙ P_LW[b](hL[t,b])` with the adopted concrete forms `P_LW[b](h) := broadcast(A_L[b] · pool(h))` and `GL(h) := broadcast(σ(G_L[b] · pool(h) + g0_L[b]))` (AMBIGUITIES A-02, A-03). Per-cell differentiation of the workspace arises through the merge's per-cell weights (§3.3) and accumulation across cycles, not through the writer; a full-rank writer is recorded as Variant W-FULL in AMBIGUITIES for later phases.

No source identification: `AL` and `AR` enter the merge as unlabeled operands distinguished only by position in a fixed evaluation order (§3.3). Neither hemisphere's communicated representation carries any label of its source (VCC-SLM §2 item 8, §12). The harness's provenance records (§9) are outside the communicated representation.

### 3.3 Merge Φ (workspace update)

Initial concrete form, adopted from VCC-SLM §6's candidate list (gated residual family), specified exactly (AMBIGUITIES A-04):

Per block `b` and cell `(x, y)`, three learned logits `μ0[b][x,y], μL[b][x,y], μR[b][x,y]` (all of `θW`) define convex combination weights by softmax over the source axis:

```
(w0, wL, wR)[b][x, y] = softmax( μ0[b][x,y], μL[b][x,y], μR[b][x,y] )     each : [XW, YW] per block
```

Merge, with scalar weights broadcast over the feature axis `D`:

```
W_{t+1}[b][x, y, :] = w0·W_t[b][x, y, :] + wL·AL[t, b][x, y, :] + wR·AR[t, b][x, y, :]
```

evaluated left-to-right as `(w0·W_t + wL·AL) + wR·AR` in FP32 (fixed numerical order, VCC-SLM §7 step 6; determinism contract §8). Properties the prototype relies on: `Φ` is differentiable in all three operands and in `θW`; the combination is convex per cell per feature, so `‖W_{t+1}‖∞ ≤ max(‖W_t‖∞, ‖AL‖∞, ‖AR‖∞)` — the merge itself cannot amplify magnitudes (a stability property of the chosen form, stated as arithmetic, not as a learning claim). The weights depend only on `θW`, not on the cycle or the operands, so `Φ` is the same function at every phase boundary. Alternatives from §6's list (normalized addition; learned cell-level aggregation) are recorded as variants in AMBIGUITIES A-04 and are not part of the reference design.

### 3.4 Readers (workspace → hemisphere)

Cell pooling and projection (grid → token pathway):

```
mS[t+1, b]  = (1/(XW·YW)) · Σ_{x,y} W_{t+1}[b][x, y, :]        mS : [D]
C_S[t+1, b] = P_WS[b] · mS[t+1, b]                              C_S : [d_S]     P_WS[b] : [d_S, D]
```

`P_WS[b]` is **bias-free** (AMBIGUITIES A-07). The context `C_S[t+1, b]` is injected at logical block `b`'s input in cycle `t+1` per §2. Because `W_0 = 0` and readers are bias-free, `C_S[0, b] = 0` identically.

---

## 4. Forward contract — Metacognate integration and loss

After cycle 2 commits `W_3`, the adapter `A_M` (parameters `θA`) produces the Metacognate's workspace input:

```
a = A_M(W_3) = W_A · flatten( cellmean(W_3) ) + b_A
    cellmean(W_3)[b, :] = (1/(XW·YW)) · Σ_{x,y} W_3[b][x, y, :]     : [NB, D]
    flatten(...) : [NB·D] = [2048]
    W_A : [d_A, NB·D],  b_A : [d_A],  a : [d_A]
```

Output:

```
ŷ = M(x, a; θM_core)        ŷ : [C_out]
L = loss(ŷ, y)
```

where `x` is the original input (VCC-SLM §10: the Metacognate retains the original linguistic input; in the miniature both hemispheres and the stand-in Metacognate receive the same source sequence — see the stand-in's concrete input form in SHAPE-INVENTORY.md §6). `A_M`'s cost is bounded: `d_A · NB · D` multiply-accumulates plus one pass over the 131,072 workspace values, independent of `T_L, T_R, d_L, d_R` (Disposition C20's "bounded"; AMBIGUITIES A-15). `d_A` is fixed when a Metacognate checkpoint is seated and recorded in the seat record (VCC-SLM §10); substituting the Nemotron-family candidate for the stand-in changes `θM_core` and possibly `d_A`, and nothing else in this contract (AMBIGUITIES A-13).

**Reference objective (Phase I).** `loss` is mean cross-entropy over target positions for token-prediction targets, or cross-entropy for single-label targets; `ŷ` is then logits over `V` (or over the label set). This is Genesis §7's "conventional supervised prediction objective" made concrete for the prototype (AMBIGUITIES A-14). All other objectives in Genesis §7 are later research, not Phase I.

**Ponder vs. learn.** The forward defined in §§2–4 is one shared computation with two callers (AMBIGUITIES A-16): `ponder()` executes the forward only (bridges active, exactly three cycles, journaled per §9, no parameter change — VCC-SLM §9), and `learn()` executes the same forward inside the transaction of §6. Normal inference executes neither: bridges inactive, no workspace is created or consulted, and no stale workspace can influence it (VCC-SLM §9; workspace lifetime is per-transaction, §9.3).

---

## 5. Backward contract — gradient pathways

Let `δ = ∂L/∂ŷ`. The unrolled graph is finite (3 cycles) and every edge below is a differentiable operation defined in §§2–4. Gradients are enumerated path by path; "→" reads "contributes gradient to".

- **P1 — Metacognate core.** `δ → θM_core` through `M`'s own operations. Present in every configuration where `θM_core` is trainable; computed-but-not-applied when frozen (§5.1).
- **P2 — Adapter parameters.** `δ → M`'s workspace input slot `→ a → θA` (through `W_A, b_A`).
- **P3 — Into W3.** `δ → a → W_3` (through `W_A` and the cell-mean). This is the sole entry of the learning signal into the workspace pathway; there is no other edge into `W_3`.
- **P4 — Merge at cycle 2 (t=2).** `∂L/∂W_3 →` (a) `θW` via the softmax weights of the `t=2` merge; (b) `AL[2, b], AR[2, b]`; (c) `W_2` via the carry weight `w0`.
- **P5 — Writers at cycle t.** `∂L/∂AS[t, b] →` (a) writer parameters `A_S[b], G_S[b], g0_S[b]` (through `vS` and `gS`); (b) `h̄S[t, b] → hS[t, b]` (through mean pooling, distributing `1/T_S` to each position) `→ θS` through block `e_b(S)` and all blocks below it in cycle `t`, including that cycle's context-injection branches (P6).
- **P6 — Readers at cycles 1 and 2.** Within cycle `t ≥ 1`, each block input carries the additive branch `+ C_S[t, b]`; gradient reaching `hS[t, b]` therefore also reaches `C_S[t, b] → P_WS[b]` (reader parameters) and `→ W_t` (through the cell-mean). There is **no** reader path at cycle 0: `C_S[0, b]` is the constant 0 (its producing tensor `W_0` is a constant, not a function of any parameter), so readers first receive gradient through cycle-1 context (i.e., from `W_1`'s use in cycle 1, in 0-based indexing the second cycle). Precisely: `P_WS[b]` receives gradient via `C_S[1, b]` and `C_S[2, b]` only.
- **P7 — Recursion into earlier cycles.** `∂L/∂W_t` (for `t = 2, 1`) decomposes exactly as P4 does at merge `t−1`: into `θW` (merge `t−1` weights), into `AL[t−1, ·], AR[t−1, ·]` (→ P5 at cycle `t−1`), and into `W_{t−1}` via `w0`. The recursion terminates at `W_0`, a constant: `∂L/∂W_0` is discarded (no producer exists).
- **P8 — Accumulation over shared parameters.** Each family's total gradient is the sum over all its applications in the unrolled graph: e.g. `∇θW` sums the three merges' contributions; `∇A_S[b]` sums over the cycles in which block `b` writes (all three); `∇θS` sums over the three cycle applications of hemisphere `S`, and within each, over all blocks and both the main path and context branches.
- **P9 — Input-side termination.** Gradients reach `E_S, PE_S` (inside `θS`) through each cycle's embedding. Gradients with respect to `x_L, x_R, y` are not defined (discrete data) and are never required.

**Non-paths (stated so the prototype can test for their absence).** No gradient flows from `L` to any hemisphere except through P3→P4→… (the workspace chain) — the Metacognate has no direct hemisphere input (§2). No gradient flows between `θL` and `θR` except through their shared dependence on `W` states and `M`. No gradient flows into `W_0`.

**Gradient validation (Genesis §3, §6 step 8).** Analytic gradients from this contract are validated against central finite differences on a policy-selected subset of scalar parameters spanning every family and every path class P1–P8, with the acceptance tolerance set in the prototype charter (PROTOTYPE-CHARTER.md §5). A path class with no finite-difference coverage is an unvalidated path, and the charter's test list names one probe per class.

### 5.1 Frozen parameters vs. detached graphs — operational definition

The specifications require the distinction (Genesis §3; VCC-SLM §11) without defining it mechanically. The contract is:

- **Frozen** is a property of a *parameter set within a transaction*, declared in the learning policy (§6). A frozen parameter (i) is excluded from the optimizer's update set — the update rule of §5.2 applies the identity map to it, and the optimizer holds **no state** for it; (ii) remains a constant *value* in the forward computation; (iii) does **not** remove or alter any graph edge: every operation consuming a frozen parameter remains a differentiable function of its *other* inputs, and gradients flow through it normally. In particular, with `θM_core` frozen, `∂L/∂a` and hence the entire workspace chain P3–P8 is computed exactly as in the trainable case; only P1's *application* is suppressed. Gradients with respect to frozen parameters may be computed and journaled for inspectability (Genesis §2 lists "gradient contributions" as inspectable) but are never applied.
- **Detached** is a property of a *tensor*: a stop-gradient boundary after which no gradient reaches the tensor's producers. **Detachment is prohibited** at every interface of this architecture — on `W_t` for all `t`, on `a = A_M(W_3)`, on `C_S[t, b]`, on `h̄S[t, b]`, and on `M`'s inputs — in every variant and configuration. No configuration in Genesis §4 or VCC-SLM §11 is a detachment configuration; the four VCC-SLM §11 configurations are all freeze configurations (§7 of this document).
- **Discriminating test** (the prototype must implement it): in Variant B configuration (frozen `θM_core`), `∇θL` through the workspace path is generically **nonzero** and matches finite differences. If the implementation had detached at `M`'s workspace input, that gradient would be exactly zero. Nonzero-and-matching is the operational signature of "frozen, not detached."

### 5.2 Parameter-update rules

Within one `learn()` transaction (§6):

1. The policy declares the trainable set `U ⊆ {θL, θR, θC, θW, θA, θM_core}` (family-granular; a family is either wholly in `U` or wholly frozen — sub-family splits other than the `θA`/`θM_core` split of A-10 are not part of the reference contract).
2. Gradients are computed for all families (frozen families' gradients are inspect-only, §5.1).
3. Candidate update, for `θ ∈ U` only: `θ' = θ − η_family · Opt_family(∇θ; state_family)`, where `Opt` and `η` are policy-declared per family and optimizer state is journaled (Genesis §11). For `θ ∉ U`: `θ' = θ`.
4. The candidate set `{θ'}` is evaluated post-update (§6 step 10) on a validation batch disjoint from the training batch. Acceptance rule (reference form): accept iff `L_val(candidate) ≤ L_val(start) + ε_tol`, with `ε_tol` declared in the policy. On rejection, or on any validation failure in steps 1–11 of §6, the starting checkpoint is retained unchanged (rollback = discard the candidate; the live parameters are never mutated before acceptance).

---

## 6. The learn() transaction — state machine and authorization boundary

Genesis §6's twelve steps, expressed as states. `learn(experience_batch, learning_policy, checkpoint)` is a controlled state transition (Genesis §6, §16), not an inference privilege.

| # | State | Entry condition | Action | Exit artifact |
|---|---|---|---|---|
| S0 | IDLE | — | no computation | — |
| S1 | ADMITTING | invocation by the harness with `(batch, policy, checkpoint)` | validate batch schema, shapes against §2–§4 contracts, provenance class (Genesis §10: actual / teacher-provided / simulated, recorded distinctly) | admitted batch + digest |
| S2 | POLICY_VERIFIED | S1 passed | verify policy signature/authorization, declared trainable set `U`, budgets, stopping conditions, `ε_tol`; **the policy must originate outside the model** — no inferred text can create or amend it (Genesis §6, §16) | verified policy record |
| S3 | CHECKPOINT_ESTABLISHED | S2 passed | load `checkpoint` as the immutable starting point; record its identity and digest; candidate area initialized empty | starting checkpoint record |
| S4 | FORWARD | S3 | run §§2–4 forward on the batch (three-cycle ponder forward) | activations, `W_0..W_3` digests |
| S5 | LOSS_EVALUATED | S4 | compute `L` (§4 reference objective) | loss record |
| S6 | BACKWARD | S5 | compute gradients per §5 paths | gradient records per family |
| S7 | GRADIENT_VALIDATED | S6 | finite-difference spot checks on the policy's probe subset (§5); norm bounds from policy checked | validation verdict |
| S8 | CANDIDATE_UPDATED | S7 passed | apply §5.2 update to a **candidate** parameter set; live set untouched | candidate checkpoint + digest |
| S9 | POST_EVALUATED | S8 | evaluate candidate on the disjoint validation batch | post-update loss record |
| S10 | JOURNALED | S9 | append the full transaction record (§9.1) to the hash-chained journal | journal record id |
| S11 | ACCEPTED | S10, and acceptance rule (§5.2.4) satisfied, and (where the policy requires it) human authorization recorded | candidate becomes the live checkpoint | new checkpoint identity |
| S11′ | ROLLED_BACK | S10, and acceptance rule not satisfied | candidate discarded; starting checkpoint remains live | rollback record (same journal entry) |
| — | ABORTED | any failure in S1–S10 | journal the failure with state and cause; parameters untouched; no partial cycles fabricated (VCC-SLM §8) | abort record |

**Authorization boundary, stated once and binding on the prototype:** the only transitions that change persistent parameters are S8 (candidate creation, reversible) and S11 (acceptance). Both are gated by the externally verified policy of S2. An inference process — including the system itself — cannot invoke `learn()`, cannot supply or amend a policy, and cannot accept its own candidate (Genesis §6 final paragraph; §16). Model-proposed policy changes remain proposals (Genesis §16).

---

## 7. Configurations and variants — the three taxonomies, disentangled

The two specifications use three independent classification axes that share the letters A–E (AMBIGUITIES A-11). The contract treats them as orthogonal:

**Axis 1 — Freeze configuration** (VCC-SLM §11.1–4), a per-transaction policy choice:

| Config | Frozen | Trainable |
|---|---|---|
| F1 | `θM_core` | `θL, θR, θC, θW, θA` |
| F2 | ∅ | all families |
| F3 | `θL, θR` | `θC, θW, θA, θM_core` |
| F4 | communication disabled (bridges inactive; `W_t ≡ W_0 = 0` for all `t`; `a = A_M(0)`; hemispheres and `M` still compute) | per policy among remaining families |

F4 is the communication-disabled *reference configuration*: the forward is executed with the workspace pathway carrying exactly zero, so any measured difference between F4 and F1/F2 at matched budgets is attributable to communication. (Whether the three cycles still execute under F4 is immaterial to outputs — with `W ≡ 0`, contexts are 0 and writes are discarded — and the prototype may skip them; the *contract* is the zero-workspace semantics.)

**Axis 2 — Training regime** (Genesis §4): Variant A (all seats random init, joint training = F2 from scratch), Variant B (pretrained `M`, frozen `θM_core` = F1, hemispheres fresh), Variant C (as B, then bounded supervised unfreezing of `θM_core` = F1 → F2 transition under a second policy), Variant D (independently pretrained seats, then coordination — a curriculum over configurations, defined concretely in the charter), Variant E (conventional single-network control, mandatory; not a configuration of this architecture at all — a separate matched model, specified in SHAPE-INVENTORY.md §7).

**Axis 3 — Communication architecture** (VCC-SLM §16): A (no communication = F4 semantics), B (direct learned corpus callosum, no workspace — a *different* forward contract, out of Phase I scope, recorded for Phase IV comparisons), C (unstructured shared latent workspace — same contracts with the `[NB, XW, YW, D]` grid replaced by a flat vector of equal value count 131,072 and cell operations replaced by their flat analogues; the merge/writer/reader forms carry over verbatim), D (the structured VCC-SLM architecture specified in this document), E (conventional matched-budget architecture = Genesis Variant E). Cycle-count controls (0, 1, 2, 3 cycles; VCC-SLM §16) are ablations of Axis 3-D, not architecture changes (AMBIGUITIES A-18): the selected architecture is exactly three cycles.

Phase I (this document and the miniature prototype) covers Axis 3-D with Axis 1 configurations F1, F2, F4 and Axis 2 regimes A, B, C-at-miniature-scale, D-at-miniature-scale, E. Axes 3-B and 3-C are Phase IV comparison work; their contracts are noted here only to the extent needed to keep the prototype's interfaces from precluding them.

---

## 8. Determinism and phase-boundary schedule

The forward executes VCC-SLM §7's nine steps per cycle, mapped onto §§2–3: (1) both hemispheres read the same committed `W_t`; (2) independent hemisphere forwards (order between hemispheres is immaterial — they share no state during the cycle — but the reference implementation executes L then R for reproducibility of any incidental logging); (3) per-block contributions computed; (4) contributions staged separately (`AL`, `AR` staging buffers, never written into `W_t`); (5) harness validates phase completion (all 8 blocks × 2 sides staged); (6) merge in the fixed order of §3.3; (7) candidate `W_{t+1}` validated (shape, finiteness); (8) commit + journal digest (§9); (9) next cycle.

Determinism contract: given identical checkpoint, inputs, and execution configuration, the forward is a fixed composition of FP32 operations in a fixed order; `W_t` digests must reproduce exactly on replay within the same execution configuration (VCC-SLM §20 criterion 8's "documented numerical contract" is: bit-exact under identical configuration on the reference implementation; cross-configuration reproducibility is classified, not assumed — Genesis §11). Any nondeterministic operation introduced by an implementation (e.g., unordered parallel reductions) must be documented in the journal record (Genesis §11) or eliminated.

Interruption: failure or authorized interruption at any point terminates the ponder/learn operation with an explicit status (§6 ABORTED; VCC-SLM §8); missing cycles are never fabricated.

---

## 9. Journaling and provenance — requirements on records (not implementation)

### 9.1 Per-transaction records

Each `ponder()` transaction must record (VCC-SLM §13): initial checkpoint identity; input identity and digest; workspace geometry; active communication configuration (Axis 1/3 identifiers); projection and merge parameter identifiers (checkpoint identity suffices where parameters are checkpoint-resident); digests of `W_0, W_1, W_2, W_3`; final Metacognate input identity (digest of `a` and of the input as presented to `M`); execution status; timing and determinism metadata (execution configuration).

Each `learn()` transaction must additionally record (Genesis §11): starting checkpoint; batch identity, digest, and provenance class; active learning policy identity; trainable and frozen parameter sets; optimizer configuration and per-family state digests; RNG state; execution configuration; loss measurements (pre and post); gradient validation results (§5 probe outcomes); candidate checkpoint identity; post-update evaluation; human authorization or policy-governed acceptance; rollback information. Hash-chaining establishes integrity and lineage of the records under stated trust assumptions — not the truth of any training example or the benefit of any update (Genesis §11).

### 9.2 Provenance

The harness retains complete communication provenance (VCC-SLM §2 item 9): for each committed `W_{t+1}`, the staged contributions' digests are journaled, so replay and counterfactual forks (VCC-SLM §13) can attribute every workspace state to the contributions that produced it. Provenance lives in the journal, never in the communicated representation (§3.2).

### 9.3 Workspace lifetime

A workspace exists only within one ponder/learn transaction: created as `W_0 = 0` at transaction start, destroyed (or archived as journal-referenced snapshots, per storage policy) at transaction end. No workspace state carries into a later transaction in the reference design. Cross-transaction persistence is OPEN (AMBIGUITIES A-19).

---

## 10. Dimensional constraints (summary; full inventory in SHAPE-INVENTORY.md)

1. `A_S[b]`, `G_S[b]` require input width exactly `d_S`; `P_WS[b]` requires output width exactly `d_S`. A hemisphere checkpoint and its bridge set are therefore bound: changing `d_S` invalidates `θC` for that side (a new seat record, not a silent resize).
2. All workspace-side shapes are functions of `(NB, XW, YW, D)` only.
3. `W_A`'s input width is `NB·D` after cell pooling — a function of geometry only; its output width `d_A` is a function of the seated Metacognate only. The adapter is the *only* component that touches both geometry and checkpoint, which is what makes Metacognate substitution a checkpoint decision rather than a redesign.
4. The only cross-space additions in the architecture are: context injection (operand already in `R^{d_S}`), the merge (all operands in workspace space), and concatenation at `M`'s input (no cross-space addition). No incompatible tensors are added anywhere (VCC-SLM §4).
5. `T_L, T_R ≥ 1`, arbitrary and independent; no contract quantity depends on them (§0 invariant).

---

*End of GENESIS-ARCHITECTURE.md. Companion documents: SHAPE-INVENTORY.md (every tensor's shape and the miniature's concrete numbers), AMBIGUITIES.md (every decision logged), PROTOTYPE-CHARTER.md (Crew CB's build charter).*
