# t46 - three provider refusals reach the card, and none of them becomes a ladder.
#
# The card's fetch has no parent widget to hand the provider's status check, and that is the whole point of the
# case. The prepare path answers a provider status that is not "success" with a modal Yes/No dialog: it has a
# parent, and a stream about to start that the user can cancel. The card passes no parent (a refusal there is a
# line on the card, not an aborted start), so the status handler's warning path has nobody to ask and returns
# without throwing: the rejection document arrives as a usable Config. Before this case the card previewed it -
# a provider that answered "Unavailable" with no renditions produced a ladder line and a preview marker.
#
# What it pins down, per destination, in one session:
#   - status "error" (the provider's rejection shape, no renditions): the provider's own words land on the
#     card, verbatim (AGENTS 9.4), and the ladder line says nothing new;
#   - a result string the client does not know (StatusResult::Unknown): the same, and the probe chain runs its
#     last step afterwards - the proof that no modal dialog was opened on the settings dialog, because a modal
#     exec() takes the step chain with it (t42 learned that from a staged rebuild);
#   - an empty document (no status, no renditions): the card refuses in its own words, because "the provider
#     recommends nothing" is not a ladder a user can read;
#   - each card asks its OWN endpoint with its OWN key: three providers on three ports, three destinations, and
#     each listener received the key of its destination (StreamingDestinations::createService(id), staged edits
#     included) - and no key appears in the OBS log (AGENTS 9.3);
#   - nothing was created and nothing applied: the profile's encoder files are byte-identical, every card's
#     ladder line is what it was before the request, and the dialog ends on Cancel;
#   - OBS quits by itself and frees every object it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't46-ladder-fetch-refusal'
	exit $global:PGCODE
}

# Three ports this case can bind, claimed by binding and never by killing what is on them (AGENTS 9.10).
$ports = @()
foreach ($cand in 41913..41942) {
	if ($ports.Count -ge 3) { break }
	if (pg_port_free $cand) { $ports += $cand }
}
pg_check ($ports.Count -eq 3) "three provider ports can be bound (found $($ports.Count) in 41913-41942)"
if ($ports.Count -lt 3) { pg_verdict 't46-ladder-fetch-refusal'; exit $global:PGCODE }

$profile = 'pregate-t46'
$ids = @('a', 'b', 'c')
$modes = @('error', 'reject', 'silent')
$words = @('provider refused', 'provider declined', 'no renditions')
$keys = @{}
foreach ($id in $ids) { $keys[$id] = "pregate-t46-key-$id" }
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile

# Every destination asks a provider of its own. Destination a follows the profile's service, so its address
# lives in service.json; b and c own their endpoints (OwnService=true in the installed profile), so theirs
# live in service_b.json / service_c.json - the files the cards' own fields write (AGENTS 9.1: the address is
# per destination, and no global override is added to make a test work).
function Set-DestinationService {
	param([string]$File, [string]$Key, [int]$Port)
	[System.IO.File]::WriteAllText($File,
		('{"type":"rtmp_custom","settings":{"server":"rtmp://refuse.test/live","key":"' + $Key +
		'","multitrack_video_configuration_url":"http://127.0.0.1:' + $Port + '/ladder"}}'))
}
# -Ladder is mandatory; a refusal mode never serves it.
$ladder = Join-Path $PG.Work 't46-ladder.json'
if (-not (Test-Path $ladder)) { [System.IO.File]::WriteAllText($ladder, '{}') }
Set-DestinationService -File (Join-Path $dir 'service.json') -Key $keys.a -Port $ports[0]
Set-DestinationService -File (Join-Path $dir 'service_b.json') -Key $keys.b -Port $ports[1]
Set-DestinationService -File (Join-Path $dir 'service_c.json') -Key $keys.c -Port $ports[2]

# The files the app must leave alone: a refusal applies nothing.
$guard = @('streamEncoder.json', 'encoders.json') | Where-Object { Test-Path (Join-Path $dir $_) }
$before = @{}
foreach ($f in $guard) { $before[$f] = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash }

# The three providers, each in a refusal shape, each started and stopped by this case (AGENTS 9.10).
$seenFiles = @{}
$providers = @()
for ($i = 0; $i -lt 3; $i++) {
	$id = $ids[$i]
	$seen = Join-Path $PG.Work "t46-seen-$id.txt"
	Remove-Item $seen -Force -ErrorAction SilentlyContinue
	$seenFiles[$id] = $seen
	$provLog = Join-Path $PG.Work "t46-provider-$id.log"
	$providers += Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
		'-Port', $ports[$i], '-Ladder', $ladder, '-Out', $seen, '-Mode', $modes[$i], '-TimeoutSec', '300' `
		-WindowStyle Hidden -PassThru -RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
}

# Readiness by each listener's health endpoint (a text/plain body, decoded tolerantly: a response with no text
# content type reaches Invoke-WebRequest as bytes, and a live provider read as dead wastes a run).
$up = $true
for ($i = 0; $i -lt 3; $i++) {
	$live = $false
	foreach ($try in 1..30) {
		Start-Sleep -Milliseconds 400
		try {
			$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$($ports[$i])/health" -TimeoutSec 2
			$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
			if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $live = $true; break }
		} catch {}
	}
	pg_check $live "the $($modes[$i]) provider is served on 127.0.0.1:$($ports[$i])"
	if (-not $live) { $up = $false }
}
if (-not $up) {
	foreach ($p in $providers) {
		Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
		# Read the witness before guessing: the listener's own log says why it is not answering.
		pg_say "  provider: see $($PG.Work)/t46-provider-*.log"
	}
	pg_verdict 't46-ladder-fetch-refusal'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t46'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# All three cards open, all three fetch buttons clicked, then one settle window for the three round trips.
# The delay:8000 sets the gap for every step that follows, so the probe's own 300 ms is put back before the
# grabs (measured in t45: a trailing long gap pushed the last steps past the scripted quit).
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'click:destinationExpander#1', 'click:destinationExpander#2', 'delay:1500',
	'label:destMtvNote_a:before', 'label:destMtvNote_b:before', 'label:destMtvNote_c:before',
	'click:destMtvFetch_a', 'click:destMtvFetch_b', 'click:destMtvFetch_c', 'delay:8000',
	'label:destMtvNote_a:refused', 'label:destMtvFetchStatus_a:refused',
	'label:destMtvNote_b:refused', 'label:destMtvFetchStatus_b:refused',
	'label:destMtvNote_c:refused', 'label:destMtvFetchStatus_c:refused',
	'delay:300',
	'geom:preview', 'grab:preview',
	'win:dialog', 'close'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@80'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 140
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
foreach ($p in $providers) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't46-refusal'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't46-ladder-fetch-refusal'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe ran, to its last step. A modal dialog opened on the settings dialog would have taken the step chain
# with it (the chain is a timer on the dialog), which is the check the Unknown-status shape exists for.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount) - no refusal opened a dialog on the page"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every probe step found its widget ($($misses.Count) MISS)"


# Each provider was dialled by the one card that owns it, with that destination's key - and the requests are
# split by who sent them (pg_ladder_asks). None of these three providers ever answers successfully.
#
# WHAT THE CHANNELS ACTUALLY ARE HERE, read off the session log of 2026-12-22 (card a, whose provider refuses):
#
#   20.724 the card asked its provider on its own - the page opened
#   20.767 the provider did not answer, the card having asked on its own - the provider refused: ...
#   22.265 the ladder ask is held - the last one went out 1539 ms ago, the floor is 5000 ms   <- the retry, waiting
#   25.735 the card asked its provider on its own - the claim changed                          <- this case's own key commit
#   25.770 the provider did not answer ...
#   31.113 the provider did not answer - ...                                                    <- the press (no "asked on its own")
#
# So two automatic asks (the page, then the claim this script itself moves) and NO retry line, because the
# held retry was superseded: its signature was the claim the user had just replaced, and redialing a superseded
# claim is a wasted request when a fresher ask of the new one is going out at that same moment (the retry's
# floor and the commit land together - 22.265 + the 5000 ms floor is exactly 25.7). Nothing was lost, and the
# ledger check below is the flood guard that would see a real one: 3 arrived = 2 asked + 1 pressed.
#
# The retry belt therefore needs a card whose claim does NOT move after the page opens - a key committed in the
# fixture rather than typed - to be observable at all; no case here pins it yet, and that gap is on the record
# in scratch/plan/CI-PENDING.md rather than papered over by an expectation this case cannot produce.
for ($i = 0; $i -lt 3; $i++) {
	$id = $ids[$i]
	$raw = ''
	if (Test-Path $seenFiles[$id]) { $raw = ([System.IO.File]::ReadAllText($seenFiles[$id])).Trim() }
	pg_ladder_asks -LogText $text -Id $id -ProviderRaw $raw -Presses 1 -Auto 2 -Retries 0 `
		-Label "the $($modes[$i]) provider, card $id"
	if ($raw -ne '') {
		$body = ($raw -split "`n")[0] | ConvertFrom-Json
		pg_check ($body.authentication -eq $keys[$id]) `
			"card $id asked with its own key (createService per destination, not the profile's)"
	}
}
# The three answers, on both channels that carry them: each provider recorded exactly one request (the loop
# above proves the wire), and the log summarises one answer per provider. The pretty body each fetch used to
# print (199 lines for one real ladder) is on DEBUG now, so the summary line is the channel - and it is the
# better one, because a count of *answers* read from the provider's own file cannot be satisfied by one
# answer printed three times.
$ans = @([regex]::Matches($text, '(?m)^.*go live: answer for .*$'))
pg_check ($ans.Count -ge 3) "all three answers are summarised in the log ($($ans.Count) answer lines)"
$reqs = @([regex]::Matches($text, '(?m)^.*go live: request -> .*$'))
pg_check ($reqs.Count -ge 3) "all three requests are named in the log ($($reqs.Count) request lines)"

# The refusals, on the cards: the provider's words, and no preview. The verb's answer line is the state, and
# two of them exist per label (the read before the fetch and the read after) - the last is the state after.
function Label-Texts {
	param([string]$Text, [string]$Object)
	$ms = @([regex]::Matches($Text, "(?m)^.*pregate-ui label: '$Object' text='.*$"))
	$out = @()
	foreach ($m in $ms) {
		# The probe's line is text=... full=... placeholder=... echo=..., and a widget's own text can
		# carry a newline: cut at the first quote that closes the text= value, then trim.
		$cut = ($m.Value -replace "^.*text='", '')
		$end = $cut.IndexOf("' ")
		if ($end -ge 0) { $cut = $cut.Substring(0, $end) }
		$out += $cut.Trim()
	}
	return $out
}
foreach ($i in 0..2) {
	$id = $ids[$i]
	$note = @(Label-Texts -Text $text -Object "destMtvNote_$id")
	pg_check ($note.Count -ge 2) "card $id's ladder line was read before and after the fetch ($($note.Count) reads)"
	if ($note.Count -lt 2) { continue }
	pg_check ($note[-1] -notmatch 'fetched preview') "the refusal left no preview marker on card $id"
	pg_check ($note[-1] -eq $note[0]) "card $id's ladder line is what it was before the request ('$($note[-1])')"
	$status = @(Label-Texts -Text $text -Object "destMtvFetchStatus_$id")
	pg_check ($status.Count -ge 1) "card $id's fetch status line was read"
	if ($status.Count -ge 1) {
		pg_check ($status[-1] -match $words[$i]) "card $id carries the provider's answer ('$($status[-1])')"
	}
}
pg_check ($text -notmatch 'fetched preview') 'no card claims a fetched preview after three refusals'

# The keys never reach the log: they travel in the request body, which is logged censored (AGENTS 9.3).
foreach ($id in $ids) {
	pg_check ($text -notmatch [regex]::Escape($keys[$id])) "the key of card $id appears nowhere in the log"
}

# Nothing created, nothing applied.
$drift = @()
foreach ($f in $guard) {
	if ((Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash -ne $before[$f]) { $drift += $f }
}
pg_check ($drift.Count -eq 0) "no profile encoder file changed: a refusal creates nothing ($($drift -join ', '))"

pg_verdict 't46-ladder-fetch-refusal'
exit $global:PGCODE

