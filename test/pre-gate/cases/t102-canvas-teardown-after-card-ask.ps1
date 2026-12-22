# t102 - the canvas the destinations page borrows has to come back (AGENTS 3b, 9.17; the round-F leak).
#
# PROBLEM, as it shipped: every session that opened Settings > Output and then closed **for real** ended with
#   `1 canvas(s) were remaining` / `Number of memory leaks: 1`. The log census of this box read it on 4 of the
#   last 4 such sessions (2026-12-21 02:42, 02:45, 02:48, 03:07); every session that never opened the page ended
#   at 0. Debt item (5) in scratch/plan/MODE.md had it written off as "unreproduced" - that reading came from
#   runs which had to be **killed** (a visible modal refuses the close, AGENTS 9.10) and so printed no ledger
#   at all. A run that never came back through obs_main is not a clean shutdown (§3 step 2).
#
# CAUSE: OBSBasicSettings::DestinationSharedByCards took `obs_get_main_canvas()` - whose body is
#   `return obs_canvas_get_ref(obs->data.main_canvas);`, a NEW reference - into a raw `obs_canvas_t *` and
#   returned without releasing. One leaked reference per call, always to the same object, which is exactly why
#   the census reads a constant 1 rather than N. It is reached from the card's own restatement: every video
#   track row and every picker item on the page is composed by
#   `DestinationEncodeLine(*def, DestinationSharedByCards(*def))`.
#
# WHY THIS CASE IS THE GATE, AND WHY IT ASSERTS THE PATH RAN: the harness could not have caught this. libobs
#   prints the census as `<tab><N> <type>(s) were remaining` with #type - the name of whatever registry it is
#   freeing - and pg_check_shutdown matched only `output|encoder|service`, the three upstream has. The fork's own
#   canvas registry was therefore exempt by omission; that closed list is gone (test/pre-gate/lib/pregate.ps1).
#   A zero leak count on a session that never reached the leaking function would be the same kind of green, so
#   the case first proves the function ran: the probe's `find:` line prints the picker's current text, and that
#   text exists only because DestinationSharedByCards composed it (AGENTS 8 rule 2 - assert the channel the
#   widget answers on). Then, and only then, the ledger: no `were remaining` line of ANY name, and
#   `Number of memory leaks: 0` from the closed session's own log (§2a step 4 - the target is 0).
#
# The quit is honest on purpose: the dialog is closed by the probe (`close`, which drops the staged edits) a step
#   and a half **before** quit@ fires, because a visible modal refuses the main window's close and the refused
#   close never comes back - that is the shape that produced the killed runs above.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't102-canvas-teardown-after-card-ask'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t102'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# One video definition named by **both** cards: the encode line the card states is then a shared one, which is
# the branch of DestinationSharedByCards that walks every staged card (the loop the leaked reference outlives).
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-a", "label": "1080p60 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 60, "denominator": 1 },
      "settings": { "bitrate": 6000, "rate_control": "CBR" } },
    { "id": "def-c", "label": "audio opus", "kind": "audio", "type": "opus_encoder", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 160 } }
  ]
}
'@

$profile = 'pregate-t102-canvas'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	'{"version": 1, "video": ["def-a"], "audio": ["def-c"]}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	'{"version": 1, "video": ["def-a"], "audio": ["def-c"]}')

# Both cards ask their provider: card a follows the profile service, card b owns its file, so the address goes
# where each card reads it (AGENTS 9.1 - a per-destination value has a per-destination home; AGENTS 3e - it is
# the service setting, taken verbatim, never a global override). The host does not answer, and that is the state
# the pre-fix census leaked in: the ask still queues, the card still restates, the canvas still gets borrowed -
# a provider that answers is not needed to reach the reference that was never handed back.
foreach ($f in @('service.json', 'service_b.json')) {
	[System.IO.File]::WriteAllText((Join-Path $dir $f),
		'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-a",' +
		'"multitrack_video_configuration_url":"https://ladder.test/api/v3/GetClientConfiguration"}}')
}

# The step budget is the quit's deadline, and it has to survive a loaded box: measured on this run the 300 ms
# chain slipped to ~2.5 s per step (a game emulator owned most of the cores), so the chain is six steps and quit@ asks
# for t+75 - long after the close, and long before the runner's patience. A quit that fires while the modal is
# still up is refused and never retried (§9.10), which is what the killed 04:14/04:16 runs came from.
$steps = @(
	'page:output',
	'delay:3000',
	'find:destTrackPick_a_v0:attr-a',
	'find:destTrackPick_b_v0:attr-b',
	'mtv:a',
	'close'
) -join ','
$stepsRun = 6

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@4,quit@75'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't102-canvas'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't102-canvas-teardown-after-card-ask'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

# The shutdown ledger, asserted first and by the shared checker - which since this case was written reads the
# registry name out of the line instead of matching three names, the omission that hid this leak.
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe ran its whole script: a chain that dies early scores the state *before* the edit, and a step that
# found no widget prints MISS rather than measuring the wrong thing (AGENTS 8 rules 1 and 2).
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed, so the page was walked in-process'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") `
	'the probe ran its last step (a chain that stops early leaves the later state unmeasured)'
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) "every step found its widget ($($misses.Count) MISS line(s))"

# The path ran, or the zero below is vacuous. Two independent witnesses that the cards restated: the page asked
# its provider (the ask is what schedules the restatement), and each video-track picker answers with the text
# that only DestinationEncodeLine(*def, DestinationSharedByCards(*def)) composes.
$asked = $text -match 'the page queued [1-9][0-9]* provider ladder request'
pg_check $asked 'the page queued at least one provider ask, which restates every card'
$attrA = @([regex]::Matches($text, '(?m)^.*GEOM attr-a .{0,80}destTrackPick_a_v0.*x264.*$'))
$attrB = @([regex]::Matches($text, '(?m)^.*GEOM attr-b .{0,80}destTrackPick_b_v0.*x264.*$'))
pg_check ($attrA.Count -eq 1 -and $attrB.Count -eq 1) `
	"both cards' track pickers carry the attribution line the leaking function composes (a=$($attrA.Count) b=$($attrB.Count))"
foreach ($m in [regex]::Matches($text, '(?m)^.*GEOM attr-[ab] .*$')) { pg_say "  note  card attribution: $($m.Value.Trim())" }

# The regression, named rather than left to the shared checker alone: this is the line the census printed for
# four straight sessions, and the registry's own name is the whole finding. Unanchored on purpose - every line of
# this file carries a `HH:mm:ss.zzz: ` prefix, so an ^\s* anchor here matches nothing and the assertion would
# read a clean zero off a broken reader (verified against the pre-fix session log of 2026-12-21 02-52-20: the
# anchored form matched 0, this form matches 1, and the closed list the checker used before matched 0).
$canvas = @([regex]::Matches($text, '(\d+) canvas\(s\) were remaining'))
pg_check ($canvas.Count -eq 0) "the main canvas came back: no 'canvas(s) were remaining' line ($($canvas.Count))"
$anyRemaining = @([regex]::Matches($text, '\t(\d+) (\w+)\(s\) were remaining'))
pg_check ($anyRemaining.Count -eq 0) "no registry held an object into obs_free_data ($($anyRemaining.Count) line(s))"
$leaks = [regex]::Match($text, 'Number of memory leaks:\s*(\d+)')
$leakCount = if ($leaks.Success) { [int]$leaks.Groups[1].Value } else { -1 }
pg_check ($leakCount -eq 0) "the closed session's own log reads Number of memory leaks: 0 (was $leakCount)"

pg_verdict 't102-canvas-teardown-after-card-ask'
exit $global:PGCODE
