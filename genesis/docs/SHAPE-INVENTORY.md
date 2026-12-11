# Mjolnir Genesis — Complete Tensor-Shape Inventory

**Crew:** CA — Formal Architecture (Phase I, paper work only)
**Date:** December 11, 2026
**Companion to:** GENESIS-ARCHITECTURE.md (the contracts this inventory instantiates).
**Verification:** every count in this document was recomputed by `shape_check.py` in this workspace (run under `nice -n 10`); the script's assertions pass. Parameter totals below are exact, not estimates.

---

## 1. Dimension symbols

| Symbol | Meaning | Miniature value | Binding |
|---|---|---|---|
| `V` | vocabulary size | 128 | task suite |
| `T_max` | maximum sequence length (position table) | 32 | prototype |
| `T_L, T_R` | actual input lengths | 1..32, independent | per example |
| `d_L, d_R` | hemisphere hidden widths | 32, 32 | checkpoint |
| `NB` | logical blocks | 8 | JD selection |
| `XW, YW` | grid coordinates | 8, 8 | JD selection |
| `D` | cell feature depth | 256 | JD selection |
| `d_A` | adapter output width | 64 | seat record |
| `d_M` | stand-in Metacognate input width | 48 | stand-in only |
| `H_M` | stand-in Metacognate hidden width | 64 | stand-in only |
| `C_out` | output width | `V` = 128 (logits) | task |

The miniature's widths (`d_L = d_R = 32`) are deliberately small: the prototype exists to verify mathematics (gradient correctness, freeze semantics, communication causality), not to exhibit capability (Genesis §13: "deliberately small"; the §13 10–50M range is a later-phase consideration and "not a mandatory minimum" — AMBIGUITIES A-20). Total miniature size is **595,712 parameters** (§8), under one million, so that finite-difference gradient checking over sampled parameters and full re-runs are cheap on shared hardware.

## 2. Workspace tensors

| Tensor | Shape | Values | FP32 bytes |
|---|---|---|---|
| `W_t` (each of `W_0..W_3`) | `[8, 8, 8, 256]` | 131,072 | 524,288 (512 KiB) |
| `W_t[b]` (per-block slice) | `[8, 8, 256]` | 16,384 | 65,536 |
| Double-buffered pair (`W_read` + `W_write`) | 2 × `[8, 8, 8, 256]` | 262,144 | 1 MiB |
| Staging `AL[t]`, `AR[t]` (all blocks, one cycle) | each `[8, 8, 8, 256]` | 131,072 each | 512 KiB each |
| Merge weights `(w0, wL, wR)[b]` | each `[8, 8]` per block; `[8, 8, 8]` total per source | 512 per source | — |

Retained snapshots for the unrolled graph and journal: `W_0..W_3` = 4 × 512 KiB = 2 MiB of FP32 activations, plus staging. (Matches VCC-SLM §3's storage table: FP32 single workspace 512 KiB, double-buffered 1 MiB.)

## 3. Logical block mapping rule (hemispheres of unequal depth)

VCC-SLM §4 requires an explicit mapping from native layers to the 8 logical blocks without giving the rule (AMBIGUITIES A-08). Adopted rule: for a hemisphere with `L_phys` physical blocks (numbered `0..L_phys−1`), logical block `b ∈ 0..7` exposes the output of physical layer

```
e_b = clamp( ⌊(b+1) · L_phys / 8⌋ − 1,  0,  L_phys − 1 )
```

Properties (verified by `shape_check.py` for `L_phys ∈ {4, 8, 12, 16, 24, 32}`): `e_b` is monotone nondecreasing in `b`; for `L_phys ≥ 8` the `e_b` are 8 distinct layers, and every logical block's segment (the layers after the previous block's exposed layer, up to and including `e_b`) is nonempty — i.e., for `L_phys ≥ 8` the rule is "the last layer of each contiguous segment of a near-equal partition"; for `L_phys < 8` some layers are exposed by two logical blocks (duplicates permitted, stated here so no implementer "fixes" it); for `L_phys = 8` the rule is the identity.

Worked examples:

| `L_phys` | `e_0..e_7` |
|---|---|
| 4 | 0, 0, 0, 1, 1, 2, 2, 3 |
| 8 | 0, 1, 2, 3, 4, 5, 6, 7 |
| 12 | 0, 2, 3, 5, 6, 8, 9, 11 |
| 16 | 1, 3, 5, 7, 9, 11, 13, 15 |
| 32 | 3, 7, 11, 15, 19, 23, 27, 31 |

Context injection under the mapping: context `C_S[t, b]` is injected at the input of physical layer `e_b` (and only there — one injection per logical block). Writers read the output of physical layer `e_b`. In the miniature, `L_phys = 8` for both hemispheres, so mapping is identity and each physical block has exactly one bridge.

## 4. Hemisphere tensors (per side `S ∈ {L, R}`, width `d_S`)

| Tensor / parameter | Shape | Miniature shape | Count (per side) |
|---|---|---|---|
| Token embedding `E_S` | `[V, d_S]` | `[128, 32]` | 4,096 |
| Position embedding `PE_S` | `[T_max, d_S]` | `[32, 32]` | 1,024 |
| Block weights `W1, W2` (×8 blocks) | each `[d_S, d_S]` | `[32, 32]` | 1,024 each |
| Block biases `b1, b2` (×8 blocks) | each `[d_S]` | `[32]` | 32 each |
| Per-block subtotal | | | 2,112 |
| **`θS` total** | | | **22,016** |
| Activations: embedded input `e_S[0]` | `[T_S, d_S]` | ≤ `[32, 32]` | — |
| Block output `hS[t, b]` | `[T_S, d_S]` | ≤ `[32, 32]` | — |
| Pooled state `h̄S[t, b]` | `[d_S]` | `[32]` | — |

`θL = θR = 22,016`; combined hemispheres **44,032**.

## 5. Virtual Corpus Callosum tensors (`θC`, per logical block `b`)

Writers (per side `S`):

| Parameter | Shape (general) | Miniature shape | Count |
|---|---|---|---|
| Content projection `A_S[b]` | `[D, d_S]` | `[256, 32]` | 8,192 |
| Gate projection `G_S[b]` | `[D, d_S]` | `[256, 32]` | 8,192 |
| Gate bias `g0_S[b]` | `[D]` | `[256]` | 256 |
| Writer subtotal per side | | | 16,640 |

Intermediates: `vS[t, b] : [D]`; `gS[t, b] : [D]`; contribution `AS[t, b] : [XW, YW, D]` = `[8, 8, 256]` (broadcast of `gS ⊙ vS` over the 64 cells).

Readers (per side `S`):

| Parameter | Shape (general) | Miniature shape | Count |
|---|---|---|---|
| Reader projection `P_WS[b]` (bias-free) | `[d_S, D]` | `[32, 256]` | 8,192 |

Intermediates: cell mean `mS[t, b] : [D]`; context `C_S[t, b] : [d_S]`.

**`θC` per block** = 2 × 16,640 (writers) + 2 × 8,192 (readers) = **49,664**.
**`θC` total** (8 blocks) = **397,312**.

## 6. Workspace update parameters (`θW`) and merge tensors

| Parameter | Shape | Count |
|---|---|---|
| Merge logits `μ0[b], μL[b], μR[b]` | each `[XW, YW]` = `[8, 8]` per block | 64 each per block |
| **`θW` total** | `[NB, 3, XW, YW]` | **1,536** |

Merge intermediates per block: weights `(w0, wL, wR)[b]`, each `[8, 8]`, softmax over the source axis per cell, `w0 + wL + wR = 1` per cell exactly (up to FP32 rounding of the softmax itself).

## 7. Metacognate adapter and stand-in Metacognate (`θM`)

Adapter `A_M` (parameters `θA ⊆ θM`):

| Item | Shape (general) | Miniature | Count |
|---|---|---|---|
| Cell-mean of `W_3` | `[NB, D]` | `[8, 256]` | (activation) |
| Flattened adapter input | `[NB·D]` | `[2048]` | — |
| Adapter weight `W_A` | `[d_A, NB·D]` | `[64, 2048]` | 131,072 |
| Adapter bias `b_A` | `[d_A]` | `[64]` | 64 |
| Adapter output `a` | `[d_A]` | `[64]` | — |
| **`θA` total** | | | **131,136** |

Adapter cost bound: `d_A · NB · D` = 131,072 MACs + 131,072 pooling reads; independent of `T_L, T_R, d_L, d_R`.

Stand-in Metacognate `M` (parameters `θM_core`) — a compact network standing in for the Nemotron-family candidate during Phase I/II; the seat contract (input: original input representation + `a : [d_A]`; output: `ŷ : [C_out]`) is the only part a later checkpoint substitution must honor:

| Parameter | Shape | Count |
|---|---|---|
| Own token embedding `E_M` | `[V, d_M]` = `[128, 48]` | 6,144 |
| Input pooling | mean over `T` → `[d_M]` | 0 |
| First layer `W_M1` + bias | `[(d_M + d_A), H_M]` = `[112, 64]`, `[64]` | 7,168 + 64 |
| Output layer `W_M2` + bias | `[H_M, C_out]` = `[64, 128]`, `[128]` | 8,192 + 128 |
| **`θM_core` total** | | **21,696** |

**`θM` total** (`θA` + `θM_core`) = **152,832**.

## 8. Parameter totals (miniature, exact)

| Family | Count | Share |
|---|---|---|
| `θL` | 22,016 | 3.7% |
| `θR` | 22,016 | 3.7% |
| `θC` (VCC: writers + readers, 8 blocks) | 397,312 | 66.7% |
| `θW` (merge logits) | 1,536 | 0.3% |
| `θA` (adapter, ⊆ `θM`) | 131,136 | 22.0% |
| `θM_core` (stand-in) | 21,696 | 3.6% |
| **Total** | **595,712** | 100% |

Observation, recorded without any claim attached: at miniature scale the communication machinery (`θC + θA`) is 88.7% of all parameters, because `D = 256` and `NB = 8` are JD-fixed while the hemisphere widths were chosen minimal. This is a consequence of the fixed geometry at small `d_S`, and it is exactly the kind of fact the Phase III comparative controls exist to price. It does not generalize to other scales and must not be quoted as an architectural property.

## 9. Transformation inventory (token ↔ grid, complete)

Every transformation between representational spaces in the architecture; there are no others (GENESIS-ARCHITECTURE.md §10.4).

| # | Transformation | Operation | Shapes |
|---|---|---|---|
| T1 | sequence → pooled state | mean over token axis | `[T_S, d_S] → [d_S]` |
| T2 | pooled state → cell content | linear `A_S[b]`, then broadcast over cells | `[d_S] → [D] → [XW, YW, D]` |
| T3 | pooled state → gate | linear `G_S[b]` + bias, sigmoid, broadcast | `[d_S] → [D] → [XW, YW, D]` |
| T4 | contributions + carry → workspace | per-cell convex combination (§ merge) | 3 × `[XW, YW, D] → [XW, YW, D]` |
| T5 | workspace → context | mean over cells, bias-free linear `P_WS[b]` | `[XW, YW, D] → [D] → [d_S]` |
| T6 | context → sequence | broadcast add at block input | `[d_S] → [T_S, d_S]` |
| T7 | workspace → Metacognate | mean over cells per block, flatten, linear `W_A` + bias | `[NB, XW, YW, D] → [NB·D] → [d_A]` |
| T8 | input → Metacognate | stand-in: own embedding, mean over tokens | `[T] → [d_M]` (stand-in-internal) |

## 10. Variant E conventional control (Genesis §4, mandatory)

A single-stream conventional network, matched on total parameters (±5%), training-data budget, and compute budget; it has no hemispheres, workspace, or bridges. Candidate configuration (verified by `shape_check.py`): residual-MLP stream, width `d = 184`, 8 blocks (same block form as §4), token + position embeddings `[128, 184]`, `[32, 184]`, output head `[184, 128]`:

| Component | Count |
|---|---|
| Embeddings | 23,552 + 5,888 |
| 8 blocks × 68,080 | 544,640 |
| Output head | 23,680 |
| **Total** | **597,760** (+0.34% vs. 595,712) |

Crew CB may adjust width by ±8 to land inside the ±5% band if implementation details (e.g., normalization parameters) shift the count; the band and the budgets, not the exact width, are the contract.

## 11. Geometry variants (recorded, not in the reference design)

Per VCC-SLM §17, for later phases only, after a working reference exists: Compact `[8][4][4][128]` (16,384 values), Wider depth `[8][8][8][512]` (262,144), Larger grid `[8][16][16][256]` (524,288). All contracts in GENESIS-ARCHITECTURE.md are written in `(NB, XW, YW, D)` so a geometry change re-instantiates this inventory mechanically; `θC` and `θA` counts scale as the formulas in §§5–7 state. The reference geometry remains `[8][8][8][256]` (Disposition C17).

---

*End of SHAPE-INVENTORY.md.*
