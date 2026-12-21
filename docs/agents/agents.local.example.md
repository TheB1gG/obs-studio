# The local file: what to rebuild on a new machine

`AGENTS.md` is the repo's rules. Everything it must **not** contain - a path, script, build directory, distro
name, port, drive letter, credential source, or a measured machine number - belongs in `AGENTS.local.md` at the
repository root. That file is not in the repo (`.gitignore` line 2, `/*`, ignores every un-negated root entry),
so on a fresh clone it does not exist: **copy this file to `AGENTS.local.md` and fill in the values below.**

Why the split exists: a rule that cites a machine-local path is a rule that points at nothing after a clone,
and a rule that cites Windows-only behaviour is noise on a Linux box. `AGENTS.md` states the goal; the local
file states the command.

## What belongs in the local file

Fill each row; where you have no equivalent, write "none here" and the reason, because a blank in the local
file is the signal that the repo rule is running unguarded.

| # | value | what `AGENTS.md` needs it for | how to find it on your machine |
|---|---|---|---|
| 1 | build directory + configuration | §3 step 2: "build the affected target" | `cmake --list-presets`; the directory you configured (this box: `build_x64/`, RelWithDebInfo) |
| 2 | deploy/rundir path | §4, §6: where the built app and its `data/` live | the build dir's rundir (this box: `build_x64/rundir/RelWithDebInfo/`) |
| 3 | launch command **and** cwd | §4: data files resolve relative to cwd on Windows | your shell's spawn form; on Windows cwd must be `bin/64bit` |
| 4 | portable-mode paths | §6: `BASE_PATH`/`CONFIG_PATH` roots | `frontend/OBSApp.cpp` and `frontend/obs-main.cpp` define `BASE_PATH` per OS (`".."` on macOS/Linux, `"../.."` on Windows) |
| 5 | the gate suite runner | §3: the pre-tag gate | `test/pre-gate/run.ps1` + `test/pre-gate/README.md` (tracked); on a non-PowerShell box say so and record how the gate is covered instead |
| 6 | suite wrappers: blocking launch, patient re-run, parse-check | §3: "a run that dies in a second must cost a second", "parse a case before spending a run on it" | write them for your shell; keep the semantics, name them in the local file |
| 7 | CI polling + job inspection | §3 steps 5 and 9: poll between steps, read jobs not the run conclusion, prove a macOS skip had no runner | `gh run list`, `gh api`, or REST with a token - record the command and the token **source**, never the token |
| 8 | the Linux parity build | §3a: gcc `-Wextra` + `CMAKE_COMPILE_WARNING_AS_ERROR` must pass before tagging | any Linux able to run the `ubuntu-ci` preset: a distro, a container, a second machine. Record its name and the recipe's location |
| 9 | ledger files | §3: every committed-but-ungated commit is listed; §3a: the exceptions are written down | pick a path inside the ignored scratch tree and use it consistently (this box: `scratch/plan/CI-PENDING.md`, `THROUGHPUT.md`, `CI-NOTES.md`, `SQUASH-PLAN.md`) |
| 10 | the snapshot tool | §2: must cover untracked files, must not touch the worktree, must refuse a dirty index | implement per OS; the requirements are the rule, the tool is yours |
| 11 | wip / shape tools | §7: one wip commit per round, collapsed once before the gate | same: semantics in the repo, script local |
| 12 | format tools + the formatter version | §3a: `check-format.yaml` pins clang-format 22 | `clang-format --version` must match the workflow; record the local binary |
| 13 | shell hygiene for harness env vars | §6: the probe environment is inherited by children | your shell's unset/clear command |
| 14 | the agent's own model endpoint | §0 pointer only | the local endpoint URL, its config files, and the audit script that checks them against the server |
| 15 | the box's load profile | §3: gate runs need an idle machine | name the current CPU hog (this box: a CUDA inference server), and the flag that marks a run "accepted on a loaded box" |

## What must NOT move to the local file

- Anything a GitHub runner enforces (compiler flags, the format job, the four required legs, the tag schema).
- Anything a code reader can verify in the tree: libobs lifetime/lock/timestamp rules, the design invariants,
  object names, file lists, CMake target lists.
- Any rule phrased as a goal. "The gate suite must pass with every SKIP explained" is a repo rule; the name of
  the script that launches it is local.

## Check the result

After filling it in, prove no repo rule dangles:

```sh
grep -o 'scratch/[a-zA-Z0-9_./-]*' AGENTS.md | sort -u          # must be empty
grep -oE '[A-Za-z0-9_/.-]+\.(ps1|py)' AGENTS.md | sort -u       # must be empty, except tracked test/ paths
```

Then confirm the local file names a real file for every entry:

```sh
grep -oE 'scratch/[A-Za-z0-9_./-]+' AGENTS.local.md | sort -u | while read f; do [ -e "$f" ] || echo "MISSING $f"; done
```
