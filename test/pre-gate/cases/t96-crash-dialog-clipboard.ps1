# t96 - the crash dialog's three buttons, driven from outside the process.
#
# Round 174 gave the dying dialog its Yes/No/Cancel contract (Yes copies the report, Cancel copies the path, No
# copies nothing), and since then that contract has been verified by an eye at the window and by nothing else:
# EVERY case in this suite runs with the dialog suppressed, because a task-modal box in an unattended run is the
# hang the suppression exists to prevent (2026-11-18, a scripted live multitrack session that sat on
# "OBS has crashed!" while its harness polled for an exit code). So a change to present_crash_report could take
# the clipboard copy away with the whole suite green.
#
# The gate opens it on purpose. OBS_PREGATE_ACTIONS=crash@<s> calls OBSProbeCrashDialog (frontend/obs-main.cpp),
# which runs the SAME present_crash_report a real fault runs, with a synthetic report; pg_start_obs's
# -CrashDialog switch is the declared exception that stops the harness from suppressing the box. The verb does
# not exit, and it REFUSES while suppression is in force, so the fourth round below measures that refusal
# instead of a hung modal - and every round ends on a scripted quit, which is the only way this case reaches the
# shutdown ledger of AGENTS 3b.
#
# The buttons are pressed with BM_CLICK through Win32, not with focus keys: OBS_PREGATE_NOFOCUS keeps a run's
# windows out of the foreground (AGENTS 9.10) and a task-modal box does take activation, so a driver that typed
# into it would be typing into whatever the person at the box is working in. BM_CLICK needs no foreground, no
# focus and no keyboard, and SMTO_ABORTIFHUNG keeps a wedged dialog costing milliseconds instead of the case.
#
# What each round pins:
#   Cancel   the clipboard holds the report's absolute path, and NOT the report body
#   Yes      the clipboard holds the report itself - sentinel, stack trace and all
#   No       the clipboard still holds the seed this case put there before the launch
#   refused  no window appears, the log says why, and the run still quits by itself with exit 0
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$CASE = 't96-crash-dialog-clipboard'
# The sentinel is the string OBSProbeCrashDialog puts in its synthetic report. It tells "the report went to the
# clipboard" from "only the path did", and it tells this case's deliberate report from a real crash next door -
# a crash report in the portable tree that does NOT carry it is a failure, not a leftover.
$SENTINEL = 'PREGATE-CRASH-SENTINEL-8f21'
# A per-run value, so the No round cannot pass on text some earlier session left on the clipboard.
$SEED = "t96-untouched-$([guid]::NewGuid().ToString('N').Substring(0, 12))"

# The instrument is proven before the first launch, because this case measures ONE thing: the clipboard. A
# session whose clipboard is dead reports six product defects that do not exist - measured 2026-12-12, after
# four green rounds earlier the same day, a value written and read back by PowerShell alone came back empty
# with GetClipboardOwner() == 0 and no OBS process anywhere. A gate that scores a channel the OS does not
# answer on measures nothing (AGENTS 8 rule 2), and its red lands on the app; so the case refuses to run and
# names the environment as the reason, the way t18-t21 refuse when the ingest is missing. The repair is on the
# box (a viewer wedged in the clipboard chain), never in this tree.
$CLIP_PROBE = "t96-clip-channel-$([guid]::NewGuid().ToString('N').Substring(0, 12))"
Set-Clipboard -Value $CLIP_PROBE
Start-Sleep -Milliseconds 200
$clipRead = try { Get-Clipboard -Raw } catch { "(unreadable: $($_.Exception.Message))" }
if ($clipRead -ne $CLIP_PROBE) {
	pg_skip "the Windows clipboard is not working in this session: a value written and read back by PowerShell alone, with no OBS involved, came back as '$clipRead'. Nothing this case asserts (the path on Cancel, the report on Yes, the seed kept on No, the silence on a suppressed crash) is measurable through a dead clipboard, so it does not run - re-run t96 once the box's clipboard works again."
	pg_verdict $CASE
	exit $global:PGCODE
}


Add-Type -Namespace T96 -Name Win -MemberDefinition @'
[DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
public static extern System.IntPtr FindWindowExW(System.IntPtr hParent, System.IntPtr hAfter, string lpszClass, string lpszWindow);
// PowerShell marshals a $null `string` argument so FindWindowExW matches NOTHING, which makes the enumerate-
// everything form unusable; real NULLs go through an IntPtr-typed overload of the same entry point.
[DllImport("user32.dll", EntryPoint = "FindWindowExW", SetLastError = true)]
public static extern System.IntPtr FindWindowExAny(System.IntPtr hParent, System.IntPtr hAfter, System.IntPtr lpszClass, System.IntPtr lpszWindow);
[DllImport("user32.dll")]
public static extern int GetDlgCtrlID(System.IntPtr hWnd);
[DllImport("user32.dll")]
public static extern uint GetWindowThreadProcessId(System.IntPtr hWnd, out uint lpdwProcessId);
[DllImport("user32.dll", CharSet = CharSet.Unicode)]
public static extern int GetWindowTextW(System.IntPtr hWnd, System.Text.StringBuilder lpString, int nMaxCount);
[DllImport("user32.dll", CharSet = CharSet.Unicode)]
public static extern int GetClassNameW(System.IntPtr hWnd, System.Text.StringBuilder lpString, int nMaxCount);
[DllImport("user32.dll")]
public static extern System.IntPtr SendMessageTimeoutW(System.IntPtr hWnd, uint Msg, System.IntPtr wParam, System.IntPtr lParam, uint fuFlags, uint uTimeout, out System.IntPtr lpdwResult);
[DllImport("user32.dll")]
public static extern bool IsWindowVisible(System.IntPtr hWnd);
'@

function Get-WindowText([System.IntPtr]$Hwnd) {
	if ($Hwnd -eq [System.IntPtr]::Zero) { return '' }
	$sb = New-Object System.Text.StringBuilder 8192
	[void][T96.Win]::GetWindowTextW($Hwnd, $sb, $sb.Capacity)
	return $sb.ToString()
}

function Get-WindowClass([System.IntPtr]$Hwnd) {
	if ($Hwnd -eq [System.IntPtr]::Zero) { return '' }
	$sb = New-Object System.Text.StringBuilder 256
	[void][T96.Win]::GetClassNameW($Hwnd, $sb, $sb.Capacity)
	return $sb.ToString()
}

# MessageBoxA(NULL, msg, "OBS has crashed!", MB_YESNOCANCEL|MB_TASKMODAL) is a #32770 top-level window of the
# process that showed it. Match the title AND the owning pid: the installed OBS shares this image name, and a
# driver that clicked into someone else's dialog would be answering a real user's crash (AGENTS 9.10). The
# process's own main-window handle is the fallback - measured on this box to name the box ('OBS has crashed!')
# while a top-level walk saw nothing, because an unfiltered FindWindowExW needs the NULL overload above.
function Find-CrashDialog([int]$ProcessId) {
	$h = [System.IntPtr]::Zero
	while ($true) {
		$h = [T96.Win]::FindWindowExW([System.IntPtr]::Zero, $h, '#32770', 'OBS has crashed!')
		if ($h -eq [System.IntPtr]::Zero) { break }
		$owner = [uint32]0
		[void][T96.Win]::GetWindowThreadProcessId($h, [ref]$owner)
		if ([int]$owner -eq $ProcessId) { return $h }
	}
	$p = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
	if ($p -and $p.MainWindowHandle -ne 0 -and $p.MainWindowTitle -eq 'OBS has crashed!') {
		$h = [System.IntPtr]$p.MainWindowHandle
		$owner = [uint32]0
		[void][T96.Win]::GetWindowThreadProcessId($h, [ref]$owner)
		if ([int]$owner -eq $ProcessId -and (Get-WindowClass $h) -eq '#32770') { return $h }
	}
	return [System.IntPtr]::Zero
}

function Wait-CrashDialog([int]$ProcessId, [int]$TimeoutSec) {
	$deadline = (Get-Date).AddSeconds($TimeoutSec)
	while ((Get-Date) -lt $deadline) {
		$h = Find-CrashDialog $ProcessId
		if ($h -ne [System.IntPtr]::Zero -and [T96.Win]::IsWindowVisible($h)) { return $h }
		Start-Sleep -Milliseconds 200
	}
	return [System.IntPtr]::Zero
}

# The three buttons of a MessageBox are its IDYES / IDNO / IDCANCEL children. Their CAPTIONS belong to the
# operating system - measured on this box: '&Ja', '&Nein', 'Abbrechen' - so a driver that looks them up in
# English finds nothing on a non-English Windows and reports a perfectly working dialog as missing (AGENTS 8
# rule 2: a green over a channel the widget does not answer on measures nothing, and a red on that channel
# blames the product for the operating system's language). The control id is locale-independent, and it is the
# thing round 174 actually changed: that a box with Yes/No/Cancel exists at all.
$IDCANCEL = 2
$IDNO = 7
$IDYES = 6

function Get-DialogButtons([System.IntPtr]$Dialog) {
	$out = @()
	$c = [System.IntPtr]::Zero
	while ($true) {
		$c = [T96.Win]::FindWindowExAny($Dialog, $c, [System.IntPtr]::Zero, [System.IntPtr]::Zero)
		if ($c -eq [System.IntPtr]::Zero) { break }
		if ((Get-WindowClass $c) -eq 'Button') {
			$out += [pscustomobject]@{ Hwnd = $c; Id = [T96.Win]::GetDlgCtrlID($c); Caption = (Get-WindowText $c) }
		}
	}
	return $out
}

function Get-DialogStatics([System.IntPtr]$Dialog) {
	$out = @()
	$c = [System.IntPtr]::Zero
	while ($true) {
		$c = [T96.Win]::FindWindowExAny($Dialog, $c, [System.IntPtr]::Zero, [System.IntPtr]::Zero)
		if ($c -eq [System.IntPtr]::Zero) { break }
		if ((Get-WindowClass $c) -eq 'Static') { $out += $c }
	}
	return $out
}

function Click-Window([System.IntPtr]$Hwnd) {
	if ($Hwnd -eq [System.IntPtr]::Zero) { return $false }
	$BM_CLICK = 0x00F5
	$SMTO_ABORTIFHUNG = 0x0002
	$res = [System.IntPtr]::Zero
	$ok = [T96.Win]::SendMessageTimeoutW($Hwnd, $BM_CLICK, [System.IntPtr]::Zero, [System.IntPtr]::Zero,
		$SMTO_ABORTIFHUNG, 3000, [ref]$res)
	return ($ok -ne [System.IntPtr]::Zero)
}

# One launch, one choice, everything the checks need read back afterwards. Every round runs the whole life of a
# session - start, the dialog, the button, the scripted quit - because the quit is what makes the shutdown
# ledger readable, and a case that ended by killing OBS would test no teardown at all (AGENTS 3).
function Invoke-CrashRound {
	param([string]$Name, [string]$Button, [string]$Seed, [switch]$CrashDialog)

	pg_say "  run   round '$Name' (button='$Button', dialog=$([bool]$CrashDialog))"
	if ($PSBoundParameters.ContainsKey('Seed')) { Set-Clipboard -Value $Seed }

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	# crash@6 lets the app finish starting (the dialog comes from a timer on the main window); quit@45 is the
	# net under the dialog rounds - it fires long after the click, and if the click never landed it still ends
	# the run instead of leaving a box on the desktop. The waits are sized to the round, not to the case: four
	# rounds have to fit under the runner's ceiling, and a round that needs its whole budget is a round whose
	# timeout gets blamed for the product.
	$actions = if ($CrashDialog) { 'crash@6,quit@30' } else { 'crash@6,quit@18' }
	$proc = pg_start_obs -Profile $profile -Collection $collection -Actions $actions -CrashDialog:$CrashDialog

	$dialog = [System.IntPtr]::Zero
	$dialogText = ''
	$bodyText = ''
	$buttonIds = @()
	$buttonCaptions = ''
	$buttonFound = $false
	$clicked = $false
	if ($CrashDialog) {
		$dialog = Wait-CrashDialog -ProcessId $proc.Id -TimeoutSec 25
		if ($dialog -ne [System.IntPtr]::Zero) {
			$dialogText = Get-WindowText $dialog
			$buttons = @(Get-DialogButtons $dialog)
			$buttonIds = @($buttons | ForEach-Object { $_.Id })
			# The captions are printed, never asserted: they are the operating system's words ('&Ja' on this
			# box), and the case's subject is which buttons exist and what each one copies.
			$buttonCaptions = (($buttons | ForEach-Object { "$($_.Id)='$($_.Caption)'" }) -join ' ')
			# The message body is OURS (CRASH_MESSAGE in frontend/obs-main.cpp) - that wording is what tells
			# the person which key does what, so it is fair to assert on it.
			$bodyText = ((@(Get-DialogStatics $dialog) | ForEach-Object { (Get-WindowText $_) }) -join ' | ')
			$wanted = switch ($Button) {
				'Yes' { $IDYES }
				'No' { $IDNO }
				'Cancel' { $IDCANCEL }
				default { -1 }
			}
			$btn = @(($buttons | Where-Object { $_.Id -eq $wanted }) | Select-Object -First 1)
			$buttonFound = ($btn.Count -eq 1)
			if ($buttonFound) { $clicked = Click-Window $btn[0].Hwnd }
		}
	}

	$exited = pg_wait_self_exit $proc 70
	$exitCode = -1
	if ($exited) {
		try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 }
	} else {
		# Only ever a failure path: pg_wait_self_exit has just said the scripted quit never happened, and the
		# checks below report exactly that. Nothing in this case turns green because of this line.
		try { $proc.Kill(); $null } catch { }
		Start-Sleep -Seconds 2
	}
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	pg_save_log -Log $log -Name "$CASE-$Name"
	$logText = ''
	if ($log) { $logText = [System.IO.File]::ReadAllText($log.FullName) }

	$clip = ''
	try { $clip = Get-Clipboard -Raw } catch { $clip = '(clipboard unreadable)' }
	# The box's own wording on the record every round that opened one: it is the text a person chooses on, and
	# a note printed once at the end from the LAST round would print the refused round's empty string.
	if ($dialog -ne [System.IntPtr]::Zero) {
		pg_say "  box   title='$dialogText' buttons: $buttonCaptions"
		pg_say "  box   body: $bodyText"
	}

	# The report this round writes is DELIBERATE, so pg_check_shutdown's "no crash report written" cannot be
	# taken wholesale: the filter is the sentinel, and a report without it is a real crash and fails the case.
	$newCrashes = @(pg_new_crashes $crashesBefore)
	$realCrashes = @($newCrashes | Where-Object {
		$body = Get-Content -LiteralPath (Join-Path $PG.Crashes $_) -Raw -ErrorAction SilentlyContinue
		(-not $body) -or ($body -notmatch [regex]::Escape($SENTINEL))
	})

	[pscustomobject]@{
		Name = $Name; Dialog = $dialog; DialogText = $dialogText; BodyText = $bodyText
		ButtonIds = $buttonIds; ButtonCaptions = $buttonCaptions; ButtonFound = $buttonFound
		Clicked = $clicked; Exited = $exited; ExitCode = $exitCode; LogText = $logText
		Clipboard = $clip; NewCrashes = $newCrashes; RealCrashes = $realCrashes
	}
}

# The checks every round owes, whatever button it pressed: the run was a real session that shut itself down, so
# the dialog was not the end of it and libobs got to tear itself down afterwards.
function Check-RoundShutdown($r) {
	pg_check $r.Exited "$($r.Name): OBS quit by itself (scripted quit, never a kill)"
	pg_check ($r.ExitCode -eq 0) "$($r.Name): OBS exit code is 0 (was $($r.ExitCode))"
	pg_check ($r.LogText -match 'pregate: ') "$($r.Name): the pregate action hook ran, otherwise the round proves nothing"
	pg_check ($r.LogText -match 'Freeing OBS context data') "$($r.Name): obs_free_data ran, so the shutdown was reached"
	pg_check ($r.LogText -notmatch 'were remaining') "$($r.Name): nothing was left registered at shutdown (AGENTS 3b)"
	pg_check ($r.RealCrashes.Count -eq 0) "$($r.Name): no REAL crash report appeared (only the probe's own): $($r.RealCrashes -join ', ')"
}

# The button SET is this product's decision (MB_YESNOCANCEL in present_crash_report); the captions belong to the
# operating system. So the gate asserts the ids and the sentence the person reads while choosing - CRASH_MESSAGE,
# which is ours - and only prints the captions (AGENTS 8 rule 2, and the measured '&Ja'/'&Nein'/'Abbrechen').
function Check-ButtonSet($r) {
	$got = @($r.ButtonIds | Sort-Object)
	pg_check (($got -join ',') -eq '2,6,7') ("$($r.Name): the box carries exactly Yes(6)/No(7)/Cancel(2) " +
		"(ids: $($r.ButtonIds -join ','); captions: $($r.ButtonCaptions))")
	pg_check ($r.BodyText -match 'copy the crash report to the clipboard') `
		"$($r.Name): the body states what Yes copies (our wording, the thing a person chooses on)"
	pg_check ($r.BodyText -match 'copy only the path') `
		"$($r.Name): and what Cancel copies"
	pg_check ($r.BodyText -match 'without copying anything') `
		"$($r.Name): and that No copies nothing"
}

pg_prepare_tree
$profile = "pregate-$CASE"
$collection = "pregate-$CASE"
[void](pg_install_profile -Name $profile -Destinations 1)
if (-not (pg_install_collection -Name $collection)) { pg_skip 'the empty collection fixture is missing'; pg_verdict $CASE; exit $global:PGCODE }


# --- Cancel: the path, and only the path -------------------------------------------------------------
$r = Invoke-CrashRound -Name 'cancel' -Button 'Cancel' -Seed $SEED -CrashDialog
pg_check ($r.Dialog -ne [System.IntPtr]::Zero) "cancel: the crash dialog opened (title '$($r.DialogText)')"
Check-ButtonSet $r
pg_check $r.ButtonFound 'cancel: the dialog presents a Cancel button (the three-button set is what round 174 gave it)'
pg_check $r.Clicked 'cancel: BM_CLICK reached the Cancel button'
$path = ''
if ($r.Clipboard) { $path = $r.Clipboard.Trim() }
pg_check ($path -like '*\Crash *.txt') "cancel: the clipboard holds a crash-report PATH (was '$path')"
pg_check ($path -and (Test-Path -LiteralPath $path)) "cancel: that path names a file that exists, so it is worth pasting"
pg_check ($r.Clipboard -notmatch [regex]::Escape($SENTINEL)) 'cancel: only the path crossed - the report body stayed in the file'
pg_check ($r.Clipboard -notmatch 'Stack trace') 'cancel: and no stack trace either'
Check-RoundShutdown $r

# --- Yes: the whole report ---------------------------------------------------------------------------
$r = Invoke-CrashRound -Name 'yes' -Button 'Yes' -Seed $SEED -CrashDialog
$clipHead = ''
if ($r.Clipboard) { $clipHead = ($r.Clipboard -split "`n")[0] }
pg_check ($r.Dialog -ne [System.IntPtr]::Zero) "yes: the crash dialog opened (title '$($r.DialogText)')"
Check-ButtonSet $r
pg_check $r.ButtonFound 'yes: the dialog presents a Yes button'
pg_check $r.Clicked 'yes: BM_CLICK reached the Yes button'
pg_check ($r.Clipboard -match [regex]::Escape($SENTINEL)) "yes: the clipboard holds the report itself (first line '$clipHead')"
pg_check ($r.Clipboard -match 'Stack trace') 'yes: the whole body crossed, not just its opening line'
pg_check ($r.NewCrashes.Count -ge 1) 'yes: the report file was written too - the dialog copies what it saved, not a second text'
Check-RoundShutdown $r

# --- No: nothing -------------------------------------------------------------------------------------
$r = Invoke-CrashRound -Name 'no' -Button 'No' -Seed $SEED -CrashDialog
$clip = $r.Clipboard
pg_check ($r.Dialog -ne [System.IntPtr]::Zero) "no: the crash dialog opened (title '$($r.DialogText)')"
Check-ButtonSet $r
pg_check $r.ButtonFound 'no: the dialog presents a No button'
pg_check $r.Clicked 'no: BM_CLICK reached the No button'
# The seed is per-run and this is the only assertion that can tell "No copies nothing" from "the copy silently
# failed on every button": the other two rounds prove a write CAN land, this one proves it does not always.
pg_check ($clip -eq $SEED) "no: the clipboard still holds the seed the case put there (was '$clip')"
pg_check ($clip -notmatch [regex]::Escape($SENTINEL)) 'no: neither the report nor its path reached it'
Check-RoundShutdown $r

# --- Suppressed: the refusal, not a hang -------------------------------------------------------------
# The shape every other case in this suite runs in, and the one this verb exists to refuse: without
# -CrashDialog the harness keeps --no-crash-dialog in force, so crash@ must answer with a log line and no
# window. A box here would sit on an unattended desktop until a human clicked it - the 2026-11-18 hang, in
# a new costume - and a case that only asserted "it did not hang" would pass on a run that did nothing at all.
# The probe verb's refusal is total, and that is the honest expectation: OBSProbeCrashDialog returns at its
# suppression check, BEFORE present_crash_report - so there is no box, nothing copied, and no report file
# either. A fabricated report from a verb that declined to run would be worse than no report: the crashes
# directory is how a session is read afterwards, and it must not carry a crash that never happened. (A REAL
# crash is the opposite order - present_crash_report writes the file first and only then chooses box or
# stdout - which is why every other case in this suite still gets its crash report with the box suppressed.)
$r = Invoke-CrashRound -Name 'refused' -Seed $SEED
pg_check ($r.Dialog -eq [System.IntPtr]::Zero) 'refused: no box opened while the harness suppresses the dialog'
pg_check ($r.LogText -match 'pregate: crash@ refused') 'refused: the refusal is spoken in the log rather than silent (AGENTS 9.14)'
pg_check ($r.Clipboard -eq $SEED) "refused: nothing was copied from a suppressed crash (was '$($r.Clipboard)')"
pg_check ($r.NewCrashes.Count -eq 0) "refused: and no report file was fabricated either (found: $($r.NewCrashes -join ', '))"
Check-RoundShutdown $r

pg_verdict $CASE
exit $global:PGCODE
