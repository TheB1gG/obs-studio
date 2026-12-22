# AGENTS.md

Operating rules for AI agents (and humans) working in this repository.

## Repository context

- This is a fork of [obsproject/obs-studio](https://github.com/obsproject/obs-studio).
- Active development branch: `31.1.2-features`; version tags follow `31.1.2-betaN`.
- Builds use CMake; the build directory and its rundir are named in the local file.

## 0. Scope: repo facts vs machine facts (read first)

This file is the rule set for **any** developer on **any** OS. A rule that names a path, script, build
directory, distro name, port, drive letter, credential source, or a measured machine number belongs in
`AGENTS.local.md` at the repository root: it is not in the repo (`.gitignore` line 2, `/*`) and a fresh clone
rebuilds it from `docs/agents/agents.local.example.md`. The test for every fact you are about to write:
**is it true for someone cloning this repo on another OS?** If not, it is local. Facts the GitHub runners
enforce **are** repo facts and stay here.

`AGENTS.md` states the goal; the local file states the command. Where a rule below names a tool generically
("the snapshot tool", "the suite wrapper", "the parity box"), the local file names the one on this box - and
if the local file is absent, the rule still binds: do the goal by hand.

Write the invariant, not the episode. A note earns its place only if you can name the **invariant** the
episode violated, that invariant is structural in the code (cite the signature, the data path, the CMake file,
the workflow), and it **rejects changes you have not seen yet**. A note that describes one change is a note:
it goes to the commit message (§1) and the plan tree. See §9 for the invariants already named.

## 1. Commit message format (mandatory)

Every commit must let a future reader (human or AI) understand what was broken,
why, and how it was fixed. Use this structure:

```
<area>: <imperative summary of the change>

PROBLEM
-------
What was broken or missing, with the observable symptoms (error messages,
wrong output, failing behavior). List each distinct symptom.

ROOT CAUSE
----------
Why it happened. Include concrete evidence where available (log lines,
decoded values, error codes, spec references) so the diagnosis can be
verified without reproducing the bug.

FIX
---
Describe every change grouped by file or subsystem ((a), (b), (c), ...) and
explain why each part is needed. Only describe changes that are in this commit.

KNOWN WORKAROUND (optional section)
-----------------------------------
Flag any platform-specific, temporary, or driver-level workarounds so they can
be revisited later. State the environment where the problem was observed.

VERIFICATION
------------
How the fix was verified: which test cases were run, what was compared against
a reference, and how metadata (headers/ffprobe) was checked.
```

Rules:

- Title: `<area>:` prefix (e.g. `qsv/hevc:`, `libobs:`, `nvenc:`), imperative
  mood, keep it under ~100 characters.
- Keep the sections in this order; omit a section only if it genuinely does not
  apply (e.g. no workaround exists).
- Never omit VERIFICATION - an unverified fix is not done.

### What the PROBLEM section is for - and what it must not record

Judge every change that came out of a red leg or a rework with these four questions, in order:

1. **Is the code, as it now stands, explicable without this history?** -> *level 0*: fold the change into the
   commit that contained the mistake and keep nothing. A signed/unsigned comparison gcc rejects and MSVC does
   not, a missing include, a comment worded wrong, a source file without a final newline.
2. **Does the fact change how the next change must be written?** -> *level 1*: it belongs in AGENTS.md
   (section 3a), not in the commit. The `-Wnewline-eof` + `CMAKE_COMPILE_WARNING_AS_ERROR` mechanism is this
   level: MSVC is silent, both macOS legs fail.
3. **Does the fact explain why the code looks wrong but is not?** -> *level 2*: fold it into the owning commit
   but keep the ROOT CAUSE, because the receiving commit's message grows to cover what it absorbs. The density
   control ids are this level: `QButtonGroup` auto-ids start at -2, so Classic is `-2` and a stored `-1`
   resolves to no button at all - an unexplained `-2` invites someone to "fix" it back.
4. **Is it OBS's own behaviour - pre-existing, or reachable at runtime by a user or a harness?** -> *level 3*:
   it is content, not a fixup. Its own commit (the P010 query answering the opposite of its name, the
   unbound-canvas null dereference because encoder create runs before the mix exists), or a full
   PROBLEM/ROOT CAUSE inside the feature commit that needed it.
5. **Is it true only on one machine?** -> *level 4*: not a repo fact at all. The path, script, port, distro
   name or measurement belongs in `AGENTS.local.md` (section 0), never in a commit message and never here.

Tie-breaker: if nobody writes it down, does someone later "clean up" the code and break it?

One home per fact: the commit says why the code is the way it is, AGENTS.md says what to do differently next
time, the plan tree in the local scratch keeps the narrative, `AGENTS.local.md` keeps the commands of one
machine. Never the same sentence twice.

## 2. Working tree hygiene (mandatory)

- **Before trying a different fix or workaround, remove the code of the test
  that did not work.** The working tree must never accumulate experimental
  leftovers from unsuccessful attempts.
- At commit time, `git diff` against the previous commit must contain only what
  the final solution needs: no debug logging added during diagnosis (unless it
  has permanent value), no commented-out code, no unrelated formatting changes.
- Revert cosmetic-only edits to files that are not part of the fix.
- **Write source with the file-edit tool, and read the diff of a touched file before
  building it.** A shell write channel (`Get-Content`/`Set-Content`, `>` redirection)
  rewrites the payload on the way in: a C block spliced into `libobs/obs-encoder.c` that
  way arrived with every `"` as the two characters `34` - `obs_encoder_valid(encoder,
  34obs_encoder_keyframe_requested34)` - and a `%s` that had gained a space, so the file
  did not compile. `git diff --stat` reported "36 insertions", which says nothing; the
  diff of the file shows it at a glance.
  diff of the file shows it at a glance.
  The edit tool's own insert line is the same shape of failure: an `insert_line` computed before an earlier edit
  to the same file lands **inside a function** (or inside a multi-line statement), and clang-format indents a
  nested function definition without objection - the compile is the only thing that sees it. Take the line from
  the file as it now stands (print `(Get-Content <file>).Count` in the step before the insert), and read the
  diff. Twice on 2026-11-21: `C2601 "local function definitions are illegal"` in a source file, and a split
  `$claim = @(...)` in a case script that then failed to parse. A rotation asserted on every boundary repairs both; the scripts that proved it are named in the
  local file.

- **Snapshot the working tree before a code change, and never with `git stash push -u`.** A tree that carries
  **untracked** work (the harness, the plan files) has files with no history to come back from, and
  `git stash push -u` deletes them from the tree *before* it discovers that it cannot proceed: when the index
  carries unmerged entries (`git ls-files -u` non-empty - the leftover of an old conflict, which this
  repository has) it dies with "Cannot save the current index state", the untracked tree is already gone, and
  the tracked files are left in their **conflicted** form - markers in them, which then fails the build.
  `git stash create` has no `-u` at all, so a git-only snapshot can never cover the untracked tree.
  The snapshot therefore has to satisfy four requirements: it covers untracked files, it does not touch the
  working tree (so a failed snapshot cannot eat files), it refuses to run while the index is unmerged, and it
  waits out the index lock a parallel git client (an IDE git extension) may be holding. The tool on this box
  and its ref/backup layout are named in the local file; a file lost before any snapshot exists is reachable
  in an IDE checkpoint commit (`git fsck --unreachable`, then `git checkout <sha> -- <path>`), and those trees
  cover tracked files only. Untracked harness files belong in the batch's commit (section 7) - that is what
  stops them from being the unprotected part of the tree.

## 2a. Operation modes: which rules are live right now

The cadence of §3 and §7 is the user's choice, not a default the agent infers, and the conversation is not the
storage for it: the mode **lives in a file in the plan tree** (its path, its format, and the command of every
step below are in the local file) - an agent that is told how to work and then forgets it is the failure this
section exists to prevent. Read the mode file at the start of every session, name the active mode in the first
answer, change it **only on the user's word**, and when a request contradicts the mode on disk, ask before
acting. The file also carries the **batch base** (the commit the wips start from, which §7 needs), the
**debt list**, and the **review instance's pid and profile** - the state of the loop, not of the code.

|  | **R** - rapid iteration | **N** - normal |
|---|---|---|
| the loop | change → build → launch for the user to judge | R's loop **plus** §3 step 2 per finished slice |
| gate suite | no | yes, over the binary that carries the change |
| Linux parity (§3a) | no | yes, before any tag |
| `wip:` commits | one per round | one per round |
| shaping, `test-*` tag, push | **never** | only on the user's exit call (below) |

### R - rapid iteration (one visible thing per round)

1. **Checkpoint first.** If the tree is dirty, make a `wip:` commit of it (§7) - a commit, never a stash (§2).
2. Make the change, and give the round a message in the terms the user judges:
   `wip: <area>: <what changes on screen> (<the mechanism>)`. The message is drafting material for §1 - one
   round, one visible thing, and a message that cannot support writing its slice's PROBLEM and FIX later is a
   squash done blind.
3. **The zero-build static pass** - it costs a fraction of a second, and skipping it prices itself in a CI leg
   (§3a): the final newline in every touched C/C++ file, clang-format **22** over the changed files against
   their base form, and the §3a read of the new code (`qsizetype`, unused parameter, unsigned `>= 0`,
   signed/unsigned, transitive STL includes). Anything skipped goes on the mode file's **debt list**, and the
   debt is paid before the tag - never by it.
4. **Close the review instance before a relink, and read the closed session's log for its leak counters.** It runs
   from the rundir, so it locks `obs64.exe` and the deployed DLLs, and the link's copy step dies with a `Permission
   denied`. A build that relinks nothing (a data-only change, every target up to date) survives that lock, so only a
   relinking round closes it. Ask the app to quit - never kill it (§3's shutdown rule) - close **only** the instance
   whose pid the mode file records (§9.10), and an instance that may carry a live stream closes only on the user's
   answer.
   **The close is not finished until that session's own log has been read** — `obs_shutdown()` runs only on a real
   close, and the two lines it produces, `Number of memory leaks:` (the `bnum_allocs()` counter
   `frontend/obs-main.cpp` prints at exit, §9.17) and §3b's `N output(s)/encoder(s)/service(s) were remaining`,
   exist nowhere else: for a session that never streamed or recorded they are the *only* teardown witness there
   is, and they are readable only once the process is gone. **The goal is 0.** A nonzero counter is named in the
   round's message and goes on the debt list; a round that touched anything on a teardown path (an encoder, an
   output, a service, an `obs_data`, a header snapshot, a pool lease) is not finished while it is nonzero. Reading
   the log *before* the close, or skipping it because "nothing was running", is how a session with blocks still
   live got reported as a clean launch — and the close tool prints the two lines itself, so forgetting the read is
   not an option the harness leaves open.
5. **Build the whole app** (the local file names the command and its measured cost): the full build catches what
   a single target does not - a header two plugins include, a CMake list a new file never joined. Then prove the
   binary is newer than every source the round touched (the stale-binary rule of §3 step 2).
6. **Launch it for the user to look at**: portable mode with the mode file's review profile (§6), launched through
   the harness's own review launcher so **every `OBS_PREGATE_*` is absent** - the human is the operator now, and the
   no-focus layer arms on the variable's *presence*, so a review session must not carry it at all: `=0` armed
   `LockSetForegroundWindow` and the focus-yield filter on a window a person was trying to click (measured
   2026-11-23; the app now reads the value the runner's hatch does - `0`/`off`/`no` = off - see
   `frontend/utility/PregateNoFocus.hpp`). Clear every `OBS_PREGATE_*` from the launching
   shell (§6) - a leftover in a shell that later starts a suite turns `t44-quiet-desktop` red (the shape named in
   local §F); raise the window **by title** only (§9.10). Record its pid in the mode file.
7. Append the round to the plan tree, then **stop and wait for the verdict**. In front of the running app the
   user's judgement *is* the gate of this mode: no suite, no probe grab and no log line stands in for it.

Forbidden in R: the gate suite, the parity build, any `test-*` tag, any push, and any shaping of history (§7) -
the wips are the working state, and history that is still being edited must not be published.

### N - normal

R's loop, and on top of it §3 step 2 in full for every finished slice: the gate suite green over the binary that
carries the change, the Linux parity build (§3a), the gcc-strictness read, one portable smoke launch with no
crash report, the data-copy rule for a locale or `data/` change, and every known red named in the CI-pending
ledger. §8's probe answers the geometry the eye cannot (`minHint`, `WIDE`, `BELOW`); the user's eye judges the
look; neither replaces the other.

The suite is not run only at the review canvas: **a slice that touches the video mode, the canvas, a resolution
or frame-rate claim, or a provider ladder must apply a canvas change and score it on the wire** - the reset
block libobs prints, not the value written to the profile (§9.14). A profile can carry `BaseCX=3840` while the
app renders 720p, and only the reset block separates the two. `test/pre-gate/README.md` names the case that
walks the matrix.

### The exit, on the user's call (a phase, not a mode)

When the user says the work is finished: clear the debt list; run the suite against the **batch base** recorded
in the mode file, in strict mode (§3 step 2, §7); shape the wips with §7's proof chain (the recorded tree hash,
the full `range-diff`, a local build); tag the new tip once (§3 step 4); read the **individual jobs** of every
leg (§3 step 9); push the branch **only after every required leg is green**, then delete the tag (§3 step 6).
Before that push the branch has never seen the work, so it reaches origin exactly once and in final form.

## 3. One gate per finished feature: finish, verify locally, shape the commits, tag once

This section is §2a's **N** mode and the exit; in **R** none of it runs and no tag exists.

The **feature**, not the commit, is what CI sees and what gets pushed. Tag runs cost ~20 min (Windows x64),
longer on arm64, 30-45 min on Ubuntu, so letting a runner discover what a local check would have caught costs a
whole cycle. Waiting for a run while doing nothing is still forbidden - start the next slice right after
tagging.

1. Finish the whole feature locally, working as if it were one commit: **development happens
   in the working tree** - build targets, run case subsets, change code freely; create the
   commits only when the feature is finished (section 7). A commit made mid-development is a
   commit that gets amended, cherry-picked or re-shaped, and each of those costs more than
   writing it last (a cherry-pick onto a tip that already contains the commit yields an empty
   commit; `--amend` applies to HEAD, which is not the commit you mean during a per-slice
   sequence).
2. Pre-tag checklist - all of it, before any tag exists:
   - the affected target builds clean in your configured build directory
   - the gate suite (`test/pre-gate/run.ps1`; its README says what each case pins down) is green, or every
     SKIP is named in the CI-pending ledger. Once the batch is committed, run it **against the batch base**
     and in strict mode, so a SKIP has to be explained instead of passing quietly. Launch it through a wrapper
     that blocks on the child's exit, so a run that dies in one second costs one second: sleeping on a
     transcript is a guess that idles through a finished run, and the suite in the foreground exceeds an
     agent tool's own timeout. A background launch stays for the pattern of step 5 (start the next slice, poll
     between steps). Before launching, parse-check a case that was just written - a syntax error must cost a
     second, not a suite run that reports only `ParserError ... 0 s` and blames a line far away.
   - the gcc-strictness read of the new code: signed/unsigned comparisons, unused members and functions, and
     STL includes Apple libc++ does not provide transitively - a read, not a script: the suite cannot do it
   - the **Linux parity build**: configure and build the tree with the CI's own `ubuntu-ci` preset
     (`CMAKE_COMPILE_WARNING_AS_ERROR=true`, gcc `-Wextra`) in any Linux environment - a distro, a WSL
     instance, a container, a second machine. A tag cycle costs 30-45 min to learn what this learns in
     minutes; the box used on this machine, its name and its recipe are in the local file.
   - the gate runs on an **idle machine**: the delivery metric counts frames delivered over a run, and CPU
     starvation from a local build, a parity build, an anti-virus scan or a large copy looks exactly like a
     starved consumer. The rule has a useful inverse: a measurement that is **not** a frame count - a
     timestamp discontinuity printed by a probe, a `were remaining` leak line, a crash report, a static check -
     is a code property, and it may be taken on a loaded box only under a flag that names the load and marks
     the verdict as not claimed. Two gates on 2026-11-10/11 were scored by a starved consumer, and one of them
     caused a 40-minute hunt for a deadlock the code did not contain.
   - one portable smoke launch (section 6) with no crash report written **and** a clean shutdown ledger: the closed
     session's log ends at `Number of memory leaks: 0` with no `were remaining` line (§2a step 4 owns the rule, §3b
     owns what the second line means) — a launch that ends nonzero tested the teardown and reported the wrong thing
   - a change that touches **only data** (a locale `.ini`, a plugin's `data/`) triggers no compile, and the copy
     into the rundir is a target's `POST_BUILD` step (`_target_install_obs` in `cmake/windows/helpers.cmake` runs
     `cmake -E copy_directory <module>/data` into the rundir) - so the app and every gate keep reading the
     **rundir's copy** of the old file. Refresh that copy with the same command the build uses, then grep the
     rundir's own file for the changed line: a data-only gate that reads a stale copy scored a tree that no
     longer exists, with no binary involved. The locale format is part of the same trap: **every value is
     quoted**, and an unquoted value is read up to the first space - a key added as `Key=fetched preview, not
     streamed` rendered as "fetched" (measured 2026-11-21), which is invisible to a grep of the file and shows
     up only on the widget.
   - never finish a verification run by killing OBS: `obs_shutdown()` only runs on a real close, and that is
     where the fan-out's outputs, encoders and services die. Ask the app to quit - `test/pre-gate` does that
     with `OBS_PREGATE_ACTIONS=quit@<s>` - and a run that had to be killed tested no shutdown at all.
   - after an operation that rewrites source files (a `git checkout`, a restore from a copy, a commit split),
     prove the binary carries that code before believing a test result: a file copy and `git checkout` give the
     file the mtime of its source, which can be older than the object file, and the build system then relinks
     the stale objects - the build is clean and the reverted behaviour is quietly back in the executable. Check
     the object timestamp, or look for the new identifier in the built binary (on Windows the frontend is
     compiled into `obs64.exe`; there is no frontend DLL to inspect). The app's **own version string** - the
     `31.1.2-beta7-142-g<sha>` the window title carries - is stamped by CMake at **configure** time, so a relink
     that follows no re-configure keeps the old SHA in the title while the binary on disk is new (measured
     2026-11-27: the deploy of `4d72168b8` opened a window titled `…-142-gcd9a1943b`, the SHA the tree was
     configured at): never read a deploy from the title bar. Timestamps are the cheap half; the strong
     proof is a build that **names the file you changed** - a gate that ran on a binary older than the source it
     is supposed to verify has scored a shape that no longer exists, and the regression it hid surfaces later as
     a fresh bug. So: compare the source mtime with the binary's before trusting a gate that is supposed to
     cover it, and read the build output for the file, not only for its exit code.
3. Shape the history to its final form **before** the gate (section 7): squash the batch and correct a build
   slip by amending the commit that contains it, so a mistake never becomes a commit of its own.
4. Tag the tip once: schema `test-<problem-or-feature>` - the name of the problem being fixed or the feature
   being added, **no whitespace** (use hyphens), e.g. `test-qsv-hevc-444-colors` - then
   `git tag test-... <commit> && git push origin test-...`.
   **A test tag must not contain an `X.Y.Z` substring.** `git describe` feeds the whole tag to
   `cmake/common/versionconfig.cmake`; its semver matcher accepts a number embedded in `test-31.1.3-...`,
   keeps the full prefixed string as `OBS_VERSION`, and `project(... VERSION ...)` then rejects
   `test-31.1.3`. Name the test after the problem or feature (`test-encoder-pool-destination-reds`), not the
   release under test.
5. Keep working on the next slice immediately; poll the run between other steps (the CI-polling commands, the
   token source and the triage notes are named in the local file).
6. When every required job is green: push the branch - that push is then a fast-forward, because green work
   reaches origin exactly once and in final form - delete the tag (mandatory: test tags are a temporary CI
   gate, not release history), and remove the covered rows from the CI-pending ledger:
   `git push origin <branch> && git tag -d test-... && git push origin --delete test-...`
7. A red leg means the feature was **not finished**: fix it by correcting the commit that was wrong (amend, or
   a fixup folded into it), never a new fixup commit on top. Delete the old tag locally and on origin, tag the
   new tip, and the branch still never saw the broken state.
8. Batching: several finished slices may share one tag at the newest tip - that build contains all earlier
   commits, so a single run gates the whole batch, which is then pushed together. The batch must be final
   **before** it is tagged: correcting it afterwards means re-tagging, not adding a commit.
9. Read the individual jobs of the "Test Tag" workflow (`.github/workflows/test-tag.yaml`), not the run
   conclusion: Windows x64, Windows arm64 **and both macOS targets** must be green. The macOS runners are
   online again (they built on 2026-11-06), so a macOS failure is a real build failure - never write it off
   as an offline-runner artefact. Ubuntu is slow; skipping it needs the user's go-ahead and the CI-pending
   entry must say so. A red Ubuntu job whose **Build** step passed but whose **Package** step died on a
   network error is an infrastructure flake, not a code failure (the CI triage notes live in the local file).
   A macOS leg may be skipped **only on the evidence that no runner was ever assigned to it**: the job listing
   shows the cancelled job with an empty `runner_name` (it stayed queued until the cancel), and a comparison
   against the last green run proves the same pool built recently. `cancelled` **with** a runner assigned, and
   `failure`, are build results and must be fixed, not skipped. When macOS is skipped, the CI-pending row has
   to state the evidence and what the batch touched, so the unverified surface is written down (the pattern:
   run 42837843752, both macOS legs cancelled after a 15 min queue with no runner, Ubuntu and both Windows legs
   green, batch = one plugin file and the harness, so the branch moved).

## 3a. What the macOS job catches and the Windows jobs do not (check before tagging)

The frontend is compiled with Apple clang on both macOS targets and the build turns warnings into errors:
`cmake/common/compiler_common.cmake` enables `-Wnewline-eof` (line 50) and sets
`CMAKE_COMPILE_WARNING_AS_ERROR ON` unless the caller decided otherwise (lines 85-86) - which the CI presets
force on anyway (`CMAKE_COMPILE_WARNING_AS_ERROR: true` in `CMakePresets.json`). MSVC never reports a missing
final newline, so a source file written without one passes every Windows job and kills both macOS jobs - that
is exactly what failed run 42284720040. Case `s01-static` checks every C/C++ file the batch changed, and the
local file names the tool that appends what is missing.

The same file turns on `-Wshorten-64-to-32` (line 48), which MSVC has no equivalent of: a Qt 6 `qsizetype`
(the return type of `QString::indexOf`/`lastIndexOf`, container `size()`) must never be assigned to `int`.
Write `const qsizetype at = name.indexOf(':');` - `int` compiles here and breaks both macOS legs.

MSVC has one rule of its own in the same area, and the other three legs accept what it rejects: an `auto`
variable whose initializer runs a Qt wrapper's **conversion operator** - the shape
`if (auto w = static_cast<Derived *>(qpointer_member))` - dies with
`C3536: 'w': cannot be used before it is initialized` (measured 2026-11-23 in
`OBSBasicSettings_Destinations.cpp`, in `RefreshDestinationLadderState`; the round built clean under
clang-format and only MSVC saw it). Take the pointer out of the wrapper first and cast a plain pointer:
`if (auto *w = static_cast<Derived *>(qpointer_member.data()))`.

MSVC has a second rule of its own in the same area, and it is leg-specific **inside** Windows: **`near` and `far`
are keywords when MSVC compiles C++ for ARM/ARM64.** An identifier with either name is therefore a syntax error on
the arm64 leg only - Windows x64, Ubuntu and both macOS legs accept it. Measured 2026-11-27:
`int created = 0, reused = 0, near = 0, updated = 0;` in
`frontend/settings/OBSBasicSettings_Destinations.cpp` died with `error C2059: syntax error: '='` on
Windows arm64 while the same file compiled on x64, and the log's columns name the token **after** the identifier,
never the identifier itself: `near = 0` reports the `=`, `near++` reports the `;`, `if (near)` reports the `)`,
and the uses downstream report `C2065: 'updated': undeclared identifier` because the declaration never landed.
The keywords are C++-only, which is why upstream's `gs_perspective(float angle, float aspect, float near, float far)`
in `libobs/graphics/graphics.c` is legal and stays as it is. A box that builds x64 sees nothing of this, so before
an arm64 leg reads the code, grep the new C++ for `near`/`far` used as identifiers (`\b(near|far)\s*(\+\+|--|=|\)|,|;)`)
and name the counter `nearMatch`.

`cmake/common/compiler_common.cmake` names `-Wunused-parameter` explicitly (line 34, next to `-Wunused-variable`
and `-Wunused-value`, while lines 32-33 silence the unused-function and unused-label variants), and the Ubuntu
leg builds with `-Wextra` plus the same set; `-Werror` is on for all three. **A parameter a function does not
use therefore kills the Ubuntu leg and both macOS legs, and MSVC never reports it.** The batch at `55c4f393a`
passed 19 of 19 pre-gate cases and lost three CI legs on
`rtmp-stream.c:107:55: unused parameter 'stream'` - a snapshot helper that took the plugin's stream pointer and
never read it. So the gcc-strictness read of new code (section 3, step 2) covers unused parameters, unused
members and unused statics next to the signed/unsigned checks: when a helper does not need a value, take it out
of the signature rather than silencing the warning.

`-Wextra` (on the Linux leg's command line, not in the clang list) brings `-Wtype-limits`, and that one is
gcc-only in practice: **a `size_t >= 0` comparison is a tautology, and Ubuntu alone turns it into an error.** The
second CI cycle of the batch at `55c4f393a` died on
`rtmp-stream.c:2069:67: comparison of unsigned expression in '>= 0' is always true [-Werror=type-limits]` with
macOS x86_64, macOS arm64 and Windows x64 all green in that run (42924150663) - `encoder_packet::track_idx` is
`size_t` (libobs/obs-encoder.h:139), so the guard is `track_idx < MAX_OUTPUT_*` and nothing more. Read added
comparisons against the type of the value, not against the compiler being built with: `>= 0`, `< 0` and
`!x`-style tests on an unsigned value, and the same tests on a function's return type, which is where a
`bool`-returning helper turns `>= 0` into `-Wbool-compare`.

These Linux-leg rules must be checked **locally, before tagging**: a gcc-only compile error has to become a
local failure, not a 30-45 minute CI leg. The parity box used on this machine, its distro name and the preset
invocation are in the local file, together with the two shell traps that cost time there: a Windows-authored
shell script arrives with CRLF, and bash treats a quoted heredoc delimiter followed by `\r` as non-matching, so
the body is echoed and the toolchain is never installed (run it as `tr -d '\r' < <file> | bash -s`); and
`apt-get install` **aborts the whole transaction** when one package name is unlocatable (a distro release
renames libraries), so a script prints its own success line while having installed nothing - filter the list
against `apt-cache policy` first.

The formatter is a CI leg of its own — `.github/workflows/check-format.yaml`, whose `clang-format` job runs
the `run-clang-format` action with `failCondition: error` (the file also carries `swift-format`, `gersemi`,
`cmake-format` and a `flatpak-validator` job) — and that workflow is `workflow_call`-only. Its one caller is
`push.yaml`'s `check-format` job, conditioned on `github.ref_name == 'master'`, under a push trigger that
lists `master` and `release/**`. **A push to any other branch starts no workflow at all**: every run in this
fork's Actions history is a `test-*` tag run, and `test-tag.yaml` runs `macos-build`, `ubuntu-build` and
`windows-build` only — no Format leg. So for a batch on a feature branch the format gate is the **local**
one, and the formatter you run locally must be that same major version, clang-format **22** (Homebrew
`clang-format@22`).
`s01-static` runs it over the changed files, comparing each against its version at the base so only drift the
batch itself added can fail the gate: the repository carries older format debt, and a repo-wide pass is the
user's call, not an agent's. Prove such a pass moved nothing but whitespace by hashing the two versions with
all spaces, tabs, CR and LF removed. The local file names both tools.

The same leg-division applies to a **cast expression**: a multi-word type name cannot be used in the
functional-cast form - `long long(x)` is a syntax error for gcc and clang (`expected primary-expression before
'long'`) while MSVC parses it. Write `static_cast<long long>(x)`; the quiet relative of the same trap is
`int(x)` where `x` is a `qsizetype` - valid syntax, and the `-Wshorten-64-to-32` narrowing above rejects it.
Measured 2026-11-23 in two lines of `OBSBasicSettings_Destinations.cpp` (the max-res entry builder and the
session-size line): the Windows legs, the whole gate suite and clang-format were green over it, and only the
local **parity build** saw it - which is what that step of section 3 is for.

`s01-static` is **not** part of a `-Cases` run: name it, or the format-and-newline pass never executes. Two
rounds of the batch that added the encoder pool reported a green suite over files the formatter rejected.


The CI-pending ledger (its path is in the local file) lists the commits that are committed but not on the
branch yet because their gate is still running (or went red). Never leave a commit out of it.

Exception: changes that only touch `.github/workflows` (CI configuration) or documentation (`AGENTS.md`) do
not change program code and do **not** require the test-tag build gate.

## 3b. libobs object ownership: hand a create result over, never assign it

Every `obs_*_create()` returns a reference the caller owns, and the wrapper types take a **second** reference
when they are assigned or constructed from it. So the two shapes below both leak the create reference:

```c
stream->output = obs_output_create(...);      /* OBSSafeRef member: assignment addrefs, nobody drops this one */
OBSService svc(obs_service_create(...));      /* constructor owns one, the create reference is extra */
```

Write it the other way round instead: create into an auto-release wrapper and assign that
(`OBSOutputAutoRelease created = obs_output_create(...); member = created.Get();`), or release the create reference
explicitly right after constructing the wrapper. The entry then owns exactly one reference.

The same wrapper bites from the other side, and the shape is easy to write on purpose: **never release a wrapper's
object by hand and then assign into the wrapper.** `obs_encoder_release(videoRecording); videoRecording =
defEncoder;` is two releases of one reference, because `OBSSafeRef::operator=` releases the value it is replacing -
so the object is freed and then freed again inside the assignment. c0000005 in `obs_encoder_release`, at the first
recording whose `recording_encoder.json` named a definition (the `advanced_video_recording` swap, found by gate
`t80` on 2026-12-01 - the line had never run, because no case had ever written that file). Assign the new object and
let `operator=` retire the old one.

A leaked reference does not merely leak memory: the object stays registered until `obs_free_data()` frees it,
which runs **after** `obs_shutdown()` unloaded the plugin modules, so the encoder type's `destroy` pointer is
read out of unloaded code and libobs calls through it. That is the OBS-quit-with-a-live-session crash, and it
cost ~350 MB of encoder state per destination per session. `test/pre-gate` fails a case on the leak even when
nothing crashes: libobs logs `N output(s)/encoder(s)/service(s) were remaining`, and any such line is a FAIL.

**The mirror image, on the borrow side: an accessor that hands out a borrowed pointer must never be wrapped in an
auto-release wrapper.** `obs_output_get_service()` returns the pointer `obs_output_set_service()` stored (that
setter's body is `output->service = service;` with **no** `obs_service_addref`), and
`obs_output_get_video_encoder2()` behaves the same way - while `obs_service_get_settings()`,
`obs_encoder_get_settings()` and `obs_output_get_settings()` **do** return a new reference, so a wrapper is right
there. The two families are not told apart by their names, so read the getter's body before wrapping it.
Measured: `AttachStreamEncoders` wrapped `obs_output_get_service(output)` in an `OBSServiceAutoRelease`, so every
connection start dropped a reference nobody had taken; a rapid start/stop cycle drove the primary connection's
service to count zero while the handler's own member still pointed at it, and the next start died in that
member's assignment - `obs_service_release` reading freed memory (`t13-rapid-stream-cycles`,
`t16-restart-inside-a-pending-stop`, crash `2026-11-23 16-28-35`). The comment at the profile-service read of the
same function states the rule for `OBSBasic::GetService()`; a getter is checked per getter, not per call site.


**The same read applies to what an enum callback hands out.** `obs_enum_output_types_with_protocol()` visits
only the types registered for that protocol, so a pointer a callback fills in can stay **null** for a
protocol/service state with no registered output - reached from a service file whose shape is not the one the
plugin writes (a built-in `rtmp_common` file carrying hand-pasted `protocol`/`server` where the app's shape is
`service` + `server:"auto"`). The codec getters dereference their argument
(`obs_get_output_supported_video_codecs` -> `find_output`), so a caller that loops the enum and reads what the
callbacks filled in must guard the object and keep its own fallback (the service's codec list) - measured as a
`c0000005` in the Settings dialog (`OBSBasicSettings_Service.cpp::ResetEncoders`, crash `2026-11-29 17-29-19`).
Generalised: an enum hands out what **exists**, not what the question implies; and a fixture written from the
schema instead of from the **writer's** shape is the fastest way into a state the code never expected (the
built-in service files are written by `rtmp-common.c`, which resolves the ingest and the protocol from
`services.json` - a fixture says the provider name and `auto`, nothing more).

## 3c. libobs locks: what a send thread may never take

`struct obs_encoder`'s `init_mutex` (recursive) is the lock `obs_encoder_start_internal()`,
`obs_encoder_stop()` and `obs_encoder_shutdown()` hold while they create/destroy the plugin context and move
the raw-video connection. **A thread that consumes the encoder's packet queue must never take it**, because
the holder is waiting on exactly that pipeline:

```
obs_encoder_start / _stop / _shutdown   [holds init_mutex]
   └─ waits for the video/encode pipeline to settle (the connection, the in-flight frame)
        └─ the encode thread delivers into the output's packet callback
             └─ the RTMP add_packet path is full and waits for the send thread to drain
                  └─ the send thread is inside a libobs entry point that takes init_mutex   ✗ cycle
```

This is not theoretical. Adding `obs_encoder_copy_extra_data()` - which took `init_mutex`, on the theory
that it is the lock guarding the plugin context the RTMP send thread reads - turned every RTMP case into a
hang: `t02`, `t12`, `t13`, `t16` ended with OBS frozen, exit -1, no `obs_free_data` line, and `t16` lost all
13 scripted actions, i.e. it deadlocked during startup. The recording-only and cold-quit cases stayed green,
because they have no send thread. The change was reverted.

So the fix for the `send_audio_header` use-after-free must not put a libobs lock on the send thread. The
shape that works is **moving the read to the thread the encoder already orders against**: the plugin snapshots
the audio header bytes (its own `bmemdup`) from the audio packet callback - that callback runs on the
encoder's own thread, where the borrowed pointer is safe by contract - and the send thread sends from the
snapshot, the way `video_headers[]`/`update_video_header_snapshot` already does for video. Rule of thumb:
snapshot the header where the lifecycle is ordered, consume it where it is not.

## 3d. libobs timestamps: a producer that restarts its own counter must re-anchor it

`packet->dts` and `packet->pts` are **counter values in the encoder's timebase**, and libobs turns them
into the timeline every output uses (`obs-encoder.c`):

```c
pkt->dts_usec = encoder->start_ts / 1000 + packet_dts_usec(pkt) - encoder->offset_usec;
```

with `offset_usec` captured once, from the first packet that encoder produced. Two consumers then treat
`dts_usec` as monotone: the interleave gate `has_higher_opposing_ts()` (`obs-output.c`, applied in
`send_interleaved()`) releases a packet of one type only while the **opposing** type's running maximum is
above it, and the muxers compute durations from it. Both maxima only ever grow.

So any plugin that can **re-create its codec context while the encoder keeps running** - x264/x265
re-open for a live resize, a live FPS change, the keyframe-grid realignment, or a late consumer's
keyframe request - restarts the counter (a fresh x264 context emits `pic_out.i_dts = -2` while the
caller's pts is already at 396) and drags the timeline of **every output attached to that encoder** back
by the elapsed encoding time. The symptom is not "bad timestamps", it is a starved consumer, and it
lands on whichever output is unlucky: the audio of every attached output is withheld until real time
catches up with the frozen maximum (measured `audio in 446 rel 0`), a destination delivers 11 of 301, an
ingest closes a publisher it never read a publish command from, an MP4 track delivers 1 frame of 283.

Anchor on the **pts** - the caller's `frame->pts`, echoed back, it never jumps - and carry the encoder's
own reordering lag across the re-open (`dts_lag`/`x264_grid_dts()`). The lag then stays frozen at the
pre-re-open value for the rest of that encoder's life, because `pts - i_dts` keeps growing once the
counters are in different universes: that is intended. A constant lag keeps the grid monotone, which is
all the consumers above require; a lag that tracks a restarted counter is what produced the defect.
Do **not** add the elapsed counter
to the new one: `base = dts_max + 1` per re-open re-adds the elapsed time at every re-open and runs the
timeline progressively ahead of real time (measured: 15 jumps up to 20 s, 63% of packets released, 21
starved outputs, against 99.6% and 0 for the lag form). A re-open that flushes and re-emits in-flight
frames keeps the *frame sequence* continuous, which says nothing about the *counter* - the comments in
that flush code speak of frames, and one of them asserted the stamps were safe. They were not.

### 3e. Provider protocols: read the implementation before writing a fixture, a URL, or a UI string

This fork already implements the multitrack/Go-Live provider protocol: `frontend/utility/GoLiveAPI_Network.cpp`
(fetch), `GoLiveAPI_PostData.cpp` (the request), `frontend/utility/models/multitrack-video.hpp` (the
`GoLiveApi::PostData` / `Config` schema), `MultitrackVideoOutput.cpp` (diff/apply of the ladder),
`plugins/rtmp-services/data/services.json` + `rtmp-common.c` (the built-in services carry
`multitrack_video_configuration_url`), `plugins/rtmp-services/service-specific/twitch.c`,
`frontend/oauth/TwitchAuth.cpp`. Before writing anything that speaks of "what the provider sends" - a test
profile, an `encoders.json` fixture, a config URL, a label about the provider's ladder - read those and use
**their** vocabulary:

- The config URL is a **service setting taken verbatim** (`MultitrackVideoAutoConfigURL`): nothing is appended
  to it, and it is a **per-destination** value edited on that destination's card (`destMtvConfigUrl_<id>`,
  Settings > Output > Streaming) that lands in that destination's `service_<id>.json` - the invariant of §9.1.
  A test that wants a local provider writes the address into the destination's `service_<id>.json`. A
  destination in `OwnService`/`rtmp_custom` form with no address written has no ladder to fetch; the built-in
  services ship one in `services.json`.
- The stream key belongs to the **POST body** (`GoLiveApi::PostData::authentication`), never to the URL. The
  body is logged censored (`GoLiveAPI_CensoredJson.cpp`); the URL line is not, so a URL that embeds a key
  leaks it.
- The ladder's **successful** response shape, measured from a live Twitch fetch (2026-11-19, schema
  `2025-01-25`, `meta.service: IVS`): top-level keys are `audio_configurations{live[],vod[]}`,
  `encoder_configurations[]`, `ingest_endpoints[]`, `meta{config_id,
  required_encode_resource_estimate_percent, schema_version, service}`. There is **no top-level `status`** on
  success: `status{result,html_en_us}` is the provider's **rejection** shape, so code that reads it on the happy
  path reads a field that never arrives.
- A ladder entry is **flat**, not nested under `video`/`audio`: `{type, width, height,
  framerate{numerator,denominator}, gpu_scale_type, canvas_index, bitrate_interpolation_points[], settings{...}}`.
  The bitrate is `settings.bitrate` (kbps); `bitrate_interpolation_points` is a **sibling** of `settings`, not
  inside it. The extras (`rate_control`, `preset`, `profile`, `bf`, `multipass`, `keyint_sec`, `lookahead`,
  `opts`, `tune`, `adaptive_quantization`, and `od_bitrate` where the provider sends it) live **inside**
  `settings`, which is stored and forwarded verbatim: the UI question is "how do we show what `settings`
  carries", not "which schema field do we invent". `meta.config_id` is what the code appends to the ingest URL
  as `clientConfigId` (`MultitrackVideoOutput.cpp:145-150`, alongside the stream key's own query items - the
  comment there names `bandwidthtest`), and that final URL is **never logged**: the connect line truncates the
  path, so a key with a query suffix cannot leak from it.
- **The domain nouns belong to OBS, not to the ladder's metaphor.** The provider's `encoder_configurations` array
  is the **ladder**, and one entry of it is a **rendition** — the word the tree already carried before this batch
  (`libobs/obs-canvas.c`, `libobs/obs-debug-overlay.c`'s *"per-rendition outputs"*, `shared/bpm`'s
  `BPM_ERM_FRAMES_INPUT` *"frames input to the encoder rendition"*, and the stats window's
  `OBSStatsRenditionInspector`). The nickname the batch coined for it out of the ladder metaphor — *r-u-n-g* — is
  **retired**: never reintroduce it, in code, in a comment, in a log sentence, in a locale string, in an
  identifier, in a probe capture tag or in a case name. `s01-static` fails a changed file that carries it. Every
  surface that stored the word moved with the retirement (`…EncoderDefs.Attr.SharedRendition`,
  `…Fetch.NoRenditions`, `EncoderPool`'s `ladder_rendition_keys`, `headroom_renditions`, and the cases
  `t72-stop-on-shared-renditions` / `t74-every-rendition-fed` / `t76-qsv-shared-rendition-lag` /
  `t101-rendition-selection-survives-encoder-change`).
  **The invariant, which is why this is here and not just done:** a word is stored in more places than the text
  that shows it. Two earlier rounds "fixed" the term by editing the visible strings and left this file, the
  identifiers and the gate names carrying it — and because a session reads its vocabulary from the rules file
  before it reads the code, the next round wrote the word back. Retiring a word therefore follows §9.5's rule for
  keys: it is not retired until every home it had is swept, and the gate is the grep, not the intention. The same
  reading applies to any synonym this project is tempted to invent for a noun upstream already owns: read what the
  tree calls it (`git grep -w <noun> <the release tag the fork branched at>` answers "was this word already
  ours?") before coining.

- The **API and the tracks are two features**, and no wording, gate, or widget may treat them as one. The GoLive
  API is the request to the provider, which answers with the ladder **and the temporary publish key the provider
  hands back** (`IngestEndpoint::authentication`, logged as "Using stream key supplied by autoconfig"): a service
  that cannot use such a key has no use for the API at all. How many audio and video tracks a connection carries
  is **the endpoint's own support**, and a plain RTMP/SRT/RIST endpoint can be given several - which is the point
  of this fork's multi-destination protocol, and the user's call to make, not the app's. So the per-destination
  `Enable GoLive API` switch (`[Stream-<id>] EnableMultitrackVideo`, absent = on, because a profile that never
  carried it streamed the ladder it always streamed) gates the request, the provider's key and the provider's
  ladder - and gates **no track**: the card states the endpoint's requirement as information
  (`Basic.Settings.Stream.Destinations.Tracks.MultiInfo`, printed by the probe's `mtv:` verb beside both counts)
  and nothing refuses, greys out, trims, or hides a track over it. A label that calls the API "multitrack" turns
  the tick into an on/off for tracks - a feature the user needs per destination, on a service that ships no ladder.
- The tracks **capability** has one owner: `StreamingDestinations::protocolAllowsMultiTrackAudio` (srt, rist, rtmp,
  rtmps yes - the fork's own muxer writes the enhanced-RTMP multitrack packets and a multitrack-video ladder
  publishes several video tracks over one RTMP connection; whip no - `whip-output.cpp` reads audio encoder index 0
  and negotiates one audio section). It is asked **per destination** (`allowsMultiTrackAudio(id)`,
  `serviceProtocol(id)`), never from the profile's service: in a session of several endpoints, the profile's
  protocol deciding one card's tracks is the bug this replaced. A new protocol joins that function, not a widget,
  and a page whose control is profile-wide while the endpoints are not shows the control when **any** endpoint can
  use it (§9.2) and states the per-endpoint truth on the card.

Hand-authoring a provider fact from memory produces a URL whose host the code never mentions and a fixture
shape that matches no struct in the tree, and a profile that cannot reach the fetch it was meant to test. The
invariants that make each of the bullets above checkable are in §9.1, §9.3 and §9.4.

### 3f. The agent's own endpoint is a machine fact, not a repo fact

The model endpoint, its config files, the alignment-audit tool, the slot/threading flags and every measured
latency live in `AGENTS.local.md` (section G). Nothing in this file quotes a context window, a port, a slot
count, a model id, a tokens-per-second rate or the token count of a document: those are per-box and go stale at
every checkpoint swap (§0). The rule that survives the move is the general one - **configuration keyed by an
identifier is silently invalidated when the identifier changes**: read the live source for every such number,
and re-run the alignment check after each change.

### 3g. A shared helper's error path belongs to the caller's surface

`HandleGoLiveApiErrors` (`frontend/utility/GoLiveAPI_Network.cpp`) answers a provider status that is not
"success" by opening a modal Yes/No on the **parent widget** it was given, through `warn_continue`, whose first
act is `BlockingConnectionTypeFor(parent)` - `object->thread() == QThread::currentThread() ? ...`, which
**dereferences** its argument to compare threads. So `nullptr` does not mean "this caller has no dialog, skip
it": it is a null dereference on the calling thread. The destination card's fetch passed no parent (its design
rule: a refusal is a line on the card, §9.2) and OBS died on a pool thread: `c0000005` in `qt6core.dll`, stack
`HandleGoLiveApiErrors'::lambda_1` -> `BlockingConnectionTypeFor+0xc`, in a crash report from the fetch thread
(the report is the witness, the discovery was `t46-ladder-fetch-refusal`, and the reading of the source had
already produced a wrong diagnosis - "the null-parent path returns without throwing" - and a fix drafted from
it).

- A function whose error path needs a widget has as many **entry points** as it has callers with different
  surfaces: `DownloadGoLiveConfig(parent, ...)` is the prepare path's (a parent, and a stream about to start
  that the user can cancel), `DownloadGoLiveConfigRaw(url, ...)` is the card's - it stops at the document,
  converts nothing, and its caller answers with `GoLiveDocumentStateOf` (the provider's own words, and whether
  the document holds a rendition).
- Where a test must score the answer, the answer is a **value**, not a dialog.
- Do not "fix" a null-parent crash by null-checking the helper that dereferences: that turns a loud crash into
  a silent no-op on the same line. Give the caller the entry point that never enters the branch.
- A crash report is evidence, a reading of the source is a hypothesis (§4: read the report before guessing).



### 3h. A dependency pin bump: read the asset digest, and configure from an empty cache

The parent pins the prebuilt dependency set in **one place**: the hidden `dependencies` configure preset in
`CMakePresets.json` — `prebuilt.version` and its `hashes`, `qt6.version` with its `hashes` and
`debugSymbols`. `cmake/windows/buildspec.cmake`, `cmake/macos/buildspec.cmake` and
`cmake/common/buildspec_common.cmake` carry **no literal version** — they read the preset through
`_get_dependency_data` — so a bump is a version-and-hash edit in one file, and a bump that edits the
buildspec files is a redundancy. `cef` is a separate pin with a separate source and its own hash check: when
the CEF version is unchanged, leave it alone and the fetch prints `skipped`.

- **The value to write is the release asset's `digest`, not the release body's checksum list.**
  `file(DOWNLOAD EXPECTED_HASH)` compares against the bytes of the asset, while the body's `### Checksums`
  block is generated when the release is published and goes stale at the first asset re-upload — and that
  happened on the release current until 2026-11-28: for tag `2026-10-11`, all nine assets the presets pin
  have a `digest` that **differs** from the body text, and every `digest` equals the hash in the preset
  (`windows-deps-2026-10-11-x64.zip`: digest `d41ed427…`, body `631024d8…`); `build_x64/abr-test/abr-findings.md`
  traced the body's value to an early upload the release replaced an hour later. A body hash makes the
  configure die in the download step. Read the assets listing, and print the digest/body pair so the
  commit's witness names both and the asset-to-key mapping is checkable (the `debugSymbols` values are the
  `-PDBs.zip` assets, which the names do not say).
- **A deps bump needs `cmake --fresh`, not a reconfigure.** `_check_dependencies` does
  `list(APPEND CMAKE_PREFIX_PATH <new prebuilt>; <new qt6>)` and writes the variable back with `CACHE ...
  FORCE`, so reusing a cache that built the previous version leaves the superseded directories **first** in
  `CMAKE_PREFIX_PATH` — and `find_package` walks that variable in order. Measured 2026-11-28 on the bump to
  `2026-11-28`, after the new assets had downloaded and extracted, the reconfigured cache read
  `obs-deps-2026-10-11-x64; obs-deps-qt6-2026-10-11-x64; obs-deps-2026-11-28-x64; obs-deps-qt6-2026-11-28-x64`:
  a build from it is green, the app runs, and the dependency set is the one the commit is replacing. This is
  §3 step 2's stale-binary trap one stage earlier, and it is invisible to a compile, to a suite and to a
  smoke launch. **The check is the cache after the configure**: `CMAKE_PREFIX_PATH` names exactly one version
  of each dependency — **and so does every other `.deps` path in every cache the build uses**, because the
  Windows tree is configured *twice*: `cmake/windows/architecture.cmake` builds the 32-bit `graphics-hook` with
  `cmake --build ${CMAKE_SOURCE_DIR}/build_x86 … -t graphics-hook`, so a **sibling build directory holds its own
  cache**, and a bump that empties only the primary one leaves that cache on the superseded generation.
  Measured 2026-12-16: the x64 cache named only `obs-deps-2026-12-14-x64` / `obs-deps-qt6-2026-12-14-x64` and
  read green, while `build_x86`'s carried `CMAKE_PREFIX_PATH` = `…-2026-12-14-x86;…-2026-11-28-x86;…-2026-10-11-x86`
  with `Detours_INCLUDE_DIR` and `Vulkan_INCLUDE_DIR` sitting inside `obs-deps-2026-10-11-x86` — the 32-bit hook
  had been compiling against a two-generations-old deps set with no symptom at all, and it surfaced only when
  the stale trees were deleted, as a generate-time *"Imported target … includes non-existent path"*. So the
  check is: grep **every** `CMakeCache.txt` under the source dir for `.deps/` and insist on one generation in
  each — which also makes deleting the old trees a **test** of that read, not merely a cleanup.
  The install itself needs no manual surgery — on a hash mismatch `_check_dependencies`
  removes the extracted tree, downloads under `EXPECTED_HASH`, re-extracts, and rewrites
  `.dependency_<dep>_<arch>.sha256`.
- **A deploy copies and never prunes.** When the new set's library sonames moved, the previous generation
  stays in the rundir beside the new one, and that tree is what a portable launch and a portable install
  read. The 2026-11-28 bump is the case: FFmpeg 8.1.3 → 9.1, `avcodec-62 → 63`, `avformat-62 → 63`,
  `avutil-60 → 61`, `swscale-9 → 10`, `swresample-6 → 7`, `avdevice-62 → 63`, `avfilter-11 → 12`,
  `zlib.dll → libz.dll`. Remove the superseded names, and let the next launch be the proof that no binary
  imports one; keep the old `.deps` trees and zips, which is the rollback.
- **`build-aux/modules/30-ffmpeg.json` (flatpak) is a coupled pair, and its leg is Linux, not Windows.**
  The manifest fetches `deps.ffmpeg/patches/FFmpeg/0001-flvdec-handle-unknown.patch` and
  `0002-libaomenc-presets.patch` from a pinned `obs-deps` ref **and applies them to its own FFmpeg tag**.
  obs-deps regenerates those patches against the FFmpeg that release builds, so the two pins move
  together and neither alone. Measured 2026-11-28 with the manifest's own invocation
  (`patch -Np1 --dry-run`, in WSL against real checkouts): the `2026-11-28` patch set lands on FFmpeg
  `n9.1` with **no offset** and fails on `n7.1.1` (`0002-libaomenc-presets.patch`: `Hunk #1 FAILED at
  1582`), exactly as the `2026-09-06` set fails on `n9.1` — the pairing is symmetric, and a preset-only
  bump leaves the Linux manifest on the previous FFmpeg while Windows and macOS move, which is the skew
  to avoid, not to document.
- **A manifest patch is re-tested whenever the FFmpeg tag moves, and an upstreamed one is deleted, not
  carried.** `build-aux/modules/patches/ffmpeg/` held the two `vaapi_encode` surface-alignment patches;
  their base commits are **not** ancestors of `n7.1.1` (which is why flatpak carries them) and **are**
  ancestors of `n9.1` — `compare <base>...<tag>` with `behind_by = 0` is the cheap ancestor test.
  `patch -Np1` reports an upstreamed patch as "Reversed (or previously applied) patch detected! Skipping
  patch." and exits 1: it does not break the build, it hides the fact, so the files leave with the bump
  (§9.5 — a retired thing sweeps its keys, and the manifest's `"type": "patch"` source is the key).
- **The gate for the manifest is a full `build-project` run — and a branch push does not give this fork one.**
  The `Flatpak 📦` job (`flatpak-build`) lives in `.github/workflows/build-project.yaml`, which is
  `workflow_call`-only. It has two callers: `push.yaml`, whose push trigger lists `master` and `release/**`
  (so a push to a feature branch enqueues nothing), and `scheduled.yaml`'s `build-project` job, which carries
  **no branch condition** and is reached by a manual `workflow_dispatch` of the `Scheduled` workflow on the
  ref you name. `test-tag.yaml` runs `macos-build`, `ubuntu-build` and `windows-build` only. A manifest bump
  therefore goes to the CI-pending ledger naming the **dispatched** run id, with the WSL dry-run matrix as the
  local half of the check — a green test tag, and a green branch push on a feature branch, say nothing about it.
- **Say what this box could not fetch.** A Windows x64 build never asks for the `macos-universal` assets, the
  Windows arm64/x86 assets, or the flatpak sources, and a dependency release whose own notes list macOS,
  arm64, x86 and Debug as not covered is not made verifiable by one local build. The VERIFICATION section
  names that surface; the batch's tag legs are what see it (§3 step 9).


## 4. Launching a local build (per OS, mandatory)

A local build resolves its **data files** (`data/obs-studio/...`) and its config relative to **the current
working directory** on Windows, and relative to the **executable/bundle** elsewhere. Get this wrong and the app
dies at startup - on Windows with **"Failed to find locale/en-US.ini"**.

### Windows

`GetDataFilePath()` (`frontend/utility/platform-windows.cpp`) first tries `data/obs-studio/<file>` **relative
to the cwd**, then falls back to `OBS_DATA_PATH "/obs-studio/"`, where `OBS_DATA_PATH` is
`"../../${OBS_DATA_DESTINATION}"` (`cmake/windows/defaults.cmake`) - also cwd-relative. So the working
directory **must** be the executable's folder (`bin/64bit`) or the rundir root.

Logs land in `%APPDATA%\obs-studio\logs\<YYYY-MM-DD HH-MM-SS>.txt` (no `obs` prefix, this fork). Crash reports
from the OBS crash handler do **not** land there: they go to a sibling `crashes` folder as
`Crash <YYYY-MM-DD HH-MM-SS>.txt` (portable mode: inside the rundir's config tree, §6). That report is the
fastest way to a Windows crash: it names the exception code, the faulting module and the **symbolised stack of
the crashed thread**, so it beats both the Event Viewer (which often blames a module that was merely loaded
last) and reproducing by hand. Read it before guessing. One exception: `0xc0000409` (`__fastfail`, e.g. a
CEF/obs-browser abort or an MSVC stack-buffer-overrun check) never reaches the OBS handler, so no report file
appears and only Windows Error Reporting knows about it; a genuine access violation (`0xc0000005`) does.

The exact paths on this box (rundir, executable, launch command, and the separate NSIS install that must never
be confused with it) are in the local file.

### macOS

`BASE_PATH` is `".."` on `__APPLE__` (`frontend/OBSApp.cpp`, `frontend/obs-main.cpp`), data is bundle-relative
(`GetDataFilePath()` in `frontend/utility/platform-osx.mm`), and the POSIX config path of the Linux block below
applies. Portable mode is compiled in only for `_WIN32` or when `ENABLE_PORTABLE_CONFIG` is set
(`frontend/obs-main.cpp`, `ALLOW_PORTABLE_MODE`), so the isolation recipe of §6 is a Windows one: on macOS run
tests against a private config home and say so in the VERIFICATION section.

### Linux

Same `BASE_PATH` as macOS (`".."`); data is resolved from the environment variable `OBS_DATA_PATH`, then
executable-relative, then at install prefix (`frontend/utility/platform-x11.cpp`), so a build-tree launch
needs `OBS_DATA_PATH` set, not a particular cwd. Config and logs follow
`os_get_config_path()`: `$XDG_CONFIG_HOME/obs-studio`, else `$HOME/.config/obs-studio`
(`libobs/util/platform-nix.c`). Portable mode again needs `ENABLE_PORTABLE_CONFIG`.

## 5. Temporary / scratch files (mandatory)

Never create temporary or scratch files **outside** the working directory (the OS temp dir, the user's config
home, another drive): analysis scripts, ffprobe/ffmpeg dumps, decoded frames, intermediate data - everything
goes into a scratch folder inside the repository (this repo reserves `scratch/` at the root, and `.gitignore`
covers it). Scratch files are temporary: remove them when they are no longer needed and never commit them.
That is also why the plans and tools the local file names are the part of the tree a commit cannot protect -
which is why §2 requires a snapshot tool that covers untracked files, and §7 requires that untracked harness
files join the batch's commit.

## 6. Portable mode for profile/config tests (mandatory when a test modifies profiles or configs)

When a test needs to create or modify **profiles, scene collections, or the global config** (encoder settings,
output paths, ...), run OBS in **portable mode**: all state then lands in the build's own tree instead of the
user's config home, which keeps tests isolated, repeatable, and free of cross-contamination with a manual
install. Never hand-edit profiles/configs under the user's config home for a test.

Path rule: in portable mode `CONFIG_PATH = BASE_PATH "/config"` (`frontend/OBSApp.cpp`) and the updater
sentinel is read from `BASE_PATH "/disable_updater"`, next to the portable markers `BASE_PATH
"/portable_mode"` and friends (`frontend/obs-main.cpp`). `BASE_PATH` is `"../.."` on Windows and `".."` on
`__APPLE__`/`__linux__` - **relative to the current working directory**, which is exactly why §4's launch rule
decides where the portable tree lands. Cite the symbol, not the line number: these definitions move, and this
file's line references rotted once already.

Flags an unattended test run needs: `--portable` (always), `--profile <P>` / `--collection <C>` (the test
profile and scene collection), `--disable-shutdown-check` (no confirmation prompt), `--disable-updater` (no
update popup; required unattended), `--startrecording` (headless/automated runs only). The sentinel file
`BASE_PATH/disable_updater` makes the no-updater choice stick for **every** launch from that tree, where the
flag covers a single launch.

Portable mode is compiled in only for `_WIN32` or with `ENABLE_PORTABLE_CONFIG` (`frontend/obs-main.cpp`,
`ALLOW_PORTABLE_MODE`). On macOS/Linux the equivalent is a private config home (§4), and the VERIFICATION
section of the commit must then say which isolation the run used - a test that wrote into the user's real
profile is not repeatable, and the next reader cannot tell the two apart after the fact.

The concrete tree on this box - the rundir layout, the global.ini/profile/scene/log/crash paths, the sentinel
location and the launch command - is in the local file.

Three rules the harness and the measurements depend on:

- **The cwd must be the executable's folder** (§4). From any other cwd, `BASE_PATH` resolves to a different
  folder: portable config lands somewhere unexpected and/or data files are not found.
- There is no simple/advanced output-mode split any more: the advanced handler is always built, `[Output] Mode`
  is not read and is removed from the profile on load, and the `[SimpleOutput]` section is swept at the same
  time. Older documents/harnesses that set `Mode=Advanced` are harmless but pointless - the sweep is the
  invariant of §9.5.
- A media source in a scene JSON uses the key `local_file` (not `input`), with forward slashes. Point it at a
  file that actually exists: a missing file encodes to near-black at ~177 kbps and invalidates any bitrate
  measurement.

Three traps make a harness run a false witness, and all three are silent:

- A **second OBS** launched while a gate attempt is running steals the case's log: the harness collects the
  newest file in the portable logs dir, so the case that is live at that moment reads *that* session's log and
  FAILs on evidence that belongs to nobody (the symptom is "N destination(s) reached 'is live' (the log said
  0)" and "no streaming or recording session to measure"). It also steals cores from the delivery metric (§3),
  and the preflight cannot see a launch that starts after its one-second sample. Smoke launches belong in the
  retry gap of the suite runner, not inside an attempt.
- The harness environment (`OBS_PREGATE_*`) is **inherited by every process the shell starts**. A manual probe
  launch that set `OBS_PREGATE_UIPROBE`/`OBS_PREGATE_UISTEPS`/`OBS_PREGATE_ACTIONS`/`OBS_PREGATE_SETTINGS`/`OBS_PREGATE_NOFOCUS` in a
  shell later used to start the suite makes the **case's own OBS** run that probe: its grabs land in the case's
  run, and a `close` step clicks Cancel on the case's Settings dialog - which destroys it before an
  `OBS_PREGATE_SETTINGS` hook armed on a timer can fire, so the case loses its assertions while the log carries
  the fingerprint `pregate-ui armed: N step(s)`. The suite's preflight cannot see this. Launch manual probes
  through the harness's own driver (it sets and removes the variables itself), and clear them in any shell that
  has ever launched OBS before starting a runner; the commands for this box are in the local file.
- **Any variable the app reads is inherited the same way, not only `OBS_PREGATE_*`.** A shell that ran the mock
  renderer with `QT_QPA_PLATFORM=offscreen` - that renderer's own documented invocation - hands that value to
  every OBS it launches afterwards, and the rundir ships only the `minimal` and `windows` platform plugins, so
  Qt aborts inside `Qt6Core.dll` (`0xC0000409`, the failfast class of section 4) **before OBS opens a log**. The
  run then leaves no witness at all: the symptom is a launch that produces no log line and exits
  `-1`/`0xC0000409`, and the visible half is the modal "This application failed to start because no Qt platform
  plugin could be initialized. Available platform plugins are: minimal, windows." Measured 2026-11-30 over three
  probe launches that I first blamed on the fixture profile; the bisect that found it starts from the fact that
  the launch fails with **no pre-gate variable set at all**. `pg_start_obs` drops `QT_QPA_PLATFORM` for every
  launch (the platform is the app's choice, never the runner's); a driver that launches OBS by itself - the
  scratch scripts - carries the same line, and a plugin/DLL version table beside the env dump
  separates this from a broken deploy.
- **A suite run prunes the portable logs dir**, and a review instance writes into that same directory. The log
  of the session a human just ran is often the only witness of the bug being fixed - the report is a feeling at
  the window, the log is what carries its timestamps - and the next `run.ps1` deletes it. Copy it out of the
  portable `config/obs-studio/logs` before starting a suite (a case's own `pg_save_log` names its copy), and
  quote the lines that matter into the plan tree: round 92's stop-after-restart diagnosis survives only as
  quoted lines, its file is gone (measured 2026-11-29).


## 7. History is written once: shape the commits at feature completion, before the gate

Squashing happens when a feature is finished and **before** it is tagged (section 3 step 3), so the runners
build exactly the history that will be published and a mistake never reaches origin as a commit of its own.
Rewriting history that is already published is a separate, deliberate act: only with the user's explicit
go-ahead, and only with the proof chain at the end of this section.

### Shaping a finished feature

- One commit per change that could be shipped on its own, described by one
  PROBLEM/ROOT CAUSE/FIX/VERIFICATION block (section 1). The default boundary is the slice/stage the plan
  documents already use.
- Build slips are corrected inside the commit that contained them (level 0/1 of section 1) - never as a fixup
  commit, and not mentioned in the message.
- When a folded change is **above level 1**, the receiving commit's message grows to cover its reasoning: a
  squash that drops a level-2 ROOT CAUSE has lost information, not just commits.
- A genuine OBS/libobs defect found along the way stays content of its own (level 3), not a fixup: its
  PROBLEM section describes behaviour that exists without the feature.
- Docs/CI-only commits stay separate from program code: the gate exception in section 3 depends on telling
  them apart, and a squash that mixes them forces a build for a comment.
- `SUPERSEDED COMMITS` is listed only when a **published** commit is re-shaped and its SHA is quoted
  somewhere (the CI-pending ledger, crash reports, older plan notes). Folded mistakes are not listed
  at all.

### Iteration rounds: one wip commit per round, squashed once at the end

When the work needs many rounds (the settings page, a dialog layout - the user judges the look, so 10-20
iterations are normal), protect every round with a commit and destroy the wip history before the gate. That
cadence, including the per-round build-and-look, is **§2a's R mode**; the shaping stays at the end.
Commit, do not stash: `git stash push -u` deletes the untracked files before it discovers that it cannot
proceed (section 2), and a commit is the only thing that covers them.

The wip tool takes a message and does four things: it waits out the index lock (a parallel git client - an IDE
git extension, or an agent that batches git calls - creates it), refuses on an unmerged index and while a
rewrite is in flight, stages **everything** including the untracked harness, and makes one `wip:` commit. Each
round then has a real diff: `git show HEAD` says what the round did, `git checkout HEAD~1 -- <path>` puts one
file back, `git reset --soft HEAD~1` undoes a round with the tree untouched. **No `test-*` tag and no push may
exist while wip commits are in the history.**

The tool must ask the **worktree**, not the index, whether the tree is clean. `git add -A` can exit 0 and the
following `git diff --cached --name-only` answer empty while two files are modified, because a parallel git
client rewrites the index between two of its own calls: the index is not a witness that survives one. So the
clean count comes from `git status --porcelain` (staged, unstaged and untracked at once) and the round is
proven by `git rev-parse HEAD` having moved - a round that quietly goes uncommitted is a round with no
protection, which is the whole point of the tool. The script on this box is named in the local file.


Two consequences of the extra commits, both silent if untracked:

- the suite's static case compares against `HEAD`, so with a wip tip it finds no changed files and passes
  vacuously: run it as `run.ps1 -Base <the commit the batch starts from>` (section 3 step 2).
- `git log` of the branch is not the batch. Name the base - `git merge-base origin/<branch> HEAD` - in the
  plan rows and in the CI-pending ledger, and count the batch from there, not from the tip.

At the end - the user satisfied, the local gate green, before any tag - the shaping tool does, in this order:
record `git rev-parse HEAD^{tree}`, anchor the wip tip with a backup branch **and** a tag, refuse a dirty tree,
and run `git reset --soft <base>`: one ref move, no file touched, no sequencer state to clean up (the trap at
the end of this section), the wips collapsed into staged changes. Then stage the final commits slice by slice
and prove the new history reproduces the recorded tree hash before tagging. The round messages are drafting
material for the section 1 messages: a shaping round that is level 0/1 leaves no trace in a message, a level
2/3 fact goes to the plan tree, never to history. The script on this box is named in the local file.

The snapshot tool (§2) is for the states too broken to commit - a half-finished hand edit, a probe experiment.
The scratch tree is gitignored, so a commit cannot protect the plans and the tools the local file names: the
snapshot's file archive is the only copy of those, and it collects them by name.

### Before rewriting published history

- Name the anchor and check whether it is public: `git tag --contains <anchor>` plus
  `git merge-base --is-ancestor <anchor> origin/31.1.2-features`. If the anchor is a **release tag**
  (`31.1.2-betaN`) then everything after it is already published, and publishing the result is a
  `--force-with-lease` push that replaces public SHAs.
- `git log --reverse --oneline <anchor>..HEAD` into the squash-plan file (its path is in the local file),
  together with the proposed grouping, **before** any rewrite. Ask the user to approve the grouping.
- Create both a backup branch and a backup tag at HEAD (`backup/pre-squash-<date>`), and record
  `git rev-parse HEAD^{tree}`. A rewrite with no backup ref is unrecoverable.
- Working tree must be clean (section 2): a rewrite may not smuggle working-tree changes in.
- Check that nothing is already in flight before starting: `Test-Path .git/rebase-merge`, `.git/rebase-apply`,
  `.git/MERGE_HEAD`, `.git/CHERRY_PICK_HEAD`. Starting a rewrite on top of a stale sequencer state leaves that
  state's todo list queued behind the new history, and the next `--continue` replays it.

### Proof, in this order (a squash that changes content is not a squash)

1. `git rev-parse HEAD^{tree}` after the rewrite **equals** the recorded baseline.
2. `git range-diff <anchor>..backup/pre-squash-<date> <anchor>..HEAD` read in full - the only allowed
   differences are reshaping and message text.
3. A local build of the affected target; cheap, and it catches what a tree comparison cannot (a lost file in a
   changed set the tree does not notice).
4. Then re-attach the tags and re-gate: the gate belongs to a commit that no longer exists, so delete the old
   `test-*` tag locally and on origin, create a fresh one at the new tip, and treat the rewritten tip as
   **unverified until that run is green** (section 3) - the `--force-with-lease` branch push happens only
   then. Release tags are never moved; scratch tags whose commits were folded away are deleted.
5. Fix every SHA quoted in the plan tree - those files are untracked, cite commits by SHA, and silently rot
   after a rewrite (the local file names the tool that rewrites them).
6. Close the rewrite by checking the sequencer state is gone: the rebase directories under `.git` must not
   exist. A rebase that was given up on is cleared with `git rebase --quit`, which moves no ref and touches no
   file. Never `--abort` - it resets the branch to the rebase's `orig-head`, i.e. the pre-rewrite history you
   have already published over - and never `--continue` onto a tip that already contains those commits: a stale
   sequencer todo list queued behind a rewritten branch replays on the next `--continue`, and the editor keeps
   showing a rebase that does not exist.

## 8. The Settings UI: probe it in-process, never write a temporary hook

The frontend carries a permanent UI test surface: `frontend/settings/OBSBasicSettings_UiProbe.cpp`, compiled in
and armed only by `OBS_PREGATE_UIPROBE=<dir>` (plus `OBS_PREGATE_UISTEPS=<step-list>`), opened by the
`OBS_PREGATE_ACTIONS` verb `settings@<seconds>`. Unset, it starts no timer, writes no file, logs no line.
**Verb reference, recipes and the meaning of every verdict: `test/ui-probe/README.md`.** Driver:
`test/ui-probe/probe.ps1` (it writes the grabs and a log copy to a directory of the caller's choosing; the one
used on this box is in the local file), viewer: `test/ui-probe/imgscale.ps1`.

Reach for it instead of a screenshot, UI Automation, or an ad-hoc `OBS_TEST_*` block, because the two questions a
settings-page bug poses are only answerable from inside the process:

- `minimumSizeHint()` / `sizeHint()` / `minimumWidth()` name the **constraint** that makes a page wider than the
  dialog; the dump's `WIDE` marks the clipped widget and its `minHint` says what to attack.
- `QWidget::grab()` renders a widget at its **full** size, so a grab of a scroll area's content carries the rows
  the viewport hides - a detail pane 250 px below the fold is in the picture, in every screenshot of a page
  scrolled to the top it is not. `BELOW` marks it, `HIDDEN` marks a widget that is not visible at all.

Rules for working on that dialog:

1. **Extend the probe, do not bolt a hook onto a settings file.** A verb that is missing (a widget class the
   script cannot reach) goes into the probe file, and the same response must update the verb list in that file's
   header comment and in `test/ui-probe/README.md`. A step whose target is absent logs `pregate-ui MISS: ...`
   rather than grabbing the wrong thing, so a probe script cannot silently measure nothing.
2. **A probe-driven change ships with an assertion.** `test/pre-gate/cases/t42-ui-probe-layout.ps1` is the layout
   case: it greps `MISS`, `WIDE` and `BELOW` over the tags it asked for, demands that the probe armed
   (`pregate-ui armed`) and ran its last step (`step: N/N`, not `done`: a script ending in `close` destroys the
   dialog and the chain of step timers dies with it), and requires the grabs to exist and be non-empty.
   Surfaces the case cannot judge are printed as `note` lines - measured, not asserted, on the record.
   **An assertion reads the widget's own channel, and the visible match.** `label:` answered
   `(no text: a QToolButton shows no text of its own)` for a text-only tool button, so the two assertions written
   against its states passed on the tooltip and on the `click:` line — whose text is read *after* the press — and
   the toggle's real wording went unmeasured (round 64; the probe gained the tool-button branch under rule 1). A
   rebuilt region also leaves hidden ghosts carrying the same names (rule 3), so a geometry assertion filters
   `HIDDEN`. A green over a channel the widget does not answer on measures nothing.
3. **A rebuilt widget is hidden, not gone.** `deleteLater()` is deferred by the dialog's own modal `exec()` loop,
   so a replacement leaves the old widgets alive and hidden for the dialog's whole life (that is why
   `RemoveWidgetForDeletion()` hides first). Assert the *hidden* state, never the absence of a widget; `ProbeFind`
   prefers visible matches and prints `no visible match ... reporting the hidden one` when only ghosts answer.
4. **Object names are the addressing scheme.** They are unique by convention, except across the Output page's two
   encoder panes (`encoderDefsList`, `encoderDefView`, `encoderDefEmptyHint` each exist twice). The unnamed verb
   forms (`pick:0`, `row:`, `data::0`, `geom`) resolve inside the tab currently shown, so use `tab:<i>` before
   dumping a tab and prefer the unnamed form per tab; a named lookup takes the dialog's first match. **A widget the probe can measure is a named widget**: a grab
   taken while a page inside a nested `QTabWidget`/`QStackedWidget` is showing is rooted at **that page**, so an
   unnamed page prints `from QWidget ''` and the pixels cannot be attributed to a tab - name every page a nested
   widget owns (measured 2026-11-22 on a `QTabWidget` nested in the Output page: the shown page carried no object
   name, the grab printed `from QWidget ''`, and a case's "the tab page answered when it was named" assertion
   became a tautology).
5. **Respect the settle window.** Steps run 300 ms apart, which is what a properties view or a card needs. A
   rebuild the dialog schedules on its own timer can land later, so put `delay:3000` in front of any state that is
   asserted - a state measured right after a pick can be the transient one (the streaming pane's detail column
   showed the empty-list hint for a pick at ~2 s and the def's fields for the same pick 3 s later).
6. **The run must close itself** (section 3) and launch by the portable/cwd rules (sections 4 and 6); nothing
   outside `scratch/` is written (section 5), and a manual OBS launch during an attempt steals the case's log
   (section 6, last bullet).
7. A new frontend source file joins the target list (`frontend/cmake/ui-settings.cmake`) and is subject to
   section 3a: final newline, no unused parameter, `qsizetype` for `indexOf`/`size()`, no unsigned `>= 0`.
   `s01-static` greps `TEMP-`/`OBS_TEST_` precisely so an inspection hack cannot survive as program code;
   the probe's markers are `OBS_PREGATE_UIPROBE-START`/`-END` and `pregate-ui`, and they pass that grep.

8. **Parse a case file before running it** (the parse-check tool the local file names), and never let the probe
   surface carry a secret. `ProbeText` prints `(hidden: N char(s), …)` for a line edit that says it holds one -
   by `echoMode() == Password` **or** by the `pregateSecret` property the frontend sets, the signal that
   survives the user pressing Show - in the masked and the revealed state alike: the probe writes a log the
   harness collects, copies beside the grabs and quotes in reports, and a measurement that leaks what it
   measured is not a measurement. Pin the secret by its absence - the fixture's known key string must not
   appear in the field's lines - and check a real value's leak with a script that reads it from its home and
   prints only the verdict (the local file names the tool), redacting every occurrence outside that home and
   naming paths and counts only.
   **The step list is one comma-separated string.** The probe splits `OBS_PREGATE_UISTEPS` on `,`; assigning a
   PowerShell **array** to `$env:` joins it with **spaces**, so the probe arms a single step holding the whole
   script, answers `pregate-ui MISS` on it, and every state the case then scores is the state **before** the
   edits - measured 2026-11-29 in `t59`, whose 16/32 red blamed the product while its own log showed the whole
   canvas matrix applied. So build the script with `-join ','` (as `t42`/`t69`/`t71` do) and keep the
   `pregate-ui step: N/N` and the `notmatch MISS` assertions: they are what make this failure a red. **The same join lives inside a script's own `param` block:** a type
   constraint is a permanent property of the variable, so `$Keys = @($Keys -split '[,\s]+')` re-joins the array
   back into the `[string]` as one space-separated value, and `pwsh -File x.ps1 -Keys A,B` hands the two names
   over as an array for the same family of reason - a sweep written that way iterates once, matches nothing,
   reports every name `absent` and still prints its counts as if it had worked. Split into a **new** variable,
   and make "nothing matched" a verdict the script refuses on, never a silent success.
9. **A case script's regex is a string in the file, not in the transcript.** The file-edit tool writes the
   payload literally, so a PowerShell double-quoted pattern needs **one** backslash per regex escape: `\S` is
   the class, and what was written as `\\S` is a literal backslash followed by `S`, which matches nothing. The
   doubled form of an alternation escape is worse than a miss - `"\\s*\\| .*$name"` parses as
   `(<left>) | (<right>)`, and the right branch `.*destAudioCheckRow_a.*$` matches **any** line carrying the
   name, so a shape assertion read a probe `step:` line and called a green tree red. `parse.ps1` cannot see any
   of this: the pattern is valid syntax. The witness is the value the assertion prints - a `checked=''` or `()`
   where a value was expected is a broken reader, not a broken widget, so the message prints the value. Two
   relatives, measured in the same round: a message that interpolates a call **with quoted arguments**
   (`"...row ('$(pg_mtv 'a' 0 'x')')"`) yields `()` - take the value into a variable and interpolate that; and a
   probe field value is quoted with `'`, so an apostrophe inside a string the probe prints truncates the value
   (the VOD refusal read as `the endpoint`) - the words that travel the probe channel carry no apostrophe.

10. **The dialog is measured, not raised.** A suite run shows its windows without activating them
   (`OBS_PREGATE_NOFOCUS` → `Qt::WA_ShowWithoutActivating`, set by `pg_start_obs` for every launch): the probe
   drives widgets programmatically and needs no keyboard, so the dialog stays behind whatever the person on the
   box is typing into, and `t44-quiet-desktop` samples `GetForegroundWindow` across a run that opens the dialog
   to keep that true. Never "fix" a step by adding `raise()` / `activateWindow()` - assert widget state (§9.2),
   not focus. The rule and its reasoning live in §9.10.
11. **A double-quoted string that interpolates a variable immediately followed by a colon is a scope
   reference, not text.** `"$try: pg-wait"` does not print `1: pg-wait` - PowerShell parses `$try:` as scope
   syntax and dies with *"Variable reference is not valid: ':' was not followed by a valid variable name
   character"*. It is a **parse** error, so it does not degrade one message, it takes the whole script down -
   and a case file that cannot parse costs a suite run that reports only `ParserError ... 0 s` and blames a
   line far away (§3 step 2). Write `"${Label}: "` / `"${try}: "`. Measured three times inside one session
   (2026-12-21/22): in `pg_ladder_asks`' label, in a scratch launcher's status line, and in a case message -
   two of the three written *after* the first was fixed, which is the signature of a rule worth stating here
   rather than a typo to forget. The cure for the cost, not only the typo: parse-check the script before
   anything runs it (the local file names the command), which makes the price a second instead of a cycle.


## 9. Design invariants: write the invariant, not the episode

Each rule below is checkable from the tree, has cost a rework more than once, and names the **class of change
it forbids** - that is the bar §0 sets for anything added to this file.

### 9.1 Configuration lives at the scope the UI exposes it

A value the user sets **per destination** must be stored per destination: the card's widget
(`destMtvConfigUrl_<id>`, `frontend/settings/OBSBasicSettings_Destinations.cpp`) persists into that
destination's `service_<id>.json`, and `MultitrackVideoAutoConfigURL()` (`frontend/utility/GoLiveAPI_Network.cpp`)
reads it back. A launch-time flag or a global setting that outranks the card is wrong in both directions: it
makes the card's value unreadable and untestable, and one global address cannot name the several ladders a page
of destinations asks for. **Never add a global override to make a test work** - write the value into the
fixture's destination service file.
fixture's destination service file.

**The settings dialog stages into its own model, and a card reads from it.** `OBSBasicSettings::destinationEdits`
is a separate `StreamingDestinations` from `OBSBasic::Get()->Destinations()`: the endpoint editor writes into the
staged one as the user types, and Apply is what writes the profile a session then reads. Two rules follow.
(1) Every value a card shows is read from the **staged** object. Reading the saved one answers a question about a
stream the user has already left, and it drifts against a widget that reads the staged one: a built-in provider
was picked on the card, and the fetch button stayed disabled under *"This destination carries no provider address
to ask."* while the greyed placeholder beside it - read from the staged service - had already moved to that
provider's address. (2) A state derived from a value the user can edit is **restated on every change of the
fields it derives from**, never computed where the widget is created: a card built once describes the state at
the moment the page opened, and the page's own restatement path (the endpoint editor's `applyFields`, which every
endpoint signal already calls) has to reach the widgets, not only the header line. One read, one owner, all the
widgets that answer that one question - and a test surface that prints both views (the probe's `mtv:` verb) is
what makes the pair checkable instead of plausible.


**A value whose only home is a file the app cannot read is not a setting.** A developer switch read out of
`global.ini` (`EnableCustomServerVodTrack`, the escape that lets a hand-typed endpoint state a VOD copy) read as
`(null)` in a portable session whose file carried the key at line 2 under `[General]` - and the app's own save
emitted that line back, so the file looked like proof the read worked (measured 2026-11-29, three runs, with the
UTF-8 BOM stripped as a control: the writer `os_fopen(..., "w,ccs=UTF-8")` adds the BOM and the reader strips
it). The consequences: (a) a switch with no widget needs **one** reader function, called by every site that
asks - the running model, the dialog's staged copy, the page that shows the row - and three inline
`config_get_bool(App()->GetUserConfig(), ...)` calls are three places that can disagree; (b) the reader accepts
the same key from the **profile's** `[General]` too, because the profile is the file a person and a harness
write and read back with certainty, and a fixture that writes a global file is a fixture that silently tests
nothing; (c) the read's **answer** is logged where it is handed to the model, because "the card shows no VOD
row" and "the session attached no copy" are one sentence for five different states, and §9.14's rule - a
request that cannot be honoured is spoken - binds a switch as much as a field.

### 9.2 The widget is the source of truth for what the UI offers

A field the card does not render is a field the user cannot set, so "the provider sends it" never justifies a
setting with no widget. A UI assertion reads **widget state** (the probe of §8), not an internal value the
dialog may have rebuilt away - and a rebuilt widget is hidden, not gone, so assert visibility, never absence.
- **A control whose visibility is a rule is built unconditionally.** The card build runs at the moment the
  destination is created, and a freshly added destination has **no endpoint at all**:
  `StreamingDestinations::createService` answers null for it (`serviceLookup` → `ServiceSource::None`, logged as
  *"has no endpoint: no service of its own, and it follows no default"*), so every widget built behind that
  null exists only for the cards that already had an endpoint when the page opened. Picking a provider
  afterwards is a **value** edit, and §9.12 forbids the rebuild that would build the missing row - so the
  restatement (`RefreshDestinationLadderState`) sets visibility on null `QPointer`s, the model is healthy, the
  address resolves, the tick is on, and the card shows nothing. Build the row and let the visibility rule own
  the showing; keep a service-object gate only around the line that **dereferences** the object. The gate that
  freezes a card's widget set is a build-time read of anything the user can supply later.


### 9.3 Secrets travel in the request body, never in the URL

The stream key is `GoLiveApi::PostData::authentication`, and the body is logged censored
(`frontend/utility/GoLiveAPI_CensoredJson.cpp`). The URL is logged in the clear - truncated at the path, which
protects a query suffix on the **ingest** URL and nothing else - so a URL that carries a credential leaks it.
Any new provider call: key in the body, URL key-free, and check the probe surface for the value (§8 rule 8).

### 9.4 Provider data is stored and forwarded verbatim

A ladder entry is **flat**, and its `settings{...}` object is passed through untouched: the bitrate is
`settings.bitrate`, `bitrate_interpolation_points` is a **sibling** of `settings`, `meta.config_id` is what the
code appends to the ingest URL as `clientConfigId` (`frontend/utility/MultitrackVideoOutput.cpp`). There is no
top-level `status` on success - `status{result,html_en_us}` is the provider's **rejection** shape. Do not invent
schema fields and do not flatten the provider's shape into a frontend struct: the UI question is **how to show
what `settings` carries**. Before writing a fixture, a URL, a label, or a profile that speaks of provider data,
read the implementation named in §3e.

### 9.5 A retired feature sweeps its keys

When a setting dies, the loader removes the dead key and its section from the profile on load: the simple /
advanced output split is gone, the advanced handler is always built, `[Output] Mode` is not read and is erased,
and the `[SimpleOutput]` keys are migrated/swept in the profile-load path
(`frontend/widgets/OBSBasic.cpp`; `frontend/utility/StreamingDestinations.hpp` documents the "kept in place and
unread" form for keys that are not swept). The profile **is** the interface between runs, harnesses and users,
so a stale key reads as a live setting - removal is not finished until the key is swept, and old documents that
set it become harmless.

**The sweep's test is presence, and libobs's name for it misleads.** `config_has_user_value()` answers "the item
exists in the profile" - its body is `config_find_item(config->sections, ...)`, not "the user changed it this
session", which is what the name reads as. So a sweep that tests it fires on keys read from the profile file, and
when such a sweep leaves its keys on disk the thing to read is the **ordering** (what rewrites that section
after the loader's `SaveSafe`, and whether an early return skips the block), not the test. The gate for the fact
is the case that asserts the on-disk file, never the in-memory config. Measured again the same way in 2026-12-04: a
sentence gated on `config_has_user_value(config, "AdvOut", "RecEncoder")` printed on every session for a key that was
**not in the file at all** - the removed item is what `config_find_item` still finds. Do not build a decision on it
when the question is "did a person set this": read the **value** and compare it, or move the decision to the surface
that wrote it.

**A loader runs before the plugins do, so a migration cannot ask the encoder registry.** The profile's model is
loaded - and its migrations run - ~2 s before `obs_load_all_modules2()` registers an encoder: a pass that refused to
migrate because `obs_get_encoder_type("obs_x265")` was not `OBS_ENCODER_VIDEO` logged at `19:50:42.199` while
`Loaded Modules:` printed at `19:50:44.191` (2026-12-04), and the profile kept the value it was supposed to consume
while the code reported it as "not a video encoder this build registers". So a pass whose **decision** reads the
registry has to be callable from `OBSBasic::OBSInit` after `LogEncoders()` and before `ResetOutputs()` - idempotent,
with the file it writes or the key it consumed as its own marker, and with the file's owner calling `SaveSafe` for a
swept key. Reading rule, the same one this section applies to a getter: check *when* a question can be answered, not
only whether the answer is right.

### 9.6 Lifetime, locks, timestamps

The three libobs invariants bind every feature that touches encoders, outputs and muxers, and they are the
rules of §3b (a create result is **handed over**, never assigned: the entry owns exactly one reference), §3c
(a thread that consumes an encoder's packet queue **never takes `init_mutex`**: snapshot where the lifecycle is
ordered, consume where it is not) and §3d (a producer that restarts its own counter **re-anchors on pts** and
carries the reordering lag; never add the elapsed counter). Their episodes stay with the commits that fixed
each; the invariant is what repeats. **§9.16 is the fourth of this family**: sharing one encoder across
consumers is a lifetime (§3b), a lock (§3c) and a timestamp (§3d) question in every one of those three senses.

### 9.7 Cite the symbol, not the line

This file referenced `OBSApp.cpp:1450` for a macro that now sits at `1490`, and `obs-main.cpp:903`/`1084` for
definitions that moved: file:line citations rot with the next commit. Name the function, macro, member, object
name, CMake target, workflow file, case id, CI run id, compiler flag, or struct field. A bare number belongs
here only when a runner, a header, or a log line prints it.

### 9.8 Configuration keyed by an identifier dies with the identifier

Anything looked up by a string - the agent's model id (local file §G), a service name, an encoder setting id, a
profile name - silently falls back to defaults when the entry for the current id is missing, and an id kept
from a previous state makes every lookup fail. Re-check the config after each change of the identifier, and
read the live source before quoting a number derived from it.

### 9.9 A measurement names its machine

Every rate, latency, bitrate, frame-delivery count, token count and KV size is a machine fact (§0). The repo
keeps the **relation** - "delivery collapses when the box is starved", "a stale binary hides a regression",
"two slots split a warm cache" - and the local file plus the plan tree keep the number and the box it came
from. A number in a repo rule is a number that will be quoted at someone whose machine disagrees.

### 9.10 A harness may only stop a process it can prove it launched

The gate suite, the UI probe and every driver share the desktop with work that is not theirs: the installed OBS
streams the development to a provider while the cases stream into the local ingest, and the browser/office apps
own processes with the same image names the suite uses. Cleanup by **image name** therefore ends a live
broadcast - and a killed OBS runs no shutdown path, so the sweep that "cleaned the box" destroyed exactly the
teardown evidence the cases exist to produce, on a session the suite never started.

The permission is a **fact that points inside the repository**: the executable lives in the tree (the rundir's
`obs64.exe`, which also covers the CEF helpers launched as that exe), the command line names a file the harness
wrote (the run's `mediamtx-run.yml`), or the parent chain reaches a process already owned (the browser children
of our OBS). `pg_owned_procs` / `pg_stop_owned` / `pg_kill_strays` in `test/pre-gate/lib/pregate.ps1` are the
only places allowed to stop a process by lookup; a case stops the `$proc` / `$ingest.proc` handle it launched,
never a name. A process whose path cannot be read (another user's) is foreign: the answer to "is this ours?" is
no, because a false positive here stops someone's broadcast.

Two consequences, both silent if untracked:

- **Ports move, listeners do not.** A port the suite wants may belong to a listener it must not kill, so every
  port is chosen by binding it and written into the run's own copy of the config
  (`pg_rtmp_port`, `pg_api_port` / `pg_api_url`, the generated `mediamtx-run.yml`), and a port that cannot be
  claimed is an error naming its owner - never a kill. A hard-wired port is a port that silently belongs to
  somebody else and makes every measuring case die.
- **The load sample classifies by the same ownership.** A foreign encoder is *not* the suite's family: its CPU
  counts as load and is named on the record. Excusing every process that shares the suite's image names hides a
  live software encode from the preflight, and the delivery metric then scores a starved box as a code defect
  (§3). The suite names what it left running in every case block, so a run next to a broadcast is readable
  after the fact, and the shared-box shape of the delivery cases goes in the CI-pending entry when
  the suite's own loaded-box acceptance was recorded (the flag that buys a diagnosis while a foreign encoder
  owns the cores is named in the local file, and the entry names the load).

- **A helper that stops processes must bind the exclusions a caller names.** A PowerShell function whose
`param` block carries no `[CmdletBinding()]` accepts an unknown named argument into `$args` and runs anyway,
so `pg_kill_strays -ExcludePid <pid>` against the parameterless helper stopped the very process the caller
meant to protect - the portable review instance with its window open on the user's screen (measured
2026-11-22, and the caller only learned because the window vanished). So: the exclusion is a declared
parameter of `pg_kill_strays`, the attribute sits **inside** the function immediately before `param` (before
the `function` keyword it is a parse error, and a parse error in `pregate.ps1` takes the whole suite down in
zero seconds), and an excluded process is named on the record the way a foreign one is - a run that leaves a
live OBS behind has to say so. Generalised: every destructive harness helper declares what a caller may
protect, and a flag it does not know is a bind-time failure, never a quiet widening of what gets stopped.

The desktop is a shared resource on the same terms: **a run may not take the keyboard.** `OBS_PREGATE_NOFOCUS`,
set by `pg_start_obs` for every launch, arms three layers: the process starts `-WindowStyle Minimized` (Qt
applies the startup show state to the app's first window, so the main window arrives as a taskbar button and is
never a foreground candidate); `PregateNoFocusFilter` in `OBSBasic::OBSInit` locks the foreground on every window
show (`LockSetForegroundWindow`, released by the user's next key press - so it is re-armed on each window) and
hands the keyboard back to the window that held it before the show; and the Settings dialog carries
`Qt::WA_ShowWithoutActivating`. **The Qt attribute alone is not enough, do not reduce this to it:** the first
`t44-quiet-desktop` run named the main window and the stats window as steals on a build that had only that
attribute, because a process launched from the foreground process' own child chain is granted the foreground, and
every window created after the first one (a floating dock, the stats window, a modal dialog, a message box a
driver dismisses) activates itself. The harness's own consoles - the per-case process, the `-Background` relay -
start `-WindowStyle Hidden`: 43 consoles that each flash into the foreground are 43 steals.
`test/pre-gate/cases/t44-quiet-desktop.ps1` samples `GetForegroundWindow` across a run that opens a window and a
modal dialog and fails when a window of the launched process holds the foreground, and it demands the
`pregate: no-focus` line in the OBS log, so a green over a binary that predates the flag cannot happen.
`OBS_PREGATE_NOFOCUS=0` is the human escape hatch: the runner drops the variable, the window opens normal-sized, and
activation is the normal one. The app reads the same values (`0`/`off`/`no` = off, `frontend/utility/PregateNoFocus.hpp`),
because the layer arms on the variable's **presence** - so a process launched straight at the executable must carry
the variable **absent** (the review launcher clears it), and an `=0` handed to the child used to lock the foreground
against the person at the desk.

A review launched that way brings one more trap: OBS creates its modeless dialogs (the output timer, the
websocket server settings, a filter or properties panel) **hidden, as top-level windows of the process**, next
to Qt's own message windows (`QTrayIconMessageWindow`, the GDI+ window, the `_q_titlebar` parents, the IME
windows). A placement helper that enumerates the pid's top-level windows and restores/raises them - the shape a
"show the window for the human" step takes - therefore puts empty full-screen rectangles above the person at the
desk and swallows the clicks meant for OBS, on the shared desktop, with no log line anywhere. So: a window tool
raises **the windows a review asks for, addressed by title**, never a window that is not already visible, and
never with the topmost flag - and it hides again what it restored. The tool on this box is named in the local
file. §2a's **R** mode is the shape that drives a review instance: it records the pid it launched, raises by
title, and asks that instance to quit **before** a relink - a rundir launch locks the deployed binaries.

Asking it to quit has a chain of its own, and every link is a wall: **a visible modal dialog refuses the main
window's close.** `OBSBasic::closeEvent` returns while `insideEventLoop` is non-zero - the temporary event loop
a modal dialog runs - and reschedules the close once per second, so a `WM_CLOSE` sent to the main window of an
app whose Settings dialog is open does nothing at all (measured 2026-11-23: the tool sat out its whole 60 s
guard and the rundir binaries stayed locked). `WM_CLOSE` on the *dialog* is not the exit either: it raises
`OBSBasicSettings`'s "Confirm Changes" box, and a message box closed by the window manager answers its
**escape button** - Cancel - which puts the modal loop straight back. So a quit sequence runs innermost-out and
answers each widget on the surface it has: **key events** for a message box (Qt owns one native window per
top-level widget, so no button has an hwnd to click - the arrows move the focus, Return presses: Left onto
Discard, then Return), then the dialog, then the main window - and the tool proves each step by re-enumerating
and printing what is still up, never by assuming the key landed. That path discards a settings edit the user
staged and never Applied, so the round's message says that it did, and the answer to "Save, Discard, or leave
it alone?" is the user's call, not the harness's.



### 9.11 A retired widget must not retire the value its replacement does not produce

When a settings control dies, delete the control and the keys that **nothing reads**. Keep the reader of a value
that is the only way to express a setting until the surface that replaces it exists: §9.5's sweep is for keys
that became dead, and a key the app still needs is not dead because its widget is gone.

The shape that broke (2026-11-21, in a real user profile - the profile and its numbers belong to the batch's
ledger, not here): the Stream tab's expert JSON box was
retired **and its reader deleted in the same change**, with the per-destination track table named as the
replacement - a stage the plan lists as not built (`B10`/`B11`). A destination whose endpoint is hand-typed
carries no provider address, so for it the profile document **was** the ladder. The enablement rule (the ladder
is the switch, §9.1) then found no ladder, `multitrackIds` came back empty, and the session ran as a plain RTMP
stream. The profile kept `[Stream1] MultitrackVideoConfigOverride` - a full provider-shaped ladder, P010 HEVC
120 fps plus x264 60 fps - and the session's entire multitrack output was one INFO line saying the keys "are no
longer read". A session that had previously run three video encoders and delivered six figures of frames
became a single plain RTMP connection, with no refusal and no warning.

Rules that follow:

- If a reader is deleted, the value has to gain a home in the rule that **consumes** it (here:
  `StreamingDestinations::multitrackLadderDocument`, counted by `hasMultitrackLadder`, fed as `custom_config`
  by `PrepareMultitrackSession`), and the log has to name which source armed the behaviour - a session must be
  readable from its log, not from the code.
- A feature that is the **only** way to express a user setting is not retired before its replacement builds.
  The replacement's ledger row is the gate for the retirement, and a plan that says "replaced by X" where X is
  `not started` is a deletion of a user feature.
- Sweep the retired **switch**, never the read **value**: a gate key no widget can set is a feature that stops
  working the moment someone clears it, so `MultitrackVideoConfigOverrideEnabled` goes and
  `MultitrackVideoConfigOverride` stays.
- The regression test names every transport: `t43` arms one destination from a ladder **file** and one from a
  ladder **document**, and proves each on the wire by the ingest's **per-path** track count
- Re-adding a reader for a retired widget's value means reading the **shape the writer wrote**, and giving the
  live source **precedence**. The box stored its document wrapped (`{"text":"<json>"}` — an obs_data of one
  member, read back by `DeserializeConfigText` = `obs_data_get_string(data, "text")`); the reader re-added for
  `MultitrackVideoConfigOverride` read the raw key, so the wrapper reached the provider-document parser, which
  found no `encoder_configurations` — and the engine preferred that document over the provider address the
  destination carries. The multitrack session was refused and the destination streamed as plain RTMP on the
  profile's encoder with the profile's own stream key, while the key the provider hands back
  (`IngestEndpoint::authentication`, logged as "Using stream key supplied by autoconfig") never reached the
  wire. Measured 2026-11-22 on the `twitch_test` profile; the user's report read "some random encoder was used
  and also the wrong stream key", which is what a refused multitrack session looks like from outside.
- A stored override is the ladder only where there is **nothing to ask**. A stored document that carries no
  `encoder_configurations` is not a ladder: it arms nothing and names itself in the log, so the plain-RTMP
  outcome has a witness instead of a silent fallback. Keep the state on the harness surface (`mtv:` prints
  `doc=` and `doc_bytes=`) so the track table that will replace the reader (B10/B11) inherits a witness, and
  `t48-ladder-document-yields` pins the precedence, the wrapper unwrap, and the published key on the wire
  (`[path live/<the provider's key>] stream is available and online, 3 tracks`).
  (`[path live/pregate-a] stream is available and online, 4 tracks ...`). The path is in the log line's own
  prefix, and that is the only binding that separates two publishers: a global first-match regex answers
  whichever session got there first, and it failed a green run.

  whichever session got there first, and it failed a green run.

### 9.12 A card's staged edit restates **in place** — the page rebuild is not a restatement

`MarkDestinationsChanged()` is the destinations page's "something changed" call, and its last act is
`QTimer::singleShot(0, …, RebuildDestinationBlocks())`: it destroys every card and builds them again. That is
right for a **structural** edit (create / rename / enable / destroy / reorder, where the list itself changes)
and wrong for a **value** edit inside one card, for two measured reasons:

- the rebuild builds every card in its **default collapsed state**, so the section the user is working in
  vanishes under their fingers. This is why the ladder's reveal is scored by *layout* and not by visibility
  (a never-shown widget keeps the parentless 640x480): the collapse is a fact about the page, not about the
  widget;
- it destroys the widgets the **next probe step** addresses. A probe script that staged an edit stopped at
  that step (steps 9 and 10 of 11 never ran), so the run scored the state *before* the edit and said nothing
  about the state after it — a green over a measurement that never happened.

So the endpoint editor, the ladder state and the track table restate the same way: write the staged model, then
run the **card's own** closures (`TouchDestinations()` plus the widgets held in `destinationLadderWidgets` /
`DestinationTrackTable`, and `restate_card` for the cost, counts and header line). A new per-card control
follows that rule and leaves `MarkDestinationsChanged()` to the structural edits. `t51` measures it: the probe
chain must reach the last step of its script with no `MISS`, which is what stops the next change from
reintroducing the rebuild behind a passing suite.

The same rule binds the encoder-definitions pane, and there it has a second edge: **a rebuild must never be scheduled by a widget that lives inside the region the rebuild tears down.** The def form's `OBSPropertiesView::Changed` called `TouchDestinations()`, whose last act is a queued `RebuildEncoderPoolPanes()`, and that rebuild recreates the form from the **stored** definition — so the user's edit was erased the moment it was made (the report of 2026-11-24: "as soon as I try to change anything it snaps back to what it was before"), and a freshly built `OBSPropertiesView` emits `Changed` on its own construction pass, so the pane rebuilt once per event-loop turn (measured: 139 property-form constructions in 200 ms in one session's log). Two answers follow, and both are in force for every property form this dialog embeds:

- an edit of the user's **stages into the model and restates in place** — `StageEncoderDefForm` runs the pane's `stageEdits` closure into `destinationEdits.encoderPool()` and sets that pane's `formEdited` — and rebuilds nothing; the construction-time emission of a fresh `OBSPropertiesView` is swallowed by a settle flag, since only on the next event-loop turn can a real edit arrive. There is **no per-form commit button**: the pane's "Apply to definition" and its `encoderDefPending` hint were removed on 2026-12-09, because a second surface that stages the same form is what users read as *"which Apply do I press?"*, while the only commit the page ever had is the dialog's (`SaveSettings` → `SaveDestinationsSettings` → `StreamingDestinations::Save` → `main->Destinations() = destinationEdits`). The rule that replaces them: **a field's signal writes memory, the dialog's Apply writes the profile, and Cancel must still be able to drop everything** — so a new per-def control stages from its own signal and never gains its own Apply;
- the "holds uncommitted work" flag is **per pane**, and the dialog's Apply stages only the panes carrying it (`StagePendingEncoderDefEdits` reads `EncoderPoolPane::formEdited`). The flag used to be a `QLabel` lit on *every* pane by one edit, so Apply staged a pane nobody had touched and wrote that form's numbers as a `settings` object onto a definition that had none — freezing plugin defaults a hand-made def must not carry (`CreateNewEncoderDef` says so, measured 2026-12-09). `ClearEncoderDefFormEdits` runs after the write **succeeds**, never on the refusal path, so a refused Apply keeps saying the edit is uncommitted;
- **what a rebuild clears is the layout it owns, never a container it shares.** `DestinationTrackTable::rebuild()`
  empties its layout with `takeAt(0)` and `RemoveWidgetForDeletion`, which destroys every widget that layout holds.
  When the Tracks section's own body layout was both the table's and the migrated encoder rows', the first picker
  change would have deleted the definition's property form along with the rows — an accident a smoke launch cannot
  see, because the build pass lays everything out and only the *second* restatement clears it. The table now owns
  `tracksTableLayout`, and rows that are not the table's are added to the section body. The class of change this
  forbids: adding a widget to a layout that some `rebuild()` empties.
- **the buttons **inside** a rebuilt region (a def's Copy/Delete, a cleanup sheet's stage) leave the rebuild to the deferred pass, because the synchronous pass destroys the sender whose `clicked()` is still on the stack. The functions they call take a `deferred` flag for exactly that; the header row's buttons, which are built once and live outside the column, keep the immediate pass.

The gate is `t69`'s edit sequence: write the form's Bitrate row through the probe's `field:` verb, read it back (no snap-back), press Apply, and score the new bitrate on the **list row the pool feeds** — plus a count of the property form's build lines, which is the loop's fingerprint.


### 9.13 The encoder reference list is positional, and every destination names a definition of its own

`EncoderRefs::video` and `::audio` are **wire positions** — the array index is the track index, and it is the
order `AcquireSlotEncoders` builds the objects in and `AttachStreamEncoders` attaches them at
(`obs_output_set_video_encoder2(output, encoder, idx)`). There is no representation for "slot 1 shared, slot 2
named". Two rules follow, and the UI has to express them rather than invent a third state:

- a slot that names nothing is **absent** from the list, never a null entry in it: the engine refuses a slot it
  cannot resolve, so a hole is a refused destination, never a silently different encode;
- **a destination always has at least one video track, and the profile's stream encoder is never one of
  them** (the user's call of 2026-12-13, completing decision A). `[AdvOut]/Encoder` + `streamEncoder.json` are
  the **seed** a definition is made from and the legacy home `write()` keeps so a downgrade streams the same;
  no connection is uploaded by them. The subject of the rule is the **track on the wire**, not the length of
  `EncoderRefs::video`: a Go-Live card encodes the provider's renditions, so owning no definition is a legal
  state, and every guard must ask `videoTrackCount(id)` / `ladderVideoTrackCount(id)` — the widest source —
  and never `refs.video.size()`. Measured the same day on a live card with **three** renditions: the
  definition the load pass had seeded could not be deleted — `Remove` disabled, picker head greyed — because
  three sites compared `refs.video.size()` with 1, leaving a reference the session never attaches sitting in
  the pool among the real definitions (§9.16). What enforces it, at every writer:
  `StreamingDestinations::migrateSharedCardsToOwnDefs()` runs on **every** load (idempotent by the reference
  file it writes — §9.5's marker rule), seeds a card whose video list is empty, and **leaves the list empty
  when the ladder arms the video** — a migration that refills what the user just deleted is §9.5's failure
  shape; `OBSBasicSettings::AddDestination` seeds a new card at creation; the card's `Remove` button and the
  picker's head entry are greyed only when nothing else carries the video (**unavailable, stated, never
  hidden** — §9.2), while **every** card shows at least one such row, ladder-armed or not (the user's call of
  2026-12-14, reversing the 2026-12-13 shape that built none under a ladder);
  `StageDestinationTrackRows` refuses an empty list in the no-ladder case only; and
  `AdvancedOutput::ResolveDestinationEncoder` answers a card that names none with a **refusal naming the id**
  — and naming the renditions when it carries a ladder, because reaching that resolver with a ladder means the
  **plain** branch, which cannot upload a rendition.

  The shape this forbids is the one that shipped: a card whose list was empty (created after a one-time
  migration, or emptied through a head entry that named the profile's encoder) ran a whole connection on the
  profile's one encode while its card offered no row to open or edit. A **one-time** migration cannot hold that
  invariant — it stops working for every profile state created after it ran.

A **row that is displayed and a reference that is counted are one fact** (measured 2026-12-14). The 2026-12-13
shape was self-consistent in both halves: a ladder-armed card built no video row *and*
`StreamingDestinations::encoderUse`/`defUsage` ignored its video list, so a seeded definition stayed deletable. What
the user saw at the window was two profiles of **one binary** rendering different Tracks sections — the picker
present where `stream_encoder_<id>.json` existed, absent where it did not — and one profile read as broken. The row
is therefore built for every card now, and the list is counted for every card again, so a definition a visible row
names cannot be deleted out from under it. What the ladder still owns is the **wire**: the fan-out attaches one
encoder per rendition and never reads the list, so the card states on its own face (`…Encoder.Tracks.LadderOwnNote`) that
the named track is what the connection encodes on the routes that DO read it — the Go-Live tick off, no provider
address to ask. Where an address is armed there is no third route: a provider that stays silent through the
fetch retries (`MultitrackVideoOutput.cpp` retries the request three times; the user's call of 2026-12-17)
**refuses** the connection rather than letting it fall through `AdvancedOutput.cpp` onto
`ResolveDestinationEncoder` — the old "continues without its multitrack-video session" plain publish was
exactly the §9.11 unreadable-session shape this closes. A control the wire ignores is spoken, never hidden, and never
removed to dodge the question (§9.14, §9.11).

**A card displays the rendition its picker holds, not every rendition** (the user's call of 2026-12-14, the same day, reversing
round 186's `destTrackRow_<id>_r<n>` loop of `5b3a51f73`). The provider's renditions are listed by the **owned row's
picker**, and a rendition's picture boxes (size, frame rate, scaler, the live tick) open in the detail host under the row
that **names** it — the round-28q interaction (`95d9cc0ea`), which the pool rows never replaced. A row per rendition
displayed tracks the person cannot act on: no picker and no Remove, because the rendition is the provider's (§9.2 — a
control that cannot change anything is not a choice), and showing all of them at once read as the card ignoring the
dropdown. The cost the user accepted with that is stated in the code and on the card: a rendition the picker does not hold
has **no box on the card** — its stored claim still applies (`MultitrackVideoOutput.cpp`'s `ladder_override_for`) and
the encoder-definitions pane still lists it. **The class of change this forbids:** re-adding per-rendition rows to the
Tracks section because "the ladder's tracks are not displayed" — where all three upload is stated by the count line
(`videoTrackCount`, the probe's `video_tracks=`) and by `…Encoder.Tracks.LadderOwnNote`; a row is where a **choice**
lives, and a row with no choice in it is the §9.2 thing again. This display question moved twice in one day: settle
the next attempt at the window, before writing a third shape.

**The card's section set is closed: Service, Tracks on this connection, Connection, and the Go-Live submenu inside
Service.** What a card uploads is not a fifth section. The box titled "Upload bandwidth" (retired 2026-12-15) named
one row of the fourteen it held — the own-encoder tick, the definition's whole property form, the audio override,
the provider's ladder answer and the service's bitrate ceiling all sat behind its chevron — and its summary line
printed the card header's total a second time. Every one of those rows is a fact about the encodes that produce the
tracks, so they are Tracks rows, and the cost sentence closes that section below them (`owner:` asserts the parent
and the slot, `t42` asserts both). The class of change this forbids: a new card section whose content another
section already states, and in particular re-creating a bandwidth/cost section "to make the number easier to find"
— the number is on the card's header line and, with the mark that says which encodes it is, at the bottom of
Tracks. The two rules that make the retirement safe rather than a deletion are the ones this section exists to
enforce: a row is deleted only when another surface states its fact (§9.11 for a value, §9.2 for a control), and
the swept keys are the ones whose **last** reader went with the box.

`StreamingDestinations::videoTrackCount(id)` is the **one** count — the greatest of the tracks file,
`EncoderRefs::video` and the ladder's renditions (the session obeys the ladder where both exist, so the widest
source is the one on the wire), floored at 1 because a connection with no video track is not a stream and the
floor only reports a card the load pass could not seed (no codec in `[AdvOut]`) — read by the card's line, the
probe's `video_tracks=` and `t51`'s `1,1,2,2` sequence, and by every guard the bullet above names.
The sequence is the readable form of this rule: the table's first add click names slot 1, and only the second
asks for a second track. A fixture that hand-writes the reference file sees the same shape (`t50` writes two
entries and gets `3 tracks (H264, H264, MPEG-4 Audio)`).

### 9.14 A number the user edits is a promise the engine keeps, and the gate measures the wire

Every field a card, a pane or a dialog exposes has to reach the encoder or output that runs it, and the case
that pins it has to read the **delivered effect**, not the call that asked for it. A setter whose value the
creation path ignores is worse than a missing field: the UI states the number, the profile stores it, the log
quotes it and the stream carries something else - and no check ever fails. Measured 2026-11-23: a def's
`width/height/framerate/gpu_scale_type` were editable (`destDefWidth_<id>`) and stored verbatim while
`CreateDestinationVideoEncoder` and `AcquireSharedEncoder` applied **the profile's** `AdvOut/RescaleRes`, so a
def that named 720p60 encoded at the canvas - and the case that shipped shaped defs (`t50`) stayed green,
because it counted tracks and not the picture.

The check for work in this area, in order:

- name the **consumer** of the field before its widget is built - the function that reads it into the live
  object - and if there is none, the widget is the thing that must not be built;
- gate it on the artifact the consumer produces: the ingest's per-path track list, ffprobe's
  `codec_name,width,height,r_frame_rate` of the live path, the muxer's header - not on a log line the same
  function prints about its own intent (the log line is for reading a session afterwards, `t53` asserts both);
- keep **one mechanism per computation** when two paths can produce the same object: the frame-rate divisor is
  `EncoderShapeFrameRateDivisor`, called by the plain path and by `MultitrackVideoOutput`, so one rendition
  cannot be two frame rates depending on which path built it;
- say out loud when a request cannot be honoured (the above-canvas warning): a silent clamp teaches the user
  that the number is decorative.
- **An outbound provider call is a cost the page budgets, and a typed field arms it at its commit.** A ladder
  request leaves this app and lands on somebody's service, so how many of them one edit produces is a code
  property, not the provider's problem. A keystroke path that arms a re-arming debounce dials the provider in every
  pause of a long typed value: measured 2026-11-30 on the stream key field, ten config requests for one key typed
  at the window, and the user named the price - "may cause that we run in a rate limit or get temporarly banned".
  The rule the card's claim rows already followed is now the rule for every field of a card: a **pick** arms
  immediately (one signal is one whole value) and a **typed** field arms at `editingFinished` - the Enter press, or
  the keyboard leaving it, which is the click outside. Staging the model and restating the card stay per keystroke;
  only the request waits. The automatic ask then carries two belts a **press never runs** (a person asking is
  allowed to ask): a claim identical to one already answered is skipped, and asks of one card are floored -
  a held ask re-arms the card's own timer for the remainder, so the tail of a burst dials and is not lost. Key the
  comparison, the preview invalidation and the skip on one **signature of the claim** (`constructMultitrackClaim`
  plus the live canvas, hashed - the key goes into the hash and is stored nowhere, AGENTS 9.3). Two ways to get
  that wrong, both measured the same day: keying on the whole **request body** never fires, because the body
  carries machine telemetry - `capabilities.memory.free` differed between two commits of one unchanged key
  (26763264000 vs 27729039360); and clearing the fetched preview on "a field moved" blinks a real count away for
  an edit that moved nothing, so the invalidation reads the same signature. The witnesses are `mtv:` `asks=` /
  `last_ask=` / `ask_held=`, driven by the probe's `type:` (write, no commit) and `text:`/`unfocus:` (the commit):
  a burst that leaves `asks` where it was, a commit that moves it by one.

### 9.15 A connection's UI state machine is bound to the output that is started — per connection

Every connection of a session carries a set of **signal homes**: `starting`, `start`, `stopping`, `stop` (and
for an extra destination, `reconnect`/`reconnect_success`). The object they are connected to must be **the
object `obs_output_start()` is called on for that connection**, and the same object recorded in that
destination's runtime entry (`StreamDestinationRuntime::output`). The whole session UI hangs off those four
signals: `OBSBasic::StreamingStart()` sets the runtime to Live, logs `Streaming destination '<name>' is live
(N of M enabled destinations up)`, arms the Stop control, the tray entry, the status-bar row and the stats row,
and starts the elapsed-time title; `OBSBasic::StreamingStop()` is the way back. A connection whose signals sit
on an object that never starts leaves the user with a stream they can watch on the platform and cannot stop:
measured 2026-11-23 on a real Twitch Go-Live start with one destination — live on the platform, 141061 frames on
`rtmp multitrack video` over twenty minutes, OBS frozen at "Connecting" with a dead Stop control, and the
session came down only because the app was closed.

The change class this forbids: introducing a connection shape whose output object is produced somewhere other
than the handler's `streamOutput` member — a session, a muxer wrapper, an output owned by a subsystem —
**without** re-homing the signals and the runtime record on it. E6 gave the extra destinations that treatment
(`StartDestinationOutput()` wires the session's output and sets `runtime->output = stream->output`) and left
the primary path reading the old member, so a multitrack primary never reached `is live` while every case that
covered it stayed green. `BasicOutputHandler::RetargetPrimaryConnectionSignals` is the one home, called on
every start, and `primaryConnectionIsSession` says which object it is.
- **The per-connection list is walked by every per-destination action, so a retired connection must leave it.**
  `AdvancedOutput::extraStreams` is the list the stop/restart/kill actions and the session's live-count walk, and
  `StartDestinationOutput` adds an entry on **every** connection — including a restart inside a live session. An
  entry that stays behind after its connection came down sits **in front of** the live one, and an action that
  answers at the first entry naming the destination stops nothing for that destination, permanently: measured
  2026-11-29, a destination restarted at 07:44:46 reached `is live`, and the Stop clicks of 07:46:08 and
  07:46:17 printed `stopping the connection of streaming destination '…'` and stopped nothing, while the card
  sat in "stopping" and the stream kept uploading. So: retire the dead entry where the next one is made
  (`StartDestinationOutput` disconnects its signals and nulls its pointer — never from the stop signal whose
  `data` *is* the entry), and let the actions select by the **liveness flag** the connection's own stop signal
  clears, not by the raw `OBSOutput` the entry carries: for a multitrack connection that pointer names the
  session's output, which the session destroys, so "is it non-null" is a read of freed memory. The gate is
  `t75-stop-after-restart`, and it scores **pre-quit** wire snapshots — a quit closes every connection and would
  satisfy a closure check for free.


Two consequences:

- `OBSSignal` connects through `signal_handler_connect_ref`, so a signal home **holds a reference** to the
  object it points at. When the connection's output dies with its owner (a session output does), the home has
  to be released once the stop report has been handed to the frontend
  (`ReleasePrimaryConnectionSignals`, called from `OBSStopStreaming`) — a held reference keeps the output
  registered into `obs_free_data()`, which is §3b's crash shape with the encoder plugins already unloaded.
- The harness may **not** excuse a missing liveness marker by judging only the wire. The ingest proves the
  bytes; the widget proves the user can act on them, and both are gateable. `t57-multitrack-primary-live` pins
  the primary's `is live` line, the `==== Streaming Start/Stop ===` markers, the witness line naming the object
  the connection runs on, and the stop report's state name — never `connecting` — beside the ingest's track
  count, so a fix that only prints log lines cannot pass and a wire-only case cannot hide a deaf UI. The
  inverse shape (a session that reports live and publishes nothing) is already on the record for `t16`; a
  session is scored from both ends.



- **A session-level state has one owner, and it computes the answer from the live set.** The "is a stream
  running" answer (`streamingActive` plus the `streaming_active` the frontend API exposes) is what
  `OBSBasic::ResetVideo()`, the close and profile-switch guards, the status bar and the websocket ask. Written
  from **one caller's** view — "the primary stopped, and some extras are still up" — it is left **true forever**
  when the primary's stop lands before the last extra's, because no extra's own report touches it. Derive it
  (`StreamingActive() || ActiveExtraDestinations() > 0`) and call that derivation from **every** place the set
  can shrink. Measured 2026-11-23 with four connections (primary's stop first, three extras still
  `stopPending`): the app then refused every video-mode change, so a `1280x720@30 → 3840x2160@60` Apply wrote
  `BaseCX=3840`/`FPSCommon=60` into the profile and kept rendering 720p30 — and the Go-Live request reports the
  **live** canvas by design (`GoLiveAPI_PostData.cpp` reads `obs_canvas_get_video_info`, overridable only by the
  card's own size/FPS claim), so the provider was asked for, and gave, a 720p30 ladder that matched the picture
  that was really encoded.
- **A refusal of a user-visible setting is spoken**: a log line, plus the message label of the dialog the user
  is standing in. The `OBS_VIDEO_CURRENTLY_ACTIVE` return of `OBSBasic::ResetVideo()` had **no witness** — no
  log, no message, no `Settings changed` annotation — so the setting looked applied (the profile carried it, the
  Video tab displayed it) while the running app ignored it. §9.14 covers the refusal path too: a number that is
  silently not honoured is a number the user learns to disbelieve.


- **A per-destination connection is built by the per-destination prepare phase, and every path that starts one
  must run it.** The phase that turns a destination's ladder into a session sits in the **session's** start
  (`AdvancedOutput::SetupStreaming`'s `multitrackIds` loop → `BasicOutputHandler::PrepareMultitrackSession`, which
  sets `StreamDestinationRuntime::multitrackSession` and `multitrackActive`), and the connection builder
  (`AdvancedOutput::StartDestinationOutput`) serves a session **only** when that pair is already set. So a
  destination the user adds to a session that is **already up**, restarted through
  `OBSBasic::RestartDestination` → `AdvancedOutput::StartDestination`, takes the plain branch: the profile's shared
  encoder, one audio mix, the profile's ingest, no ladder asked — while its card carries one. This is §9.15's
  new-shape class one step further out: a **session-scoped setup** consumed by a **destination-scoped start**.
  The marker is `StreamDestinationRuntime::multitrackPrepared` — "this session's prepare has answered for this
  destination" — set when the destination is handed to the prepare, cleared when the session ends, carried by
  `OBSBasic::RefreshStreamRuntimes` beside the session it protects, and consulted by the restart path, which asks
  for that destination's ladder and builds the connection from the answer. Two consequences of that shape: the
  answer arrives on the GUI thread seconds after the request, so the continuation must prove its handler is still
  the live one (`AdvancedOutput::alive`, cleared by `~AdvancedOutput`) and that the connection is still wanted
  (the `Preparing` state — the user's own stop moved it); and the plain publish of a destination that carries a
  ladder is **spoken** in the session log, because a silent plain connection over a card that names a provider is
  the §9.11 unreadable-session shape.


### 9.16 An encode session is shared only by bitstream identity, and a shared set has more than one owner

One hardware encoder object is one encode session (NVENC/AMF/QSV cap the adapter - the 13th session on a GeForce
dies at `NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY`), so a ladder costs one session per video rendition per **unshared**
destination. `MultitrackEncoderPool` (`frontend/utility/MultitrackEncoderPool.{hpp,cpp}`) is the one place that
decides sharing. Its unit is **one rendition (one rendition)**, and a rendition's key is the **sharing identity**:
codec/type, width and height, the frame rate (with the canvas-rate divisor the rendition's rate claim computes),
the **keyframe interval** (`keyint_sec`, else `keyint` frames, else the plugin's default), the canvas **UUID and
geometry** (not a per-session canvas index), and the effective colour format; for audio the track settings, the
mixer and the system format. The quality knobs - bitrate, preset, profile, b-frames, lookahead, multipass, tune,
rate control - are deliberately **out** of the video key, so the consumer that creates the encoder sets the
bitrate and preset of the shared rendition and every later consumer uploads that one: the ladder's per-destination
quality numbers are traded against the adapter's session budget. That trade is the user's call of 2026-11-24, and
it is what makes the arithmetic work - 15 encodes -> **7** sessions, where the full-settings identity gave 11.

- **The frame rate and the keyframe interval are in the key, and they are load-bearing.** 720p60 and 720p30 of
  the same codec are different bitstreams (the encoder's own rate, the GOP measured in frames, the muxer's
  timescale), and a 2 s GOP and a 5 s GOP differ in the grid the muxer's keyframe-alignment check keys on.
  Dropping either from the key deduplicates streams that are not the same stream.
- **The key also carries `gpu_scale_type`, and a `shared` ladder override must supply it — that is how a shared
  encode silently stops being shared.** Measured on the user's session of 2026-11-29: two cards' 720p60 rows,
  both overridden to the **same** def in `shared` mode, both `obs_qsv11_v2`, same size, same rate, same
  `keyint`, same NV12/709/Partial — were encoded **twice**, because the provider's rows carry different scale
  types (`OBS_SCALE_BICUBIC` on one card's row, `OBS_SCALE_BILINEAR` on the other's; the mixes print
  `scaling: Bicubic` vs `scaling: Bilinear`) and `rendition_identity` puts `gpu_scale_type` in the key while
  `apply_ladder_override` replaces only `type` and `settings`. The scale type is a real bitstream fact (one
  encoder has one mix and therefore one scale operation), so the field stays in the key; what has to move is
  **whose** value a shared rendition carries - a shared override's def supplies the scale type the way it already
  supplies the codec and the settings, or the def's `shared` promise is broken by the provider's document.
  The symptom at the window is the expensive part: the destination that should have **joined** pays a hardware
  encoder **create** it did not need (a QSV create measured 0.8-1.2 s of app-wide stall, gate `t76`), and every
  connection already running gets a frame gap while it lasts.
  **The same rule covers the colour trio.** `format`, `colorspace` and `range` are in the key, they are
  **top-level row fields** (not `settings`), and the provider sends them per card - so two cards of one rendition
  whose rows name different colour are two encodes, and the sharing audit of 2026-11-29 found the trio to be the
  one component of the key with **no lever at all**: `apply_ladder_override` replaced only `type`,
  `gpu_scale_type` and `settings`. A `shared` def supplies the trio now - it already carries it, because staging
  a provider row into a def stores that row's `format`/`colorspace`/`range` - resolved through the same tables
  `ApplyEncoderShapeSize` reads (§9.14's one mechanism), applied to the rendition **before its identity is computed**,
  and named on the create/join line beside the row value it replaced. A def that names a field leaves the row's
  value alone: "unset" is never a silent default, and the encode count is the witness either way.


- **The frame-sync view is per consumer, and libobs completes it at start.** Each connection owns one
  `obs_encoder_group_t` and names it on its outputs (`obs_output_set_encoder_group`); the renditions it created join
  that view as **owned** members through `obs_encoder_set_group`, which is what the view's readiness counts. A
  rendition it did not create needs **no frontend membership work**: `obs_encoder_start_internal` registers the
  consumer's view with `inherited = !first` - the consumer that starts an encoder owns the view, a consumer that
  joins an encoder already producing is anchored by that owner, and the keyframe request on that path is what
  makes the joiner decodable. So there is no ordering to get right between connections, and a fan-out that
  prepares every destination before starting any of them (the normal case) shares. `obs_encoder_group_add_shared`
  is the API for a member that must be **counted** by a view that is not its owner's - not for a joining
  consumer; a frontend that calls it on a not-yet-producing encoder refuses its own connection (measured
  2026-11-24: the primary's RTMP output starts asynchronously, so at the next destination's start the shared
  encoders were not active and the fan-out refused to stream - a self-inflicted deadlock the API made easy).

- **Sharing is a lease, never a second creation.** The first consumer of a key creates the encoder object and
  their frame-sync group; every later consumer joins those same objects. The pool owns them, a consumer holds a
  lease, and a lease is released **after its output stopped** - releasing while an output runs destroys the
  encoder under it. A consumer that does not share the stream's lifetime (the stream dump) takes its **own
  consumer id** (`…#dump`): one consumer's teardown must never destroy encoders another is feeding.
  The lease must be returned by a teardown that **always runs**, not by an event posted to a queue: releasing from
  a consumer's `stop`-signal handler through `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` covers a
  user-initiated stop and loses every object when the app is **closed with the session live**, because the queue is
  never drained - the pool then holds the objects for the life of the process and `obs_free_data()` reports them
  (`N encoder(s) were remaining`; 16 of them, measured 2026-11-23 on a three-destination ladder session closed from
  the window's X, with no release line in the log at all). So the release belongs in the consumer's destructor -
  which runs on the main thread, inside the main window's teardown, before `obs_shutdown()` unloads the plugins -
  and a queued release is only an optimisation on top of it. Gate: `t64-quit-with-live-ladders` (quit with three
  ladder destinations live: every set torn down, zero `were remaining`), next to `t63`'s stop-then-quit order.
  Under per-rendition keys a session holds **one lease per rendition**, so every release and re-key path walks the list: a
  live apply that moves one rendition's shape re-keys that entry alone and rewrites the key in **both** the session's
  and the stream dump's lease lists - a lease naming a key the pool no longer holds is a consumer that is never
  removed, and an entry with a consumer left on it is never freed.
- **Sharing granularity is a user-visible cost, and the provider is not deterministic.** Whole-ladder keying (the
  S1 shape) shares only byte-identical ladders, and destinations whose canvas claims differ never have those:
  measured 2026-11-23, three Twitch cards (claims 4K60 / 2048x1152@60 / 4K60) produced **15 video encodes over 11
  distinct rendition identities** on an adapter that grants 8 sessions - four renditions encoded twice - and the user's
  report read "no nvenc reuse, burning all the sessions with identical encodes". The audio set shared fine,
  because a track's identity carries no ladder. Two **identical** Go-Live requests 86 s apart returned **different
  ladders** (2560x1440 hevc, p5/bf2/7500 vs a 1080p-only p6/bf3/6000 ladder), so byte-identical ladders across
  independently fetched destinations are luck, never a design assumption - which is why the unit is the rendition and
  must never go back to the ladder. Therefore: `rendition_identity` is the single source of the rendition key, a ladder
  fixture never assumes the provider answers twice the same way, and the gate is `t65-overlapping-ladders` (two
  ladders agreeing on 2 of 3 renditions: 6 rendition requests -> **4** video encoder objects, 2 renditions uploaded on a shared
  encode, the fan-out's before/after totals).
- **The log names the sharing once per connection, not once per rendition.** A rendition key is a JSON identity, and a
  session of three destinations on a five-rendition ladder is 15 pool events: those sit at `LOG_DEBUG`
  (`poolEventLevel`), while the per-connection summary - `destination 'x' encodes C video encoder(s) for its M
  rendition(s) and uploads J rendition(s) on encodes a connection before it made` - and the fan-out's session totals stay at
  info. The user's words of 2026-11-24: "we are trying to find out and fix why we share a lot less nvenc session
  than anticipated, not to log everything to the logfile". A gate that asserted the removed duplication sentence
  would reward noise instead of sessions, so `t65` asserts the arithmetic and the **absence** of that sentence.

- **A live apply that would change a shared set's identity is refused, and the refusal is spoken** on the card
  (§9.14): the set's bitstream is what the other consumers are encoding. A single-consumer set is rekeyed after
  the apply, because it has nobody to break.
- **Readiness is per consumer view, not per encoder.** On the libobs side a frame-sync group is a **consumer
  view**: one encoder serves several (`obs_encoder_start2`, `obs_output_set_encoder_group`,
  `obs_encoder_group_add_shared`). A joining view counts only its **own** members - an inherited member is already
  running, so counting it leaves the view's `num_encoders_started` below its `encoders.num` forever and its
  `start_timestamp` never lands, which drops every frame of the new session. `packet->group` is the **delivering
  view**, and keyframe alignment, the interleave gate and the muxer key on it, never on
  `encoder->encoder_group` (the primary group is one of the views, not their owner). The per-view
  `num_encoders_started` is also what resets one view's `start_timestamp` while another consumer keeps running,
  which is what lets the owner restart; §9.6's timestamp contract binds every view of the encoder.

The gate for the whole chain is `test/pre-gate/cases/t63-shared-ladder-encoders.ps1`: three destinations on one
ladder must produce **three** encode sessions and not nine, three ingest paths each carrying the full track count,
and a teardown with no `were remaining` line. The count is scored on the wire (the ingest's per-path track list)
and in the fan-out log's "before/after sharing" pair with its distinct-set count - not on a widget, and not on the
encoder names alone.

### 9.17 A borrowed buffer keeps its owner

`obs_data_get_json()`, `obs_data_get_json_pretty()` and their `_with_defaults` twins return **`data->json`**: `obs_data_get_json_internal` in `libobs/obs-data.c` frees its own cache, stores `data->json = json_dumps(...)`, and returns that pointer. The caller therefore holds a **borrowed** buffer that the `obs_data` releases on its next `get_json` call and at `obs_data_destroy` — the right code is `std::string copy = obs_data_get_json(data);` and **no release at all**, which is what every other frontend site already does.

Both releases are wrong, and the fork shipped one of them at three sites. `bfree()` on that pointer is a cross-allocator free (jansson's `malloc` against the header `bmalloc` wrote — the comment in libobs's body, *"NOTE: don't use libobs bfree for json text"*, is a warning about exactly that), and it dies as `STATUS_HEAP_CORRUPTION` `0xc0000374`, a failfast, so **no OBS crash report is written** (§4 names that exception class) and the Event Viewer gives only a module and an offset. `free()` is no better: it leaves `data->json` dangling, and `obs_data_destroy` frees it a second time — that AV surfaces far from the call, in `~EncoderDef` inside the pool's `std::vector` at the settings dialog's destruction (crash reports 2026-11-24 13-33-07 and 13-36-06, on the page that edits encoders).

The rule generalises past references: §3b says read the **getter's body** before wrapping it in an auto-release wrapper, and the same read decides a buffer's release — what a getter allocates it may hand over, what a getter **stores** it owns. A heap corruption detected asynchronously is a search for the last writer, not for the crashing frame; when one line is copied into a third site, fix the class (grep the pattern) and put the contract where the next reader has to read it.

**The mirror image: a buffer a function is *handed* is released on every exit path, the early returns included.** The four send wrappers in `plugins/obs-outputs/rtmp-stream.c` (`send_packet`, `send_packet_ex`, `send_packet_start_ts`, `send_audio_packet_ex`) take ownership of `packet->data` — a hand-built sequence-start/-end tag whose bytes `obs_parse_*_header` or `bmemdup` allocated (`bfree`), or a real frame that is a referenced `encoder_packet` (`obs_encoder_packet_release`) — and every one of them opens with `if (handle_socket_read(stream)) return -1;`, the dying-socket path. That return released nothing, so **each send abandoned while the connection died left its bytes live**: `bnum_allocs()` counts live libobs-allocator blocks (`libobs/util/bmem.c`; the `Number of memory leaks:` line `frontend/obs-main.cpp` prints at exit is that counter, **not** the CRT's), so the count is literally the number of abandoned sends. The box's own log census says who pays it: of 199 session logs, 130 report `0`, and every nonzero one is a session whose connections died — 1-3 on the stream/recording-cycle and restart-in-a-pending-stop cases, 12 on a three-destination session stopped and then quit, 31 on the same shape quit with the connections live. `release_send_packet(packet, is_header, is_footer)` is now the single owner, called from the success tail **and** from the early return. Two rules follow: in a function that owns something, read **every** `return`, not only the tail; and a leak count in the log is a gateable signal — a case that streams into a socket it then closes measures abandoned sends, which is why the count belongs in the case's notes (`t75` prints it) and why an owner that frees on one path only is invisible to a clean-ingest gate.

**`da_resize(da, 0)` does not release the array — `da_free` does.** `darray_resize` in `libobs/util/darray.h` ends in `darray_ensure_capacity`, which returns at once when the requested size is within the current capacity: "clear the queue" written as `da_resize(q, 0)` sets the count to zero and leaves the allocation live, and the queue's buffer is released only by `da_free` (which zeroes the struct, so a later `da_push_back` works). Measured 2026-11-29: `obs_x264_flush_queue_free` — the re-emit queue the live-resize/FPS re-open machinery (this file's §3d flush) fills — cleared that way on destroy, so every x264 encoder that had queued in-flight frames kept one block (2560 B = 64 slots × 40 B) alive to the end of the process; the exit count of `t15` went 3 → 0 and `t16`'s 3 → 2 when destroy switched to `da_free`. Reading rule, the same one this section applies to getters: **read the callee** — `da_resize`, `da_reserve` and `darray_ensure_capacity` are capacity calls, never frees, and a queue's destructor is the place that proves it.


### 9.18 A box layout's overlap is a minimum-size overflow, and an explicit minimum beats every policy

When a row of a settings column paints on top of its neighbours, the layout is not the suspect: a `QBoxLayout`
never overlaps siblings — it **overflows** when the sum of the items' minimums exceeds the container, and the items
placed after the grown one land inside its rect. So the reading is each item's minimum in the probe's geometry dump
(`t69`'s `geom:` pair, asserted at 0), never the paint order.

The pin that hides is the **explicit** minimum. `qSmartMinSize()` takes an explicit `minimumSize` before any policy
and clamps the hint by the maximum, so `setSizePolicy(..., Expanding)` cannot undo a `setMinimumHeight(formHeight)`.
That is the shape `CreateEncoderPropertyView` leaves behind: it calls `setScrolling(false)`, and
`OBSPropertiesView::RefreshProperties` ends with `if (disableScrolling)
setMinimumHeight(widget->minimumSizeHint().height())` — the full form becomes the view's minimum, **re-applied on
every refresh**, and the same function resets the policy to `MinimumExpanding` (whose contract makes `sizeHint` the
minimum) and calls `adjustSize()`. Measured 2026-11-24: a 430×360 NVENC form in a 379 px column overflowed 9 px on
the `t69` fixture and ~54 px on a real ladder profile — the report read *"make a copy and delete, they still clip
over the color range box"*, and the covered field was unreadable while the buttons were unclickable. Four
consumer-side attempts from round 60 (stretch factor, `Expanding`, invalidate+activate, a queued re-activation)
moved nothing, which is the signature of an explicit minimum.

The fix is the **container**: give the widget the width and the height its content needs, and let the surface that
scrolls be the page's own. On the encoder-def pane that means the property form leaves the side column and sits
**under** the defs list (`QSplitter(Qt::Vertical)`, the list at a floor, the detail column at the full pane width —
measured: form `713x345`, the NVENC ladder row `713x434`, every field painted). A scroll area inside a fixed-height
column is a box inside a box, and it gets judged as one, twice: *"the area with the settings where you added the
scrolling is too tiny"* (answered with a 240 px floor), then *"the scrolling now clips again. Can't you just remove
the scrolling completely and move the encoder settings under the encoder definition box?"*. Spend the prose budget
the honest way in the same direction: a multi-sentence attribution line shows its identifying sentence plus a named
disclosure toggle (`encoderDefAttributionMore`), because the block above a form *is* its height budget. Gate:
`t69`'s two pairs (form↔buttons, buttons↔reason line) at 0 overlap, **and** the form's rect at least its
`sizeHint` — a rect shorter than the hint means a viewport came back.

Where a consumer-side override is all that is left (the widget cannot move), the shape that works is the scroll
area's own contract, **re-asserted on `PropertiesRefreshed`** because the refresh is what re-applies the pin and a
field with a trigger binding — the colour-range combo — runs it under the user's finger: `setScrolling(true)`,
`setMinimumHeight(0)`, `setSizePolicy(Expanding, Expanding)`, the widget added with a stretch so it takes the slack,
and one `activate()` at the end of the build so the state is true on the pass that placed it and not on the next
paint. Bound any explicit minimum added there by the content (`qMin(content, floor)`), and expect the neighbours'
numbers to move — they are the budget. That is a fallback, not the answer: it is what the two rounds above were,
and it bought one report of "too tiny" and one of "clips again".

Two consequences. A **shared builder's intent is not the consumer's**: `setScrolling(false)` is written for the
advanced-output splitter panes, which grow and want every field visible — the builder is right, and stays right
once the consumer stops putting the form in a hole: stacked, the explicit minimum the builder sets *is* the height
the layout has room for, so no consumer-side line is needed at all. And shrinking the form moves the cost onto its
neighbours, so the block above it *is* the height budget (the ladder profile's column gave the form 123 px for 360
px of content because the attribution block took 90): the number is what the next geometry round spends, and
§9.14's rule — say it out loud when a request cannot be honoured — applies to a scroll area too, which is why the
vertical bar of `VScrollArea` stays visible.


**Placement is scored by layout order, never by rect.** A `QBoxLayout` places its items in the order they were
added, so "is X under Y" is a property of the layout, and the probe answers it with `layout:<name>`
(`layout: <tag> '<parent>' #<index> <class> '<name>' visible|HIDDEN`, the index counting **within one parent**,
because a card section's body is a plain widget whose own layout holds the rows). A rect comparison cannot
answer it on a destination card: a `DestinationSection` collapses its body, and a widget hidden by its parent
keeps the geometry of its last open layout — measured 2026-11-29, a row added directly after the box it follows
reported a top 354 px below that box, and the assertion blamed a layout that was right. So a placement gate
dumps the named section and compares indices of the same parent, and the widget whose order is measured has to
carry an object name (`destUploadSection_<id>`, `destServiceSection_<id>`, `destGoLiveSection_<id>`), since an
unnamed one prints under its class name and cannot be addressed. The related rule: a row that belongs to a
feature is relocated by **take-out-and-add of the registered widget** (`removeWidget` from its first host,
`addWidget` to the feature's section) — the card builder keeps the widgets, the object names and the staging
connects, and the moved row keeps the visibility owner it had (`RefreshDestinationLadderState`), which is what
made the debug-overlay row's move to the GoLive submenu a two-line change.

### 9.19 An initial widget state is not a transition: write the state's visible consequences by hand

`setChecked(v)`, `setCurrentIndex(i)`, `setText(t)` and friends fire their signal **only on a change**, so asking a
control for the value it already holds fires nothing — and any consequence of that value that is installed by a
`connect` (or by the control itself) never runs for it. A collapsible that starts **shut** is the shape that shows
it: `setChecked(false)` on an already-unchecked `QToolButton` emits no `toggled`, so a body hidden by
`toggled → setVisible` stays visible, and if the arrow is set *literally* one line later the widget reads as closed
to the eye, to the probe's `checked=` field and to a `setOpen(false)` call, while its content keeps its rows laid
out. Measured 2026-12-01 in `DestinationSection` (`frontend/settings/OBSBasicSettings_Destinations.cpp`) after the
round that flipped the class default from open to shut: the report was *"the text of cards … is shown even though
they are collapsed according to the arrow"*. The code that shipped was consistent **before** the default flipped —
which is what makes this class of defect invisible to the change that reveals it, and why a default flip is not a
"cosmetic" change.

Therefore, for every widget whose state has more than one visible half (a body plus an indicator, a section plus a
summary, a field plus its warning line):

- **one private writer** applies the whole visible state (`applyOpen(bool)` here: body visibility **and** arrow
  together), so the halves cannot disagree;
- the **constructor calls it** with the state it just set — construction is not a transition, so the connect
  cannot describe it;
- the **public setter calls it unconditionally**, next to the `set*` on the control, so a "stay in the state you
  are already in" call is honest rather than a silent no-op (the setter is idempotent; double application on a
  real change costs nothing);
- and the **gate asserts both halves in one case** — for a collapsed section, `checked=False` **and** a body row
  reported `HIDDEN`; for an open one, the inverse. An arrow assertion alone and a body assertion alone were each
  green over this bug; only the pair fails.

The same trap has a second face in the harness: a driver that sets a widget to the value it already carries sees
**no** signal, so a step that expects a restatement (a preview, a re-fetch, a rebuild) has to change the value or
call the restatement, never re-`click:` the same state and read the old answer.

### 9.20 A setting's truth is the layer that consumes it: a default is also a display, and a tag is two tags

- **A registered default is also what the form stands on.** `obs_data_set_default_int(settings, "color_range",
  VIDEO_RANGE_PARTIAL)` does two separate things, and a cure that reaches only one of them leaves the feature
  half-fixed: it supplies the value `obs_data_get_int` answers with (which libobs must not mistake for a user
  choice, the `has_user_value` gate of §9.14), **and** it supplies the entry `OBSPropertiesView` shows when
  nothing was written. A plugin that registers a concrete value for a key it never reads therefore **displays a
  decision nobody made** while the encode follows the video mode - measured 2026-12-06, every QSV encoder form
  stood on `Rec. 709` / `Partial (Limited)` over a 601/Full canvas while its P010 cells proved the encode was
  correct the whole time, because the plugin takes its range and matrix from the mix it is fed
  (`obs-qsv11.c`: `params.VideoFullRange = voi->range == VIDEO_RANGE_FULL`). So a colour census of a plugin is
  **two reads**, not one: does it *read* the key, and does it *display* the key - and the honest registered
  value for a key the plugin has no opinion about is the enum's `*_DEFAULT`. Score it on the widget, never on
  the wire: the wire is already right in this defect, which is what makes it survive a suite. `color_format` is
  the deliberate exception on both sides - a plugin's own P010/NV12 default is how a 10-bit delivery is asked
  for at all, and gating it silently drops every P010 mix.
- **A recording carries its colour twice, from two pieces of code, so a gate reads the layer the fix moves.**
  The container's Colour/colr element comes from the mix (the video-io's `video_output_info`); the bitstream's
  comes from the value the plugin hands its own codec context (the SPS VUI, the AV1 sequence header's CICC).
  Measured the same day: `obs-ffmpeg-av1.c`'s raw `obs_data_get_int(settings, "color_space")` reached only the
  codec context, so a cell that read the container's stream fields was **green over the defect it was written to
  catch** - the muxer was already tagging from the mix. The same reading rule as §9.14's, one stage further
  down: name the consumer of the value, and measure what *it* produces. And where a layer carries no record at
  all (`unknown`, `unspecified`, an extracted elementary stream with no VUI), say so on the record rather than
  calling the two layers a contradiction - "no tag" is not "a wrong tag", and a file that contradicts itself is
  a finding only when both halves actually spoke.


### 9.21 A file the app identifies by a key inside it is addressable only by that key

`OBSBasic::RefreshSceneCollectionCache` builds the collection map from the **`name` member of the JSON**, and
falls back to the file's stem only when that key is empty; the insert is `try_emplace`, so on a collision the
**first file the directory walk reaches owns the name and the other becomes unreachable** — it gets no map entry
at all, and every lookup by name (`--collection`, `[Basic] SceneCollection`, `GetSceneCollectionByName`) answers
with the winner's *path*. A hand-copied collection is therefore not a copy of a scene set, it is a second claim
on the original's identity, and the app never says so: no log line, no dialog, no error — a session that "loaded
`review-twitch`" and showed one scene was reading `liveshape-probe.json`, while the file the harness had just
written with 41 scenes sat in the same directory never opened (measured 2026-12-10; the witnesses were the
unopened file's unchanged mtime next to the *other* file's quit-time mtime, and the absence of the new scene
names from the log entirely).

The rule generalises to every fixture that is made by copying a file rather than by asking the writer to make it
— the same shape covers `service_<id>.json`, `encoders.json` and the profile directories. **A profile directory is
named by `[General] Name=` inside its own `basic.ini`, not by the directory** (measured twice: 2026-12-13 and
2026-12-14 — a copied profile whose `Name=` still carried the original's text made the app create `<requested>2`
beside it, load `Destinations='(null)'` and model zero cards, while the launcher's read-back proof printed the four
identity keys as asked; the 2026-12-13 note concluded "only use app-created profiles", which is the wrong lesson —
the app created `r190tebcopy22` for a directory it had itself created one launch earlier, because overwriting
`basic.ini` moved the name again). So: copy the directory **and rewrite that key in the same step**, then prove the
identity from the running side — the log's `loading the model of profile '<x>' (dir '<x>')` with a non-null
`[Streaming] Destinations=` and a card count greater than zero. So:

- **a copied fixture rewrites the key that names it**, in the same step that copies it — a fixture that does not is
  a fixture that may be shadowing the file it was copied from, and shadowing it *silently for both*;
- **the file name is not evidence of what a session loaded.** Prove the identity from the running side: the
  artifact the load produced (a grid row count, a widget, the file's own quit-time rewrite — OBS writes back only
  the collection it loaded, so its mtime names the file), never from the argument passed on the command line;
- when a count disagrees between two witnesses (the log said 31, the grid said 41), read **which object each one
  walks** — `OBSBasic::LogScenes` enumerates the tree widget at one point in `LoadData`, the grid reads the model
  after it settles, and only the second is the state the user sees (§9.14's rule against gating on a line a
  function prints about its own intent).

### 9.22 A command lives on the surface whose state it changes: two docks, two orders

The Scenes dock's tree and the Scene Grid dock hold **two different orders of the same scenes**, and each is
persisted by its own key of the collection file: the tree's is `scene_order` / `scene_layout` (written from
`SceneTree::SaveLayout()`), the grid's is `scene_grid_manual` — the scene UUIDs in the order the person dropped
them — beside `scene_grid_mode` (written from `SceneGridList::ManualSceneUuids()`). A control therefore belongs to
the surface whose state it changes, and a toolbar that carries **another dock's `QAction`** is not tidiness: it is
one order with two faces, and the person who presses it watches the other dock move.

That is what shipped. `OBSBasic.ui`'s `sceneGridToolbar` added `actionSceneUp` / `actionSceneDown` — the **Scenes**
dock's commands, auto-connected to `OBSBasic::on_actionSceneUp_triggered` → `SceneTree::MoveSceneDown`. While the
grid was only a projection of the tree there was one order and the sharing was harmless; the moment the dock gained
its Manual list, the arrows under a grid with an order of its own were reordering the tree (report of 2026-12-10:
*"it reorders them also in the scene tree dock even though I never clicked anything there"*). The shape to keep:

- **the widget owns its state edit** — `SceneGridList::MoveCurrentSceneUp/Down` (one body,
  `ReorderCurrentScene(qsizetype)`, because the four near-identical reorder bodies of `SceneTree` are exactly what
  produced the null-parent crash of 2026-12-10) reads and writes `manualUuids` alone and emits
  `manualListChanged()` like the three list edits, and
  touches no scene, no tree row and no selection;
- **the dock owns its command** — `OBSBasic::SetupSceneGridToolbar` takes the tree's pair out of that toolbar and
  puts the named `sceneGridUpAction` / `sceneGridDownAction` in their place; the Scenes dock's row and Edit ▸ Order
  keep the tree's pair untouched. It is built **after** `SetupSceneGridContextMenu()`, because both end in the one
  writer and that writer dereferences the menu's five actions;
- **the one writer states what each arrow can do** — `RestateSceneGridMode` greys the two where the view has no
  order of its own and puts the reason on their tooltip (the All view is the tree's projection, so its order is
  edited in the Scenes dock) — §9.2 and §9.14 read together: unavailable rather than inert, and spoken.
- **the sharing cuts both ways, and the test is what the command *changes*, not what it looks like.** The Scene
  Grid's `+` was the Scenes dock's folder-aware menu button cloned into the grid on the reasoning that two
  neighbouring docks must not offer two different `+`s — and a folder is a row of the tree, so that row offered a
  command whose result the grid cannot display (§9.2). The dock's `+` is now its own `QAction`
  (`sceneGridAddAction` → `AddSceneToGrid`), which creates a scene **and** puts it in the grid's list, because the
  Manual view shows only what that list holds and a press that produced an invisible cell is the §9.14 lie. The
  gate tells the two buttons apart by the object behind the glyph: `[Add Scene]{ah=icon-plus}` (an action this dock
  owns) against `[]{ah=-}` (a created button with no action) — a case that counted five buttons could not see which
  of the two the first one was, which is how the clone passed a suite for two rounds.

The class of change this forbids: **wiring a `QAction` into a dock's toolbar or context menu when it mutates state
another widget owns.** And on the test side, a gate that measures only the surface it pressed: independence is a
relation, so `gridmove:` prints **both** orders around one press (`grid=A->B` **and** `tree=A->B`, `moved=`,
`tree_moved=`), `gridmode:` prints the grid's own `list=` beside the mode and the arrows' `*_enabled=`, and
`t92-scene-grid-order` asserts the pair live and then in the two persisted keys — whose end state is deliberately
**two different orders in one file**, because a fixture that ended with the two agreeing cannot tell independence
from coincidence.

### 9.23 A press selects; only a released click activates

Both surfaces that show scenes follow their selection, and `QAbstractItemView` sets the current item **inside
`mousePressEvent`** — long before a drag could begin. So every mouse gesture that ended up choosing a scene and
every gesture that ended up *moving* one answered with the same switch on the way down: dragging a scene to another
place in the Scenes list while a stream was up put that scene on air (`OBSBasic::SetCurrentScene` →
`TransitionToScene`, and the session log printed `User switched to scene` for a gesture whose whole purpose was
housekeeping), and opening a scene's context menu cut the preview under the cursor. The comment at the tree's
`clicked` handler — *"Only mark scene active on left-click"* — is why this read as handled for years: `clicked`
fires on the release, and the line behind it (`MarkSceneActive`) only records last-used for sorting. The activation
lives on the other wire, the press-time one, in `onItemSelectionChanged` (the tree) and in `OBSBasic`'s
`currentItemChanged` lambda (the grid).

The rule and its five consequences, all of them measured on 2026-12-10 and all of them in
`frontend/components/PressGesture.hpp` + the two widgets' `mousePressEvent`/`mouseMoveEvent`/`mouseReleaseEvent`:

- **Suppress the activation, never the selection.** Qt's `InternalMove` drags **the selection**: a view whose
  press-time selection was suppressed has nothing to drag and cannot reorder at all. The highlight stays Qt-native;
  what is deferred is what the application *does* with it, behind one accessor (`ActivationPending()`).
- **One threshold, borrowed from Qt:** `QApplication::startDragDistance()`, compared per axis exactly as
  `QAbstractItemView::mouseMoveEvent` does. Two thresholds put a dead zone — or an overlap — between the highlight
  and the activation.
- **Classify at the event the view is guaranteed to see: the release.** A drag's release lands where the finger
  stopped, a click's where it started, and a release is never filtered away — while a pointer-move that carries no
  button need not reach a `QAbstractScrollArea` viewport at all (measured: the grid classified from a posted move,
  the tree classified nothing until its release did). The verdict is therefore kept one step past the release
  (`LastWasDrag()`), so a caller can read what the widget decided rather than what it had decided *so far*.
- **Disarm where the drag ends, not only at the release.** During a real drag the drag manager holds the pointer and
  the view is not guaranteed to see the release that ends it; a flag left armed would then stop the surface
  activating anything, forever — a worse defect than the one the guard fixes. `startDrag()` (and the grid's own
  `StartCellDrag()`) marks *and* drops the gesture when it returns.
- **Activate the item the press landed on, not the current index.** `currentChanged` does not fire for a press on
  the item that is already current, and after a rearrange the highlight is left sitting on the dropped row — which
  is exactly the row the person clicks next to make it live. A release that waited on the signal would leave that
  scene unreachable by any amount of clicking.
- **Before removing an activation, find who consumes it.** The right button can stop switching scenes because the
  scene menu takes its subject from the cursor position (`SceneTree::SceneNameAt(pos)` / the cell under the point),
  not from the current row. Where a consumer *does* read the selection, that consumer has to be moved to the
  position first — otherwise the menu starts acting on the wrong item.

A new hand-started drag carries its identity **in the payload**, not in `QDropEvent::source()`: that field is filled
by Qt's drag manager alone, so an event posted at a viewport — the only way any drag on these docks has ever been
driven or measured — has none (read the deployed `qevent.h`: no public `QDropEvent` constructor takes a source). The
grid's cell drag is a private MIME type plus the widget's address for that reason, which is also how `DropOnly`'s
original promise (*nothing leaves the grid by dragging*) survives the grid gaining a drag of its own.

The gate is `t93-click-vs-drag` with the probe verbs `scenegesture:` / `gridgesture:` (§8): a click must switch, a
rearrange must not, a right-click must not, and each line carries the widget's own `pending_mid=` /
`drag_classified=` / `target_match=` beside the outcome — because `switched=no` is the same reading for a guard that
works and for a wire that was never connected (§8 rule 2). The app's own `User switched to scene` count is the
second channel: four choosing gestures owe four lines, four non-choosing ones owe none.

### 9.24 A themed toolbar glyph belongs to the action, not only to the button that paints it

OBS recolours a toolbar glyph with a stylesheet rule that matches the `class` property — `.icon-trash`,
`.icon-filter`, `.icon-up`, `.icon-down`, `.icon-plus` in `frontend/data/themes/Yami.obt`, each one a
`qproperty-icon: url(theme:Dark/x.svg)`. Two facts about that mechanism are not obvious from either side of it, and
both cost a round:

- **A stylesheet reads the object it polishes.** For a toolbar entry that is the `QToolButton` Qt created for the
  action, never the `QAction`. `OBSBasic.ui` declares the hook on the **action**
  (`<property name="class">icon-trash</property>` on `actionRemoveScene`), so the declaration is inert and the
  button paints the monochrome `:/res/images/minus.svg` the form shipped. That is the report of 2026-12-10 — *"the -
  of removeselecteditem and the open scene filters button … are black instead of white"* — and the reason the `+` of
  the same row looked fine: it is a created `QToolButton` carrying the property itself (`CreateSceneAddMenuButton`).
  Grep the `.ui` and every hook is there, correctly spelled; the file is where the key is written and the widget is
  where it has to exist.
- **Putting it on the button is necessary and not sufficient.** `QToolBar` watches `QAction::changed()` and re-copies
  the **action's** icon onto its button (`QToolBarPrivate::_q_actionChanged`), so any restatement of the command —
  `setEnabled`, `setToolTip`, `setText` — restores the dark glyph. The grid's two arrows are restated by
  `RestateSceneGridMode()` on every mode and list change, so they measured `bl=254` at startup and `bl=0` after the
  first scene drag, with the `class` property still sitting on the button; the two buttons whose state never moves
  stayed bright, which is what let this read as "some icons are black" instead of a rule.

The shape that holds is `ThemeToolbarRow` (`frontend/widgets/OBSBasic_Scenes.cpp`): it reads the hook **off the
action** — so `OBSBasic.ui` remains the one place that says which glyph a command wants, and no code path invents an
icon name or a theme path — sets it on the button, re-polishes the button, and **hands the resolved icon back to the
action**, which is what makes the toolbar's own re-sync copy a themed icon from then on. Re-run it on
`OBSApp::StyleChanged`: each sheet resolves the hook to its own file, so a hand-back taken under one theme is a dark
glyph under the next.

The gate reads the pixels and not the source (§8): `mainlabel:` prints, per toolbar entry, `al=`/`bl=` (the mean
luminance of the opaque pixels of the icon as the action carries it and as the button paints it) and `ah=`/`wh=` (the
hook on those two objects), and `t94-scene-grid-add-button` demands every glyph bright **after a drag** — the step
that strips a button-only theme. `al=254 bl=254` beside it is what separates the durable fix from the fragile one;
`al=0 bl=254` is the state that shipped for a round and looked correct at rest.



### 9.25 A popup is opened by a **click**, never by a press — and the press belongs to the keyboard

A widget that opens a popup (a combo list, a menu, a dropdown panel) from inside its own `mousePressEvent` breaks
two things at once, and neither is visible to a harness that only posts a press:

- **the press is what takes the keyboard.** `QLineEdit::mousePressEvent` → `handleMousePress` → `setFocus`; a
  subclass that handles the press for its own purpose and `return`s without calling its base leaves a field the
  person cannot type into, and the release does not repair it. Call the base and do your own work **around** it.
- **a popup shown while the button is still down eats that button's release.** Qt positions the list with its
  current row under the cursor, and the release of the same physical click is delivered to the popup - so one
  click both opens the list **and** chooses the row under the pointer. Every state the row derives from that
  selection then restates, and to the person it reads as the control acting on its own. Decide in the press
  (only the press knows whether the visit already had the focus or a list up), **act in `mouseReleaseEvent`**.

Measured 2026-12-13 on the headroom row: enabling a resolution override, Apply, then clicking into the box made
the `(auto)` mark vanish and took the keyboard away (`focus_after_press=no focus_after_click=no` while the field's
own counter insisted it had opened the list). The gate's old `:click` step passed because it posted only the press:
**a press is not a click** - a probe gesture must send the release too, to the widget the window system holds at
that point (`QApplication::widgetAt(global)`), or it measures a gesture no hand performs.

Witness discipline, because `Qt::Popup` visibility is unreadable from a run that never raises its window (9.10): the
widget records its own decisions in properties (`propHeadroomPressHandled`, `propHeadroomOpenArmed`,
`propHeadroomReleaseSeen`, `propHeadroomReleaseArmed`, `propHeadroomOpenedOnClick`) and the gate asserts those;
whether the list then appeared is printed as the note beside the verdict (8 rule 2 - assert the channel the widget
answers on). `release_seen`/`open_armed` are the pair that separates "the field decided not to open" from "the
harness lost the release" - without them a synthetic-gesture failure and a product failure read identically.

The class of change this forbids: any press handler that opens a popup/menu/list, swallows a press to do something
else, or relies on a click's release arriving at the widget the press started on.

