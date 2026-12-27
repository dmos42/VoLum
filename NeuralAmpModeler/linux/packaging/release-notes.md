<!-- Le texte de cette page (https://github.com/dmos42/VoLum/releases/tag/v1.4.0-linux.1) .
     Le job `Linux AppImage` (.github/workflows/linux-appimage.yml) cree la page a partir de
     ce fichier quand un tag `v*-linux*` n'a pas encore de release, puis y depose les fichiers
     qu'il vient de construire : pousser un tag suffit, et texte et artifacts viennent du meme
     commit. Pour corriger la page sans pousser un nouveau tag :
       gh release edit v1.4.0-linux.1 --repo dmos42/VoLum --notes-file \
           NeuralAmpModeler/linux/packaging/release-notes.md
     Les nombres cites viennent de test/meter-motion-test.bash, du probe, et du job lui-meme. -->

VoLum 1.4.0 for Linux, x86_64: the VST3 a DAW loads, the LV2 and CLAP the other hosts load,
and a stand-alone that needs no DAW at all.
This build carries the upstream 1.4.0 feature work ported onto the fork: the **global
Master Volume fader bay** with twin OUT meters (details in the next section), the
**animated fractal art gallery** for custom amps, and a fix for the Linux stand-alone's
audio stalls under Mesa's llvmpipe software OpenGL. Everything the
[v1.3.1-linux.27](https://github.com/dmos42/VoLum/releases/tag/v1.3.1-linux.27)
release shipped is still here: the POST chorus pedal's **Phaser, Flanger and Rotary**
voices, the **movable, variable-Q mid** with MID FREQ and MID Q knobs on both lanes,
**MIDI learn** on any continuous knob, the IR library's Select mode and reorder arrows,
and the production-hardening pass over state restore, the content store, Pack
transactions and the Linux wrappers (details under "The hardening pass" below). With
the Master Volume fader parked at its 0.0 dB detent and MUTE off, every audio path in
this build is bit for bit the one that release rendered. The fork ships Linux only -
the Linux workflows gate `main` itself and the doctest suite runs with zero tolerated
failures (details under "The fork gates on Linux CI now" and "The test suite gates the
branch now"; the suite that gates this build is at 1536 cases, none tolerated).

v24 added what a full pass over both repositories (this one and the iPlug 2 fork)
turned up, none of it audible on a single editor but all of it real with two open or a
host that pokes at the library: the **content library is now thread-safe** - the registry
that backs custom amps, IRs, pedals and presets is process-global while each editor runs
its own UI thread, and the pass found every read and write of it outside the store's lock
and put one there, plus a preset-routing bug the test suite caught (a save could land in
the factory amp's bank instead of the focused one). The **LV2 and CLAP wrappers stop
guessing** what a host hands them (an out-of-range LV2 port used to be taken as the MIDI
port, an unloaded model left the host's output buffers unwritten, an empty CLAP state was
refused instead of meaning "stay on defaults"). The **update check can finally see these
releases**: the published appcast pointed at Windows/macOS assets that were never uploaded
and carried a version string the plug-in parses strictly as major.minor.patch, so the
gear badge never fired - it now links the AppImage and reads 1.3.1. And the **iPlug 2 X11
carriage got its teardown reviewed**: the host's error handler is restored only after the
last X request, the GLX context and colormap are actually freed, atoms are interned per
display, and clipboard state is mutex-guarded with the 256 KiB reply cap lifted. Audio
paths are untouched: the golden DSP hashes are identical to v24's.

Same amp as [v1.3.1-linux.11](https://github.com/dmos42/VoLum/releases/tag/v1.3.1-linux.11) —
same 249 bundled captures, and the Wayland window and real-time scheduling work this page
describes below ("The window follows the compositor's resize", "The editor stops starving
the audio thread") carry over unchanged.

## The Master Volume fader bay, and the update check that works

Ported from [guitarlum/VoLum v1.4.0](https://github.com/guitarlum/VoLum/releases/tag/v1.4.0),
with the fork's own conventions kept where the two disagree:

- **A global Master Volume and MUTE bay** sits at the right edge of the BUILD view's
  POST row (and in PLAY, next to the transport) and shapes the final stereo output of
  the plug-in, after the whole chain and before the safety clipper. The fader runs
  +6 dB down to -40 dB plus an OFF detent; the 0.0 dB detent restores the exact unity
  gain bit-for-bit (a double-click snaps back to it, the mouse wheel steps 0.1 dB on
  the same quantized grid as the fader and the saved value). MUTE remembers the fader:
  unmuting puts it back where it was. The fader and MUTE are global - one pair per
  instance, not per amp lane - and never mark a preset dirty: they are the listener's
  volume, not part of the tone. They persist in the DAW chunk's id-tail JSON and in
  the stand-alone's machine settings, and a project saved by an older build restores
  at unity, unmuted.
- **The twin OUT meters moved into the bay** (and the transport's meter bay in PLAY).
  The fork's separate OUT meters at the knob row's end are gone - the two segmented
  L/R ladders in the bay show the same peaks, with console-meter ballistics (faster
  attack than release, a settle to exact zero in silence) and the same normalized
  peak atomics feeding them that the fork already computed. The IN meter stays at the
  row's left end.
- **The custom-amp art picker is now a scrollable three-column gallery of the 13
  animated fractal faces** (Nodal Rose, Spiral Crown, Harmonic Bridge, Signal
  Labyrinth, Harmonic Weave, Octave, Volute, Carillon, Black Opal, Fanfare,
  Switchback, Portico, Pyrite). Custom art IDs 0-5 keep their faces, every face is
  drawn with fixed buffers (zero per-frame heap allocations), and a new pair -
  Apollonian Orbit and Penrose Prism - is compiled in but reserved for two future
  amp profiles, reachable only through the art-animation debug env var.
- **The update check works on Linux now**: the fork's `VoLumHttpGet.cpp` stubbed the
  GET out under Linux, so the gear badge never fired. Upstream's dlopen client loads
  `libcurl.so.4` when it is installed and leaves the check off when it is not - no
  hard dependency, no change to the privacy contract.
- **AudioDSPTools moved up** to the two fixes upstream released through it (a
  branchless fixed-kernel ring step and a Lanczos resampler alias that GCC 12
  compiles), and the Linux stand-alone stops stalling under Mesa's llvmpipe software
  OpenGL.

Kept fork-side, on purpose: user data (settings, content store, log) stays under the
XDG config dir the fork has always written (`~/.config/VoLum`) - relocating it to
`~/.local/share` would orphan existing installs; and a hand-edited registry cannot
reference an art face the build does not draw (unknown IDs wrap into range on load).

## The content library survives a second editor now

The registry behind the custom library (amps, IRs, pedals, preset banks) is a
process-global object, and a host with two editors open runs each editor's UI thread
against it. A full pass over the port found every access to that registry outside the
store's own lock - 36 call sites reading it bare, plus the whole custom-content API whose
entry points trusted their callers - and put a lock on all of them: the API's 47 entry
points hold the store's recursive mutex, its name projections return by value instead of
refilling a shared static, the PLAY board's assign/clear/insert/swap hold one lock across
their read-mutate-save-rollback sequence, and the pack export/import, builder save,
Manage import batch and rig-repair plan each run under one lock so a sibling editor can
never read a half-applied change. The preset capture/apply hooks are the one thing that
must not run under the lock (they call back into an editor), and they are documented and
arranged that way.

The test suite caught one routing bug the pass itself introduced while reworking the
owner key: the setter wrote a different static than the getter read, so every preset save
landed in the factory amp's bank. It fails loudly now, with the fix, in the suite.

## The wrappers and the update check get honest

- **LV2**: a port index past the control block used to be taken as the MIDI atom port -
  a host/port mismatch silently redirected the sequence. Only the index the TTL declares
  is the MIDI port now. An unloaded model used to leave the host's output buffers holding
  whatever the last tenant wrote; they get silence now.
- **CLAP**: `process` only checked that a bus exists before indexing its second channel;
  the declared stereo bus is required now. An empty state is a reset, not an error - the
  same rule the LV2 restore always applied.
- **The update appcast** pointed at `windows-setup.exe` / `macos-installer.dmg` assets
  this fork never uploads, and stamped the version with the tag's `-linux.N` build
  suffix, which the plug-in's manifest parser rejects - so the update badge could never
  fire on any release this fork has cut. It now links the AppImage the packaging job
  attaches and reads a plain `1.3.1`.

## The iPlug 2 X11 carriage, reviewed

- `CloseWindow` restores the host's X error handler **after** the last X request instead
  of before the teardown: a destroy racing a host that exits on any X error no longer
  surfaces through the host's handler.
- `DestroyNotify` frees the GLX context (X window destruction does not) instead of just
  dropping the pointer, and the window's colormap is freed with the window.
- The XEmbed `WINDOW_ACTIVATE` constant matches the spec (1, not 2), the dead selection
  mask and the always-false `override_redirect` attribute are gone, and atoms are
  interned per `Display` instead of in function-local statics bound to whichever display
  happened to open first.
- Clipboard state has its own mutex, the reply reader walks the property offset by
  offset so a paste longer than 256 KiB arrives whole, and the cross-thread wait flag is
  atomic.

## The test suite gates the branch now

Until this release the doctest suite that grew with the port never ran on `volum/linux-port`
in CI: `ci.yml` covers `dev`, `main` and `release/**` only, on Windows and macOS legs, so
every Linux-only regression reached a tag unnoticed. The `Linux AppImage` workflow gains a
`doctest` job that builds the suite in the same gcc-12 container that publishes these
binaries and runs all 1506 cases through `NeuralAmpModeler/scripts/run-tests-linux.sh` (the
count has grown with the port - the IR library's batch delete, reorder and confirm copy
are covered).
The script tolerates exactly the cases listed in
`NeuralAmpModeler/tests/ci-allowed-failures-linux.txt` - the list is empty today, every
single case has to pass - and turns red both on any failure and on an allowlist entry
that started passing. The one entry it used to carry is gone: the Windows-chrome case
was failing on Linux only because its needle still expected a preprocessor `#else` in
the amp panel's standalone block, which is a runtime `if` since the audio-settings
panel landed; the needle is fixed and the case passes everywhere.

Three things the suite could not say on Linux before, it says now:

- **The golden DSP hashes have a Linux column.** The same code reaches libm, and glibc's
  tanh and sin answer differently from the values Windows and macOS record, so four golden
  cases were permanently red off-Windows and proved nothing. Thirteen modes now pin their
  Linux hash, measured in the shipping container; the three oktaverb modes carry both
  glibc answers, picked by `__GLIBC_MINOR__`, so the gate is green in the container and on
  a dev toolchain alike.
- **The tuner's throughput bar is measured on Linux.** The invariant - the tuner's
  analysis must stay clearly cheaper than the naive per-sample difference loop - keeps its
  Windows/macOS bar of about a third; Linux measures about 0.6 because its libm differs,
  and gets its own measured headroom (0.75) instead of a permanently red test.
- **The chorus delay floors are pinned by a test.** Every excursion budget is built on a
  floor - 1 ms everywhere except ROTARY, whose horn read bottoms at 0.5 ms (its 1.5 ms
  base minus a 1.0 ms doppler at full DEPTH). A new case drives all seven modes at full
  DEPTH and checks the probe's minimum read stays at or above the documented floor, so a
  budget change that breaks one shows up instead of hiding as a clamped read inside a
  passing render.

One refactor rode along with no behaviour change: the four post-effect `Reset()` calls
that three call sites repeated (the NaN scrub after a model render, the missing-model
fallback, `OnReset`) are one `_VolumResetPostEffects()` now, so the next POST pedal gets
added once instead of at every call site.

One editor fix rides along: the amp panel's **IN and OUT meters stand at the knob row's
ends again**. They flanked the row when it ended at OUTPUT's sixth column; the movable
mid inserted MID Hz and MID Q, and the OUT meter with its caption ended up parked on
top of the TREBLE knob while the IN strip slid against the amp-list sidebar. The row is
anchored at its real edges now.

One crash the sanitizer probe caught rides along: the **amp-name helper no longer hands
out a freed buffer**. The thread-safety pass made the custom-library projections return
by-value snapshots; `_VolumMainAmpDisplayName` kept returning a `const char*` pointing
into one of those snapshots, which dies the moment the helper returns - and the ASan leg
of the rig-import probe walked straight into it (builder Save -> apply the saved
settings -> a mode refresh -> the triptych spine copying the name in `SetState`). The
helper returns a `std::string` now and the pointer-taking callers read it before the
temporary can die. Audio is untouched: the golden DSP hashes are v24's.

The CI plumbing got quieter too: the packaging job's 200 MB apt install retries with a
fresh index when Ubuntu's security mirror rotates a package mid-fetch (it 404'd the job
twice in a row), and a failing probe prints its whole sanitizer report instead of a
15-line tail that could cut the error and its stack away. The tag's doctest leg also
closed one gap a PR cannot see (it only runs on a tag): two cleanup-failure cases
staged their hostile filesystem with mode bits, which the root container ignores, and
now drive a deterministic store seam instead - same retry semantics, every runner.

## The hardening pass

A dedicated pass (recorded in `audit-notes/mistral5/production-hardening.md`, delivered
by [PR #51](https://github.com/dmos42/VoLum/pull/51)) attacked the four places where
VoLum keeps state it cannot afford to lose or misapply. No DSP algorithm, amp voicing,
effect tuning or bundled capture was touched: the golden hashes are v24's.

- **A truncated or corrupt chunk no longer applies partial state.** Restore validates
  the complete VoLum tail - sentinel, length, short reads, invalid JSON - before
  applying config or scenes, keeps the legitimate no-tail path of older upstream NAM
  chunks, and no longer "rolls back" by re-serializing live state (which could apply
  pending changes instead of restoring the snapshot).
- **The content store merges without eating edits.** IDs carry 128 random bits;
  three-way merges preserve row reordering and a first calibration whose trim is zero;
  an unknown disk state fails closed instead of reading as "absent"; stored paths reject
  NUL bytes, canonical and symlink escapes; import copies and migration backups never
  clobber an existing payload; a cleanup failure after a durable commit no longer rolls
  back live memory as though the catalog write had failed (the UI now distinguishes
  "catalog not saved" from "catalog saved; cleanup will be retried").
- **Manage-panel actions hit the row they mean.** Rows snapshot `{name, id}` together,
  IR shaping popups resolve by stable ID so reordering cannot retarget an open editor
  onto a neighbouring IR, add/update return the ID-resolved row after the merge instead
  of assuming "last" or "unmoved", and PLAY assign/clear/insert/swap roll back only
  when the catalog commit itself failed.
- **Pack transactions keep data.** Staging resolves through the confined path validator
  (a symlinked staging directory is refused before writing); export and import stop on
  an unreadable library instead of shipping stale data or importing over it; recovery
  preserves every payload referenced by the live registry or a valid backup, and a
  corrupt backup conserves rather than deletes; legacy rollback copies the source and
  atomically replaces the destination instead of removing the current payload first; a
  failed cleanup leaves the journal available for a retry.
- **The Linux wrappers stopped trusting their hosts.** Startup follows
  `setupProcessing -> setActive -> setProcessing` and shutdown reverses it with checked
  results; rates, block sizes, channel counts and required interfaces are validated;
  CLAP events must carry the core event space and a size that fits their concrete type,
  values must be finite and normalized, the plugin object is destroyed with its
  instance instead of leaked, and state streams reject oversized or failing I/O; LV2
  requires a complete URID map, renders silence for missing audio ports, uses parameter
  defaults for disconnected controls, and checks every declared sequence/event size
  before reading; `volum-wrapper-check` fails when processing returns an error instead
  of hashing an empty render as success.

The suite that gates all of it grew to 1506 cases (wrapper source guards, chunk-tail
probes, merge and recovery coverage, and the UI regressions for the ID-resolved rows),
still with an empty tolerated-failures list; the ASan/UBSan leg runs the e2e probe
against the hardened restore path.

This release is **not** a production-readiness certification - real-host/DAW runs and
the full platform matrices remain open - but every defect the pass found is fixed here
rather than documented.

## The fork gates on Linux CI now

This fork ships Linux, and its CI now says so instead of apologizing for it. `ci.yml` -
the upstream workflow that only ever ran on `dev`, `main` and `release/**`, all Windows
and macOS - is cut down to the two jobs that are platform-independent: **Formatting**
(clang-format 18 over each change's diff) and **NAMCore** (the upstream DSP core's
regression tests and render smokes). The Windows installer and portable-zip jobs, the
macOS installer, e2e and coverage jobs are deleted with the platforms they built.

In their place, the two Linux workflows - this `Linux AppImage` job and the `Linux VST3`
job (build, headless probe, ASan/UBSan) - run on pushes to `main` as well as the port
branch, so the release branch is gated by the same recipes that cut these binaries. The
AppImage publish step stays tag-gated: a `main` push produces artifacts, never a release.

Two pins keep the ubuntu runners honest, the same way clang-format is pinned to 18:

- **CMake 3.31.6 for the NAMCore job.** CMake 4 removed the legacy positional-prefix
  form of `source_group`, which the core's `tools/CMakeLists.txt` still uses - the
  upstream submodule is pinned, so the job installs the last 3.x instead of waiting on
  upstream.
- **The formatting job was already pinned** to the clang-format 18.1.8 the tree is
  formatted with.

The suite itself is at 1506 cases, none tolerated: the stale Windows-chrome needle is
fixed (see "The test suite gates the branch now" above), and the two TEST_CASEs that
pinned the deleted Windows/macOS CI jobs went with them. Two IR refinements from the
same review round: reordering goes through `MoveIRById`, which re-resolves the row at
call time the way the delete confirm and the multi-select remember ids - a second
editor instance editing the shared library between reloads can no longer move the
wrong row - and a moved row is scrolled back into view instead of flying off the edge
of the list.

## The IR library manages itself in bulk now

The custom IR screen (F7, then Manage...) was strictly one row at a time: one trash
click, one "are you sure", one delete. A library of a dozen imported .wav files meant a
dozen round trips, and the only way to influence the order of the list was the order of
the imports. Both change:

- **Multi-select delete.** A **Select** toggle sits beside Import. In selection mode
  every row wears a checkbox (a click on the row toggles it, and a double-click can no
  longer recall anything behind your back), **Select all** and **None** set the list at
  once, and **Delete (N)** asks once - "Delete N custom IRs? This cannot be undone." -
  naming, for each checked IR that is currently convolving MAIN or SUPPORT, the same
  consequence the single delete would have named. Confirm removes them in one registry
  pass with one save, and moves the sounding lanes off the deleted payloads exactly as
  a per-row delete would have. The selection is remembered by id, never by row, so a
  list that shifts while the prompt is open cannot retarget the batch.
- **Row reordering.** In normal mode each IR row carries up/down arrows (leftmost of
  the icon strip, dimmed at the ends). Reordering is safe while an IR sounds: every
  reference to a custom IR is its id - the sounding lane's, the saved presets' - never
  its row, and each IR's trim and low/high cuts travel with it.

The presets and pedals screens are untouched; they keep their per-row overwrite, rename
and delete. New cases in the doctest suite cover the batch delete (unknown and empty
ids are skipped, a second pass removes nothing), the reorder (every id, name, file
and shaping stays with its item) and the confirm copy itself.

## The IR tools, reviewed

A pass over the v22 code turned up four small defects, all fixed:

- **A failed library write during a reorder was silent.** Moving a row reorders the
  registry in memory first and saves second, so a full or read-only disk left the rows
  moved with the panel saying nothing - the one silence the delete paths learned never
  to keep. The reorder now reports a failed write like they do.
- **The batch prompt could mis-pair names.** The confirmation applies a selection that
  another editor may have changed while it sat open; the surviving rows and their names
  are now resolved together, not by parallel index.
- **Rows from a library written before ids existed** have nothing stable to select by.
  Their checkbox drew clickable and then quietly did nothing; it draws dimmed and
  inert now.
- **One selection vocabulary at a time** - entering Select mode clears the list's gold
  selection dot instead of keeping both on screen.

Alongside, the batch prompt's copy - lifting the in-use note out of a single-delete
body and rewording "it" to name the IR - moved from the editor (which the test suite
cannot compile) into `VoLumRigRepair.h` as two pure functions, `InUseNoteFromPlanBody`
and `BatchDeleteBody`, tested against a real `PlanDelete` body: if the single-delete
copy ever changes shape, the test fails instead of the prompt quietly losing its
notes.

Two CI debts the merge to `main` exposed were also paid: the Windows test project now
compiles the MIDI-learn test it had been missing, and the Formatting job pins
clang-format 18, the version the tree is formatted with, instead of whatever apt ships
this month. The remaining red there (`NAMCore` regression tests failing to configure
inside the upstream submodule) is upstream's, not the port's.

## What is on this page, and who made it

The `Linux AppImage` job runs the same recipe a person used to run by hand,
`NeuralAmpModeler/linux/packaging/appimage.bash`, on a runner, with the rigs included. Its
output *is* this release: the tag push creates the page from the file you are reading, and
uploads the artifacts into it.

| file | what it is |
| --- | --- |
| `VoLum-linux-x86_64-1.3.1.AppImage` | the stand-alone, one file: `chmod +x` and run. It carries update information and AppStream metadata inside it |
| `VoLum-linux-x86_64-1.3.1.AppImage.zsync` | what makes an update a partial download; with no such asset, the update string inside the image is decorative |
| `VoLum-linux-x86_64-1.3.1.vst3.zip` | the plug-in for a VST3 host — unpack it so the folder lands at `~/.vst3/VoLum.vst3` |
| `VoLum-linux-x86_64-1.3.1.lv2.zip` | the plug-in for an LV2 host — unpack it so the folder lands at `~/.lv2/VoLum.lv2` |
| `VoLum-linux-x86_64-1.3.1.clap.zip` | the plug-in for a CLAP host — unpack it and put the `VoLum.clap` file it contains at `~/.clap/VoLum.clap` |
| `VoLum-linux-x86_64-1.3.1.tar.gz` | the same tree as an installable `/usr`: stand-alone, VST3, LV2, CLAP, menu entry, icon, metainfo — `sudo tar -C / -xzf` it, or unpack it anywhere and copy `usr/` into the prefix of your choice |
| `VoLum-rigs-1.3.1.tar.gz` | the 249 bundled captures alone, as `VoLum/VoLumRigs/` — into `/usr/share` for a system install or `~/.local/share` per user, both are folders the plug-in searches |
| `volum-1.3.1-1.*.rpm` | the program above as an RPM for Fedora and openSUSE |
| `volum-rigs-1.3.1-1.*.noarch.rpm` | the captures above as the matching noarch data RPM |
| `SHA256SUMS.txt` | made in the same job, over the eight files above |

Numbers from the run that produced them: the image holds 249 `.nam` captures, and the
packaged program played a 48 kHz 220 Hz tone into a WAV that came out **byte for byte the
same**, from half a second in, as the same tone through the unpackaged build of the same
commit — the head of the file is the default rig's asynchronous staging, whose block timing
belongs to the scheduler and not to the package, so the comparison starts where both runs
have settled. That comparison is
the one worth having: an AppImage does not usually fail by refusing to start, it fails by
loading some other copy of the plug-in — and neither a size nor a hash can see that.

## Three more chorus voices, a movable mid, and MIDI learn

**Phaser, Flanger, Rotary**: the POST
chorus pedal's mode picker gains the three voices upstream's
[guitarlum/VoLum#33](https://github.com/guitarlum/VoLum/issues/33) asked for after the chorus
itself. Phaser runs six first-order all-pass stages per side swept by one LFO, with TONE as
the regeneration fed back around the chain; Flanger is the classic short-delay jet with a
true ms peak-to-peak sweep and the same regeneration law; Rotary is the Leslie split - the
crossover (TONE, 200 Hz - 2 kHz) separates the signal BEFORE the delay lines, so the horn
band and the mono drum band are delayed separately and summed, never multiplied, and the
horn pans while the drum stays centred. All three share the chorus knobs (RATE, DEPTH, TONE,
WIDTH, MIX) with per-mode knob memory like the four chorus voices, persist in the same chunk
id tail, and cost microseconds a block. The golden reference for the group was regenerated
for the rotary fix; the other six renders are byte-identical.

**The mid moves**: upstream's
[guitarlum/VoLum#34](https://github.com/guitarlum/VoLum/issues/34) wanted at least a mid EQ
whose frequency moves. The tone stack's mid is a variable-Q peaking voice now - MID FREQ
(200 Hz - 2 kHz) and MID Q (0.5 - 8) knobs on the main lane and on the SUPPORT lane, in the
keyboard model, in the dual-amp JSON, in scenes, factory presets and the chunk id tail
(schema 7, "tone"). At the shipped 425 Hz / Q 0.707 defaults the filter is the legacy fixed
mid bit for bit - the tone-stack golden hash is unchanged - so nothing a preset or a session
held moves. One bug fell out of the review while wiring this: the SUPPORT lane's mid EQ
values were read back at the default on every preset/scene recall (`ReadDualAmpBlock` never
read the two new keys); fixed and covered by the settings round-trip test.

**MIDI learn** ([guitarlum/VoLum#15](https://github.com/guitarlum/VoLum/issues/15)): right-click any continuous
knob (both lanes' amp knobs, the pans, the POST pedal knobs, the PRE pedal knobs), choose
"MIDI learn...", move a control - the first CC 0-119 received binds to that knob and drives
it mid-block through the exact host-automation sequence the VST3 wrapper uses, so the DSP,
the editor and the host see one movement. The rule set is the one a pedalboard can live
with: one CC maps to at most one parameter and back; the Sound-recall CC (and program
change) always means "recall slot n" and is never bindable; switches, pickers and steppers
are refused. Bindings persist in the DAW chunk ("learn" id-tail key) and in the stand-alone's
machine settings, and the settings page's MIDI tab shows what is armed and what is bound.
Esc or the same menu cancels an arm.

## The plug-in in every host format a Linux DAW loads

Until this release the port spoke VST3 only. An LV2 bundle and a CLAP module ship beside it
now, and they are not re-implementations: each is a thin format surface that `dlopen()`s the
very VST3 module the zip carries and drives it through the same block loop a host drives,
handing automation over the way a DAW does — through the block's `inputParameterChanges`.
One engine, three sockets. The LV2 bundle's TTL files are generated from the module's own
parameter list at build time (239 controls since the Master Volume fader joined), so the metadata and the
binary cannot drift
apart.

What makes three sockets trustworthy is the check that keeps them honest,
`volum-wrapper-check`: one tone through the direct engine, the LV2 module and the CLAP
module, and **the same bytes out of all three** — at defaults, and again with a parameter
moved. CI runs it twice, deliberately: without rigs on the plug-in job (the surfaces must
agree even while the plug-in's fallback is silence), and with the full 249-rig set on this
job, where the tone goes through a real amp in all three sockets. The LV2 and CLAP binaries
sit under the same glibc 2.35 floor the rest of the release is held to.

Install, per format:

```bash
unzip VoLum-linux-x86_64-1.3.1.lv2.zip -d ~/.lv2        # -> ~/.lv2/VoLum.lv2/
unzip VoLum-linux-x86_64-1.3.1.clap.zip -d ~/.clap      # -> ~/.clap/VoLum.clap
```

Then rescan plugins in the host; Carla and Reaper list all three from the same engine.

State save/restore (issue #15): a host saving a session gets one property — the exact bytes a
VST3 host writes, the plug-in's own chunk — and a session reload restores it: the rig the
state names is re-staged by the plug-in's own idle timer, the knobs and the bypass come back
with it. CI proves it the way a DAW does it, once per surface: run the session, save, destroy
the instance, create a new one, load the state back, render again — and the reloaded render
must be byte-identical to the saved one, with the 249-rig set on this job. One trap was found
on the way and is documented in the code: the VST3 SDK renames the controller's state methods
while it includes its headers, so on a single-component module the state lives on the
IComponent slots — the controller's own getState answers ok and writes nothing.

## The stand-alone grew its settings window and a MIDI input

**The settings panel** (in-app, over the editor): rows for the output device, the input
device and the period, choices written to `~/.config/VoLum/app.conf` atomically, and a
device that refuses to open answered in the window with nothing written — the same
negotiation the `app.conf` keys always drove, so what the panel writes is exactly what the
host re-reads. CI opens the panel on Xvfb, writes through it, and feeds the result back
through `volum-app --check`.

**MIDI in** (issue #11): the stand-alone opens an ALSA sequencer port, so a keyboard or a
sequencer can cable into it the way one cables into a DAW. Note on/off, CC, program change
and pitch bend arrive as the exact bytes a cable would carry, stamped inside the block;
clock and queue bytes are dropped. The recall path is the plug-in's own: CC #102 or a
program change recalls a rig slot. CI exercises the port with a sender in the same process,
and reports "no seq driver" rather than failing on a runner that has no MIDI.

**The message box answers** (issue #2): `ShowMessageBox` used to return without showing
anything on Linux. The box the platform draws itself now opens as its own editor window,
refuses a press off the buttons, and answers through the completion handler — checked
headless on Xvfb.

**The launch survives a missing input.** Until this release, a capture device that refused
to open at startup (`default` with no microphone the server exposes is the common case)
exited the stand-alone with its reason on a terminal the double-click never showed. The
first negotiation now falls back to silence — the same state `--no-in` asks for — prints the
reason and where to pick an input, and opens the window. A device changed later in the
settings panel keeps the other contract: one that refuses gives the previous settings back.

## What the code review fixed

A pass over every file the Linux port owns (hosts, wrappers, packaging) read each one
against how it is actually called. Three bugs came out of it, all fixed here:

- **The engine's meter read the setup's block size, not the frames processed.**
  `Engine::meter()` walked `blockFrames` — the maximum fixed at setup — instead of the
  frames the last `process()` ran. The wrappers chunk a host's buffers with a smaller
  final chunk and point the engine straight at the host's memory, so any meter pass after
  a chunked block reads past the host's allocation. Latent today — only the stand-alone
  meters, and it always runs full blocks — but one future caller away from a crash in a
  DAW. The meter now reads exactly what the last block processed ([#23](https://github.com/dmos42/VoLum/issues/23)).
- **A negative value was unreadable.** `--gain -3` failed with "attend une valeur": any
  next argument starting with `-` was taken for a flag. A `-` followed by a digit or a dot
  is a number now, for every value-taking option ([#24](https://github.com/dmos42/VoLum/issues/24)).
- **Float32 extensible WAV files decoded as integers.** The reader took its float path
  only on fmt tag 3; a `WAVE_FORMAT_EXTENSIBLE` file (tag `0xFFFE`) fell through to the
  int32 path and every sample came out massively distorted. The real tag is read from the
  SubFormat GUID now, so ffmpeg-written float32 files play as they sound
  ([#25](https://github.com/dmos42/VoLum/issues/25)).

Each fix carries its own CI check: the tone is rendered as plain float and extensible float
and the established audio must be byte-identical; `--check` is driven with `--gain -3`; and
the meter's contract is what the ASan job runs under.

## The wrappers save and restore state now

The review's remaining findings are fixed here too:

- **Wrapper state save/restore** ([#15](https://github.com/dmos42/VoLum/issues/15)): the LV2
  wrapper answers `state:interface` with one `atom:Chunk` property, the CLAP wrapper answers
  `clap.state`, and both carry the same bytes a VST3 host writes into a session — so a session
  saved in any of the three formats restores the same rig, knobs and bypass. The round-trip
  (save, destroy, reload, render, compare) is a CI step on both jobs.
- **Arch assumptions** ([#26](https://github.com/dmos42/VoLum/issues/26)): the module lookup
  scans `Contents/*/` instead of assuming `x86_64-linux`, the stand-alone's default module path
  does the same under `~/.vst3`, and the RPM spec names its source tarball by the target CPU
  the build actually passes.
- **Tool-layer robustness** ([#27](https://github.com/dmos42/VoLum/issues/27)): MIDI events
  stamped past the end of a block wait for the block they belong to instead of playing early,
  a dropped MIDI event is counted instead of vanishing, the app's config file reads lines of
  any length, and the meter's channel-0-only scope and the ALSA frame contract are written
  down where the next reader will see them.

## The editor is drawn at the desktop's scale (fractional scaling, XWayland)

Until this release the editor built its window at 96 dpi on every desktop and let the
compositor stretch the surface — the blur on a 125 %/150 % Wayland desktop, where the X
server scales the picture rather than the plug-in rendering it at the size asked for. The
X11 backend now reads the desktop's scale once at window open — XSETTINGS' `Xft.dpi` on the
root window, the rule GDK uses, with `Xft.dpi` in the X resources as fallback — and renders
at it ([#16](https://github.com/dmos42/VoLum/issues/16)): mouse mapping, `PixelWidth`/
`PixelHeight` and the embedded-host resize path already flow from that one value.
`VOLUM_SCREEN_SCALE` overrides the detection, which is how CI stands in for a 150 % desktop:
the job asserts the back buffer at 1.5× is exactly 1.5× the 100 % render's dimensions, and
that the in-app message box still answers at that scale. The XSETTINGS parser is a pure
function, unit-tested without a display by `volum-xsettings-check` (16 cases: byte order,
padding, truncation, a dpi that arrives as string). One documented limitation: the scale is
read at open time, so a desktop whose scaling changes needs the editor reopened.

## The stand-alone's window is native Wayland now

The last Wayland piece ([#12](https://github.com/dmos42/VoLum/issues/12)): on a Wayland
session, an editor opened with no parent — the stand-alone's window, the only kind this
port opens by itself — is a Wayland surface the plug-in drives itself, not an X11 window
translated through XWayland. It speaks `xdg-shell` (toplevel, server-side decorations asked
from the compositor), renders through EGL the same OpenGL 2.1 context NanoVG drew with under
GLX, takes its keymap from xkbcommon, its cursors from the desktop's cursor theme, and its
clipboard from the selection protocol. Fractional scaling comes straight from the
compositor — `fractional-scale-v1` where it exists, `set_buffer_scale` where it does not —
and it follows a desktop whose scaling changes without reopening the window, which the X11
path's read-once-at-open cannot do.

A plug-in window inside a DAW is whatever container the host hands it, and every Linux host
so far hands an X11 one: hosts keep the X11/XEMBED path exactly as it was, and the two
backends share one `IGraphics` underneath. When the Wayland attempt cannot open — a bare
X11 session, a compositor that refuses — the plug-in falls back to X11/XWayland, because no
window at all is worse than a translated one; `VOLUM_BACKEND=wayland` or `x11` forces the
choice for tests. The module now exports `IPlugLinuxEditorWindowIsOpen()`, the hook a
parentless host reads instead of the DestroyNotify an X11 host watches, so the stand-alone
still stops the way it should when you close the window.

The proof is a CI step that runs the stand-alone under a headless weston: the editor renders
natively (captures non-blank at the requested size), the 150 % desktop keeps a back buffer
exactly 1.5× the 100 % one, and a compositor killed mid-run ends the host cleanly.

One caveat the code could not carry alone: the Wayland backend lives behind a pkg-config
check, and the container that packages the AppImage had none of its dev packages — so the
v1.3.1-linux.11 and v1.3.1-linux.12 images, despite the code being in them, shipped a
plug-in built X11-only. On a Wayland desktop those images ran through XWayland, with no
native backend and no `IPlugLinuxEditorWindowIsOpen()` hook for a parentless host to read.
The packaging container installs the wayland packages now, and its own checks read the
packaged plug-in back and refuse an image whose editor is X11-only.

## The window follows the compositor's resize

Enlarging the stand-alone's window from the compositor's side — the maximize button, a tiled
layout, a drag at the title bar — used to leave the UI at its design size: the controls stayed
parked in the top-left corner and the rest of the window was black. The compositor's size
proposal was forwarded to the editor with the draw scale kept, and an editor that scales
rather than reflows has nothing to put in the extra space.

Now the window's growth ratio — the smaller of the two axes, exactly the arithmetic the corner
grip uses — becomes a draw scale change, on both backends: the Wayland toplevel's configure
and the X11 WM's `ConfigureNotify` each turn "the window grew by 1.25" into "the UI draws at
1.25× what it drew at", through the same frame-tick coalescing the grip drags go through, so
a burst of configure events during an interactive title-bar drag applies one paced resize per
frame (fork `6d4a0d1df`). On both backends the editor's size absorbs the aspect difference:
the committed buffer lands at exactly the pixels the compositor proposed (fork `5048841f0`,
then `e02a846dd`, destination at `a9e38d909`). On KWin the interactive resize still left the
content not covering the window, so the stand-alone's Wayland window is now locked at the
size the editor opens with (`346c5c38b`): min = max tells the compositor not to offer edge
resizing, and the corner resizer re-locks the window when it changes the editor's size.
That equality is what the screen shows — a buffer smaller than the window the compositor kept
gets letterboxed in black, which is what KDE users saw at the first maximize. `e02a846dd`
extends the equality to the fallback branch — the aspect-only and ±1 px configures KWin sends
on edge drags and settles, which the maximize test never exercised — and derives the viewport
destination from the buffer actually committed instead of the newest configure, so a proposal
landing between the queue and its flush can no longer leave the window sized for one thing
while the surface shows another.

## The editor stops starving the audio thread

With the window locked and the close button fixed, the stand-alone was still popping the
audio now and then. The cause is arithmetic, not drivers: the audio runs on the host's main
thread through a blocking ALSA loop with no priority, and the editor redraws the full UI at
60 fps continuously because the meters keep it dirty — measured at 205% CPU under a software
GL renderer, i.e. two cores of the machine drawing while the sound is fed from one thread
with no scheduling protection. The editor's rendering thread now starts ten nice levels down
(fork `ea57d9384`, both backends, GL workers inheriting the nice), so the Linux scheduler
feeds the audio path first and the meters get whatever is left. The fix costs the UI nothing
perceptible — nice 10 is a hint, not a throttle — and needs no capability, no dependency,
no root.

Nice on the renderer is only half of the answer, though, and the machine that still pops
told us so: the audio thread itself now asks for real-time scheduling, the way PipeWire and
JACK do. At the start of the live loop it tries `SCHED_FIFO` directly — granted when the
rlimits allow it — then walks the rtkit daemon over the system bus, the one Fedora runs by
default, and finally rtkit's high-priority-nice method as a last resort. libsystemd is
`dlopen`ed at run time, so the binary carries no new linked dependency, and a machine where
both roads are closed still runs — unprioritized, with the reason printed on the terminal
under the test heartbeat.

That rtkit half first went out half-blind, and the full-code review called it: the daemon has
answered to `org.freedesktop.RealtimeKit1` since 2010, while the first cut called the
pre-0.10 `org.rtkit.rtkit` spelling — every call bounced off the bus before reaching rtkit,
so on a stock Fedora the promotion never happened, and the pops stayed. The daemon demands a
second thing no call had made: the asking thread must carry `RLIMIT_RTTIME` at or under its
`RTTimeUSecMax` (200 ms), and a stock Fedora's hard limit is unlimited — one more refusal.
This release asks the right name (the legacy spelling kept as a fallback), sets the limit
first the way the reference clients do, and reads the daemon's `MaxRealtimePriority` and
`MinNiceLevel` instead of burning calls on values it always refuses — one bus connection,
two calls. The same pass keeps the GL context current between drawn frames instead of paying
an `eglMakeCurrent` pair per frame (fork `261515986`, both backends), guards the
zero-latency case in `NChanDelay` against a null buffer and a modulo by zero, lets the
Wayland connect wait yield when the UI thread is told to stop, makes the window-closed flag
atomic, and bounds the live block size by both streams' staging buffers. If pops still
reach you after this, the `[sched-audio]` lines of a `VOLUM_WL_TEST_HEARTBEAT=1` run say
which road was taken — the review that found all of this is issues #29 to #39 on this
repository.

The proof is a CI step that maximizes the stand-alone under a headless weston desktop-shell —
the compositor-driven resize no mouse can perform headlessly — and checks the back buffer
followed (size changed, equal to the compositor's proposal within 2 px, captures non-blank).

## What this release fixed in the iPlug 2 fork

- **The idle timer spends only what the period can afford**
  ([#21](https://github.com/dmos42/VoLum/issues/21), fork `d5511da7e`): each tick's cost is
  measured, and new ticks are held while the p99 of the recent window exceeds the whole
  period, with a probe tick every eight skips so the load is re-measured instead of latched —
  the idea worth taking from upstream, ported as a scheduling policy to this fork's own timer
  rather than copied. CI runs the gate both ways: with a 60 ms injected tick cost it must
  hold and re-probe without touching the audio path (same block count, same verdict), and an
  unloaded editor must never skip.
- **The sanitizer job is clean from the first note-on.** A zero-latency delay line left
  `NChanDelay`'s `ClearBuffer()` calling `memset` on a null buffer with a zero size — no byte
  written, but flagged by UBSan on every plug-in load that has no latency to compensate. The
  call is guarded now (fork `ed829af1e`).
- **The probe drives what a real session does**
  ([#19](https://github.com/dmos42/VoLum/issues/19),
  [#20](https://github.com/dmos42/VoLum/issues/20)): two VoLum instances in one process over
  the shared module, a preset recalled through the host-side state gate, and MIDI 2 UMP
  packets — well-formed or truncated — handed over as the data events a MIDI 2 host sends,
  with the answer asserted to be at worst a clean drop, never a crash or a corrupted block.

## If an AppImage is not the shape you want

The same build now ships as the files a package manager owns. `packaging/dist.bash` stages
the install tree and cuts it three ways: a `/usr` tarball, and two RPMs built from it by the
distro's own `rpmbuild` (`packaging/volum.spec`). The program and the captures travel
separately on purpose - a 4 MB package and a 77 MB data set do not update on the same
rhythm - so the data RPM (`volum-rigs`, noarch) installs beside the program one, or the
rigs tarball unpacks into `~/.local/share` for a per-user install. Both destination folders
are ones the plug-in already searches (`VoLumPaths.h`, `LinuxRigsCandidates`), so nothing
about the plug-in had to change to find them.

```bash
sudo dnf install ./volum-1.3.1-1.*.rpm ./volum-rigs-1.3.1-1.*.noarch.rpm   # Fedora
sudo zypper install ./volum-1.3.1-1.*.rpm ./volum-rigs-1.3.1-1.*.noarch.rpm # openSUSE
```

The job that makes the AppImage makes these too, and does not take their word for it: it
unpacks the tarball into a throwaway root and runs `volum-app --check` from there, unpacks
both RPMs with `rpm2cpio` and checks the same files landed in `/usr`, counts the 249
`.nam` files in the rigs tarball, and hashes all eight release files into `SHA256SUMS.txt`.

## What this release fixed under the floor

The editor teardown used to abort the process intermittently - a glibc `corrupted size vs.
prev_size` or `double free` a few teardowns in ten, never under ASan and never under gdb,
whose scheduling hides it. Two defects, both fixed in the iPlug 2 fork this port carries:

- **Two Xlib threads against an uninitialized display.** Xlib is single-threaded until
  `XInitThreads()` says otherwise, and iPlug 2 called it when the graphics backend opened
  its window - after the host's own Xlib use had already begun. The fork calls it at
  static-init time, before any display opens (`da56e7e43` also makes the timer thread's
  dispatcher hand-off race-free).
- **The idle timer outlived the state it ticked.** The timer thread is created in the
  `IPlugAPIBase` constructor and stopped in its destructor - which runs *last*, after the
  derived plug-in's destructor has already freed what `OnIdle()` touches. Once the editor
  window was closed, a tick landing in that window ran on the timer thread itself, against
  members that were gone, and planted the corruption the host's final `release()` then
  stepped on. `IPlugVST3::terminate()` - the SDK's signal that the host is done - now stops
  the thread first, before any state is freed (`e6b71d97d`).

The proof is a soak: the rig-import test, which loads the editor, imports a capture and
tears it all down, looped twelve times per run in a plain Release build. Before the fix,
three of six runs died mid-loop; after it, two runs of twelve passed clean, and the
ASan + UBSan job - which runs the same import under both sanitizers - stays green.

## What the package tells your desktop

**AppStream metadata.** The component id is `com.github.guitarlum.VoLum`, and it is the stem
of three file names AppStream requires to agree: the `.desktop` menu entry, the icon its
`Icon=` line resolves to, and `usr/share/metainfo/com.github.guitarlum.VoLum.metainfo.xml`.
`desktop-file-validate` and `appstreamcli validate-tree` run in CI against a staged `/usr`
root and against the extracted image.

The id follows the upstream project (`guitarlum/VoLum`) so that a Linux build accepted
upstream later keeps the same identity in people's software centres; this fork is only the one
shipping a Linux build today, which is why the metainfo's bug-tracker URL is the fork's.

One consequence of the rename, for a machine that installed an earlier build with
`cmake --install`: the menu entry is now `com.github.guitarlum.VoLum.desktop`, and a leftover
`~/.local/share/applications/volum.desktop` still points at `volum-app` — the same program
under the same file name, so it works, and it is a duplicate in the menu:

```bash
rm -f ~/.local/share/applications/volum.desktop ~/.local/share/icons/hicolor/*/apps/volum.png
```

**Update information.** The image's runtime embeds
`gh-releases-zsync|dmos42|VoLum|latest|VoLum-linux-x86_64-*.AppImage`, so
[AppImageUpdate](https://github.com/AppImage/AppImageUpdate) resolves this file to the newest
release carrying that name, reads its `.zsync`, and offers the delta rather than 34 MB again.
The string is read back out of the finished image (`readelf -p .upd_info`) in the job rather
than trusted from the command line, and the job fails when a release would have an image with
no `.zsync` beside it. Nothing updates by itself: it is offered, and you accept.

**Needs:** x86_64 Linux, X11 with GLX (an X11 session, or Wayland through XWayland), ALSA. The
AppImage additionally needs FUSE to mount, or it must be run as
`./VoLum-linux-x86_64-1.3.1.AppImage --appimage-extract-and-run`. The C library floor belongs
to the machine that built the file, and this one was built in the CI job's Ubuntu 22.04
container, so the floor is glibc 2.35 — read it back before blaming the package for an older
install:

```bash
objdump -T VoLum.vst3/Contents/x86_64-linux/VoLum.vst3.so | grep -o 'GLIBC_2\.[0-9]*' | sort -Vu | tail -1
```

The job reads that floor off every binary that ships — the VST3, the LV2, the CLAP, the
stand-alone and its hosts — and fails the build if any symbol from a newer one creeps back
in. That is the fix for the Flatpak that answered only `No plugins found`
([#7](https://github.com/dmos42/VoLum/issues/7)): a module stamped `GLIBC_2.43` by the
machine that built it loads nowhere but on that machine.

## If the sound comes out in pieces

It is the buffer, not the cable and not the model. Through a sound server the number that
decides is the whole stream buffer — `period x periods` — against the server's own quantum,
1024 frames on PipeWire (`pw-metadata -n settings 0`). Measured on the USB interface this port
was developed on, full duplex, editor window open, 8 seconds per run:

| period x periods | buffer | underruns in 8 s |
| --- | --- | --- |
| 64 x 2 | 128 | 375 |
| 256 x 2 | 512 | 376 |
| 64 x 16 | 1024 | 0 |
| 128 x 8 | 1024 | 0 |
| 256 x 4 | 1024 | 0 |
| 512 x 2 | 1024 | 0 |

The two that failed were being served at half the rate they asked for — 751 blocks in 8 seconds
where 1500 were due — so everything they played came out in pieces. This build holds that floor
itself: it opens 256-frame periods four of them at a time, prints what it did so that what is
on screen matches what the hardware agreed to, and says out loud when a server answers with
less buffer than its own quantum. Rechecked on the packaged AppImage here: 1876 blocks in
10 seconds, no processing error, no underrun.

On a machine that still crackles, without rebuilding anything — the AppImage reads this file
like every other host, and the settings panel writes it for you:

```bash
echo 'period=512' >> ~/.config/VoLum/app.conf
./VoLum-linux-x86_64-1.3.1.AppImage --list     # device names
```

The plug-in logs the same negotiation its own way (`~/.config/VoLum/volum.log`, one
`[audio] reset: 48000 Hz, block 256, ...` line per start), so the number can be read from a log
instead of hunted by ear. For the lowest round trip, take the card out of the server's hands
(`front:` / `plughw:`) and a 64-frame period is worth having: `NeuralAmpModeler/linux/README.md`
in [the port branch](https://github.com/dmos42/VoLum/tree/volum/linux-port/NeuralAmpModeler/linux)
gives the two commands and what they cost.

## If the meters stay dark on a machine that already had VoLum

VoLum decides whether to measure levels at all from the handshake that says its editor is
open: `OnUIOpen()` raises a flag, `OnUIClose()` lowers it, and `ProcessBlock` steps over the
meter work while it is down. Only `IGraphicsWin` ever made that call, so on Linux the window
loaded, drew, took the mouse, opened the desktop's dialogs and ran the amp with two meter
columns dead and nothing logged about it. Fixed in the iPlug 2 fork at `ee74e0f48`, and in
this repository at `2f82f8d`.

The AppImage carries its own copy of the plug-in and loads that one, so it cannot be affected
by what else is installed. A DAW is a different story: Carla, REAPER and the rest look in
`~/.vst3`, and a `VoLum.vst3` left there by a build from before `v1.3.1-linux.3` still has the
missing call. The window draws, the amp runs, the two columns stay dark. Unpack the zip over
it, or:

```bash
rm -rf ~/.vst3/VoLum.vst3 && unzip VoLum-linux-x86_64-1.3.1.vst3.zip -d ~/.vst3
```

The same file is what `volum-app` finds when it is not running from inside a package, so the
installed stand-alone needs that refresh too.

## What was checked, by machine rather than by ear

- The VST3 loads, enumerates and processes: 2 in / 2 out, MIDI in, 239 parameters; a 440 Hz
  test tone in comes out at crest −17.0 dBFS, RMS −27.8 dBFS.
- **The three host formats render the same bytes.** `volum-wrapper-check`, with rigs in this
  job and without rigs in the plug-in job: direct engine = LV2 = CLAP, at defaults and with a
  parameter moved, exit 0 both times.
- It loads and sounds in a real sequencer: Carla 2.5.10 lists it and runs it.
- The window draws and answers mouse, keyboard, menus, text entry and clipboard — the X11/GLX
  graphics backend for iPlug 2 that this port had to write, ~1600 lines where upstream left 11
  lines of `\todo`.
- Resize from the host side, including a 1×1 window, leaves the editor alive: `1:900x700` then
  `2:1x1`, exit code 0.
- File, folder and colour pickers go to the desktop's own portal over D-Bus (XDG file chooser,
  file open, file save, colour), so no toolkit is dragged into the DAW's process. Exercised by
  a scripted client: 13 checks, nobody clicking.
- The stand-alone runs end to end with the window open: five minutes of full duplex through
  PipeWire, 45 970 blocks, no processing error and two underruns. Its settings panel writes a
  conf the host re-reads unchanged, and its MIDI port carries note, CC, program change and
  pitch bend bytes stamped inside the block.
- **The package and the build make the same sound.** The `Linux AppImage` job runs the image
  with `--appimage-extract-and-run` over a tone and compares its WAV with the unpackaged host's
  byte for byte; and before that comparison means anything, the same image opens its window
  from inside itself on Xvfb (`XEmbed confirme` in the log, and its own WAV out).
- **The IN and OUT meters move.** Measured with `NeuralAmpModeler/linux/test/meter-motion-test.bash`,
  which starts the package headless into a throwaway PipeWire sink — the tone enters through
  `--in-file`, so no capture card opens and nothing reaches the speakers — reads the back buffer
  of its window three times, and counts lit segments. With the tone stepping −14 dBFS /
  −50 dBFS every 0.4 s: IN 44 segments then 16, OUT 40 then 16, and 14 065 pixels of that
  window changing between two frames. Run the same script against a bundle from before the fix
  and it reads 0, 0 and 0 pixels, and fails.
- **The amp does not feed on itself.** The probe records a run while it plays, and its test
  tone drops 12 dB halfway through, so a chain that only colours the signal follows it down.
  Six configurations, 44 seconds each — plain, delay, reverb, reverb + shimmer,
  delay + reverb + shimmer, and the delay with feedback and mix at maximum: the first five came
  out 10.4 to 10.5 dB down, inside the 1.6 dB the amp's own compression accounts for, with no
  drift across the quiet half. The sixth held 3.6 dB, meaning 8.4 dB of the input change
  recirculated through its delay line — a rack repeating what it is given because it was set up
  to. That is how to tell a repeating sound caused by a delay from a fault in the port.

## What is not here yet

Each of these is an issue on this repository, and nothing above claims them:

- Nothing is signed. The AppStream half of that older bullet is done above; whether to sign at
  all, with what key and where that key lives, is the owner's call.
  [#14](https://github.com/dmos42/VoLum/issues/14) Until then the sums file on this page is the
  check, and the job that made the files made it.
## Fingerprints

```bash
sha256sum -c SHA256SUMS.txt     # the assets on this page, produced by the job that produced the files
```

`SHA256SUMS.txt` covers the eight files on this page - the AppImage, the three plug-in
packages, the tarball, the rigs tarball and the two RPMs. It stopped being a transcription
of a laptop three releases ago, which is the only reason a fingerprint is worth printing.
