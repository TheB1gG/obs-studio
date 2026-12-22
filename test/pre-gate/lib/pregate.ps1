# ---------------------------------------------------------------------------
# pre-gate suite - shared helpers.
#
# Why this exists: every harness used while building the streaming-destination
# feature ended its run by TerminateProcess-ing OBS. A killed process never runs
# obs_shutdown(), so nothing tested the teardown of a session - and quitting OBS
# while a multi-destination session is live crashes. Every OBS case here therefore
# ends with a real quit through the OBS_PREGATE_ACTIONS hook, and the assertions
# below are written so that a run which never reached obs_shutdown cannot pass.
# ---------------------------------------------------------------------------

$ErrorActionPreference = 'Stop'

function pg_paths {
	$libDir = $PSScriptRoot                                  # test/pre-gate/lib
	$caseDir = Split-Path $libDir -Parent                     # test/pre-gate
	$root = Split-Path (Split-Path $caseDir -Parent) -Parent   # repo root

	$run = Join-Path $root 'build_x64\rundir\RelWithDebInfo'
	@{
		Root     = $root
		Case     = $caseDir
		Fixtures = Join-Path $caseDir 'fixtures'
		RunDir   = $run
		Wd       = (Join-Path $run 'bin\64bit')
		Exe      = (Join-Path $run 'bin\64bit\obs64.exe')
		Cfg      = (Join-Path $run 'config\obs-studio')
		Logs     = (Join-Path $run 'config\obs-studio\logs')
		Crashes  = (Join-Path $run 'config\obs-studio\crashes')
		Profiles = (Join-Path $run 'config\obs-studio\basic\profiles')
		Scenes   = (Join-Path $run 'config\obs-studio\basic\scenes')
		Global   = (Join-Path $run 'config\obs-studio\global.ini')
		Sentinel = (Join-Path $run 'disable_updater')
		Work     = (Join-Path $root 'scratch\tmp\pregate')
		Rec      = (Join-Path $root 'scratch\tmp\pregate\rec')
		MtxExe   = if ($env:OBS_PREGATE_MEDIAMTX) { $env:OBS_PREGATE_MEDIAMTX } else {
			'E:\Downloads\mediamtx_v1.21.0_windows_amd64\mediamtx.exe'
		}
		MtxConf  = (Join-Path $caseDir 'mediamtx-api.yml')
		Media    = if ($env:OBS_PREGATE_MEDIA) { $env:OBS_PREGATE_MEDIA } else {
			'D:/obs/2026-10-27_22-10-05.mp4'
		}
		Api      = 'http://127.0.0.1:9997'   # the preferred ingest API port; pg_api_port moves the suite off a port someone else serves
	}
}

$PG = pg_paths

# --- result plumbing: every check lands here, the runner reads the exit code ---
$script:pgFails = @()
$script:pgSkipped = $false

function pg_say([string]$text) { Write-Output $text }

function pg_check([bool]$ok, [string]$what) {
	if ($ok) { pg_say "  ok    $what" } else { pg_say "  FAIL  $what"; $script:pgFails += $what }
}

function pg_skip([string]$why) { pg_say "  SKIP  $why"; $script:pgSkipped = $true }

function pg_verdict([string]$name) {
	if ($script:pgSkipped) {
		$global:PGCODE = 2
		pg_say "RESULT $name SKIP"
	} elseif ($script:pgFails.Count) {
		$global:PGCODE = 1
		pg_say "RESULT $name FAIL ($($script:pgFails.Count)): $($script:pgFails -join ' | ')"
	} else {
		$global:PGCODE = 0
		pg_say "RESULT $name PASS"
	}
}

# --- process ownership: the only processes this suite may touch --------------
#
# The box this suite runs on also carries a live broadcast: the installed OBS (the system location, not this
# repository's rundir) streams to a provider, and the msedgewebview2 processes on the machine belong
# to Edge, Teams and the IDE. Cleaning up by image name - the shape this library
# had - therefore cut the broadcast (a killed OBS never runs obs_shutdown(), so it
# also loses its own teardown) and every browser on the desktop.
#
# A process is the suite's only when a fact about it points at this repository:
#   obs64.exe           the executable lives under the repo tree (the rundir). The
#                       CEF helpers of our own OBS are launched as that same exe,
#                       so they match by the same rule
#   mediamtx.exe        the command line names the run config the suite writes
#                       (scratch/tmp/pregate/mediamtx-run.yml) - a relay with a
#                       config of its own, i.e. the user's ingest, is not ours
#   msedgewebview2.exe  the parent chain reaches an owned obs64, or the command
#                       line carries a path inside the repo (portable mode keeps
#                       the browser cache in the rundir's config tree)
# Everything else stays running, including a process whose path cannot be read
# because it belongs to another user: the answer to "is this one ours?" is no.
function pg_procs {
	param([string[]]$names = @('obs64.exe', 'mediamtx.exe', 'msedgewebview2.exe'))
	# Win32_Process and not Get-Process: the image name cannot say whose process this
	# is, and the verdict needs the executable path, the command line and the parent
	# pid - one query for all three, and it tolerates what it is not allowed to read.
	$filter = ($names | ForEach-Object { "Name='$_'" }) -join ' OR '
	@(Get-CimInstance -ClassName Win32_Process -Filter $filter -ErrorAction SilentlyContinue)
}

function pg_path_in_repo([string]$path) {
	if ([string]::IsNullOrEmpty($path)) { return $false }
	try { $full = [System.IO.Path]::GetFullPath($path) } catch { return $false }
	$root = $PG.Root.TrimEnd('\')
	# A boundary compare, not a substring: the sibling of the repo must not match it.
	if ($full.Length -le $root.Length) { return $false }
	if (-not $full.Substring(0, $root.Length).Equals($root, [System.StringComparison]::OrdinalIgnoreCase)) { return $false }
	return $full[$root.Length] -eq '\'
}

function pg_cmd_in_repo([string]$cmdline) {
	if ([string]::IsNullOrEmpty($cmdline)) { return $false }
	# WebView2 children carry --user-data-dir= in their command line, and in portable
	# mode that directory is inside the rundir's config tree - the repo fact that makes
	# the child ours. The same string mixes separators, so normalize before comparing.
	$root = $PG.Root.TrimEnd('\')
	return $cmdline.Replace('/', '\').IndexOf($root, [System.StringComparison]::OrdinalIgnoreCase) -ge 0
}

function pg_owned_procs {
	param($procs = (pg_procs))
	# Normalize the snapshot before anything reads it (the same rule as pg_foreign_procs below): a function
	# that returns @() hands its caller $null, and an unguarded $null in this loop indexes [int]$null.
	$procs = @($procs) | Where-Object { $null -ne $_ }
	$byPid = @{}
	foreach ($p in $procs) { $byPid[[int]$p.ProcessId] = $p }
	$owned = @{}
	$mtxConf = [System.IO.Path]::GetFullPath((Join-Path $PG.Work 'mediamtx-run.yml'))
	foreach ($p in $procs) {
		$id = [int]$p.ProcessId
		if ($p.Name -eq 'obs64.exe' -and (pg_path_in_repo $p.ExecutablePath)) { $owned[$id] = $p; continue }
		if ($p.Name -eq 'mediamtx.exe' -and $p.CommandLine -and
			$p.CommandLine.IndexOf($mtxConf, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) { $owned[$id] = $p }
	}
	# A browser child hangs below our OBS by one or more hops, so the chain is closed
	# by walking it until the set stops growing: the snapshot lists parents in whatever
	# order WMI returned them, so one pass would miss a grandchild read before its sire.
	while ($true) {
		$grew = $false
		foreach ($p in $procs) {
			$id = [int]$p.ProcessId
			if ($owned.ContainsKey($id) -or $p.Name -ne 'msedgewebview2.exe') { continue }
			$anc = [int]$p.ParentProcessId
			for ($hop = 0; $hop -lt 24 -and $byPid.ContainsKey($anc); $hop++) {
				if ($owned.ContainsKey($anc)) { $owned[$id] = $p; $grew = $true; break }
				$anc = [int]$byPid[$anc].ParentProcessId
			}
			if (-not $owned.ContainsKey($id) -and (pg_cmd_in_repo $p.CommandLine)) {
				$owned[$id] = $p; $grew = $true
			}
		}
		if (-not $grew) { break }
	}
	@($owned.Values)
}

function pg_owned_pids { @((pg_owned_procs) | ForEach-Object { [int]$_.ProcessId }) }

function pg_foreign_procs {
	param($procs = (pg_procs))
	# The absence of processes must read as an empty list, not as a process. A function that has nothing to
	# return hands its caller $null (pg_procs ends in @(...) and WMI matched nothing), and piping $null into
	# Where-Object yields ONE $null item: a "process" with no Name, no pid and an unreadable path, which this
	# function's contract then calls foreign. The preflight therefore reported "a broadcast is live on this
	# box" and refused every run on the cleanest state a box can be in - no obs64, no mediamtx, no
	# msedgewebview2 (measured 2026-11-22, after the review sessions were closed; the same suite ran minutes
	# earlier while a lingering browser child made the snapshot non-empty). An empty snapshot is the case the
	# ownership rules exist to handle, so it is filtered where it enters, not at each reader.
	$procs = @($procs) | Where-Object { $null -ne $_ }
	$owned = @{}
	foreach ($p in (pg_owned_procs -procs $procs)) { $owned[[int]$p.ProcessId] = $true }
	@($procs | Where-Object { -not $owned.ContainsKey([int]$_.ProcessId) })
}

function pg_proc_who($p) {
	if ($null -eq $p) { return 'no such process (empty snapshot)' }
	if ($p.ExecutablePath) { return $p.ExecutablePath }
	if ($p.CommandLine) { return (($p.CommandLine -split '\s+')[0]) }
	return 'path unreadable - foreign by default'
}

# --- the box's own load ------------------------------------------------------
#
# ONE mechanism for "how busy is this machine". Two of them is how a run gets launched on a box that one
# script called idle and the other called starved - the preflight would refuse a run the launcher had
# promised was safe, or accept one the launcher had waited for (AGENTS.md 9.14: keep one mechanism per
# computation when two paths can produce the same object). run.ps1's preflight calls this to decide whether
# to run; scratch/tmp/wait-idle.ps1 calls it to decide WHEN to run.
#
# Win32_Processor.LoadPercentage reads 0 on this box even under 12 spinners (measured 2026-11-11), so the
# utilization is sampled directly: the sum of the per-process CPU-time deltas over one wall-clock second,
# divided by the core count. It costs two Get-Process passes and it names the processes that moved.
function pg_cpu_util {
	param([int[]]$ExcludePids = @())
	$cores = [Environment]::ProcessorCount
	$before = @{}
	foreach ($pr in Get-Process) { try { $before[$pr.Id] = $pr.CPU } catch { } }
	Start-Sleep -Milliseconds 1000
	$used = 0.0
	$suite = 0.0
	$movers = @()
	foreach ($pr in Get-Process) {
		if (-not $before.ContainsKey($pr.Id)) { continue }
		try { $delta = $pr.CPU - $before[$pr.Id] } catch { continue }
		if ($delta -le 0) { continue }
		# The suite's own process family is not external load: a repeat loop (scratch/tmp/pg-repeat.ps1) ran
		# cases back to back and the preflight refused runs 2-12 in 4 s each, because the previous case's OBS
		# x264 threads and its lingering browser children were still burning cores. Scoped by pid, so a
		# foreign instance of the same image is not excused by this line.
		if ($ExcludePids -contains [int]$pr.Id) { $suite += $delta; continue }
		$used += $delta
		if ($delta -gt 0.25) { $movers += [pscustomobject]@{ Name = $pr.ProcessName; Sec = $delta } }
	}
	[pscustomobject]@{
		Util   = [math]::Round(100 * $used / $cores)
		Used   = $used
		Suite  = $suite
		Cores  = $cores
		Movers = @($movers)
	}
}

function pg_stop_owned($procs) {
	foreach ($p in @($procs)) {
		# The snapshot is a CimInstance, it carries no Kill() - stop it by pid.
		try {
			Stop-Process -Id ([int]$p.ProcessId) -Force -ErrorAction Stop
			pg_say "  kill  the suite's own $($p.Name) pid $($p.ProcessId)"
		} catch {
			pg_say "  kill  the suite's own $($p.Name) pid $($p.ProcessId) refused: $($_.Exception.Message)"
		}
	}
}

# --- process lifecycle -------------------------------------------------------
# Sweeps the leftovers of an earlier attempt of THIS suite. It never kills by image
# name: a live broadcast (a second OBS, the user's own ingest, the desktop's WebView2
# hosts) shares those names and must stay up - see the ownership rules above.
#
# [CmdletBinding()] is load-bearing, not style: a PowerShell function without it binds an
# unknown named argument into $args and carries on, so a call written
#     pg_kill_strays -ExcludePid 18148
# against a parameterless function silently kills the very process the caller named. Measured
# 2026-11-22: it ended the user's portable review instance (pid 18148, a window open on screen)
# while the caller believed it was protected. A destructive helper therefore declares every
# exclusion a caller can ask for, and a flag it does not know is a bind-time error.
function pg_kill_strays {
	[CmdletBinding()]
	param(
		# A process this run owns but must not stop: the review instance a human is looking at.
		# It stays named on the record, exactly like a foreign process, so a run that left a
		# live OBS behind says so.
		[int[]]$ExcludePid = @()
	)
	$all = pg_procs
	$owned = @(pg_owned_procs -procs $all)
	if ($ExcludePid.Count) {
		foreach ($p in @($owned | Where-Object { $ExcludePid -contains [int]$_.ProcessId })) {
			pg_say "  note  left running, it is excluded (a review window): $($p.Name) pid $($p.ProcessId)"
		}
		$owned = @($owned | Where-Object { $ExcludePid -notcontains [int]$_.ProcessId })
	}
	pg_stop_owned $owned
	foreach ($p in (pg_foreign_procs -procs $all)) {
		pg_say "  note  left running, it is not ours: $($p.Name) pid $($p.ProcessId) ($((pg_proc_who $p)))"
	}
	# The 2 s settle is what the ports and the log/crash comparisons need after a real
	# kill; a run that killed nothing should not pay it once per case.
	if ($owned.Count) { Start-Sleep -Seconds 2 }
}

function pg_crash_names {
	@(Get-ChildItem $PG.Crashes -Filter 'Crash *.txt' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
}

function pg_new_crashes([string[]]$before) {
	@(pg_crash_names | Where-Object { $before -notcontains $_ })
}

# --- portable tree and fixtures ---------------------------------------------
function pg_prepare_tree {
	if (-not (Test-Path $PG.Exe)) { throw "no OBS build in the rundir: $($PG.Exe)" }
	New-Item -ItemType Directory -Force -Path $PG.Work, $PG.Rec, $PG.Logs, $PG.Crashes | Out-Null
	if (-not (Test-Path $PG.Sentinel)) { New-Item -ItemType File -Path $PG.Sentinel | Out-Null }

	# ConfirmOnExit defaults to true, so a modal "really quit?" dialog would sit between the scripted quit
	# and the shutdown path, and the case would then fail for a reason unrelated to what it tests.
	if (Test-Path $PG.Global) {
		$raw = [System.IO.File]::ReadAllText($PG.Global)
		$eol = if ($raw.Contains("`r`n")) { "`r`n" } else { "`n" }
		$g = $raw -replace "`r`n", "`n"
		if ($g -match '(?m)^ConfirmOnExit=') {
			$g = $g -replace '(?m)^ConfirmOnExit=.*$', 'ConfirmOnExit=false'
		} elseif ($g -match '(?m)^\[General\]\s*$') {
			$g = $g -replace '(?m)^(\[General\])\s*$', "`$1`nConfirmOnExit=false"
		} else {
			$g = "[General]`nConfirmOnExit=false`n" + $g
		}
		[System.IO.File]::WriteAllText($PG.Global, ($g -split "`n" -join $eol))
	}
}

# 'a' follows the profile service (the layout a user gets by importing a service), 'b' and any further
# destination carry a service file of their own - the two shapes the destination engine has to keep apart.
# Up to four destinations exist for the layout probes: a settings-page case has to measure the page with
# several destination cards at once. The lifecycle cases stay at two.
function pg_install_profile {
	param([string]$Name, [int]$Destinations = 2, [int]$SharedKbps = 3000,
		[string]$OverrideOn = '', [int]$OverrideKbps = 500, [string]$Server = '',
		[switch]$Reconnect = $true)

	if (-not $Server) { $Server = pg_rtmp_url }

	$dir = Join-Path $PG.Profiles $Name
	if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
	New-Item -ItemType Directory -Force -Path $dir | Out-Null

	$override = if ($OverrideKbps) { "`nVideoBitrateOverride=true`nVideoBitrate=$OverrideKbps" } else { '' }
	$list = 'a'
	$sections = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
	if ($OverrideOn -eq 'a') { $sections += $override }
	$extra = @('b', 'c', 'd')
	$extraName = @{b = 'Backup'; c = 'Third'; d = 'Fourth'}
	for ($i = 1; $i -le 3; $i++) {
		if ($Destinations -lt ($i + 1)) { break }
		$id = $extra[$i - 1]
		$list += ",$id"
		$sec = "[Stream-$id]`nName=$($extraName[$id])`nEnabled=true`nOwnService=true"
		if ($OverrideOn -eq $id) { $sec += $override }
		$sections += "`n`n$sec"
	}

	$ini = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'profile-basic.ini'))
	$ini = $ini.Replace('{{NAME}}', $Name).Replace('{{REC}}', ($PG.Rec -replace '\\', '/'))
	$ini = $ini.Replace('{{DESTLIST}}', $list).Replace('{{SECTIONS}}', $sections)
	$ini = $ini.Replace('{{RECONNECT}}', $(if ($Reconnect) { 'true' } else { 'false' }))
	[System.IO.File]::WriteAllText((Join-Path $dir 'basic.ini'), ($ini -replace "`r`n", "`n"))

	[System.IO.File]::WriteAllText((Join-Path $dir 'streamEncoder.json'),
		"{`"bitrate`": $SharedKbps, `"rate_control`": `"CBR`"}")
	[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
		"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$Server`",`"key`":`"pregate-a`"}}")
	# The comment above promises this: every destination marked OwnService=true gets the file that flag
	# names. It used to write b's alone, so c and d were marked as owning a service that does not exist,
	# and the engine refuses them before it can dial anywhere - "streaming destination 'c' has no readable
	# service file" (StreamingDestinations::createService). A case that never asserts c's liveness never
	# sees it; t58 measured that refusal where it meant to measure a stalled connection.
	# A case that wants a destination elsewhere (a second port, a dead ingest, no endpoint at all) writes
	# its own service_<id>.json after this install, which is what the ladder cases do.
	for ($i = 1; $i -le 3; $i++) {
		if ($Destinations -lt ($i + 1)) { break }
		$id = $extra[$i - 1]
		[System.IO.File]::WriteAllText((Join-Path $dir "service_$id.json"),
			"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$Server`",`"key`":`"pregate-$id`"}}")
	}
	return $Name
}

function pg_install_collection {
	param([string]$Name, [switch]$WithMedia)

	$fixture = if ($WithMedia) { 'collection-media.json' } else { 'collection-empty.json' }
	if ($WithMedia -and -not (Test-Path $PG.Media)) { return $false }

	$path = Join-Path $PG.Scenes "$Name.json"
	if (Test-Path $path) { Remove-Item $path -Force }
	$json = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures $fixture))
	$json = $json.Replace('{{NAME}}', $Name).Replace('{{MEDIA}}', ($PG.Media -replace '\\', '/'))
	[System.IO.File]::WriteAllText($path, $json)
	return $true
}

# --- one OBS run ------------------------------------------------------------
function pg_log_names {
	@(Get-ChildItem $PG.Logs -Filter '*.txt' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
}

function pg_newest_log([string[]]$before) {
	$new = @(Get-ChildItem $PG.Logs -Filter '*.txt' -ErrorAction SilentlyContinue |
		Where-Object { $before -notcontains $_.Name } | Sort-Object LastWriteTime)
	if ($new.Count) { return $new[-1] }
	return $null
}

# Keep the case's OBS log under scratch/tmp/pregate so it outlives libobs' ten-log rotation, and name it after
# the case the way the ingest log is (mediamtx-<case>.log): a red's two accounts then sit side by side.
function pg_save_log {
	param($Log, [string]$Name)

	if (-not $Log) { return }
	try {
		$dest = Join-Path $PG.Work ($Log.Name + '.' + $Name + '.log')
		Copy-Item -LiteralPath $Log.FullName -Destination $dest -Force
		pg_say "  note  OBS log kept: $dest"
	} catch {
		pg_say "  note  OBS log could not be kept: $($_.Exception.Message)"
	}
}


# The launcher's half of the quiet desktop (AGENTS.md section 9.10): user32's LockSetForegroundWindow is the
# documented pattern - the process that starts a GUI app locks the foreground so the new app cannot yank the
# keyboard away, and Windows releases the lock on the user's next key press. The frontend arms the same lock
# for its own windows (PregateNoFocusFilter in frontend/widgets/OBSBasic.cpp); this layer covers the launch
# instant itself, including the suite's own consoles. LSFW_LOCK=1, LSFW_UNLOCK=2 (the names WinUser.h uses).
if ($IsWindows -and -not ('PgWin.Foreground' -as [type])) {
	Add-Type -Namespace 'PgWin' -Name 'Foreground' -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool LockSetForegroundWindow(uint uLockCode);
'@
}

function pg_lock_foreground {
	if ($IsWindows) { $null = [PgWin.Foreground]::LockSetForegroundWindow(1) }
}

function pg_unlock_foreground {
	if ($IsWindows) { $null = [PgWin.Foreground]::LockSetForegroundWindow(2) }
}

function pg_start_obs {
	param([string]$Profile, [string]$Collection, [string]$Actions, [switch]$Stream, [switch]$Record,
		[switch]$Verbose, [switch]$CrashDialog, [switch]$Updater)

	$argv = @('--portable', '--profile', $Profile, '--collection', $Collection,
		'--disable-shutdown-check')
	# The updater is off for every gate by default: a session under measurement must not reach for a release
	# page, and the automatic check's offer dialog is precisely the visible modal that refuses a scripted quit
	# (AGENTS 9.10). -Updater is the DECLARED exception, and the only one that works for the updater's own gate:
	# the automatic path is the only verdict path that answers in the log without opening a dialog, so it is the
	# only one a headless case can score (t103). A caller that wants the network ask says so by name rather than
	# clearing a variable the helper sets anyway (AGENTS 9.10: an unknown flag is a bind-time failure, never a
	# quiet widening of what the run does).
	if (-not $Updater) { $argv += '--disable-updater' }
	# A crash must not be able to wait for a click: --no-crash-dialog (and the env, for any launch path that
	# builds its own argument list) makes OBS answer on stdout with the report text and exit with code 5, so
	# the run ends and the crash is the result instead of the deadlock. See frontend/obs-main.cpp.
	# -CrashDialog is the one exception, and it is a DECLARED switch rather than a caller clearing the
	# variable afterwards: the variable is set INSIDE this function, so a case that removed it before the
	# call would still be handed it - and a caller asking for something a helper does not know about is
	# exactly how a harness quietly does the wrong thing (AGENTS 9.10: a helper declares what a caller may
	# protect, and a flag it does not know is a bind-time failure, never a quiet widening). t96-crash-dialog-
	# clipboard is the case that needs the box to exist, because the box is what it measures; the probe verb
	# OBSProbeCrashDialog also refuses while suppression is in force, so a case that forgets this switch gets
	# a log line and a run that still ends on its own rather than a task-modal box nobody can click.
	if ($CrashDialog) {
		Remove-Item Env:OBS_NO_CRASH_DIALOG -ErrorAction SilentlyContinue
	} else {
		$argv += '--no-crash-dialog'
		$env:OBS_NO_CRASH_DIALOG = '1'
	}
	# A QT_QPA_PLATFORM left in the shell's environment is inherited by the launch and decides which platform
	# plugin Qt loads. The rundir ships 'minimal' and 'windows' only, so a leftover value from a headless
	# experiment ('offscreen') dies with "This application failed to start because no Qt platform plugin could
	# be initialized. Available platform plugins are: minimal, windows." - an abort inside Qt6Core (exit
	# 0xC0000409) that runs **before** OBS opens a log, so the run leaves no witness at all and reads as a
	# broken deploy. The platform is the app's choice, never the runner's: drop the variable here.
	Remove-Item Env:QT_QPA_PLATFORM -ErrorAction SilentlyContinue
	# The same inheritance rule covers the Qt scaling variables, and their failure is quieter and worse. Qt 6 reads
	# QT_SCALE_FACTOR, QT_AUTO_SCREEN_SCALE_FACTOR, QT_ENABLE_HIGHDPI_SCALING, QT_SCREEN_SCALE_FACTORS and QT_FONT_DPI
	# from the environment, so a leftover QT_SCALE_FACTOR=2 - the mock-render drivers' documented invocation -
	# multiplies the whole UI a second time on top of the OS's own DPI scaling (this box runs at 192 DPI, 200 %).
	# Nothing crashes, no object name moves, no geometry assertion in a case changes meaning, and the person at the
	# desk sees a page that "looks scaled very wrong". The fingerprint is Qt's own `Unable to set geometry` warning
	# with a size that is the saved window state times two (measured 2026-11-30: 4632x2140 and 5200x2140 requested on
	# a 3840-wide monitor, the frame landing at x=11507 where no monitor is). Scaling is the app's and the OS's
	# choice, never the runner's: drop every one of them for every launch.
	foreach ($qt in @('QT_SCALE_FACTOR', 'QT_AUTO_SCREEN_SCALE_FACTOR', 'QT_ENABLE_HIGHDPI_SCALING',
			'QT_SCREEN_SCALE_FACTORS', 'QT_FONT_DPI')) {
		Remove-Item "Env:$qt" -ErrorAction SilentlyContinue
	}
	# The desktop is shared: a run must not take the keyboard from the person working on the box - the
	# development is livestreamed from this machine and the developer types on it while the gate runs.
	# OBS_PREGATE_NOFOCUS (set for every launch below) arms three layers:
	#   * the process starts -WindowStyle Minimized, and Qt applies the startup show state to the app's first
	#     window, so the main window arrives as a taskbar button and is never a foreground candidate;
	#   * PregateNoFocusFilter in frontend/widgets/OBSBasic.cpp locks the foreground on every window the run
	#     shows and hands the keyboard back to the window that held it before the show (the stats window, a
	#     floating dock, the modal Settings dialog, a message box a driver dismisses);
	#   * the dialog widgets carry Qt::WA_ShowWithoutActivating (frontend/settings/OBSBasicSettings.cpp).
	# The suite measures this: test/pre-gate/cases/t44-quiet-desktop.ps1.
	# To WATCH a run, set OBS_PREGATE_NOFOCUS=0 before launching the runner: the variable is dropped, the
	# window opens normal-sized, and every window activates the way it always did.
	$noFocus = $true
	if ($env:OBS_PREGATE_NOFOCUS -in @('0', 'off', 'no')) {
		Remove-Item Env:OBS_PREGATE_NOFOCUS -ErrorAction SilentlyContinue
		$noFocus = $false
	} elseif (-not $env:OBS_PREGATE_NOFOCUS) {
		$env:OBS_PREGATE_NOFOCUS = '1'
	}
	if ($Stream) { $argv += '--startstreaming' }
	if ($Record) { $argv += '--startrecording' }
	# The DEBUG lines libobs writes at encoder create are the pairing of instance name with type id;
	# without --verbose they never reach the file a case reads.
	if ($Verbose) { $argv += '--verbose' }

	if ($Actions) { $env:OBS_PREGATE_ACTIONS = $Actions }
	if ($noFocus) { pg_lock_foreground }
	$proc = Start-Process -FilePath $PG.Exe -ArgumentList $argv -WorkingDirectory $PG.Wd -PassThru `
		-WindowStyle $(if ($noFocus) { 'Minimized' } else { 'Normal' })
	if ($noFocus) { pg_unlock_foreground }
	Remove-Item Env:OBS_PREGATE_ACTIONS -ErrorAction SilentlyContinue
	return $proc
}

# OBS has to close itself: the shutdown path is what is under test, so a case that ends by killing
# the process never ran the code it is supposed to check.
function pg_wait_self_exit($proc, [int]$timeoutSec) {
	$deadline = (Get-Date).AddSeconds($timeoutSec)
	while ((Get-Date) -lt $deadline) {
		if ($proc.WaitForExit(2000)) { return $true }
	}
	return $false
}

# "Freeing OBS context data" is what obs_free_data() logs (libobs/obs.c). Any output still registered
# at that point is torn down by libobs while its core video data goes away - the crash this suite
# exists to catch, so it is asserted directly instead of only watching for a crash report.
function pg_check_shutdown {
	# CmdletBinding is not decoration here. Without it a PowerShell function takes an unknown named argument
	# into $args and runs anyway, so a mistyped budget would silently widen what the suite refuses to accept
	# (AGENTS 9.10's rule for every helper a caller may protect): with the attribute, -MaxLeak is a bind error.
	[CmdletBinding()]
	param([string]$logText, [object[]]$crashes, [int]$exitCode, [bool]$selfExited, [int]$MaxLeaks = 0,
	     [string]$LeakDebt = '')

	pg_check $selfExited 'OBS quit by itself (scripted quit, never a kill)'
	# Exit 5 is --no-crash-dialog's own code (frontend/obs-main.cpp, EXIT_OBS_CRASHED): OBS took a crash and
	# answered it on stdout instead of opening the task-modal dialog a human would click. Naming it here
	# keeps 'the app died' apart from 'the app was killed' and 'the app hung'.
	$crashExit = ($exitCode -eq 5)
	pg_check ($exitCode -eq 0) "OBS exit code is 0 (was $exitCode$(if ($crashExit) { ' - OBS CRASHED, the crash dialog was suppressed' }))"
	pg_check ($crashes.Count -eq 0) "no crash report written ($($crashes -join ', '))"
	pg_check ($logText -match 'pregate: ') 'the pregate action hook ran, otherwise the case proves nothing'
	pg_check ($logText -match 'Freeing OBS context data') 'obs_free_data ran, so the shutdown was reached'

	$parts = $logText -split 'Freeing OBS context data'
	if ($parts.Count -gt 1) {
		pg_check ($parts[1] -notmatch "Output '[^']+': (stopping|User stopped)") `
			'no output was left registered when libobs started freeing its data'
	}

	# libobs counts what it had to destroy by itself, and says so. Anything left in those lists was still
	# owned by the frontend when obs_free_data() ran, which is after obs_shutdown() unloaded the plugin
	# modules - the object's type information then points at code that is gone. This is the assertion that
	# catches a leaked reference whether or not it happens to crash.
	#
	# The name is read from the line, never matched against a list. The census macro prints #type - whatever
	# registry libobs or this fork adds is printed under its own name - so a closed list silently exempts every
	# registry it does not name: `output|encoder|service` here hid `canvas(s)`, which is the one registry the
	# fork added, for as long as every Settings-card session leaked exactly one (the log census of this box:
	# `canvas=1` in 4 logs, no other name ever). AGENTS 3b's sentence names the three because that is all
	# upstream has; the rule is "any such line is a FAIL", and the reader of this line is what enforces it.
	$leaked = [regex]::Matches($logText, '\t(\d+) (\w+)\(s\) were remaining')
	$counts = @($leaked | ForEach-Object { $_.Groups[2].Value + '=' + $_.Groups[1].Value }) -join ', '
	pg_check ($leaked.Count -eq 0) "libobs found no objects still registered at shutdown ($counts)"

	# The other half of the shutdown ledger. libobs prints its live allocator block count at the end of every
	# real close (frontend/obs-main.cpp prints bnum_allocs()), and AGENTS 2a step 4 makes 0 the target. It sat
	# here as a note for weeks while three Settings-dialog sessions stayed at 44/66/156 live blocks and every
	# case reported green - a number nobody refuses is a number nobody reads, which is AGENTS 9.14's rule about
	# gating on the artifact rather than on intent. From round 196 it is asserted.
	#
	# Scope, said out loud because the sentence gets misread: this counter is the **libobs allocator** only
	# (bmalloc / bzalloc / brealloc-from-NULL / bmemdup / bstrdup - libobs/util/bmem.c). Qt `new`, the CRT heap
	# and a plugin's own malloc are invisible to it, so a green means "no libobs-allocator block was live at
	# exit", never "this process leaks nothing"; that second claim needs its own instrument.
	#
	# A case with a known debt declares it rather than muting the gate: -MaxLeaks N -LeakDebt '<what it is and
	# what would clear it>'. The budget and its reason print beside the number on every run, so a budget is a
	# dated admission on the transcript, and a new case inherits the strict default of 0.
	$leakMatch = [regex]::Match($logText, 'Number of memory leaks:\s*(\d+)')
	if (-not $leakMatch.Success) {
		pg_check $false 'the session printed its shutdown leak counter (no "Number of memory leaks:" line: it never came back through obs_main, so it was killed, hung, or died on the way down)'
		pg_say '  note  exit leak counter: ABSENT'
	} else {
		$leak = [int]$leakMatch.Groups[1].Value
		pg_check ($leak -le $MaxLeaks) "the libobs allocator returned every block it took (live at exit: $leak, budget: $MaxLeaks)"
		$leakNote = if ($MaxLeaks -ne 0) { " (budget ${MaxLeaks}: $LeakDebt)" } else { '' }
		pg_say "  note  exit leak counter: $leak$leakNote"
	}
}

# Read the growing log while the run goes up, so the case knows whether it is looking at a session that
# uploads or at one that was refused. OBS owns the log file, so the read has to ask for share mode
# read/write; and a refused first attempt is not the end of the story when reconnect is on, so the gate
# waits for the deadline and reports what it saw instead of guessing early.
function pg_wait_live {
	param([string[]]$LogsBefore, [int]$Want, [int]$TimeoutSec = 30)

	$deadline = (Get-Date).AddSeconds($TimeoutSec)
	$seen = 0
	while ((Get-Date) -lt $deadline) {
		$log = pg_newest_log $LogsBefore
		if ($log) {
			$text = ''
			try {
				$stream = [System.IO.File]::Open($log.FullName, [System.IO.FileMode]::Open,
					[System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
				$reader = [System.IO.StreamReader]::new($stream)
				$text = $reader.ReadToEnd()
				$reader.Dispose(); $stream.Dispose()
			} catch {}
			$seen = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
			# Answer as one hashtable: pg_say writes to the pipeline, so a note emitted from inside a
			# function whose result is a boolean arrives as a second value and the caller gets an array.
			if ($seen -ge $Want) { return @{ok = $true; seen = $seen} }
		}
		Start-Sleep -Milliseconds 700
	}
	return @{ok = $false; seen = $seen; note = "after $TimeoutSec s the log showed $seen of $Want destination(s) live"}
}

# Cycles and liveness, for the cases that start and stop sessions repeatedly.
#
# Scripted actions run as timers on the main window, so an action that never fires, or fires seconds late,
# means the UI thread was blocked: that is OBS being unresponsive, and a clean exit afterwards would hide it.
# Every start and stop also has to show up as a real output transition. A start that silently no-ops because
# the previous cycle's encoder never came free is exactly the stuck-encoder failure these cases look for, and
# it reads as a missing separator line in the log.
function pg_log_seconds {
	param($m)
	([int] $m.Groups[1].Value * 3600) + ([int] $m.Groups[2].Value * 60) + [int] $m.Groups[3].Value +
		([int] $m.Groups[4].Value / 1000.0)
}

function pg_check_cycles {
	param([string]$logText, [int]$streamStarts = 0, [int]$streamStops = 0, [int]$recStarts = 0,
		[int]$recStops = 0, [double]$latenessTolSec = 3.0, [double]$maxGraphicsStallMs = 2000,
		[double]$maxStopLatencySec = 0, [double]$fps = 0, [int]$frameAllowFrames = 80,
		[switch]$AllowRefusedStarts, [int]$minDeferredStarts = 0)

	$scheduled = @{}
	foreach ($m in [regex]::Matches($logText, '(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*pregate: ''([^'']+)'' scheduled for t\+(\d+) s')) {
		$armedAt = pg_log_seconds $m
		$scheduled[$m.Groups[5].Value + '@' + $m.Groups[6].Value] = @($armedAt, [double]$m.Groups[6].Value)
	}

	$worst = 0.0
	$worstKey = ''
	$fired = @{}
	foreach ($m in [regex]::Matches($logText, '(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*pregate: running ''([^'']+)'' \(t\+(\d+) s\)')) {
		$key = $m.Groups[5].Value + '@' + $m.Groups[6].Value
		$fired[$key] = $true
		if (-not $scheduled.ContainsKey($key)) { continue }
		$late = (pg_log_seconds $m) - $scheduled[$key][0] - $scheduled[$key][1]
		if ([math]::Abs($late) -gt [math]::Abs($worst)) {
			$worst = $late
			$worstKey = $key
		}
	}

	$missing = @($scheduled.Keys | Where-Object { -not $fired.ContainsKey($_) })
	pg_check ($missing.Count -eq 0) ("every scripted action ran, so the main loop stayed alive ($($scheduled.Count) scheduled, missing: $($missing -join ', '))")
	if ($scheduled.Count -gt 0) {
		pg_check ([math]::Abs($worst) -le $latenessTolSec) (
			"no action ran more than $latenessTolSec s after its timer (worst: $worstKey by $([math]::Round($worst, 2)) s)")
	}

	$seen = [ordered]@{
		'stream start' = ([regex]::Matches($logText, '==== Streaming Start ')).Count
		'stream stop'  = ([regex]::Matches($logText, '==== Streaming Stop ')).Count
		'rec start'    = ([regex]::Matches($logText, '==== Recording Start ')).Count
		'rec stop'     = ([regex]::Matches($logText, '==== Recording Stop ')).Count
	}
	$want = [ordered]@{'stream start' = $streamStarts; 'stream stop' = $streamStops; 'rec start' = $recStarts;
		'rec stop' = $recStops}
	foreach ($k in $want.Keys) {
		if ($want[$k] -le 0) { continue }
		pg_check ($seen[$k] -ge $want[$k]) ("$k happened at least $($want[$k]) time(s): the log shows $($seen[$k])")
	}

	# Refusals and forced teardowns: the fingerprints of an output or encoder that did not come free.
	$alarm = @('Failed to start output', 'is already active', 'Tried to start output', 'Tried to stop output',
		'Invalid call to obs_', 'Forcing shutdown', 'Failed to allocate memory', 'Failed to create',
		'start streaming refused', 'start recording refused')
	$hits = @()
	foreach ($line in ($logText -split "`r`n")) {
		foreach ($p in $alarm) {
			if ($line -match $p) {
				$hits += $line.Trim()
				break
			}
		}
	}
	foreach ($h in ($hits | Select-Object -First 6)) { pg_say "  note  refused or forced: $h" }
	if (-not $AllowRefusedStarts) {
		pg_check ($hits.Count -eq 0) "no start was refused and no output was forced down through the cycles ($($hits.Count) such lines)"
	} else {
		pg_check ($true) "a refused start is allowed by this case (the cycles it counts are the ones performed)"
	}

	# A streaming start that lands while the previous session is winding down is *deferred* by the frontend
	# and served by the stop handler once the last connection is down: the request is honoured, not lost (it
	# used to be refused and dropped, which is defect 2's restart window). The two log lines are that
	# contract's observable pair, so a deferral that is never served fails the run.
	$deferredStarts = ([regex]::Matches($logText, 'start streaming deferred')).Count
	$servedStarts = ([regex]::Matches($logText, 'serving the streaming start')).Count
	pg_check ($servedStarts -ge $deferredStarts) (
		"every streaming start deferred by a winding-down session was served ($deferredStarts deferred, $servedStarts served)")
	if ($minDeferredStarts -gt 0) {
		pg_check ($deferredStarts -ge $minDeferredStarts) (
			"this case entered the wind-down window at least $minDeferredStarts time(s): the log shows $deferredStarts deferral(s)")
	}

	# How long a stop takes to come home. A fan-out session has to walk every one of its connections down;
	# measured on a healthy cycle the separator follows the request by 1.2-1.9 s. Far above that means a
	# connection is being held - and while it is held StreamingActive() still answers "running", so every
	# start issued in that window is refused and lost. That window is what t16 drives on purpose.
	if ($maxStopLatencySec -gt 0) {
		$sepAt = @{}
		foreach ($kind in @('Streaming', 'Recording')) {
			$startTimes = @()
			$stopTimes = @()
			foreach ($m in [regex]::Matches($logText, "(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*==== $kind Start =+")) {
				$startTimes += pg_log_seconds $m
			}
			foreach ($m in [regex]::Matches($logText, "(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*==== $kind Stop =+")) {
				$stopTimes += pg_log_seconds $m
			}
			$sepAt[$kind] = @($startTimes, $stopTimes)
		}
		$lateStops = @()
		$worstStop = 0.0
		foreach ($m in [regex]::Matches($logText, '(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*pregate: running ''(stop|rec-stop)'' \(t\+(\d+) s\)')) {
			$kind = if ($m.Groups[5].Value -eq 'stop') { 'Streaming' } else { 'Recording' }
			$asked = pg_log_seconds $m
			$startTimes = @($sepAt[$kind][0] | Where-Object { $_ -lt $asked })
			$stopTimes = @($sepAt[$kind][1] | Where-Object { $_ -lt $asked })
			# Was anything of this kind actually running when the request came? A start that was refused
			# leaves nothing to stop, and then no separator may be demanded of the stop action that follows.
			$running = ($startTimes.Count -gt 0) -and
				(($stopTimes.Count -eq 0) -or ($startTimes[-1] -gt $stopTimes[-1]))
			if (-not $running) {
				pg_say ("  note  {0} at {1} s asked while nothing was running: nothing to bring down" -f
					$m.Groups[5].Value, $m.Groups[6].Value)
				continue
			}
			$finished = @($sepAt[$kind][1] | Where-Object { $_ -ge $asked } | Select-Object -First 1)
			if ($finished.Count -eq 0) {
				$lateStops += "$($m.Groups[5].Value) at $($m.Groups[6].Value) s never reported a finished stop"
				continue
			}
			$took = $finished[0] - $asked
			if ($took -gt $worstStop) { $worstStop = $took }
			if ($took -gt $maxStopLatencySec) {
				$lateStops += "$($m.Groups[5].Value) at $($m.Groups[6].Value) s took $([math]::Round($took, 2)) s"
			}
		}
		foreach ($s in ($lateStops | Select-Object -First 4)) { pg_say "  note  slow stop: $s" }
		pg_check ($lateStops.Count -eq 0) (
			"every stop of a session that was actually up finished within $maxStopLatencySec s of being asked (worst observed: $([math]::Round($worstStop, 2)) s)")
	}

	# Frame accounting over each output's own session window.
	#
	# The counters libobs prints at a stop belong to different lifetimes: "Total frames output: N" is
	# what one output sent, while its encoder's "Total frames drawn" spans the encoder's whole run,
	# which begins with the first consumer that started it. A recorder sharing that encoder, or a
	# destination attached later, is charged for frames drawn before it existed - comparing the two
	# counters called a healthy 2 s recording a loss of 296 of 359. The window of a stream output is
	# its session's "Streaming Start" to "Streaming Stop" separator, of the recorder the recording's,
	# and what an output should have delivered is fps times that window.
	#
	# The allowance is a start window, not a stop tail: a start reaches the ingest ~1.2 s after its request
	# (the connect), spawns its muxer ~1.2 s after it, and at launch waits for the graphics thread to exist -
	# while the drawn counter already counted from the request. The stop tail is intact, because the muxer
	# gates the close on the packet's capture timestamp (sys_dts_usec), so the file ends at the press. The
	# deficit is a constant 36-39 frames over runs of 3.2 s and of 24.3 s, and the containers hold exactly
	# what the log claims (a 2.0 s run holds 60 frames; the 181-of-219 run holds 181 packets), so 80 frames
	# is the allowance and the starved shape defect 1 left behind (12 frames of a 10 s run) is what fails it.
	pg_check_frame_windows -logText $logText -fps $fps -allowFrames $frameAllowFrames

	$g = [regex]::Match($logText, 'obs_graphics_thread\([^)]*\): min=([\d.]+) ms, median=([\d.]+) ms, max=([\d.]+) ms')
	if ($g.Success) {
		pg_say ("  note  graphics thread over the run: median {0} ms, max {1} ms (a frame period is 33.3 ms)" -f
			$g.Groups[2].Value, $g.Groups[3].Value)
		pg_check ([double]$g.Groups[3].Value -le $maxGraphicsStallMs) (
			"the graphics thread never stalled (max {0} ms over {1} ms)" -f $g.Groups[3].Value, $maxGraphicsStallMs)
	}
}

# What each output delivered across its own session window, against what that window calls for.
#
# An output's "Total frames output" counter is its own; the encoder's "Total frames drawn" spans the
# encoder's whole run, which starts with the first consumer that opened it - so a recorder sharing the
# encoder, or a destination attached later, is charged for frames drawn before it existed. The window
# of a stream output is its session's "Streaming Start"/"Streaming Stop" separators, the recorder's the
# recording's, and the number it should reach is fps times that window minus the start-window allowance: a
# start needs ~1.2 s to reach the ingest or to spawn its muxer, and the drawn counter counts from the request
# while the output sends only once its session is up. The stop tail is intact - the ffmpeg muxer closes the
# file on the packet's capture timestamp (sys_dts_usec), so the recording ends at the instant Stop was pressed.
function pg_check_frame_windows {
	param([string]$logText, [double]$fps = 30, [int]$allowFrames = 80)

	if ($fps -le 0) { $fps = 30 }

	# The case knows its own profile frame rate; without it a 25 fps profile would be measured against 30.
	$fm = [regex]::Match($logText, 'Output Size: \d+x\d+ (\d+(?:\.\d+)?) fps')
	if ($fm.Success) { $fps = [double]$fm.Groups[1].Value }

	$windows = New-Object System.Collections.Generic.List[object]
	$openKind = @{}
	foreach ($m in [regex]::Matches($logText,
			'(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*==== (Streaming|Recording) (Start|Stop) =+')) {
		$t = pg_log_seconds $m
		$kind = $m.Groups[5].Value
		if ($m.Groups[6].Value -eq 'Start') {
			$w = [pscustomobject]@{Kind = $kind; Start = $t; End = $null}
			$windows.Add($w)
			$openKind[$kind] = $w
			continue
		}
		if ($openKind.ContainsKey($kind)) {
			$openKind[$kind].End = $t
			$openKind.Remove($kind)
		}
	}

	# A session ended by quitting OBS has no "Streaming Stop" separator - the counters print during the
	# teardown, so the window is still open there. Its end is the last counter line of the run.
	$lastCounter = 0.0
	foreach ($m in [regex]::Matches($logText,
			"(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*Output '[^']+': Total frames output: \d+")) {
		$t = pg_log_seconds $m
		if ($t -gt $lastCounter) { $lastCounter = $t }
	}
	foreach ($w in @($openKind.Values)) {
		if ($lastCounter -gt $w.Start) { $w.End = $lastCounter }
	}

	if ($windows.Count -eq 0) {
		if ($lastCounter -gt 0) {
			pg_check $false 'the log carries output counters but no session separator, so the frames cannot be scored'
		} else {
			pg_say '  note  frame accounting: this log has no streaming or recording session to measure'
		}
		return
	}

	$bad = @()
	$measured = 0
	$worstLoss = 0
	$worstText = 'every run was too short to judge'

	# The two counters of a stop block belong to the run that just ended: "Total frames output" is what
	# this output sent, "Total drawn frames" what its encoder produced for it. They are written in
	# separate passes and interleave between outputs, so they are paired by output name and by index -
	# the i-th "frames output" of an output with the i-th "drawn frames" of the same output.
	#
	# A run shorter than two seconds is not judged: at 30 fps its entire frame count is inside the
	# latency allowance, and demanding 2.7 s of delivery from a 1.2 s reconnect is not a finding.
	$sent = @{}
	$drawn = @{}
	foreach ($m in [regex]::Matches($logText,
			"(\d{2}):(\d{2}):(\d{2})\.(\d{3}):\s*Output '([^']+)': Total (frames output|drawn frames): (\d+)")) {
		$t = pg_log_seconds $m
		$e = [pscustomobject]@{T = $t; N = [int]$m.Groups[7].Value}
		if ($m.Groups[6].Value -eq 'frames output') {
			if (-not $sent.ContainsKey($m.Groups[5].Value)) { $sent[$m.Groups[5].Value] = @() }
			$sent[$m.Groups[5].Value] += $e
		} else {
			if (-not $drawn.ContainsKey($m.Groups[5].Value)) { $drawn[$m.Groups[5].Value] = @() }
			$drawn[$m.Groups[5].Value] += $e
		}
	}

	foreach ($name in $drawn.Keys) {
		$dl = $drawn[$name]
		$sl = @()
		if ($sent.ContainsKey($name)) { $sl = $sent[$name] }
		for ($i = 0; $i -lt $dl.Count; $i++) {
			$t = $dl[$i].T
			$got = if ($i -lt $sl.Count) { $sl[$i].N } else { 0 }

			# The run this stop closes: the innermost window of its own kind containing the line, so a
			# recorder stopped inside a live stream is measured over its recording, not the stream.
			$w = $null
			foreach ($cand in $windows) {
				if ($null -eq $cand.End -or $cand.Start -ge $t -or $cand.End -lt $t) { continue }
				if ($null -eq $w -or ($cand.End - $cand.Start) -lt ($w.End - $w.Start)) { $w = $cand }
			}
			if ($null -eq $w) { continue }
			$span = $t - $w.Start
			if ($span -lt 2) { continue }

			$measured++
			$lost = $dl[$i].N - $got
			if ($lost -gt $worstLoss) {
				$worstLoss = $lost
				$worstText = "$name delivered $got of $($dl[$i].N) drawn over a $([math]::Round($span, 1)) s $($w.Kind) run"
			}
			if ($lost -gt $allowFrames) {
				$bad += "$name delivered $got of $($dl[$i].N) drawn over a $([math]::Round($span, 1)) s " +
					"$($w.Kind) run (lost $lost frames, allowance $allowFrames)"
			}
		}
	}

	if ($measured -eq 0) {
		pg_check $false ("the frame accounting judged none of the $($windows.Count) session windows " +
			'(every run shorter than two seconds, or no drawn-frame counter to read)')
		return
	}

	foreach ($b in ($bad | Select-Object -First 4)) { pg_say "  note  starved run: $b" }
	pg_check ($bad.Count -eq 0) (
		"$measured output runs delivered their encoder's frames (worst loss $worstLoss frames: $worstText)")
}

function pg_session {
	param([string]$Case, [string]$Actions, [int]$Destinations = 2, [int]$SharedKbps = 3000,
		[string]$OverrideOn = '', [int]$OverrideKbps = 500, [switch]$Stream, [switch]$Record,
		[switch]$Media, [switch]$Ingest, [int]$ExitTimeoutSec = 150, [string[]]$ExpectInLog = @(),
		[int]$ExpectLive = 0, [string]$Server = '', [switch]$Reconnect = $true,
		[int]$LiveTimeoutSec = 30, [int]$ExpectStreamStarts = 0, [int]$ExpectStreamStops = 0,
		[int]$ExpectRecStarts = 0, [int]$ExpectRecStops = 0, [double]$MaxStopLatencySec = 0,
		[switch]$AllowRefusedStarts, [int]$ExpectDeferredStarts = 0)

	pg_prepare_tree
	if (-not $Server) { $Server = pg_rtmp_url }
	if ($Ingest -and -not (pg_ingest_ready)) {
		pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
		return
	}
	$profile = "pregate-$Case"
	$collection = "pregate-$Case"
	[void](pg_install_profile -Name $profile -Destinations $Destinations -SharedKbps $SharedKbps `
		-OverrideOn $OverrideOn -OverrideKbps $OverrideKbps -Server $Server -Reconnect:$Reconnect)
	if (-not (pg_install_collection -Name $collection -WithMedia:$Media)) {
		pg_skip "a content-carrying scene needs a sample file (set OBS_PREGATE_MEDIA, looked for: $($PG.Media))"
		return
	}

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	# Not $ingest: PowerShell variable names are case-insensitive, and a local called $ingest overwrites the
	# -Ingest switch - the ingest then never gets started and the case runs against no listener at all.
	$session = $null
	if ($Ingest) {
		pg_say "  ingst starting the ingest ($($PG.MtxExe))"
		$session = pg_ingest_start $Case
		pg_say ("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)" +
			$(if ($session.apiMoved) { ', moved off the yml''s port - it was served by someone else' } else { '' }) +
			"), log $($session.log)")
	}
	pg_say "  run   profile=$profile destinations=$Destinations actions='$Actions'"

	$proc = pg_start_obs -Profile $profile -Collection $collection -Actions $Actions -Stream:$Stream -Record:$Record

	# A case that wants to shut a running session down has to have one. "Uploading" and "connected to
	# nothing" are different teardown paths, so scoring the shutdown of a session that never went live would
	# be testing something else while claiming to test this - say which one it was, and say it before the
	# shutdown checks get to look.
	if ($ExpectLive -gt 0) {
		$live = pg_wait_live -LogsBefore $logsBefore -Want $ExpectLive -TimeoutSec $LiveTimeoutSec
		if ($live.note) { pg_say ("  note  " + $live.note) }
		pg_check $live.ok ("the session was really uploading: $ExpectLive destination(s) reached 'is live' within $LiveTimeoutSec s")
	}

	$exited = pg_wait_self_exit $proc $ExitTimeoutSec
	$exitCode = -1
	if ($exited) {
		try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 }
	} else {
		try { $proc.Kill(); $null } catch {}
		Start-Sleep -Seconds 2
	}
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	# Keep the case's own OBS log. libobs retains only the ten newest logs, so a 19-case suite rotates its
	# evidence out before it finishes: a delivery red on a case that ran early had no log left to read.
	pg_save_log -Log $log -Name $Case
	if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; return }
	$text = [System.IO.File]::ReadAllText($log.FullName)
	pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

	# Every session case, not just the cycle cases: the actions were scheduled on the main window, so seeing
	# them all run near their time is the liveness proof; the cycle counts only mean something when given.
	pg_check_cycles -logText $text -streamStarts $ExpectStreamStarts -streamStops $ExpectStreamStops `
		-recStarts $ExpectRecStarts -recStops $ExpectRecStops -maxStopLatencySec $MaxStopLatencySec `
		-AllowRefusedStarts:$AllowRefusedStarts -minDeferredStarts $ExpectDeferredStarts

	if ($ExpectLive -gt 0) {
		$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
		pg_check ($live -ge $ExpectLive) "$ExpectLive destination(s) reached 'is live' (the log said $live)"
	}
	foreach ($pattern in $ExpectInLog) {
		pg_check ($text -match $pattern) "the log contains /$pattern/"
	}
	if ($session) {
		foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
		pg_ingest_stop $session
	}
}

# --- ingest: cases that count bytes on the wire, not labels in a dialog ------
function pg_ingest_ready { Test-Path $PG.MtxExe }

# The RTMP port the ingest serves and every case streams into. 1935 is the port mediamtx-api.yml names and the
# one the generated profile services carry, but Windows reserves dynamic TCP port ranges at boot
# (`netsh int ipv4 show excludedportrange protocol=tcp`) and a reservation that covers 1935 - which is what
# happened on 2026-11-10, range 1895-1994 - makes the ingest die on "listen tcp :1935: bind: access denied".
# The suite then spends 40 s per case reporting "the ingest never answered", which blames the code under test
# for a listener that could never exist. So the port is chosen by binding it: the first candidate that answers
# a bind is the number the generated yml, the profile services and the readiness probe agree on, and it is
# printed so a transcript names the port it measured. The same rule now covers a port a live broadcast already
# owns: the suite does not kill what it did not start, so the number is the thing that moves.
function pg_port_free([int]$port) {
	# A bind on the loopback is the honest test, and the listen table catches what a
	# wildcard listener claims on a specific address the probe would not see.
	if (Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue) { return $false }
	try {
		$probe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $port)
		$probe.Start()
		$probe.Stop()
		return $true
	} catch { return $false }
}

function pg_rtmp_port {
	if ($script:pgRtmpPort) { return $script:pgRtmpPort }
	foreach ($cand in @(1935, 19350, 19351, 19352, 19353, 19354)) {
		if (pg_port_free $cand) {
			$script:pgRtmpPort = $cand
			return $cand
		}
	}
	throw ('no RTMP port can be bound on the loopback (tried 1935 and 19350-19354); ' +
		'check "netsh int ipv4 show excludedportrange protocol=tcp"')
}

function pg_rtmp_url { "rtmp://127.0.0.1:$(pg_rtmp_port)/live" }

# The ingest's API port, chosen by the same bind test as the media port. 9997 is what mediamtx-api.yml names,
# but a box that carries a broadcast may run its own relay on it - and the suite kills only its own processes,
# so a taken 9997 must move the suite and not the relay. Every reader of the API goes through pg_api_url, which
# reports the number this process chose (the run's copy of the yml carries the same one).
function pg_api_port {
	if ($script:pgApiPort) { return $script:pgApiPort }
	$want = ([System.Uri]$PG.Api).Port
	foreach ($cand in @($want, 9987, 9998, 9999, 19997, 29997)) {
		if (pg_port_free $cand) {
			$script:pgApiPort = $cand
			return $cand
		}
	}
	throw ("no ingest API port can be bound (tried $want, 9987, 9998, 9999, 19997, 29997)")
}

function pg_api_url { "http://127.0.0.1:$(pg_api_port)" }

# A TCP connect is the only honest check that the RTMP port is really served: the ingest answers on its API
# even when the media listener it needs is the one that died, and a case that streams into nothing would
# report a shutdown problem instead of saying that nothing was ever uploaded.
function pg_tcp_open([string]$host_, [int]$port) {
	try {
		$client = [System.Net.Sockets.TcpClient]::new()
		$client.Connect($host_, $port)
		$client.Close()
		return $true
	} catch {
		return $false
	}
}

function pg_ingest_start {
	param([string]$Case = 'case', [string[]]$Paths = @())
	New-Item -ItemType Directory -Force -Path $PG.Work | Out-Null

	# An orphaned ingest would pass the API check below while refusing the RTMP port, and the case would then
	# fail on connections nothing attempted. So take the leftovers down - and only the suite's own: a relay the
	# user runs for a live broadcast has a config of its own, and killing by image name would end the broadcast
	# (pg_owned_procs). Then refuse to run at all if a port is still busy.
	$mine = @(pg_owned_procs -procs (pg_procs -names @('mediamtx.exe')))
	foreach ($p in $mine) { try { Stop-Process -Id ([int]$p.ProcessId) -Force -ErrorAction Stop } catch {} }
	if ($mine.Count) { Start-Sleep -Seconds 2 }
	$apiPort = pg_api_port
	$rtmpPort = pg_rtmp_port
	# The committed yml is the template; the run's copy names the ports that were actually free, so the ingest's
	# API and media listeners, the profile services and the readiness probe below all agree on those numbers.
	$conf = Join-Path $PG.Work 'mediamtx-run.yml'
	$yml = (([System.IO.File]::ReadAllText($PG.MtxConf) -replace
		'(?m)^rtmpAddress: :.*$', "rtmpAddress: :$rtmpPort") -replace
		'(?m)^apiAddress: :.*$', "apiAddress: :$apiPort")
	if ($Paths.Count) {
		# The fixture lists two paths on purpose ("MediaMTX refuses an unlisted path, so a wrong stream key
		# fails loudly"), and that rule is kept: a case that publishes to more - three destinations, or the
		# key a provider hands back in endpoint.authentication - names its paths and they join the run's own
		# copy of the config. Without this a correct publish is refused ("path '…' is not configured") and
		# the case reads a listener's configuration as a code failure (measured on the first t48 run, where
		# all three publishes reached the ingest, correctly named, and were turned away).
		$extra = ($Paths | ForEach-Object { "  ${_}:`n    source: publisher" }) -join "`n"
		$yml += "`n" + $extra
	}
	[System.IO.File]::WriteAllText($conf, $yml)
	foreach ($port in @($rtmpPort, $apiPort)) {
		$owner = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue |
			Select-Object -First 1
		if ($owner) {
			# The picker above chose this port by binding it, so an owner here won the race between the
			# bind and the launch - and it is not the suite's. Say whose it is, and do not touch it.
			$who = Get-Process -Id $owner.OwningProcess -ErrorAction SilentlyContinue
			throw ("port $port is served by pid $($owner.OwningProcess)" +
				$(if ($who) { " ($($who.ProcessName), $(if ($who.Path) { $who.Path } else { 'path unreadable' }))" } else { '' }) +
				' - a listener this suite did not start, and the suite will not kill what it did not start. ' +
				'Free the port, or move that listener off it; the suite does not kill by image name any more.')
		}
	}

	# One log per case, named after it, and the previous run's copies are swept: the shared file was
	# overwritten by the next case, so the ingest side of a starved run - the only witness that a
	# "delivered 13 of 295 frames" red came from the listener closing the publisher (a 10 s write timeout,
	# which the client then reports as "WriteN, RTMP send error 10053") and not from the code under test -
	# never outlived the case that produced it. The file of a case is replaced by that case's next run, so
	# the directory holds one log per case, not a growing history.
	$mtxLog = Join-Path $PG.Work ('mediamtx-' + $Case + '.log')
	if (Test-Path $mtxLog) { Remove-Item $mtxLog -Force -ErrorAction SilentlyContinue }
	$p = Start-Process -FilePath $PG.MtxExe -ArgumentList "`"$conf`"" -WorkingDirectory $PG.Work `
		-RedirectStandardOutput $mtxLog -RedirectStandardError "$mtxLog.err" -PassThru -WindowStyle Hidden

	# The ingest has to answer on its API before OBS is started: a run whose ingest never came up would fail
	# with "no destination reached is live", which blames the code under test for a missing listener.
	for ($i = 0; $i -lt 20; $i++) {
		Start-Sleep -Milliseconds 600
		$api = $false
		try {
			$null = Invoke-RestMethod -Uri "$(pg_api_url)/v3/paths/list" -TimeoutSec 3
			$api = $true
		} catch {}
		if ($api -and (pg_tcp_open '127.0.0.1' $apiPort) -and (pg_tcp_open '127.0.0.1' $rtmpPort)) {
			# The caller captures this value whole, so the function emits nothing: a pg_say line
			# here would land in the array and take $session.proc with it. The chosen ports
			# therefore travel inside the hashtable for the caller to print.
			return @{ proc = $p; log = $mtxLog; port = $rtmpPort; apiPort = $apiPort;
				apiMoved = ($apiPort -ne ([System.Uri]$PG.Api).Port) }
		}
	}

	$exited = $false
	try { $exited = $p.HasExited } catch {}
	$reason = ''
	if (Test-Path "$mtxLog.err") { $reason = (@(Get-Content "$mtxLog.err" -TotalCount 3) -join ' / ') }
	elseif (Test-Path $mtxLog) { $reason = (@(Get-Content $mtxLog -TotalCount 6) -join ' / ') }
	else { $reason = 'the ingest wrote nothing at all' }
	try { $p.Kill(); $null } catch {}
	throw "the ingest at $($PG.MtxExe) never answered on $(pg_api_url) (exited=$exited): $reason"
}

function pg_ingest_stop($ingest) {
	# A bare $null statement would emit to the output stream and corrupt any caller that captures the
	# function's return value, so the Kill is assigned.
	if ($ingest -and $ingest.proc) { try { $null = $ingest.proc.Kill() } catch {} }
}

function pg_ingest_reject_lines($ingest) {
	if (-not (Test-Path $ingest.log)) { return @() }
	@(Select-String -Path $ingest.log -Pattern 'rejected|closed an incoming|invalid' |
		Select-Object -First 6 -ExpandProperty Line)
}

function pg_ingest_path([string]$name) {
	foreach ($attempt in @($name, ($name -replace '/', '~1'), [uri]::EscapeDataString($name))) {
		try { return Invoke-RestMethod -Uri "$(pg_api_url)/v3/paths/get/$attempt" -TimeoutSec 5 } catch {}
	}
	try {
		$list = Invoke-RestMethod -Uri "$(pg_api_url)/v3/paths/list" -TimeoutSec 5
		foreach ($item in $list.items) { if ($item.name -eq $name) { return $item } }
	} catch {}
	return $null
}

# The rate the ingest counted on its way in, for every path over the same window: the paths are judged
# against each other, so sampling them at different times would compare two different pieces of content
# instead of two encoders. kbps is -1 when the path never appeared.
function pg_ingest_kbps_pair {
	param([string[]]$names, [int]$seconds = 15)

	$first = @{}
	foreach ($n in $names) {
		for ($i = 0; $i -lt 25 -and -not $first.ContainsKey($n); $i++) {
			$row = pg_ingest_path $n
			if ($row) { $first[$n] = $row } else { Start-Sleep -Seconds 1 }
		}
	}
	if ($first.Count -eq 0) { return $null }

	$probe = @($first.Values)[0]
	$fields = @($probe.PSObject.Properties | Where-Object { $_.Name -match 'Byte' } | ForEach-Object { $_.Name })
	$field = if ($fields -contains 'inboundBytes') { 'inboundBytes' } elseif ($fields.Count) { $fields[0] } else { '' }
	if (-not $field) { return $null }

	$t0 = Get-Date
	Start-Sleep -Seconds $seconds
	$out = @{}
	foreach ($n in $names) {
		$later = pg_ingest_path $n
		if ((-not $later) -or (-not $first.ContainsKey($n))) {
			$out[$n] = [pscustomobject]@{ kbps = -1.0; field = $field }
			continue
		}
		$dt = ((Get-Date) - $t0).TotalSeconds
		$out[$n] = [pscustomobject]@{
			kbps  = [math]::Round((([long]$later.$field - [long]$first[$n].$field) * 8.0 / $dt) / 1000.0, 1)
			field = $field
		}
	}
	return $out
}

# A session whose destinations are measured at the ingest rather than read back from the UI. With no
# override both paths must cost the profile bitrate; with one, that path must cost the override and the
# other must stay at the profile value, which is the whole point of encoding a destination of its own.
function pg_bitrate_case {
	param([string]$Case, [int]$Destinations = 2, [int]$SharedKbps = 3000, [string]$OverrideOn = '',
		[int]$OverrideKbps = 800, [int]$AudioKbps = 160, [int]$SampleSeconds = 15, [switch]$NoMedia)

	pg_prepare_tree
	if (-not (pg_ingest_ready)) {
		pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
		return
	}
	if ($OverrideOn -and -not $NoMedia) {
		if (-not (pg_install_collection -Name "pregate-$Case" -WithMedia)) {
			pg_skip "a content-carrying scene needs a sample file (set OBS_PREGATE_MEDIA, looked for: $($PG.Media))"
			return
		}
	}

	[void](pg_install_profile -Name "pregate-$Case" -Destinations $Destinations -SharedKbps $SharedKbps `
		-OverrideOn $OverrideOn -OverrideKbps $OverrideKbps)
	if (-not (pg_install_collection -Name "pregate-$Case" -WithMedia:(-not $NoMedia))) {
		pg_install_collection -Name "pregate-$Case" | Out-Null
	}

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$ingest = pg_ingest_start
	[Console]::WriteLine("  ingst ingest is up (pid $($ingest.proc.Id), RTMP on $($ingest.port), API on $($ingest.apiPort)" +
		$(if ($ingest.apiMoved) { ', moved off the yml''s port - it was served by someone else' } else { '' }) +
		"), log $($ingest.log)")
	$warmup = $SampleSeconds + 12
	$quitAt = $warmup + ($SampleSeconds * $Destinations) + 12
	pg_say "  run   profile=pregate-$Case shared=${SharedKbps}kb/s override-on='$OverrideOn' override=${OverrideKbps}kb/s"

	$proc = pg_start_obs -Profile "pregate-$Case" -Collection "pregate-$Case" `
		-Actions "quit@$quitAt" -Stream
	$live = pg_wait_live -LogsBefore $logsBefore -Want $Destinations -TimeoutSec 30
	if ($live.note) { pg_say ("  note  " + $live.note) }
	pg_check $live.ok "the session was really uploading before anything was sampled ($Destinations destination(s) live)"
	pg_say "  meas  sampling both paths together for $SampleSeconds s after a ${warmup}s warm-up"

	$names = @('live/pregate-a')
	if ($Destinations -ge 2) { $names += 'live/pregate-b' }
	$pair = pg_ingest_kbps_pair -names $names -seconds $SampleSeconds
	$rows = [ordered]@{}
	if ($pair) {
		$rows['a'] = $pair['live/pregate-a']
		if ($Destinations -ge 2) { $rows['b'] = $pair['live/pregate-b'] }
	}

	$exited = pg_wait_self_exit $proc 150
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else {
		try { $proc.Kill(); $null } catch {}
		Start-Sleep -Seconds 2
	}
	Start-Sleep -Seconds 2
	$log = pg_newest_log $logsBefore
	pg_save_log -Log $log -Name $Case
	if (-not $log) { pg_ingest_stop $ingest; pg_check $false 'OBS wrote a log file'; return }
	$text = [System.IO.File]::ReadAllText($log.FullName)
	pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

	# Audio and the RTMP framing ride along in the ingest counter, so the configured cost of a path is its
	# video plus the audio it shares.
	$expected = @{ a = ($SharedKbps + $AudioKbps); b = ($SharedKbps + $AudioKbps) }
	if ($OverrideOn -eq 'a') { $expected['a'] = $OverrideKbps + $AudioKbps }
	if ($OverrideOn -eq 'b') { $expected['b'] = $OverrideKbps + $AudioKbps }

	if ($rows.Count -eq 0) {
		pg_check $false 'the ingest reported the paths this session was supposed to publish'
		return
	}

	# What E6 changes is who pays for which encoder, so the pair is judged as a ratio. An encoder that is not
	# handed content complex enough to fill its target undershoots that target, and it undershoots on both
	# paths at once - an absolute window around the configured cost would be measuring the clip, not E6. The
	# absolute number here is only a floor proving something was actually moving.
	foreach ($id in @('a', 'b')) {
		if (-not $rows.Contains($id)) { continue }
		$measured = $rows[$id].kbps
		$want = $expected[$id]
		pg_say ("  meas  path {0}: {1} kb/s over {2} (configured cost {3} kb/s)" -f $id, $measured, $rows[$id].field, $want)
		pg_check ($measured -ge 0.35 * $want) ("path '{0}' carried a real stream: {1} kb/s against a configured {2}" -f
			$id, $measured, $want)
	}

	if ($rows.Count -ge 2 -and $rows['a'].kbps -gt 0 -and $rows['b'].kbps -gt 0) {
		$gotRatio = [math]::Round($rows['b'].kbps / $rows['a'].kbps, 3)
		$wantRatio = $expected['b'] / $expected['a']
		pg_check ([math]::Abs($gotRatio - $wantRatio) -le 0.15 * $wantRatio) (
			"path b costs {0} of path a, measured {1} (a={2} kb/s, b={3} kb/s)" -f
			[math]::Round($wantRatio, 3), $gotRatio, $rows['a'].kbps, $rows['b'].kbps)

		if ($OverrideOn) {
			$own = if ($OverrideOn -eq 'a') { $rows['a'].kbps } else { $rows['b'].kbps }
			# Named for what it is: the peer destination's own encode, seeded from the same
			# [AdvOut] settings. The two destinations do not share an encoder object - each card
			# names a definition of its own (AGENTS 9.13), which is what the adv_stream_<id>
			# check below proves.
			$peer = if ($OverrideOn -eq 'a') { $rows['b'].kbps } else { $rows['a'].kbps }
			pg_check ($own -lt 0.75 * $peer) (
				"the destination with its own bitrate pays less than its peer's seeded encode: $own against $peer kb/s")
			pg_check ($text -match 'adv_stream_[ab]') 'the destination built a video encoder of its own (named adv_stream_<id>)'
		}
	}
	if ($Destinations -ge 2) {
		pg_check ($text -notmatch 'multitrack-video') 'the plain streaming path was used, so no multitrack guard applies'
	}

	foreach ($line in (pg_ingest_reject_lines $ingest)) { pg_say "  note  ingest refused: $line" }
	pg_ingest_stop $ingest
}

<#
    Splits the requests one provider recorded into the two channels that send them, and gates each.

    WHY THIS EXISTS. A destination card dials its provider from two places, and the rules governing the two
    are not the same:

      - the page asks **on its own** - OBSBasicSettings::RunAutoLadderFetch, when the claim moves or the page
        opens. That path carries the cadence belts of AGENTS 9.14: the same-question skip, the
        kLadderAskFloorMs floor, and exactly ONE retry of a round trip that got no answer at all
        (destinationLadderRetriedAsk - "once per claim per card", a press is never retried because the person
        pressing Fetch IS the retry).
      - a person asks by pressing **Fetch** - OBSBasicSettings::FetchDestinationLadder, which runs NEITHER
        belt, because a person is allowed to ask again.

    A case that counts the provider's own request file alone is therefore measuring the SUM of two quantities
    with different contracts, and it goes red on correct behaviour the moment it presses the button it came to
    test: t45, t46 and t47 each click destMtvFetch_<id> and each asserted "asked exactly once", a number the
    app cannot honour without breaking the press contract (the automatic ask had already dialled).

    The channels are separable from the session log, because only the automatic path speaks it:

        streaming destination '<id>': the card asked its provider on its own - <reason>
        streaming destination '<id>': the ladder ask is held - ...
        streaming destination '<id>': the ladder was answered from cache - ...

    (the retry is the first line with reason "the provider did not answer the first request"; a cached answer
    prints the third and sends NO request, which is why the arithmetic below excludes it - AGENTS 9.14: a
    request that is not honoured is spoken, so the log is a complete ledger of what left the app).

    So this counts each and fails when the provider's total is not exactly the automatic asks plus the presses
    the case performed. That catches three things the single number it replaced could not tell apart: a flood
    (a request nobody asked for), a silent ask (a request with no log line behind it), and a press that got
    retried. Assert-only by design: pg_say writes to the output stream, so a helper that both printed and
    returned would mix its notes into the returned value.
#>
function pg_ladder_asks {
	[CmdletBinding()]
	param(
		[Parameter(Mandatory = $true)][AllowEmptyString()][string]$LogText,
		[Parameter(Mandatory = $true)][string]$Id,
		[Parameter(Mandatory = $true)][AllowEmptyString()][string]$ProviderRaw,
		[int]$Presses = 0,
		[int]$Auto = -1,
		[int]$Retries = -1,
		[string]$Label = ''
	)

	$tag = if ($Label) { "${Label}: " } else { "card '$Id': " }
	$q = [regex]::Escape($Id)
	$autoLines = @([regex]::Matches($LogText,
		"(?m)^.*streaming destination '$q': the card asked its provider on its own - .*$"))
	$retryLines = @($autoLines | Where-Object { $_.Value -match 'the provider did not answer the first request' })
	$held = @([regex]::Matches($LogText, "(?m)^.*streaming destination '$q': the ladder ask is held - .*$"))
	$cached = @([regex]::Matches($LogText,
		"(?m)^.*streaming destination '$q': the ladder was answered from cache - .*$"))
	$posts = @($ProviderRaw -split "`n" | Where-Object { $_.Trim() -ne '' })

	foreach ($l in $autoLines) {
		pg_say ("  meas  {0}the page asked on its own: {1}" -f $tag, ($l.Value -replace '^.*on its own - ', '').Trim())
	}
	foreach ($l in $held) {
		pg_say ("  meas  {0}an ask was held: {1}" -f $tag, ($l.Value -replace '^.*the ladder ask is held - ', '').Trim())
	}

	$asked = @($autoLines | Where-Object { $_.Value -notmatch 'the provider did not answer the first request' })
	if ($Auto -ge 0) {
		pg_check ($asked.Count -eq $Auto) (
			"$tag the page asked its provider on its own $Auto question(s) - $($asked.Count) ask line(s), " +
			"$($retryLines.Count) of them a retry (a press never prints this line, so presses are not counted here)")
	}
	if ($Retries -ge 0) {
		pg_check ($retryLines.Count -eq $Retries) (
			"$tag the automatic ask retried a round trip that got no answer $Retries time(s) - got $($retryLines.Count) " +
			"(the product allows one per claim per card; a press is never retried)")
	}
	pg_check ($posts.Count -eq $autoLines.Count + $Presses) (
		"$tag every request the provider recorded is accounted for: $($posts.Count) arrived = $($autoLines.Count) the " +
		"page asked + $Presses pressed ($($cached.Count) answered from cache cost no request, $($held.Count) held) - " +
		"an unexplained request is a flood, and a request with no line behind it is an ask that did not say who asked")
}

