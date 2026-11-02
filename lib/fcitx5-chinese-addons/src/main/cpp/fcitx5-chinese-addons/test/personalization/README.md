# Standalone PreferenceStore tests

Compiles the actual `../../im/pinyin/personalization.cpp` with C++17 and
standard-library dependencies only. Warnings are errors.

## Host build

```sh
cmake -S . -B build-host
cmake --build build-host --config Debug
ctest --test-dir build-host -C Debug --output-on-failure
```

## Covered behavior

- Active alternatives and active first-candidate selections count equally.
- Default acceptance supplies weak evidence; passive selection supplies none.
- One active selection targets the top three; two consecutive selections can
  take first place ahead of an older high-count preference. Recent support
  expires after eight effective selections in the same group.
- Long-term counts saturate at 15; targets are 8/5/3/1 at counts 1/2/3/4.
- Normal full, abbreviated and mixed spellings aggregate cumulative active
  counts for the same text, verified reading and scheme, capped at 15. Recent
  streaks remain exact-spelling-specific; default acceptance stays weak.
  Correction, unknown readings and different schemes do not share. Shared
  frequency preserves ranking, fixed slots, undo, forget, clear and reload.
- Complete same-composition evidence learns a phrase immediately. Adjacent
  commit evidence needs three occurrences before creating a phrase.
- Bounded replacement protects manual pins; undo replays replacement, weak
  support, shared evidence and phrase thresholds.
- When the target range for strong preferences in the same domain is full,
  prefer the earliest remaining free slot in that domain.
  All six three-word learning orders, learned English promotion, expired recent
  boosts, weak-only native slots, fixed pins/uppercase English, domain isolation
  and save/reload preserve this behavior.
- Fixed slots and consumption/spelling boundaries remain protected; ordering
  returns an exact index permutation and preserves stable unlearned fill.
- v3 round trips, v1/v2 migration, malformed-stream transactionality, sequence
  limits, clear/forget boundaries and restart-identical ordering.

## Integration contract

Supply normalized input and independently verified selection sources.
Strings are byte-bounded: input 256, text 1024, pronunciation 256, scheme 128.
Batches are limited to 256; records and manual pins to 1024; undo to 64 events.
Context keys are bounded opaque hashes, never raw surrounding text.

`selectionSnapshots()` carries actual choices and their sources;
`completedComposition()` validates complete, contiguous, known-reading
selections. Atomic lattice parts do not manufacture extra active choices.
The addon applies ranking after candidate expansion and preserves native
indices. Automatic English hints are not manual fixed slots.

`learnedPhrases()` is the source for a separate derived dictionary. Undo,
forget, replacement and clear must synchronize that dictionary. Sidecar
undo does not revert committed text or independent legacy history.

`load` is transactional. `save` does not clear dirty; call `markSaved` only
after atomic replacement. Before overwriting migrated v1/v2 data, atomically
back up the original bytes to the corresponding versioned backup; a backup
failure prevents replacement. Old v1 scores never imply active counts.

Native integration tests are `test/testpinyin.cpp` and libime
`test/testpinyincontext.cpp`.
