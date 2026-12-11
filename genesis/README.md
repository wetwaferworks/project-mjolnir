# Mjolnir Genesis

Genesis is a separate project that lives inside this repository, in
conjunction with Project Mjolnir. It is not a Mjolnir stage: it has its own
phase numbering (Genesis Phases I–VIII) and never takes an M-number.
Nothing in Mjolnir core (`mj_*`) depends on Genesis; Genesis can be
deleted from this tree without Mjolnir core noticing. That one-way
relationship is what "separate project, same repository" means here.

## What Genesis is

Genesis is a learning architecture built around three seats: two
hemisphere networks and a Metacognate, communicating through a structured
four-dimensional workspace (the Virtual Corpus Callosum, VCC) under a
fixed geometry chosen by JD: `W[8][8][8][256]` — 8 logical blocks, an
8×8 cell grid, 256 features per cell — with exactly three recurrent
pondering cycles per transaction (`W0 → W1 → W2 → W3`). Learning happens
only inside a gated transaction (`learn()`): a candidate parameter change
is computed, evaluated, journaled, and then accepted or rolled back. That
transaction is Mjolnir's dream cycle generalized from weight edits to
gradient learning; Genesis inherits this repository's ledger, store, and
gate discipline by adjacency.

## Status

- **Phase I — specification: complete.** The formal architecture,
  computation contracts, tensor-shape inventory, ambiguity log, and
  prototype charter are in `docs/` (Crew CA, December 11, 2026).
- **Phase I — miniature prototype: in progress** on branch
  `genesis/miniature-prototype`. A 595,712-parameter FP32 reference
  implementation of the contracts, with finite-difference gradient
  verification, frozen-vs-trainable Metacognate arms, a
  split-information communication task, and a matched conventional
  control (Variant E). It proves mathematics, not speed; it makes no
  superiority, novelty, or awareness claims.
- **Phase I — gradient discrimination strengthened** on branch
  `genesis/ge-discriminator-2026-12-11` (Crew GE, under Gizmo's
  Consolidated Disposition F-03): Crew CG's verification showed the
  charter's per-scalar FD check cannot by itself distinguish a
  detached backward from a correct one at miniature magnitudes.
  `tests/test_genesis_grad.c` adds per-path norm floors, exact-zero
  controls, an exact-identity gradient check, and scale-aware FD;
  `tests/run_negative_controls.sh` preserves five injected faults
  (complete and partial detachment, a scaled gradient) as permanent
  negative controls. The corrected explanation is in
  [docs/GRADIENT-DISCRIMINATION.md](docs/GRADIENT-DISCRIMINATION.md);
  PROTOTYPE-CHARTER.md carries it as an appended errata.
- Later phases (foundational learning at larger scale, the
  Nemotron-family Metacognate seat, PCHIE learning integration,
  NanoTensor representation work) wait for the prototype's independent
  verification and for JD's decisions.

## Relationship to PCHIE

PCHIE (the harness in the `bolt-pch-ie` repository) sits inside Mjolnir
at the top level; Genesis consumes PCHIE **by recorded contract, never
by linkage**, exactly as Mjolnir core does. The exact commits and named
contracts Genesis is written against are recorded in
[GENESIS-PIN.md](GENESIS-PIN.md). Nothing Genesis produces is wired into
PCHIE's official runners (this repository's invariant 10 binds Genesis
too). Genesis keeps its own journal file in the mapped format of
[docs/JOURNAL-MAPPING.md](docs/JOURNAL-MAPPING.md); unification with
Mjolnir's MJL1 ledger is a Phase VI decision and is not pre-decided here.

## Two open questions (JD/Gizmo's, not decided here)

- **A-19 — workspace persistence across transactions.** The reference
  contracts and the prototype adopt the stateless recommendation: every
  transaction starts at `W0 = 0` and no workspace survives its
  transaction. The question is left visibly open in
  [docs/AMBIGUITIES.md](docs/AMBIGUITIES.md); the prototype exposes it as
  configuration, not as a hardcode.
- **A-21 — whether the adapter θA freezes with the Metacognate in
  Variant B / configuration F1.** The contracts adopt the recommendation
  that θA stays trainable (the frozen set is `θM_core` only). The
  prototype implements this behind a configuration flag, so the B′ split
  (adapter frozen) is a switch, not a rebuild.

## Layout

```
genesis/
  README.md          this file
  GENESIS-PIN.md     the PCHIE contract pin
  docs/              the specification and its authority chain
  include/genesis/   public headers (prototype)
  src/               the miniature implementation, C17 (prototype)
  tests/             gradient checks and acceptance tests (prototype)
```

The prototype builds only with `-DMJ_GENESIS=ON` (default OFF), so the
M0/M1 build and its test suite are untouched by Genesis's presence.

Run data (journals, checkpoints, workspaces produced by runs) is never
committed; it lives outside the repository, per this repository's
standing rule.
