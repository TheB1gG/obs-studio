# t44 - the quiet desktop: a suite run must not take the keyboard off the person working on the box.
#
# Why this is a case and not a comment: the gate runs on a machine that is also used - the development is
# livestreamed from this box (AGENTS.md section 9.10) and the developer types into an editor while the suite
# runs. Every window this suite opened used to activate itself: the OBS main window at startup, and the modal
# Settings dialog of the probe (t42, t25, t29, t30, t43). Keys typed during those moments landed in OBS, and
# the only way to see it is to watch the foreground window across a real run - a screenshot afterwards proves
# nothing, because the activation happens in the second the window appears.
#
# The mechanism under test is OBS_PREGATE_NOFOCUS, set by pg_start_obs for every launch. It arms three layers:
# the process starts -WindowStyle Minimized, and Qt applies that startup show state to the app's first window, so
# the main window arrives as a taskbar button; PregateNoFocusFilter (frontend/widgets/OBSBasic.cpp) locks the
# foreground on every window the run shows and hands the keyboard back to the window that held it before the
# show; and the Settings dialog carries Qt::WA_ShowWithoutActivating (frontend/settings/OBSBasicSettings.cpp).
# The first version of this had only the Qt attribute, and this case named two steals - the main window and the
# stats window - because a process launched from the foreground process' own child chain is granted the
# foreground, and windows created after the first one activate themselves.
#
# What is asserted: (a) the flag reached the binary (the log carries the no-focus line), (b) the run really
# opened a window and a modal dialog, so the measurement is not over an empty run, and (c) at no sampled moment
# was the foreground window owned by the process this case launched. (b) is not decoration: without it, a build
# that never showed a window would pass (c) for the wrong reason.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not $IsWindows) {
	pg_skip 'the foreground window is a Windows concept (GetForegroundWindow) - the suite gate is the Windows leg'
	pg_verdict 't44-quiet-desktop'
	exit $global:PGCODE
}

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the flag is read in-process, so it needs the rundir binary"
	pg_verdict 't44-quiet-desktop'
	exit $global:PGCODE
}

if (-not ('PgWin.Focus' -as [type])) {
	Add-Type -Namespace 'PgWin' -Name 'Focus' -MemberDefinition @'
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr hWnd, System.Text.StringBuilder text, int count);
[DllImport("user32.dll")] public static extern int GetWindowTextLengthW(IntPtr hWnd);
'@
}

function pg_fg_title([IntPtr]$h) {
	if ($h -eq [IntPtr]::Zero) { return '' }
	$len = [PgWin.Focus]::GetWindowTextLengthW($h)
	if ($len -le 0) { return '(no title)' }
	$sb = New-Object System.Text.StringBuilder ($len + 1)
	$null = [PgWin.Focus]::GetWindowTextW($h, $sb, $sb.Capacity)
	return $sb.ToString()
}

function pg_fg_pid([IntPtr]$h) {
	$owner = [uint32]0
	$null = [PgWin.Focus]::GetWindowThreadProcessId($h, [ref]$owner)
	return [int]$owner
}

# The window the person is typing into. GetForegroundWindow returns NULL on a desktop with no focus at all - a
# disconnected RDP session, a locked workstation, a service session - and then the case has nothing to measure:
# the assertion would be true only because nobody could lose focus, which makes it a SKIP, not a pass.
$baseline = [PgWin.Focus]::GetForegroundWindow()
if ($baseline -eq [IntPtr]::Zero) {
	pg_skip 'no foreground window on this desktop (no interactive session) - a focus steal cannot be measured'
	pg_verdict 't44-quiet-desktop'
	exit $global:PGCODE
}
"note: foreground at start: pid $(pg_fg_pid $baseline) '$(pg_fg_title $baseline)'"

$profile = 'pregate-t44-quiet'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)

# The dialog is the loudest of the two steals, so the run opens it, and the probe carries it: a step script of
# two steps ends with close, which clicks Cancel, so the modal loop exits and the scripted quit at t=20 is the
# real shutdown of a session that closed its own dialog (AGENTS.md section 3: never finish a run by killing).
$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t44'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null
$steps = 'page:output,close'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@6,quit@20'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

# Sample the foreground across the whole run: the main window appears ~2 s after launch, the dialog at t=6 s.
# The owned set is the suite's own processes by the ownership rules of AGENTS.md section 9.10 plus the process
# this case launched; it is refreshed every 2 s because a CIM query per 100 ms sample is CPU load of its own,
# and this case measures a window property, not frame delivery.
$steals = @{}
$owned = @(pg_owned_pids) + @($proc.Id)
$nextOwned = (Get-Date).AddSeconds(2)
$deadline = (Get-Date).AddSeconds(120)
$samples = 0
while (-not $proc.HasExited) {
	if ((Get-Date) -ge $deadline) { break }
	$samples++
	if ((Get-Date) -ge $nextOwned) {
		$owned = @(pg_owned_pids) + @($proc.Id)
		$nextOwned = (Get-Date).AddSeconds(2)
	}
	$fg = [PgWin.Focus]::GetForegroundWindow()
	$fgPid = pg_fg_pid $fg
	if ($owned -contains $fgPid) {
		$key = "$fgPid|$fg"
		if (-not $steals.ContainsKey($key)) {
			$steals[$key] = "pid $fgPid window '$(pg_fg_title $fg)'"
		}
	}
	Start-Sleep -Milliseconds 100
}

$exited = $proc.HasExited
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't44-quiet'
if (-not $log) { pg_check $false 'OBS wrote a log file'; pg_verdict 't44-quiet-desktop'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The flag reached the binary. A gate run over a binary that predates the source change is green over nothing
# (AGENTS.md section 3), and this line is the fingerprint that says the launched OBS carries the code.
pg_check ($text -match 'pregate: no-focus') 'the no-focus flag reached the frontend (the log names it)'

# The measurement has to have a window to bite on: the dialog opened, the probe armed (so the dialog showed, not
# just the action firing into a closed page), and the probe ran its last step - close - so the dialog showed and
# went away. A run that displayed no window at all would pass the steal count for the wrong reason.
pg_check ($text -match "pregate: running 'settings'") 'the run opened the Settings dialog (the steal this case is about)'
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed, so the dialog really showed'
pg_check ($text -match 'pregate-ui step: 2/2') 'the probe ran its last step (close), so the dialog showed and closed'

pg_check ($samples -ge 20) "the foreground was sampled across the run ($samples samples, ~$([math]::Round($samples / 10.0, 1)) s)"
pg_check ($steals.Count -eq 0) `
	"no window of the launched run took the foreground ($($steals.Count): $(($steals.Values) -join ' | ')))"

pg_verdict 't44-quiet-desktop'
exit $global:PGCODE

