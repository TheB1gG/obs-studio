<#
	The pre-gate suite. Run it after a local build and before any test-* tag exists (AGENTS.md section 3):
	one green tag run costs 20+ minutes, and none of the CI legs ever quits OBS while a session is live -
	which is exactly how the multi-destination shutdown crash survived two slices.

	  pwsh -NoProfile -File test/pre-gate/run.ps1
	  pwsh -NoProfile -File test/pre-gate/run.ps1 -Cases t03-quit-while-streaming-two
	  pwsh -NoProfile -File test/pre-gate/run.ps1 -NoMeasure        # lifecycle only, the fast half
	  pwsh -NoProfile -File test/pre-gate/run.ps1 -Strict          # a SKIP is a failure (for gating)
	  pwsh -NoProfile -File test/pre-gate/run.ps1 -ForceBusy       # accept a run measured on a loaded box

 Before the first case the runner runs a preflight: active compilers, the WSL VM, CPU load, free memory and
 free disk. The delivery check counts frames delivered over a run, so a busy machine reads exactly like a
 starved consumer, and the suite refuses to measure on one (AGENTS.md section 3). -ForceBusy accepts it, and
 the transcript then prints "ACCEPTED ON A LOADED BOX" so the record says which kind of run it was.

 The suite coexists with a live broadcast: it stops only the processes it can prove it launched (the rundir's
 own obs64, the ingest started with scratch/tmp/pregate/mediamtx-run.yml, and that OBS's browser children),
 and it picks a free ingest API port instead of taking 9997 from whoever serves it. An instance it did not
 start keeps running, is named by the preflight, and its CPU counts as load - so -ForceBusy is the switch
 that runs the delivery cases next to it, on the record.

	-ExcludePid  keeps a process this run owns but must not stop - the review instance a human is judging.
	pg_kill_strays declares and records the exclusion (AGENTS 9.10); the runner now forwards it, because a
	sweep a caller cannot narrow takes the window off the screen and, being a kill, runs no obs_shutdown -
	so the teardown evidence that round's own gate exists to produce is never written.

	Exit code 0 means every case passed; 1 means at least one failed or errored. Each case runs in its own
	powerhouse so a crashed OBS cannot take the rest of the suite with it.
#>
[CmdletBinding()]
param(
	[string]$Cases = '',
	[string]$Base = 'HEAD',
	[switch]$NoMeasure,
	[switch]$Strict,
	[int]$CaseTimeoutSec = 0,
	[switch]$Background,
	[switch]$ForceBusy,
	# A process this run owns but must NOT stop: the review instance a human is looking at. The helper already
	# declares and records the exclusion (pg_kill_strays, AGENTS 9.10); what was missing was the caller's way to
	# name it - measured 2026-12-15, a review window launched before t42 was swept mid-session by the runner's
	# own pg_kill_strays, which killed it, so it ran no obs_shutdown and left no teardown ledger at all. An
	# exclusion a caller cannot state is not an exclusion.
	[int[]]$ExcludePid = @()
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$env:PREGATE_BASE = $Base

# The ceiling is a property of the CASE, not of the runner. One number for every case is a coin flip for the
# shaped ones: t82's quick tier (two encoder families x three containers x every reachable combo, an OBS launch
# per cell) measured ~410 s on the run that passed and ran out at 422 s on the next - and a case that dies at
# the wall is reported TIMEOUT, which reads like a product hang and costs a hunt for a hang that is not there.
# A case that needs more says so here, by name; the default stays, because the ceiling exists to catch the hung
# OBS and the stuck ingest port, and a case that genuinely hangs must still die. A TIMEOUT line prints the
# window it ran out of, so wall clock and hang stay two different sentences.
$CASE_TIMEOUTS = @{ 't82-colour-tag-matrix' = 1500 }
if (-not $CaseTimeoutSec) { $CaseTimeoutSec = 420 }

# The library comes first: the stray cleanup and the preflight below both need its process-ownership rules,
# and a runner that killed by image name would take a live broadcast down with it.
$pgLib = Join-Path $PSScriptRoot 'lib\pregate.ps1'
if (-not (Test-Path $pgLib)) { throw "missing the suite library: $pgLib" }
. $pgLib

# The suite outlasts most shells that wait for it. -Background starts another runner and returns at once;
# follow it in scratch/tmp/pregate/run-<time>.txt, which every case appends to as it finishes. The relay is
# written as a -Command line because Start-Process mangles quoted argument lists, and the child's own output
# is captured to a file: a launcher that dies quietly is worse than one that does not start.
if ($Background) {
	$quoted = @()
	if ($Cases) { $quoted += "-Cases '$Cases'" }
	if ($Base -ne 'HEAD') { $quoted += "-Base '$Base'" }
	if ($PSBoundParameters.ContainsKey('CaseTimeoutSec')) { $quoted += "-CaseTimeoutSec $CaseTimeoutSec" }
	if ($NoMeasure) { $quoted += '-NoMeasure' }
	if ($Strict) { $quoted += '-Strict' }
	if ($ForceBusy) { $quoted += '-ForceBusy' }
	$cmd = "& '$PSCommandPath' $($quoted -join ' ')"
	$relay = Join-Path $repo 'scratch/tmp/pregate/background-out.txt'
	New-Item -ItemType Directory -Force -Path (Split-Path $relay) | Out-Null
	# -WindowStyle Hidden: a relay console that flashes into the foreground steals the keyboard mid-sentence
	# on a box where a person is typing while the gate runs.
	$p = Start-Process -FilePath 'pwsh' -ArgumentList @('-NoProfile', '-Command', $cmd) `
		-WorkingDirectory $repo -PassThru -WindowStyle Hidden -RedirectStandardOutput $relay -RedirectStandardError "$relay.err"
	Write-Output ("detached runner pid " + $p.Id + " - follow scratch/tmp/pregate/run-*.txt")
	Write-Output ("launcher output: " + $relay + " (and .err)")
	exit 0
}

# Anything still running from an earlier attempt of this suite poisons the ports and the log/crash
# comparisons, and OBS's browser children outlive it often enough to matter: they burn cores, which the
# preflight below reads as a busy box. It is scoped to the processes the suite can prove it launched
# (pg_owned_procs in lib/pregate.ps1): the box also carries a live broadcast - a second OBS installed in
# the system location streaming to a provider, a relay of the user's own, and the WebView2 processes of Edge, Teams
# and the IDE - and killing by image name ended every one of them.
pg_kill_strays -ExcludePid $ExcludePid

# Preflight: is this machine quiet enough to measure on? The delivery check counts frames delivered over a
# run, and CPU starvation reads **exactly** like a starved consumer: two gates on 2026-11-10/11 were scored
# while local builds ran, and one of them cost a 40-minute hunt for a deadlock the code did not contain.
# A loaded box is a hard stop rather than a note - a gate that passes on a loaded machine proves less than
# one that refuses to run - and only -ForceBusy accepts it, on the record.
$busy = @()
$probe = 'cl', 'link', 'MSBuild', 'VBCSCompiler', 'gcc', 'g++', 'cc1plus', 'ninja', 'cmake', 'ccache', 'vmmem', 'wslservice'
# Win32_Processor.LoadPercentage reads 0 on this box even under 12 spinners (measured 2026-11-11), so the
# utilization is sampled directly: the sum of the per-process CPU-time deltas over one wall-clock second,
# divided by the core count. It costs two Get-Process passes and it names the processes that moved.
#
# Ownership, not image name, decides what counts as the suite's own: a second process with the suite's
# names is exactly what a live broadcast looks like (an OBS installed in the system location streaming to a
# provider while the cases stream into the local ingest), and its encoder eats the cores the delivery metric
# measures. The suite family is therefore only the processes the suite can prove it launched; everything
# that merely shares their image names is load, named on the record (AGENTS.md section 3: a starved box
# reads exactly like a starved consumer, so a foreign encoder must never be invisible to this sample).
$suitePids = @(pg_owned_pids)
$foreign = @(pg_foreign_procs)
# Two facts were printed as the scarier one. A process that shares the suite's image names is FOREIGN - the
# suite must not stop it - but only an obs64 or a mediamtx can carry a stream. The msedgewebview2.exe hosts of
# Edge, Teams and the IDE (README, third row of the ownership table) were announced as "a broadcast is live on
# this box", which sends a reader hunting a stream that does not exist while the IDE is simply open (measured
# 2026-12-21: six WebView2 hosts, no OBS running anywhere, and the refusal blamed a broadcast next to a real
# 58% CPU spike from an unrelated app). Both kinds stay running and both still count as load: only ownership
# excuses CPU here (AGENTS.md 9.10), never this relabelling.
$carryStream = @('obs64.exe', 'mediamtx.exe')
$streaming = @($foreign | Where-Object { $carryStream -contains $_.Name })
$desktop = @($foreign | Where-Object { $carryStream -notcontains $_.Name })
if ($streaming.Count) {
	Write-Output "preflight: a broadcast is live on this box - a process with the suite's image names that it did not start:"
	foreach ($f in $streaming) { Write-Output ("  - {0} pid {1} ({2})" -f $f.Name, $f.ProcessId, (pg_proc_who $f)) }
	Write-Output '  they stay running: the suite kills only its own. Their CPU counts as load below.'
}
if ($desktop.Count) {
	Write-Output "preflight: desktop apps share the suite's image names (the WebView2 hosts of Edge, Teams, the IDE) - they carry no stream:"
	foreach ($f in $desktop) { Write-Output ("  - {0} pid {1} ({2})" -f $f.Name, $f.ProcessId, (pg_proc_who $f)) }
}
$foreignNames = ($foreign | ForEach-Object { "$($_.Name) pid $($_.ProcessId)" }) -join ', '
$streamingNames = ($streaming | ForEach-Object { "$($_.Name) pid $($_.ProcessId)" }) -join ', '
# The sample is the library's own (pg_cpu_util), so the gate and the launcher that waits for a quiet box
# measure the machine the same way - and a run is never refused for a load the waiter had already discounted.
$samp = pg_cpu_util -ExcludePids $suitePids
$cores = $samp.Cores
$used = $samp.Used
$suite = $samp.Suite
$movers = $samp.Movers
$util = $samp.Util
if ($suite -gt 0.5) { Write-Output ("preflight: the suite family used " + [math]::Round($suite, 1) + " CPU-s in the sample (its own obs64, mediamtx, browser children) and is not counted as load") }
if ($util -gt 25) {
	$top = ($movers | Sort-Object Sec -Descending | Select-Object -First 4 |
		ForEach-Object { "$($_.Name) $([math]::Round($_.Sec, 1))s" }) -join ', '
	$busy += "CPU at $util% of $cores cores over the last second" + $(if ($top) { " (top: $top)" } else { '' })
	if ($streaming.Count) { $busy += "a live broadcast is running outside the suite ($streamingNames) and shares the cores" }
}
$hot = @($movers | Where-Object { $probe -contains $_.Name } | ForEach-Object { $_.Name } | Select-Object -First 4)
if ($hot.Count) { $busy += ("compiler/VM active: " + ($hot -join ', ')) }
$freeGB = [math]::Round((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory / 1MB, 1)
if ($freeGB -lt 4) { $busy += "only $freeGB GB physical memory free" }
$drive = ($repo -split ':')[0]
$freeDiskGB = [math]::Round((Get-PSDrive $drive).Free / 1GB, 1)
if ($freeDiskGB -lt 5) { $busy += "only $freeDiskGB GB free on ${drive}: (the cases write recordings)" }
if ($busy.Count -and -not $ForceBusy) {
	Write-Output 'PREFLIGHT FAIL - the machine is not idle, and the delivery metric cannot tell CPU starvation from a code defect'
	foreach ($b in $busy) { Write-Output "  - $b" }
	if ($streaming.Count) {
		Write-Output "  the broadcast is not the suite's and will not be stopped for a run: $streamingNames"
		Write-Output '  a case that measures frames delivered over a run shares those cores with it, so the delivery numbers (t07-t09) are a shared-box measurement'
	}
	Write-Output '  let the job finish first, or pass -ForceBusy to accept a run measured on a loaded box (and say so in scratch/plan/CI-PENDING.md)'
	exit 2
}
$note = if ($ForceBusy -and $busy.Count) { ", ACCEPTED ON A LOADED BOX: $($busy -join '; ')" } else { '' }
if ($streamingNames) { $note += ", coexisting with a live broadcast: $streamingNames" }
elseif ($desktop.Count) { $note += ", next to $($desktop.Count) desktop WebView2 host(s) that share the image names" }
Write-Output ("preflight: machine usable (CPU " + $util + "% of $cores cores, $freeGB GB RAM free, ${drive}: $freeDiskGB GB free$note)")

# The redirect files of a case stay open after the case's own process is gone: OBS and the ingest
# are its grandchildren and inherit the stdout handle, so they keep the file alive as long as they
# run. Reading it the plain way threw "the process cannot access the file" 5 s into a case and, with
# $ErrorActionPreference = 'Stop', took the whole suite down with it. Open it for shared reading
# instead, and give a lingering grandchild a moment to go.
function Read-SharedText {
	param([string]$Path)
	if (-not (Test-Path $Path)) { return '' }
	for ($try = 0; $try -lt 40; $try++) {
		try {
			$fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read,
				[System.IO.FileShare]::ReadWrite)
			$sr = New-Object System.IO.StreamReader($fs)
			$text = $sr.ReadToEnd()
			$sr.Dispose()
			$fs.Dispose()
			return $text
		} catch [System.IO.IOException] {
			Start-Sleep -Milliseconds 500
		}
	}
	return ''
}

$caseDir = Join-Path $PSScriptRoot 'cases'
$all = @(Get-ChildItem $caseDir -Filter '*.ps1' | Sort-Object Name | ForEach-Object { $_.BaseName })

$wanted = if ($Cases) { @($Cases -split '[,\s]+' | Where-Object { $_ }) } else { @($all) }

# Name a case by its full name or by an unambiguous prefix: -Cases t15 means
# t15-mixed-stream-and-recording-cycles. Typing the long names by hand is how a gating run ends up
# launching nothing at all (the runner exits, the transcript file never appears).
$expanded = @()
foreach ($name in $wanted) {
	$hits = @($all | Where-Object { $_ -eq $name })
	if ($hits.Count -eq 0) {
		$hits = @($all | Where-Object { $_.StartsWith($name) })
	}
	if ($hits.Count -eq 1) {
		$expanded += $hits[0]
	} elseif ($hits.Count -gt 1) {
		throw "case '$name' is ambiguous (matches: $($hits -join ', '))"
	} else {
		throw "no such case '$name' (available: $($all -join ', '))"
	}
}
$wanted = $expanded
if ($NoMeasure) { $wanted = @($wanted | Where-Object { $_ -notmatch '^t0[789]' }) }

$logDir = Join-Path $repo 'scratch\tmp\pregate'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$transcript = Join-Path $logDir ("run-{0}.txt" -f (Get-Date -Format 'yyyy-MM-dd HH-mm-ss'))

$results = @()
$startAll = Get-Date
foreach ($name in $wanted) {
	$line = "--- {0} ---" -f $name
	Write-Output $line
	Add-Content -Path $transcript -Value $line

	$start = Get-Date
	$outFile = Join-Path $logDir "$name.out.txt"
	$errFile = Join-Path $logDir "$name.err.txt"

	# A case runs as its own process with a hard ceiling: a hung OBS or a stuck harness must not sit there
	# holding the ingest ports while the rest of the suite queues up behind it. The window is hidden: 43
	# consoles that each flash into the foreground steal the keyboard of anyone working on the box.
	$child = Start-Process -FilePath 'pwsh' `
		-ArgumentList @('-NoProfile', '-File', (Join-Path $caseDir "$name.ps1")) `
		-WorkingDirectory $repo -PassThru -WindowStyle Hidden -RedirectStandardOutput $outFile -RedirectStandardError $errFile
	$limitSec = if ($CASE_TIMEOUTS.ContainsKey($name)) { $CASE_TIMEOUTS[$name] } else { $CaseTimeoutSec }
	$timedOut = -not $child.WaitForExit($limitSec * 1000)
	if ($timedOut) {
		try { $child.Kill(); $null } catch {}
		# Scoped to the suite's own processes: a hung case leaves its OBS, its browser children and
		# its ingest behind, and the box may at the same moment carry a broadcast that must stay up.
		pg_kill_strays -ExcludePid $ExcludePid
		Start-Sleep -Seconds 2
	}

	$code = if ($timedOut) { -1 } else { try { $child.ExitCode } catch { -1 } }
	$text = Read-SharedText $outFile
	$err = Read-SharedText $errFile
	if ($err.Trim()) { $text += "`nSTDERR:`n" + $err }
	Add-Content -Path $transcript -Value $text

	$escaped = [regex]::Escape($name)
	$verdict = if ($timedOut) { 'TIMEOUT' }
	elseif ($text -match "RESULT\s+$escaped\s+PASS") { 'PASS' }
	elseif ($text -match "RESULT\s+$escaped\s+SKIP") { 'SKIP' }
	elseif ($text -match "RESULT\s+$escaped\s+FAIL") { 'FAIL' }
	else { 'ERROR' }

	$secs = [math]::Round(((Get-Date) - $start).TotalSeconds)
	$results += [pscustomobject]@{ Case = $name; Verdict = $verdict; Code = $code; Seconds = $secs }
	@($text -split "`r?`n" | Select-Object -Last 24) | ForEach-Object { Write-Output "  $_" }
	$whyLimit = if ($timedOut) { " of a $limitSec s ceiling - wall clock or a hang: name which before blaming the product" } else { '' }
	Write-Output ("  -> {0} in {1} s{2} (exit {3})" -f $verdict, $secs, $whyLimit, $code)
}

$failed = @($results | Where-Object { $_.Verdict -in 'FAIL', 'ERROR', 'TIMEOUT' })
$skipped = @($results | Where-Object { $_.Verdict -eq 'SKIP' })
$passed = @($results | Where-Object { $_.Verdict -eq 'PASS' })

Write-Output ''
Write-Output '===== pre-gate summary ====='
foreach ($r in $results) { Write-Output ("  {0,-6} {1,-40} {2,5} s" -f $r.Verdict, $r.Case, $r.Seconds) }
Write-Output ("  {0} passed, {1} failed/errored, {2} skipped in {3} min" -f
	$passed.Count, $failed.Count, $skipped.Count,
	[math]::Round(((Get-Date) - $startAll).TotalMinutes, 1))
Write-Output "  full transcript: $transcript"

if ($skipped.Count -and -not $Strict) {
	Write-Output '  NOTE: skipped cases did not run - a gate may not be tagged over a skip without saying so'
}

$exit = if ($failed.Count) { 1 } elseif ($Strict -and $skipped.Count) { 1 } else { 0 }
exit $exit
