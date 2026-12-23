# t106 - the Output page's Audio tab is hidden, not deleted, and the probe refuses to measure it.
# The other Output tabs remain reachable. The single expected MISS is the hidden-tab witness;
# every other probe step must resolve, and the session must close through obs_shutdown().

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process"
	pg_verdict 't106-hidden-audio-tab'
	exit $global:PGCODE
}

$profile = 'pregate-t106-hidden-audio'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t106'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Index 2 is Audio in advOutTabs. It must produce a MISS, never a silent setCurrentIndex().
$steps = @(
	'page:output', 'tab:0', 'delay:500',
	'tab:2',
	'tab:1', 'delay:300',
	'tab:3', 'delay:300',
	'tab:0',
	'close'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps

$chainMs = 0
$stepCount = ($steps -split ',').Count
foreach ($one in ($steps -split ',')) {
	if ($one -match '^delay:(\d+)$') { $chainMs += [Math]::Max(700, [int]$Matches[1]) }
	elseif ($one -match '^(page|tab):') { $chainMs += 1200 }
	else { $chainMs += 700 }
}
$quitAt = [Math]::Ceiling((3000 + $chainMs + 25000) / 1000.0)
pg_say "  note  chain: $stepCount steps, quit scheduled at $quitAt s"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions ('settings@3,quit@' + $quitAt)
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 120
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't106-hidden-audio'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't106-hidden-audio-tab'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script reached its last step ($stepCount steps)"

$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
$missText = ($misses | ForEach-Object { $_.Value.Trim() }) -join ' | '
pg_check ($misses.Count -eq 1) "exactly one probe MISS is expected (got $($misses.Count): $missText)"
pg_check ($missText -match "tab '2' of 'advOutTabs'.*is hidden") `
	"the hidden Audio tab answers with its own MISS ($missText)"

foreach ($at in @(0, 1, 3)) {
	pg_check ($text -match "pregate-ui tab: tab $at of 'advOutTabs' =") `
		"Output tab $at remains navigable after the hidden-tab refusal"
}

pg_verdict 't106-hidden-audio-tab'
exit $global:PGCODE
