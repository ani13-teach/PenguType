# Standalone PreferenceStore tests

This directory is independent of fcitx, libime, Gradle and the parent CMake
build. It compiles the actual `../../im/pinyin/personalization.cpp` with only
C++17 and standard-library dependencies. Checks remain enabled in Release.

## Host build (when a host C++17 toolchain is available)

```sh
cmake -S . -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

## Existing Windows Android NDK and x86_64 emulator

Run from this directory in Git Bash. These commands create only standalone
build outputs, then execute one native test binary in `/data/local/tmp`; they
do not install an app, access app data or run the shared native/Gradle build.

```sh
C:/Android/Sdk/cmake/3.22.1/bin/cmake.exe -S . -B build-x86_64 -G Ninja \
  -DCMAKE_MAKE_PROGRAM=C:/Android/Sdk/cmake/3.22.1/bin/ninja.exe \
  -DCMAKE_TOOLCHAIN_FILE=C:/Android/Sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-26 \
  -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Debug
C:/Android/Sdk/cmake/3.22.1/bin/cmake.exe --build build-x86_64
MSYS_NO_PATHCONV=1 C:/Android/Sdk/platform-tools/adb.exe -s emulator-5554 push \
  build-x86_64/test_personalization /data/local/tmp/pinyin-personalization-worker-a
MSYS_NO_PATHCONV=1 C:/Android/Sdk/platform-tools/adb.exe -s emulator-5554 shell \
  'chmod 700 /data/local/tmp/pinyin-personalization-worker-a && /data/local/tmp/pinyin-personalization-worker-a'
MSYS_NO_PATHCONV=1 C:/Android/Sdk/platform-tools/adb.exe -s emulator-5554 shell \
  'rm /data/local/tmp/pinyin-personalization-worker-a'
```

For the independent arm64 compile, use the same configure/build commands with
`-B build-arm64` and `-DANDROID_ABI=arm64-v8a`. The available emulator is x86_64,
so arm64 validation is compilation only. Warnings are errors on both targets.

## Covered behavior

- Multiple choices under one input; immediate finite correction boost; repeated
  corrections survive later input events; recency decays per submission.
- Saturating default/passive acceptance cannot promote itself to a strong
  preference, refresh a correction's recency, or confirm context support.
- Full/abbreviated/mixed spellings share explicit preferences for the same
  text, nonempty resolved pronunciation and scheme (at most 8 points, using
  max rather than summing input records). Correction inputs and entries without
  pronunciation keep exact-input strength. Shared lexical frequency stays at 0.5.
- zhiyao -> 制药 -> zhiy/zy, reverse sharing, decay, v1 reload, undo and forgetting
  from an unlearned spelling; passive/default acceptance never creates strong
  shared preferences. The standalone ranking check uses a representative score
  gap; actual decoder/list coverage lives in testpinyin and must run separately.
- Context supports 1/2 contribute at most 0.25/0.5; at least 3 explicit events
  are required for substantial and lasting context preference. Unknown context
  falls back exactly to the context-free score.
- Precise undo of the last batch and earlier batches, even after saturation,
  decay, capacity evictions and advancement beyond the undo checkpoint.
- Batch deduplication, invalid observations, finite total score, manual pins,
  dirty handling, forgetting, deep copy and move construction.
- Record, lexical, context and pin capacities; weak eviction; retention and
  update of confirmed records when capacity is full.
- Versioned binary-string round trips; duplicate/oversized/invalid fields,
  integer overflow, NaN/Inf, excess whitespace, every truncated prefix and a
  deterministic corrupted-file corpus; malformed loads preserve current state
  and undo evidence. Stream failures and caller locale/format flags are tested.

## Integration notes

The fixed public interface is `fcitx::personalization::PreferenceStore`, `Query`,
`Observation`, `InputKind`, `Intent`, `LearningId`. The addon CMake source list
already includes `personalization.cpp` and requires C++17.

- Use the engine thread, or supply external synchronization. Each completed
  non-sensitive submission calls `observe` once. An empty batch is still an
  event; batches over 256 entries are rejected and return zero. Invalid
  individual observations are ignored, and duplicate identities count once
  per submission with their strongest intent.
- Input is compared byte-for-byte, retaining boundaries; supply normalized
  lower-case input. Scheme is a stable identity. Encoded pronunciation is binary
  safe. Byte limits: input 256, text 1024, pronunciation 256, scheme 128.
- Context must already be a reliable hashed identifier, at most 128 ASCII bytes
  using letters/digits/`:`/`-`/`_`. Empty means no reliable context. The store
  does not derive reliability or a hash from surrounding text.
- Scores are finite in `[0, 16]`. A first Alternative adds 2 lasting points and
  6 recent points (plus at most 0.1 lexical and 0.25 context); further explicit
  events add 2 lasting points up to 10. Recent points decay by 7/8 per event.
  Weak acceptance is capped at 0.5 and shared frequency at 0.5. All constants
  are centralized in `personalization.cpp::Limits`.
- Records, contexts, lexical entries and manual pins each have a 1024-entry
  budget. Two explicit corrections confirm a record; three confirm a context.
  New records cannot evict confirmed ones; existing records remain updatable.
- `undo` retains at most 64 recent events and recomputes the state as though
  that submission never occurred, including its decay. IDs are not serialized.
  `forget` and successful `load` establish new undo boundaries.
- `forget` removes every ordinary spelling of a text/pronunciation/scheme and
  its contexts so shared strength cannot resurrect a forgotten word. Correction
  or pronunciation-less identities are still exact-only. It also clears shared
  text/pronunciation frequency. Other schemes and correction records retain
  their own strong records. Manual pins remain independent;
  call `setManualPin(input, text, false)` explicitly if deletion should unpin.
- Pins are keyed by input/text and persisted; `score` does not apply pin order.
  The integration must enforce manual pin precedence in its final list.
- Failed `load` leaves all state untouched. Successful load is clean. `save`
  does not clear dirty: call `markSaved` only after the caller's atomic file
  replacement succeeds. Version 1 uses bounded hex string fields and strictly
  validated decimal integer score units; it does not modify legacy history.
- `score` performs bounded map lookups. A nonserialized, at-most-1024-entry
  pronunciation index is rebuilt after observation, replay, forgetting and load;
  no candidate query scans all records. Existing version-1 files remain valid.
  `observe` decays the bounded record and context tables; rare `undo` replays at
  most 64 batches. Full addon integration,
  latency on physical devices, and IME privacy gating require the shared tester.
