# VoLum production-hardening audit — 2026-12-18

## Status

- Repository: `dmos42/VoLum`
- Baseline: `70efe5ced9ca10c6af2526bcf032aa72547ff4a3` (`v1.3.1-linux.25`)
- Work branch: `vibe/production-hardening-f792b0`
- Scope: state/chunk restore, custom-content store and UI, Pack transactions, and the Linux VST3/CLAP/LV2 host boundaries.
- Result: the findings below are fixed in the working diff and the targeted tests listed below pass.
- Release status: **not certified production-ready**. Full CMake builds, plug-in linking, real-host runs, and the complete platform test matrices remain required. No tag or release was created by this pass.

This is a record of the findings made and fixed in this pass, not a proof that no other defect exists. No DSP algorithm, amp voicing, effect tuning, or bundled capture was intentionally changed.

## Findings fixed

### 1. Chunk restore could apply partial or corrupt state

Files: `NeuralAmpModeler/Unserialization.cpp`, `NeuralAmpModeler/VoLumChunkIdTail.h`.

- A chunk that truncated after a readable per-amp selection could still apply config and scene state. Restore now validates the complete tail before applying either config or scenes, while preserving the legitimate no-VoLum-tail path used by older upstream NAM chunks.
- The ID-tail probe now distinguishes an absent tail from a malformed one, including a sentinel without its length, invalid lengths, short reads, and invalid JSON. Overflow checks use subtraction rather than overflow-prone position addition.
- Config application retains its original ordering before scene assignment, but happens only after validation.
- Rollback based on calling `SerializeState()` was removed: serialization could apply pending changes and synchronize the current scene instead of restoring a snapshot. Validation and rejection of corrupt queues remain.

### 2. Content-store merges could lose edits or delete the wrong payload

Files: `NeuralAmpModeler/VoLumContentStore.h`, `NeuralAmpModeler/VoLumCustomNamImport.h`.

- IDs now contain 128 random bits instead of 64.
- Three-way merges preserve intentional row reordering and the `trimCalibrated` flag, including a first calibration whose trim value is zero.
- A clean store refreshes from disk under the registry lock; unflushed changes and pending deletes still veto a refresh. An unreadable registry is not hidden by pending in-memory work.
- Filesystem `exists()` errors are no longer treated as proof that a registry is absent. Load, save, ensure-loaded, and Pack pre-import inspection fail closed on an unknown disk state.
- Stored paths reject NUL bytes, directories, canonical escapes, and symlink escapes. Payload-reference checks recognize separator/case aliases and filesystem-equivalent files so a surviving row keeps its payload.
- Import copies and migration backups use no-clobber semantics. An existing payload or backup is never overwritten by a copy race.
- Registry commit and obsolete-payload cleanup are reported separately. A cleanup failure after a durable commit no longer rolls back live memory or MIDI/PLAY state as though the catalog write had failed.
- Failed payload removals remain queued for retry, and the UI distinguishes “catalog not saved” from “catalog saved; cleanup will be retried”.
- PLAY prefill records commit success/failure consistently on every direct-write path.

### 3. Custom-content UI actions could target the wrong row or hide write failures

Files: `NeuralAmpModeler/VoLumCustomContentApi.h`, `NeuralAmpModeler/VoLumCustomOverlay.h`, `NeuralAmpModeler/VoLumLayoutBuild.inc.cpp`, `NeuralAmpModeler/VoLumPlayRuntime.inc.cpp`, `NeuralAmpModeler/VoLumSettingsPresets.inc.cpp`.

- Manage-panel rows now snapshot `{name, id}` together. IR shaping popups resolve by stable ID, so inserting or reordering rows cannot retarget an open editor onto a neighbouring IR.
- Add/update operations return the affected row resolved by stable ID after the disk merge, rather than assuming the new item is still last or that an edited row never moved.
- Preset add/overwrite and custom-content mutations distinguish a failed catalog commit from a post-commit cleanup failure. Invalid preset overwrite targets return failure instead of success.
- Write-result reads that were outside the store lock now hold it across failure and commit-state inspection.
- PLAY assign/clear/insert/swap roll back only when the catalog commit itself failed.
- The redundant unlocked preset-hook owner write was removed.

### 4. Pack archives and recovery could escape staging or discard recoverable data

Files: `NeuralAmpModeler/VoLumPack.h`, `NeuralAmpModeler/VoLumPackActions.inc.cpp`, `NeuralAmpModeler/VoLumPackArchive.h`.

- Archive entry names containing NUL are rejected. CRC32 table initialization is thread-safe static initialization instead of a racy manual `built` flag.
- Pack staging and rollback paths are resolved through the confined content-store path validator; a symlinked staging directory is refused before writing.
- Export and import stop when `EnsureLoaded()` fails instead of exporting stale data or importing over an unreadable library.
- Recovery preserves payloads referenced by the durable live registry or a valid backup, including backup-only references and catalog-only Add commits. A corrupt backup causes conservative preservation rather than deletion.
- Legacy rollback copies read the source and atomically replace the destination. A missing or unreadable source no longer removes the current payload first.
- Filesystem errors during journal, backup, rollback, and stage discovery fail recovery instead of being interpreted as “absent”. Quarantine selection also handles errors and exhausted name attempts without overwriting an existing quarantine.
- Failed abandon/cleanup leaves the transaction journal available for a later retry. Post-commit stage-cleanup failure is reported as a committed import with cleanup pending, not as an unapplied import.

### 5. Linux wrapper lifecycle and host-input validation were unsafe

Files: `NeuralAmpModeler/linux/tools/host-support.h`, `wrapper-support.h`, `volum-clap.cpp`, `volum-lv2.cpp`, `volum-wrapper-check.cpp`.

Shared/VST3:

- Wrapper lookup now uses the real `VoLum.vst3` bundle name in user and system VST3 folders.
- Startup follows `setupProcessing -> setActive -> setProcessing`; shutdown reverses it and checks results. Error paths clean up partial initialization.
- Rates, block sizes, channel counts, required component/controller interfaces, and parameter counts are validated. Engine-setup exceptions clean up the loaded module, and closing clears queued parameter changes.

CLAP:

- The plugin object is destroyed with its instance instead of leaked.
- Active/processing states are tracked separately; activation, processing, deactivation, and destruction follow the host lifecycle.
- Process buffers and channel pointers are checked. Events require the core event space and a size large enough for their concrete type; parameter values must be finite and normalized.
- Parameter flush no longer calls `process(0)`. It applies normalized values directly to the controller while audio is stopped.
- State streams reject invalid buffers, oversized reads/writes, and allocation failures. Text-to-value parsing rejects trailing junk, overflow, NaN, infinity, and out-of-range values.
- Static descriptor initialization uses `std::call_once`; factory initialization cannot leak a C++ exception through the C entry point.

LV2:

- Instantiation requires one complete URID map and a finite positive sample rate.
- Activation performs the VST3 setup and processing transitions; deactivation and cleanup stop them.
- Missing/invalid audio ports produce silence. Disconnected control ports use parameter defaults rather than forcing every control to zero; non-finite controls are ignored and finite controls are clamped.
- MIDI input must be an `atom:Sequence`. Event iteration checks the declared sequence and event sizes before reading each event.
- State is marked `LV2_STATE_IS_POD` without falsely claiming portability. Descriptor initialization is thread-safe and exceptions do not cross the C descriptor entry point.

Memory streams and check tool:

- `MemIBStream` accepts null buffers only for zero-length I/O, avoids zero-write resize side effects, checks position/size overflow, and prevents signed overflow in relative/end seeks.
- `volum-wrapper-check` now fails when direct or saved-state processing returns an error instead of hashing an empty/partial render as success.

## Verification evidence

All counts below are from the final working tree. Sanitizer runs are separate executions, not additional unique test cases.

| Check | Result |
| --- | --- |
| Content store + custom content + CRUD edge | 147/147 cases, 1,075 assertions |
| Same content group under ASan/UBSan | 147/147 cases, 1,075 assertions; no finding |
| Pack transactions and recovery | 74/74 cases, 1,420 assertions |
| Same Pack group under ASan/UBSan | 74/74 cases, 1,420 assertions; no finding |
| Pack machine settings | 6/6 cases, 81 assertions |
| PLAY + direct prefill | 42/42 cases, 656 assertions |
| Chunk codec/version/round-trip/safe-read group | 78/78 cases, 92,415 assertions |
| UI source and behavior regressions | 170/170 cases, 3,859 assertions |
| Upgrade migration | 15/15 cases, 140 assertions |
| Linux wrapper source guards | 5/5 cases, 64 assertions |
| CMake/Visual Studio test-source parity | 102/102 files registered in both descriptors; equivalent local check passed (`pwsh` unavailable) |
| Content store + prefill under TSAN | 81/81 cases, 873 assertions; no finding |
| Out-of-tree executable `MemIBStream` boundary harness | Passed |
| CLAP, LV2, and `volum-wrapper-check` syntax | Passed with real CLAP/LV2/VST3 headers; temporary X11 declarations only |
| `git diff --check` | Passed |

The new wrapper test is registered in both `NeuralAmpModeler/tests/CMakeLists.txt` and `NeuralAmpModeler/projects/NeuralAmpModeler-Tests.vcxproj`, as required by the repository rules. The Windows/parity script itself still needs to run in CI because `pwsh` is unavailable here.

The wrapper source guards are not a substitute for runtime host tests. The temporary memory-stream harness and X11 declarations were outside the repository and are not delivered as project files.

### Reproduction commands

Run from the repository root with GCC and the vendored include layout:

```bash
INC=(
  -INeuralAmpModeler/tests
  -INeuralAmpModeler
  -INeuralAmpModeler/tests/third_party
  -IiPlug2/WDL
  -IiPlug2/IPlug
  -IiPlug2/Dependencies/Extras
  -IiPlug2/Dependencies/Extras/nlohmann
  -INeuralAmpModelerCore/NAM
  -Ieigen
)
CXXFLAGS=(-std=c++20 -O1 -g -pthread "${INC[@]}")

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_content_store.cpp \
  NeuralAmpModeler/tests/test_volum_custom_content.cpp \
  NeuralAmpModeler/tests/test_volum_content_crud_edge.cpp \
  -o /tmp/test_volum_content_group
/tmp/test_volum_content_group

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_pack.cpp \
  -o /tmp/test_volum_pack
/tmp/test_volum_pack

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_play.cpp \
  NeuralAmpModeler/tests/test_volum_play_prefill.cpp \
  -o /tmp/test_volum_play_group
/tmp/test_volum_play_group

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_chunk_codec.cpp \
  NeuralAmpModeler/tests/test_volum_chunk_version.cpp \
  NeuralAmpModeler/tests/test_volum_state_roundtrip.cpp \
  NeuralAmpModeler/tests/test_volum_chunk_safe_read.cpp \
  -o /tmp/test_volum_chunk_all
/tmp/test_volum_chunk_all

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_ui_regressions.cpp \
  -o /tmp/test_volum_ui_regressions
/tmp/test_volum_ui_regressions

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_pack_machine_settings.cpp \
  -o /tmp/test_volum_pack_machine_settings
/tmp/test_volum_pack_machine_settings

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_upgrade_migration.cpp \
  AudioDSPTools/dsp/wav.cpp \
  -o /tmp/test_volum_upgrade_migration
/tmp/test_volum_upgrade_migration

g++ "${CXXFLAGS[@]}" \
  NeuralAmpModeler/tests/test_main.cpp \
  NeuralAmpModeler/tests/test_volum_linux_wrappers.cpp \
  -o /tmp/test_volum_linux_wrappers
/tmp/test_volum_linux_wrappers
```

On Windows, also run `pwsh NeuralAmpModeler/scripts/check-test-source-parity.ps1` before the full test build.

For ASan/UBSan, add `-fsanitize=address,undefined -fno-omit-frame-pointer` to compile and link, then run with:

```bash
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  /tmp/test_volum_content_group
```

For TSAN, use `-fsanitize=thread -fno-omit-frame-pointer` and `TSAN_OPTIONS=halt_on_error=1`.

## Build and release gates still open

The following checks were attempted but could not complete in this environment:

1. `cmake --build /tmp/volum-tests-build -j2` stops in `test_nam_rigs.cpp` because `Eigen/Dense` is absent. The complete doctest binary therefore was not linked or run through CMake.
2. A fresh Linux configure with Unix Makefiles stops at `NeuralAmpModeler/linux/CMakeLists.txt:63`: OpenGL is missing `OPENGL_opengl_LIBRARY`, `OPENGL_glx_LIBRARY`, and `OPENGL_INCLUDE_DIR`. Ninja is also unavailable in the sandbox.
3. No complete VST3/CLAP/LV2/standalone link or package was produced here. Syntax-only wrapper checks and the memory-stream executable do not prove bundle loading, host interoperation, UI behavior, or audio equivalence.
4. No real DAW/host, hardware, Windows, or macOS run was performed. The existing real-time, multi-instance, portability, and code-signing limitations remain release-relevant.
5. `clang-format` 18 was unavailable, so the repository formatting job still needs to run in CI.

Before tagging a new release, a maintainer must provide the missing dependencies and require, at minimum:

- the complete Linux CMake build and full doctest suite with zero allowed failures;
- `volum-wrapper-check` direct/LV2/CLAP byte equality and state round-trips on the linked bundles;
- VST3 probe, editor/resize smoke, ASan/UBSan CI, and real-host tests;
- the relevant Windows/macOS build and test matrices if those artifacts are included;
- formatting, package contents, hashes, and the project's code-signing decision;
- explicit maintainer approval of the tag and release notes.

The latest published release observed during this pass was `v1.3.1-linux.25`. This report does not select or approve its successor.

## Documentation delivery

The canonical handoff for this pass is this report plus the GitHub branch/pull request. Publication to Forgejo and Gitea was **not performed**: no Forgejo/Gitea instance URL or connected publication credentials were available in this environment. The remaining external-publication step must not be reported as completed.
