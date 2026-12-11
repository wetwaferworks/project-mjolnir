# Genesis Contract Pin

Genesis is written against the exact commits below, never against a
floating "latest". A pin bump is a deliberate commit that names the new
commit and re-runs the re-verification checks listed at the bottom of
this file.

| Counterparty | Repository | Pinned commit |
|---|---|---|
| PCHIE (the harness) | `wetwaferworks/bolt-pch-ie` | `d20d50c6e7fd4105bcfd1f5f3294c0fc9492ce47` |
| TensorBeing-Web (the embodiment carrying the `deliberate()` doorway) | `wetwaferworks/TensorBeing-Web` | `36b0dfc0f859f2bdb87db4c3d2731b767af017d9` |
| TensorBeing (native embodiment) | `wetwaferworks/TensorBeing` | `8132e761adcf53e7cf4e467d49af9699258a2de4` |
| NanoTensor Stream Engine (pack formats; touched at Phase VII only) | `wetwaferworks/NanoTensorStreamEngine-o2` | `0c63bb74ce1216c27d8ff21dc0ff1819c5e8611e` |

Pin bumped: December 11, 2026 (Crew BN propagation run, Gizmo's
Preliminary Technical Review checklist item 7, authorized by JD). The
bolt pin moves `77e66219...` -> `d20d50c6...` (Merge Run 2's B1/B2/B3
merges, Crew BL's DREAM seal layout 2, and the CLAIMS.md hygiene
commit) and the NTSE pin moves `8cde15cc...` -> `0c63bb74...` (Merge
Run 2's A1/A2/A3 merges). The TensorBeing-Web and TensorBeing pins were
re-verified against their trees' mains at the time of this bump and
remain current as written. Re-verification per the list below: (1) bolt
allocated no new journal event codes in the span... the only
`event_ledger.h` change is the comment recording the B10 speaker-tag
ratification... so Genesis's journal-mapping fields stand unchanged;
(2) bolt's hash-chain format and record framing are unchanged
(`src/core/chain.c` byte-identical across the span), so the Genesis
journal format and its mapping stand; (3) the web `deliberate()`
doorway is untouched by this bump; (4) nothing PCHIE-visible changed on
the Genesis side.

Pin established: December 11, 2026, on branch
`genesis/miniature-prototype`. Compatibility of this repository's main
(`cca1e4383bca0ef40131b4ac3047bd7160f793b5`) with the PCHIE and NTSE pins
above was verified the same morning (Mjolnir Compatibility Crew:
research-log chain, MJHEMI2 sealed sample sets, and the golden gate run
all verified against the pinned trees; NTSE packs are outside Mjolnir's
input surface and are refused strictly).

## Named contracts consumed

From bolt-pch-ie at the pinned commit:

- **The journal event-code ledger** — `include/pchie_c/event_ledger.h`.
  Event codes are allocated in bolt first; Genesis takes numbers from
  the ledger, it does not mint them. Genesis Phase I/II emits its own
  journal in the mapped format of `docs/JOURNAL-MAPPING.md`; the ledger
  is the authority for any code Genesis's records cite.
- **The hash-chain format** — the append-only, hash-chained record
  discipline Genesis's journal follows field-for-field in its own file
  (see `docs/JOURNAL-MAPPING.md`).
- **`pchie.research.v1`** — the research-log chain format, where
  applicable (Mjolnir core's `mj_replay` already consumes it read-only).

From TensorBeing-Web at the pinned commit:

- **The `deliberate(text, ponder=true)` doorway semantics** — the
  ponder-only activation through which the VCC activates, including the
  one-shared-forward ruling (AMBIGUITIES A-16): `ponder()` and the
  forward inside `learn()` are one computation with two callers.
  Known limitation recorded by the compatibility audit: the web tree
  vendors bolt's hemi headers but not `hemi_set.c`, so the web being
  cannot emit MJHEMI2 sample sets itself. Genesis design does not
  assume it can.

## Re-verification on a pin bump

1. Bolt allocates or changes journal event codes → Genesis's
   journal-mapping fields are re-checked against the new ledger.
2. Bolt's hash-chain format or journal record framing changes → the
   Genesis journal format and its mapping are re-verified before any
   further Genesis journaling work.
3. The `deliberate(text, ponder=true)` semantics change in
   TensorBeing-Web → the VCC doorway contract (ponder-only activation;
   one shared forward) is re-checked.
4. Genesis changes anything PCHIE-visible (journal records it emits,
   checkpoint formats) → `docs/JOURNAL-MAPPING.md` is updated in the
   same commit. Genesis-internal changes (merge form, cycle internals,
   shapes) require no PCHIE re-verification and say so in their commit
   message.
