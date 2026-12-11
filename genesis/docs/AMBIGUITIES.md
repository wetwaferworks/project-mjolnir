# Mjolnir Genesis / VCC-SLM — Ambiguity and Decision Log

**Crew:** CA — Formal Architecture (Phase I)
**Date:** December 11, 2026
**Rule of this document:** no silent choices. Every dimensional or definitional gap found in the two specifications is listed here with either (a) the resolution adopted in GENESIS-ARCHITECTURE.md / SHAPE-INVENTORY.md and its justification from the texts, or (b) an explicit **OPEN** marker for JD/Gizmo. Items marked OPEN carry the crew's recommendation; the contracts are written under the recommendation so that Crew CB is never blocked, and each OPEN item names exactly what changes if the ruling goes the other way.

**Count: 21 items — 19 resolved, 2 OPEN.**

---

### A-01 — Shape of the hemispheric hidden state `hS[t, b]` — RESOLVED
VCC-SLM §6 names `hL[t,b]` "left hemispheric hidden state" without a shape; a transformer-style state is a sequence of token vectors, a pooled state is a single vector, and the writer equation is written as if either could feed it.
**Resolution:** `hS[t, b] : [T_S, d_S]` (per-token), and the writer consumes it through mean pooling (T1 in the inventory). Justification: §6 requires the implementation to "define how token sequences are transformed into the spatial grid," which presupposes sequence-shaped states; pooling is the simplest deterministic, differentiable reduction and keeps every interface independent of `T_S`.

### A-02 — Construction of the writer output `P_LW[b](h)` — RESOLVED (with variant recorded)
§6's equation requires `P_LW[b](hL)` to be elementwise-multipliable with a gate and mergeable with `W[t, b]`, hence `[XW, YW, D]`-shaped, but no construction is given; a direct linear map `[d_S] → [XW·YW·D]` costs 16,384·`d_S` parameters per writer and dominates any miniature.
**Resolution:** `P_LW[b](h) := broadcast(A_S[b] · pool(h))` — project to `[D]`, broadcast over the 64 cells; per-cell differentiation enters via the merge's per-cell weights and cross-cycle accumulation. Justification: VCC-SLM §5 directs "simple, inspectable projection mechanisms" for the initial implementation; §6 requires a defined transformation, not a full-rank one.
**Recorded variant W-FULL:** direct per-cell projection `[d_S] → [XW·YW·D]`, for Phase IV comparison if the bottleneck is suspected of binding. Not in the reference design.

### A-03 — Form, shape, and ownership of the gates `GL, GR` — RESOLVED
§6 writes `GL(hL[t,b])` as a function of the hidden state and §5 says gates "may regulate" transfer, but neither the functional form, the output shape, nor which parameter family owns gate parameters is specified.
**Resolution:** `GL(h) := broadcast(σ(G_L[b] · pool(h) + g0_L[b]))`, shape `[D]` broadcast to `[XW, YW, D]`; gate parameters belong to `θC`. Justification: the gate must be `[XW, YW, D]`-broadcastable to satisfy §6's `⊙`; a sigmoid linear gate is the simplest inspectable form (§5); gates are part of the bridge machinery, hence `θC` (cf. §11's "trainable hemispheres and bridges").

### A-04 — Concrete form of the merge `Φ_b` — RESOLVED (alternatives recorded as variants)
§6 offers candidates ("normalized addition, gated residual updates, and learned cell-level aggregation") and requires "a simple deterministic and differentiable update" initially, without selecting one.
**Resolution:** per-cell convex combination `W' = w0·W + wL·AL + wR·AR` with `(w0, wL, wR)` a per-cell softmax over learned logits `μ ∈ θW` (GENESIS-ARCHITECTURE.md §3.3). Justification: it is in the gated-residual family, is exactly specifiable in one line, is differentiable in all operands and parameters, and its convexity gives a stated stability property the prototype's tests can rely on. **Variants recorded:** normalized addition `Φ = (W + AL + AR)/3`-family, and learned cell-level aggregation (per-feature weights), both deferred to later phases per §6's "initially."

### A-05 — Contents of the parameter family `θW` — RESOLVED
VCC-SLM §11 names `θW` "workspace update parameters" without contents; §13's journaling mentions "merge parameter identifiers," implying merge parameters exist.
**Resolution:** `θW` is exactly the merge logit fields `{μ0[b], μL[b], μR[b]}` (1,536 values at reference geometry). Nothing else is a workspace parameter; in particular `W_0` is not learned (A-06).

### A-06 — Initialization of `W_0` — RESOLVED
§13 journals an "initial workspace digest" and §9 requires explicit initialization, but no initial value is specified anywhere.
**Resolution:** `W_0 := 0` for every transaction. Justification: §9 requires initialization to be *explicit*; zero is the only choice that adds no parameters and no cross-transaction state, and with bias-free readers (A-07) it makes Cycle 1 exactly context-free, matching §8's Cycle-1 description. **Variant recorded:** learned or persistent `W_0` — see also OPEN item A-19.

### A-07 — Reader reduction and bias — RESOLVED
§6 writes `CL[t+1,b] = P_WL[b](W[t+1,b])` with `W` a `[XW, YW, D]` slice and `CL` destined for a `[d_S]`-shaped injection point; the reduction from slice to vector is unspecified.
**Resolution:** mean over cells, then a **bias-free** linear map `[D] → [d_S]`. Justification: mean pooling is the reader-side mirror of the writer's T1 pooling; bias-freedom is required for the designed property `W_0 = 0 ⇒ context = 0` (A-06), which §8's cycle semantics rely on ("Both hemispheres receive the same committed workspace snapshot" — at `W_0` that snapshot must contribute nothing, or Cycle 1 is not an initial-representation cycle).

### A-08 — The logical block mapping rule — RESOLVED
VCC-SLM §4 mandates "an explicit mapping from native layers to logical communication blocks" for unequal depths but supplies no rule.
**Resolution:** the last-layer-of-segment rule `e_b = clamp(⌊(b+1)·L_phys/8⌋ − 1, 0, L_phys − 1)` (SHAPE-INVENTORY.md §3), with its monotonicity, distinctness for `L_phys ≥ 8`, identity at `L_phys = 8`, and duplicate-exposure for `L_phys < 8` all stated and machine-checked. Justification: §4 requires the mapping to exist and be explicit; any monotone rule satisfies the text, and this one also guarantees every physical layer is "covered" by a segment when `L_phys ≥ 8`.

### A-09 — Parameter sharing across the three cycles — RESOLVED
Neither specification states whether the cycles apply the same hemisphere/bridge parameters or per-cycle copies; §11's "three recurrent cycles shall be unrolled" suggests recurrence but does not say "shared."
**Resolution:** shared — one parameter set, three applications; gradients sum over applications (path P8). Justification: the architecture is called *recurrent* throughout (§2 item 6, §8), the hemispheres are single seats (§2 item 1–2: two hemispheres, not six), and per-cycle copies would triple `θC`/`θW` and contradict the seat structure.

### A-10 — Family membership of the adapter parameters — RESOLVED
VCC-SLM §11 lists five families and separately lists gradient investigation "through the Metacognate workspace adapter," leaving `A_M`'s parameters unassigned.
**Resolution:** `θA ⊆ θM`, with `θM` split for policy purposes into `θA` (adapter) and `θM_core` (the seated network). Justification: the adapter exists only as the Metacognate's input interface (§10 defines it inside Metacognate integration), and §11's freeze configurations require distinguishing "the Metacognate" from its interfaces (see A-21). The split is bookkeeping with one operational consequence (A-21); no other contract depends on it.

### A-11 — Three overlapping variant taxonomies — RESOLVED
Genesis §4 (Variants A–E: training regimes), VCC-SLM §11 (configurations 1–4: freeze sets), and VCC-SLM §16 (Variants A–E: communication architectures) reuse letters for different classifications, and §16's Variant D ("four-dimensional structured workspace with VCC") vs. Genesis §4's Variant D ("independently pretrained seats") directly collide.
**Resolution:** the three are orthogonal axes (GENESIS-ARCHITECTURE.md §7): Axis 1 freeze configuration (F1–F4), Axis 2 training regime (Genesis A–E), Axis 3 communication architecture (VCC A–E). All crew documents use the axis-qualified names. Justification: each taxonomy classifies a different thing in its own text; treating them as one list makes the specifications self-contradictory, treating them as axes makes all three simultaneously satisfiable.

### A-12 — Relationship between `x_L` and `x_R` — RESOLVED
Genesis §3 defines separate input representations `x_L, x_R` without stating whether they are the same input, two views, or disjoint parts.
**Resolution:** the contract permits arbitrary distinct sequences (independent lengths); task suites choose per task — shared input for the standard tasks, complementary subsequences for the split-information task (PROTOTYPE-CHARTER.md §3). Justification: Genesis §15 requires recording "robustness to missing hemispheric inputs," which presupposes the inputs can differ and can be independently degraded; a contract requiring `x_L = x_R` could not express that.

### A-13 — What fixes `d_A` (adapter output width) — RESOLVED
§10 requires a "bounded" adapter into "the Metacognate's native representation" without naming the width or its owner.
**Resolution:** `d_A` is a property of the seated Metacognate checkpoint, recorded in the seat record before experimentation (§10's own requirement that "the exact checkpoint shall be recorded"); the adapter contract is `A_M : [NB, XW, YW, D] → [d_A]`, so substituting checkpoints (stand-in → Nemotron-family candidate) changes `θM_core` and possibly `d_A`, and no other contract. Justification: this is the only reading under which Disposition C20/C21 (miniature stand-in first, Nemotron candidate as the seat) is a checkpoint decision rather than a redesign, as the tasking requires.

### A-14 — The Phase I loss and output form — RESOLVED
Genesis §3 leaves `loss(ŷ, y)` abstract and §7 lists many candidate objectives.
**Resolution (prototype scope):** `ŷ` = logits over `V` (or a task label set); `loss` = mean cross-entropy; this is Genesis §7's mandated starting point ("Begin with a conventional supervised prediction objective"). All other §7 objectives are explicitly out of Phase I scope.

### A-15 — The meaning of "bounded" adapter cost — RESOLVED
§10: "The interface must be bounded in computational and memory cost," unquantified.
**Resolution:** bounded = `Θ(d_A · NB · D)` MACs and `Θ(NB · XW · YW · D)` reads, independent of `T_L, T_R, d_L, d_R` (GENESIS-ARCHITECTURE.md §4). At the miniature: 131,072 MACs. Any future adapter whose cost depends on sequence length or hemisphere width violates the contract as resolved here.

### A-16 — Relationship between `ponder()` and the `learn()` forward — RESOLVED
VCC-SLM §9 defines ponder-only communication; Genesis §6 defines `learn()` steps 4–6 as "forward execution of both hemispheres; Metacognate integration" without stating whether that forward *is* the three-cycle ponder forward.
**Resolution:** one shared forward (GENESIS-ARCHITECTURE.md §§2–4); `ponder()` = forward only, journaled, no updates; `learn()` = the §6 state machine wrapped around the same forward plus backward and candidate update. Justification: Genesis §13 requires the prototype to demonstrate learning "under a frozen Metacognate" through the same integration the VCC-SLM specifies; two different forwards would make the VCC-SLM acceptance criteria (§20 items 5–6) and the Genesis criteria (§18 items 1–3) refer to different systems.

### A-17 — Genesis §3's `ŷ = M(h_L, h_R)` vs. VCC-SLM §10's `M(original_input, A_M(W3))` — RESOLVED
Genesis §3 has the Metacognate consuming the hemispheric latents directly; the later, architect-selected VCC-SLM (§2: "JD has selected") has it consuming the original input and the workspace only. The two forwards differ materially.
**Resolution:** VCC-SLM §10 governs; hemisphere final states are not a Metacognate input (GENESIS-ARCHITECTURE.md §2). Justification: VCC-SLM is the later document, records JD's selections as design requirements ("shall not be silently altered"), and its §1 states the Genesis architecture is its basis ("Following the formulation of the Mjolnir Genesis architecture, JD has selected a hybrid interhemispheric communication mechanism..."). Genesis §3's equation is read as the pre-VCC schematic of which §10 is the refinement.

### A-18 — "Exactly three cycles" vs. §16's 0/1/2-cycle controls — RESOLVED
VCC-SLM §2 item 6 and §8 mandate exactly three cycles; §16 instructs comparing "zero, one, two, and three recurrent cycles as research controls."
**Resolution:** exactly three is the architecture; 0/1/2-cycle runs are ablations (experimental controls), not architecture variants — §16's own wording ("as research controls," "The three-cycle configuration remains JD's selected initial architecture"). The prototype charter schedules them as controls only.

### A-19 — Workspace persistence across transactions — **OPEN**
§9 (VCC-SLM) requires workspace "initialization, reset, persistence, and lifetime must be explicit" but does not choose a persistence policy; §13 supports "controlled counterfactual forks," which interact with any persistence choice.
**Crew recommendation (adopted in the reference contracts):** stateless — every transaction starts at `W_0 = 0` and no workspace survives its transaction (GENESIS-ARCHITECTURE.md §9.3). **If ruled otherwise:** only §9.3 and the journaling requirements change (a carried-workspace digest field per transaction); no shape or gradient contract is affected. **For:** JD/Gizmo.

### A-20 — Prototype size: Genesis §13's 10–50M vs. the miniature brief — RESOLVED
Genesis §13 offers "approximately 10–50 million total parameters" as an initial research target; the Phase I tasking directs "low millions or below."
**Resolution:** the miniature is 595,712 parameters. Justification: §13 itself states the target "is not a mandatory minimum," and its own §13 ordering (minimal numerical demonstration first, transformer-scale investigation after mathematical validation) supports a sub-million verification prototype; finite-difference validation cost also argues for small. The 10–50M range is recorded as a Phase II+ consideration, not a Phase I requirement.

### A-21 — Is the adapter `θA` frozen in Variant B / configuration F1? — **OPEN**
Genesis §4 Variant B: "Freeze the Metacognate's parameters... Train the hemispheres and necessary interface projections." VCC-SLM §11 configuration 1: "Frozen Metacognate with trainable hemispheres and bridges." Whether the workspace adapter counts as part of "the Metacognate" (frozen) or as a "necessary interface projection" / bridge (trainable) is not stated, and the choice changes what Variant B's research question is: with a frozen, never-trained adapter, the frozen Metacognate receives its workspace input through a random projection, which is a materially different (and arguably broken) guidance channel; with a trainable adapter, "frozen Metacognate" means frozen *core*.
**Crew recommendation (adopted in the contracts, GENESIS-ARCHITECTURE.md §7 F1):** `θA` is trainable in F1; the frozen set is `θM_core` only. Textual basis: §4-B's own phrase "necessary interface projections" — the adapter is the one projection without which the frozen seat cannot receive the workspace at all. **If ruled otherwise:** only the F1 row of the configuration table changes (`θA` moves to the frozen column), and the prototype charter's Variant B test splits into B (adapter trainable) and B′ (adapter frozen) — the charter already notes this contingency (PROTOTYPE-CHARTER.md §4). **For:** JD/Gizmo.

---

*End of AMBIGUITIES.md. Resolved: A-01…A-18, A-20 (19). OPEN: A-19, A-21 (2), both with recommendations adopted in the contracts and named change-points if overruled.*
