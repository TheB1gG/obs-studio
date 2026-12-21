# t88 - a destination's picture claim follows a [Video] section edited **on disk**, and a person's number does not.
#
# WHY THIS CASE EXISTS. The user's report of 2026-12-07, one round after the dropdown ceilings were made to follow
# an Apply: "The settings drift apart, while you change the profiles on disk. The GoLive settings still showed the
# config from when Video was set to 3840x2160 but you restarted OBS with a 1280x720 video resolution, and the
# settings did not update. Maybe we can write in the fetched settings for which resolution and FPS they were
# fetched, so they get updated if you change settings in .ini and not via UI?"
#
# The fetched answer was not the stale thing - LadderAskSignature hashes the URL, the key, the claim AND the live
# obs_video_info, so a 4K answer can never be served to a 720p session. What was stale is the **claim**:
# basic.ini carried [Stream-a] MultitrackVideoRequestSizeAuto=false with CanvasWidth/Height=3840x2160 while
# [Video] ran BaseCX=1280 BaseCY=720. The claim keys ARE the request (constructMultitrackClaim reads them behind
# the Auto flags), so the provider was legitimately asked for a 4K ladder - and the claim got there because
# un-ticking Auto leaves the field showing the SESSION, whose text the next commit stores as the card's claim.
# Nothing recorded that it had been a copy, so nothing could tell the copy from a choice.
#
# THE FIX THIS CASE PINS (OBSBasicSettings_Destinations.cpp, FollowStaleMaxResClaim): every claim commit stamps
# the session it was made against into [Stream-<id>] MultitrackVideoRequestClaimedFrom. A claim equal to its own
# stamp is provably a copy; when the session it names no longer runs, the claim follows the session - once, in the
# log, on the sentence under the row, and into the file on Apply. A claim that differs from its stamp is the
# person's and is never rewritten; it is only named, beside the session it outranks.
#
# WHAT THIS CASE PINS DOWN, on three fixture cards and one launch:
#
#   a  claim 3840x2160@60, stamp 3840x2160@60, session 1280x720@30 -> the copy: claim_state='followed', and the
#      field, the sentence, the staged keys and (after Apply) the FILE all name 1280x720@30/1, stamp included.
#   b  claim 1920x1080@60, stamp 3840x2160@60, session 1280x720@30 -> the choice: claim_state='chosen', the number
#      survives unchanged on the widget and on disk, and the sentence names claim and session both.
#   c  claim 1280x720@30, stamp 1280x720@30, session 1280x720@30   -> the true one: claim_state='current', and a
#      claim that already describes reality is not touched at all.
#
# The three read as one proof: `followed` on a and c identical on disk would mean the pass rewrites everything,
# and `chosen` on b is what stops it being a machine that overwrites user settings because a file moved.
#
# Nothing dials a provider: the fixture carries no configuration URL, so the follow's ask returns before it
# records a request - asserted with asks='0' on every card (AGENTS 9.14's budget for outbound asks). Nothing is
# killed: the run closes its dialog and quits itself, and pg_check_shutdown fails on a "were remaining" line
# (AGENTS 3b) or a crash report newer than the launch.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
# A review window a human is looking at is not a stray; OBS_PREGATE_KEEP_PID carries its pid (AGENTS 9.10).
$t88Keep = @()
if ($env:OBS_PREGATE_KEEP_PID) {
	$t88Keep = @($env:OBS_PREGATE_KEEP_PID -split '[,\s]+' | Where-Object { $_ } | ForEach-Object { [int]$_ })
}
pg_kill_strays -ExcludePid $t88Keep

$profile = 'pregate-t88'
[void](pg_install_profile -Name $profile -Destinations 4)
$dir = Join-Path $PG.Profiles $profile
$ini = Join-Path $dir 'basic.ini'

# The session the file names, written by hand rather than through the UI: this case is about a profile whose
# [Video] section moved while the app was not looking, so the fixture states the file the way an editor would.
$text = [System.IO.File]::ReadAllText($ini)
$text = $text -replace '(?m)^BaseCX=.*$', 'BaseCX=1280'
$text = $text -replace '(?m)^BaseCY=.*$', 'BaseCY=720'
$text = $text -replace '(?m)^OutputCX=.*$', 'OutputCX=1280'
$text = $text -replace '(?m)^OutputCY=.*$', 'OutputCY=720'
$text = $text -replace '(?m)^FPSCommon=.*$', 'FPSCommon=30'

# The three provenances. The stamp text is the app's own format - the row's size text, '@', the trimmed rate from
# FpsEntryText - because the comparison is a string compare on purpose: writing the stamp in some other shape
# would make every claim look chosen (MaxResSessionStamp in OBSBasicSettings_Destinations.cpp).
function pg_claim([string]$section, [string]$w, [string]$h, [string]$fps, [string]$stamp)
{
	$lines = @(
		$section,
		'MultitrackVideoRequestSizeAuto=false',
		'MultitrackVideoRequestFpsAuto=false',
		"MultitrackVideoRequestCanvasWidth=$w",
		"MultitrackVideoRequestCanvasHeight=$h",
		"MultitrackVideoRequestOutputWidth=$w",
		"MultitrackVideoRequestOutputHeight=$h"
	)
	# An empty $fps writes no rate keys at all - the shape the review profile of 2026-12-07 actually carries
	# (Auto off, a size claimed, no Fps key), which is the half-claimed case the judgement must handle: a
	# card that never claimed a rate must not have one invented for it by a follow.
	if ($fps) {
		$lines += @("MultitrackVideoRequestFps=$fps", 'MultitrackVideoRequestFpsDenominator=1')
	}
	$lines += "MultitrackVideoRequestClaimedFrom=$stamp"
	($lines -join "`n") + "`n`n"
}
# The template already opens [Stream-a]/[Stream-b]/[Stream-c]/[Stream-d]; the keys go in right after each header,
# the way t45 stages its claim, so nothing here has to invent a section.
foreach ($one in @(@('a', 3840, 2160, 60, '3840x2160@60'), @('b', 1920, 1080, 60, '3840x2160@60'),
		   @('c', 1280, 720, 30, '1280x720@30'), @('d', 3840, 2160, '', '3840x2160@60'))) {
	$block = pg_claim "[Stream-$($one[0])]" $one[1] $one[2] $one[3] $one[4]
	$text = $text.Replace("[Stream-$($one[0])]" + "`n", "[Stream-$($one[0])]" + "`n" + $block)
}
[System.IO.File]::WriteAllText($ini, $text)
pg_say '  note  fixture: a is a copy of a 4K60 session that is gone, b is a chosen 1080p60, c matches the 720p30 run'
pg_say '  note  d claims a size and no rate at all - the review profile shape - and must follow without gaining a rate'

$steps = @(
	'page:output',
	'click:destinationExpander#1', 'delay:400',
	'mtv:a',
	'mtv:b',
	'mtv:c',
	'mtv:d',
	'apply', 'delay:1500',
	'grab:output',
	'close'
)
# ONE comma-separated string (AGENTS 8 rule 8): an array assigned to $env: joins with spaces, and the probe then
# arms a single step holding the whole script and scores the state BEFORE every edit.
$env:OBS_PREGATE_UISTEPS = ($steps -join ',')
$stepsRun = ($steps -join ',').Split(',').Count

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t88'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@6,quit@60'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 130
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't88'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't88-claim-stamp-follows-file'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") "the step script ran through its last step ($stepsRun steps)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every probe step found its widget (a MISS names the entry that is not there)'
pg_check ($text -notmatch 'video mode not applied') 'no Apply needed the refusal: the video mode was never blocked'

function pg_mtv_line([string]$id)
{
	$m = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '$id' .*$"))
	if ($m.Count -eq 0) { return $null }
	return $m[0].Value.Trim()
}
function pg_field([string]$line, [string]$name)
{
	if (-not $line) { return '' }
	return [regex]::Match($line, "$name='([^']*)'").Groups[1].Value
}

$lineA = pg_mtv_line 'a'
$lineB = pg_mtv_line 'b'
$lineC = pg_mtv_line 'c'
pg_check ($lineA -and $lineB -and $lineC) 'all three cards answered the probe'
if (-not ($lineA -and $lineB -and $lineC)) {
	pg_verdict 't88-claim-stamp-follows-file'
	exit $global:PGCODE
}

# Read every field into a name before asserting on it: a message that interpolates a call with quoted arguments
# yields () and a green over a value that never printed measures nothing (AGENTS 8 rule 9, measured in t59).
$aState = pg_field $lineA 'claim_state'
$aSize = pg_field $lineA 'claim_size'
$aFps = pg_field $lineA 'claim_fps'
$aFrom = pg_field $lineA 'claim_from'
$aField = pg_field $lineA 'maxres_field'
$aInfo = pg_field $lineA 'maxres_info'
$aAsks = pg_field $lineA 'asks'
$bState = pg_field $lineB 'claim_state'
$bSize = pg_field $lineB 'claim_size'
$bFrom = pg_field $lineB 'claim_from'
$bInfo = pg_field $lineB 'maxres_info'
$bAsks = pg_field $lineB 'asks'
$cState = pg_field $lineC 'claim_state'
$cSize = pg_field $lineC 'claim_size'
$cAsks = pg_field $lineC 'asks'

foreach ($one in @(@('a', $aState, $aSize, $aFps, $aFrom, $aField, $aAsks),
		   @('b', $bState, $bSize, '', $bFrom, '', $bAsks),
		   @('c', $cState, $cSize, '', '', '', $cAsks))) {
	pg_say ("  mtv   {0} state={1} claim={2}@{3} from={4} field={5} asks={6}" -f $one[0], $one[1], $one[2], $one[3],
		$one[4], $one[5], $one[6])
	# No address on these cards: an ask would be a provider call nobody asked for (AGENTS 9.14).
	pg_check ($one[6] -eq '0') "card $($one[0]) dialled no provider on its way through (asks='$($one[6])')"
}

# --- a: the provable copy follows the session the file names.
pg_check ($aState -eq 'followed') "card a judged its claim a copy of a session that is gone (claim_state='$aState')"
pg_check ($aSize -eq '1280x720') "and the claim now names the picture that runs ('$aSize', was 3840x2160)"
pg_check ($aFps -eq '30/1') "with the rate that runs ('$aFps', was 60/1)"
pg_check ($aFrom -eq '1280x720@30') "the stamp moved with it, or the next launch would call this copy chosen (claim_from='$aFrom')"
pg_check ($aField -eq '1280x720') "the field shows the followed picture (maxres_field='$aField')"
pg_check ($aInfo -match 'copied') `
	"and the sentence under the row says the repair out loud rather than leaving a new number unexplained (maxres_info='$aInfo')"
pg_check ($text -match 'picture claim \(3840x2160@60\) was a copy of a session that no longer runs') `
	'the follow is readable from the log, naming the session it copied (AGENTS 9.14: a number that moves is spoken)'

# --- b: the chosen claim survives, named and untouched.
pg_check ($bState -eq 'chosen') "card b judged its claim the user's own (claim_state='$bState')"
pg_check ($bSize -eq '1920x1080') "and the number it was given is the number it kept (claim_size='$bSize')"
pg_check ($bFrom -eq '3840x2160@60') "with its own provenance left alone (claim_from='$bFrom')"
pg_check (($bInfo -match '1920x1080') -and ($bInfo -match '1280x720')) `
	"while the sentence names both the claim and the session it outranks (maxres_info='$bInfo')"

# --- c: a claim that already matches reality is not a thing to do.
pg_check ($cState -eq 'current') "card c, whose claim is the running picture, answered current (claim_state='$cState')"
pg_check ($cSize -eq '1280x720') "and stayed where it was (claim_size='$cSize')"

# --- d: the half-claimed card - the review profile's real shape. It follows on the half it claimed and gains no
# rate claim from the repair: the row never offered one, so the app must not invent one (AGENTS 9.2).
$lineD = pg_mtv_line 'd'
$dState = pg_field $lineD 'claim_state'
$dSize = pg_field $lineD 'claim_size'
$dFps = pg_field $lineD 'claim_fps'
$dFrom = pg_field $lineD 'claim_from'
$dAsks = pg_field $lineD 'asks'
pg_check ($lineD -and $dState -eq 'followed') "card d followed on its claimed half alone (claim_state='$dState')"
pg_check ($dSize -eq '1280x720') "its claimed size moved to the session ('$dSize', was 3840x2160)"
pg_check ($dFps -eq '(session)') "and the rate stayed unclaimed, which is what its card ever said (claim_fps='$dFps')"
pg_check ($dFrom -eq '1280x720@30') "with the stamp restated whole (claim_from='$dFrom')"
pg_check ($dAsks -eq '0') "and no provider was dialled to do it (asks='$dAsks')"

# --- the file, after Apply. The profile is the interface between runs, harnesses and users, so this is where the
# fix either lands or does not; the widget alone would pass on a restatement that never reached disk (AGENTS 9.5).
$onDisk = [System.IO.File]::ReadAllText($ini)
function pg_section([string]$body, [string]$section, [string]$key)
{
	# A profile written by the app can carry several physical occurrences of the same section (the fixture
	# inserts the claim block after the template header, and Save writes its own section body). The parser's
	# answer is the later occurrence, so score the value the app would read - not the first empty header.
	$blocks = @([regex]::Matches($body, "(?ms)^\[$section\]\r?\n(.*?)(?=^\[|\z)"))
	for ($i = $blocks.Count - 1; $i -ge 0; $i--) {
		$value = [regex]::Match($blocks[$i].Groups[1].Value, "(?m)^$key=(.*)$").Groups[1].Value.Trim()
		if ($value -ne '') { return $value }
	}
	return ''
}
$aDiskW = pg_section $onDisk 'Stream-a' 'MultitrackVideoRequestCanvasWidth'
$aDiskH = pg_section $onDisk 'Stream-a' 'MultitrackVideoRequestCanvasHeight'
$aDiskF = pg_section $onDisk 'Stream-a' 'MultitrackVideoRequestFps'
$aDiskS = pg_section $onDisk 'Stream-a' 'MultitrackVideoRequestClaimedFrom'
$bDiskW = pg_section $onDisk 'Stream-b' 'MultitrackVideoRequestCanvasWidth'
$bDiskS = pg_section $onDisk 'Stream-b' 'MultitrackVideoRequestClaimedFrom'
$cDiskW = pg_section $onDisk 'Stream-c' 'MultitrackVideoRequestCanvasWidth'

pg_check ($aDiskW -eq '1280') "Apply wrote the followed width into the profile (file says '$aDiskW')"
pg_check ($aDiskH -eq '720') "with the height ('$aDiskH')"
pg_check ($aDiskF -eq '30') "and the rate ('$aDiskF')"
pg_check ($aDiskS -eq '1280x720@30') "beside its restamped session (ClaimedFrom='$aDiskS')"
pg_check ($bDiskW -eq '1920') "the chosen claim of card b is on disk exactly as it was written ('$bDiskW')"
pg_check ($bDiskS -eq '3840x2160@60') "with its original stamp, so the next launch still knows it was chosen ('$bDiskS')"
pg_check ($cDiskW -eq '1280') "and card c was never rewritten at all ('$cDiskW')"
# Card d is the half-claimed one: the follow moved its claimed size and left the rate it never claimed absent -
# a repair that wrote MultitrackVideoRequestFps would have turned the app's guess into the user's request.
$dDiskF = pg_section $onDisk 'Stream-d' 'MultitrackVideoRequestFps'
$dDiskW = pg_section $onDisk 'Stream-d' 'MultitrackVideoRequestCanvasWidth'
pg_check ($dDiskF -eq '') "the file gained no rate key for card d (MultitrackVideoRequestFps='$dDiskF')"
pg_check ($dDiskW -eq '1280') "and the followed size is what the file carries ('$dDiskW')"

pg_verdict 't88-claim-stamp-follows-file'
exit $global:PGCODE


