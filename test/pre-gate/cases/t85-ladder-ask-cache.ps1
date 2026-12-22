# t85 - a ladder the provider already answered is not asked for again, and a press still asks.
#
# WHY THIS CASE EXISTS. The destination card dials its provider by itself: opening Settings queues one request
# per card that carries an address and a key (QueueLadderFetchForOpenPage), and the one guard that knows "this
# exact question was already answered" - destinationLadderAskSignatures - is a member of the dialog and dies
# with it. Measured on this box 2026-12-06 in a real review session: one Settings open with three ladder cards
# asked the provider three times and wrote 741 of that session's 954 log lines (51 KB on a 212-line baseline),
# and the next open of the same dialog did it again with nothing changed in between. The provider says a ladder
# - and the temporary publish key that comes with it - is good for 48 hours, so the second ask bought nothing.
#
# The answer is GoLiveConfig::Cache (frontend/utility/GoLiveConfigCache.hpp): an answer is remembered for the
# life of the **process**, keyed on the claim the card would send. This case is its gate, and it is deliberately
# a pair of launches rather than one, because a relation is the only honest witness of "one request fewer":
#
#   A (the cache as shipped): dialog 1 asks, dialog 2 opens the same card with the same claim and must NOT ask;
#   B (the control, mtvcache:clear at the top of the script): the same script with an empty cache, so every
#     dialog asks - which is what turns A's number from "the page never asked" into "the cache saved one".
#
# What it pins down:
#   - the provider's own request file is the wire: its line count is the number of requests that left the app,
#     read from the listener and not from a line the app chose to print (AGENTS 9.14: gate the artifact);
#   - the ledger agrees with the wire: the provider's total equals the sum of every dialog's `asks=` - which is
#     the rule that a cache hit must NOT count as an ask, and the reason the count is requests and not answers;
#   - a cached answer still renders: dialog 2 shows preview='yes' and the provider's two renditions in
#     ladder_preview= with its asks= unmoved - a card that silently showed nothing would fail here, not pass;
#   - a press is a person asking (AGENTS 9.14): it goes out with the answer in hand, and `cache='forced'`;
#   - the hit is spoken once in the log and the cache counts itself through the probe (`mtvcache:show`);
#   - nothing streams, nothing is applied (the dialog ends on Cancel), OBS quits by itself and frees everything.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't85-ladder-ask-cache'
	exit $global:PGCODE
}

# Two provider ports, one per launch: the address is part of the cache key, and a phase that reused the other
# phase's listener would read a request count its own run did not cause.
$ports = @()
foreach ($cand in 41973..42012) {
	if (pg_port_free $cand) { $ports += $cand }
	if ($ports.Count -eq 2) { break }
}
pg_check ($ports.Count -eq 2) "two provider ports can be bound (found $($ports.Count) in 41973-42012)"
if ($ports.Count -ne 2) { pg_verdict 't85-ladder-ask-cache'; exit $global:PGCODE }

$profile = 'pregate-t85'
$key = 'pregate-t85-stream-key'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# The provider's answer, in the success shape (flat rows, no top-level status - AGENTS 3e). Two renditions, because
# "the cached answer still rendered" is only a fact when there is something countable to render.
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 3000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 852, "height": 480, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1200, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t85-cfg", "required_encode_resource_estimate_percent": 42,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@

# One dialog's walk, and every request in it is caused by this script: the card starts with **no key**, so the
# page-open pump's own guard (a provider refuses a request that carries none) refuses it and the ask that
# follows is the one a committed edit armed. Three commits of the key field, two distinct values, in the order
# key-one, key-two, key-one: the third is the same question the first asked, and that is the request the cache
# is supposed to save. Then a press, which is a person asking and goes out whatever the cache holds.
#
# The claim is the key (ladderAskHash mixes it in, AGENTS 9.3 keeps it out of every print), so three commits
# are three asks of two distinct claims. The commit is the Enter the `text:` verb sends (editingFinished),
# never a keystroke: a `type:` step would stage nothing and ask nothing.
#
# Each commit is followed by `delay:6000` and a `delay:300` to put the probe's own spacing back: the floor
# between one card's automatic asks is kLadderAskFloorMs (5 s), and an ask that lands inside it is held and
# re-armed - real, but late, and a case that reads the card before it lands measures the state before the edit
# (AGENTS 9.12). The probe arms per dialog (its arming sits in the settings constructor), so the same script
# runs for both opens of one process - which is the only way to score a cache that outlives the dialog.
$key1 = 'pregate-t85-key-one'
$key2 = 'pregate-t85-key-two'
# There is deliberately NO `mtvcache:clear` at the head of this list. The probe arms per dialog, so one script
# runs for BOTH opens of one process, and a clear here would wipe the process-wide singleton at the start of the
# second dialog - destroying the exact thing this case exists to measure ("the process still remembers the
# answer"). Measured 2026-12-22: with the clear in front of both opens, phase A dialled 6 times instead of 4 and
# every d2 read answered cache='miss'. The process is fresh when phase A launches, so d1 needs no clear, and
# phase B inserts its own clear in front of each committed key below.
$scriptSteps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:1500', 'delay:300',
	'mtv:a',
	"text:destinationEndpointKey:$key1", 'delay:6000', 'delay:300', 'mtv:a',
	"text:destinationEndpointKey:$key2", 'delay:6000', 'delay:300', 'mtv:a',
	"text:destinationEndpointKey:$key1", 'delay:6000', 'delay:300', 'mtv:a',
	'click:destMtvFetch_a', 'delay:9000', 'delay:300', 'mtv:a', 'mtvcache:show',
	'close'
) -join ','
# The control: the same walk with the cache emptied in front of every committed ask, so no automatic ask can be
# served from memory. The step list is one comma-separated string built by a replace, not an array (AGENTS 8
# rule 8: a PowerShell array assigned to $env: joins with spaces, and a step with a leading space is a MISS).
$controlSteps = ($scriptSteps -replace 'text:destinationEndpointKey', "mtvcache:clear,text:destinationEndpointKey")

# One launch: the fixture's endpoint, its own listener, its own request file, one dialog opened twice.
function Run-T85Phase {
	param([string]$Tag, [int]$Port, [string]$Steps)

	$seen = Join-Path $PG.Work "t85-seen-$Tag.txt"
	Remove-Item $seen, (Join-Path $PG.Work "t85-provider-$Tag.log") -Force -ErrorAction SilentlyContinue

	# The destination's own endpoint (AGENTS 9.1): the address lives in **this destination's** service file, and
	# nothing global points the app at a provider. The key is deliberately **empty** here - the page-open pump
	# refuses a card whose key line is empty (a provider answers such a request with a refusal the card would
	# then show as though the user had asked for it), and that guard is what makes every request this case
	# counts one this script caused. The typed values below are what arm the asks.
	#
	# The file is named for the destination, not for the profile - but the **name is not what points the card at
	# it**. pg_install_profile marks destination a with FollowsProfileService=true, and serviceLookup() reads
	# owns_service first and only then falls back to the profile's service.json, so a service_a.json that no key
	# names is a file the card never opens (this file's own comment on that rule: "a file no key points at must
	# not silently put an old stream key back into use"). Measured 2026-12-22: the ask died at the address guard
	# - "the ladder ask is refused - this destination carries no provider address to ask" - while the probe
	# printed own='(not owned: follows the profile's service)' beside a service_a.json that demonstrably carried
	# the address. t55's c/d cards are the shape that works: OwnService=true in [Stream-<id>] plus rtmp_custom
	# with the address inside settings. The key is flipped below, and asserted there before it is flipped.
	[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"",' +
		'"multitrack_video_configuration_url":"http://127.0.0.1:' + $Port + '/ladder"}}'))
	$ini = Join-Path $dir 'basic.ini'
	$claim = @('MultitrackVideoMaximumAggregateBitrateAuto=true', 'MultitrackVideoMaximumVideoTracksAuto=true') -join "`n"
	$text = [System.IO.File]::ReadAllText($ini)
	# The card has to be told it owns its endpoint, or the file above is dead weight (§9.1: the key, not the
	# file name, is what the loader reads). Asserted before the replace so a changed fixture shape fails loudly
	# instead of quietly testing a card that asks nothing (§8 rule 2: a green over a channel that never answers
	# measures nothing). Only this destination exists in the profile, so the literal is unambiguous here.
	$follows = 'FollowsProfileService=true'
	$owns = 'OwnService=true'
	# Flip FIRST, then assert the state the file is left in. pg_install_profile hands destination a over marked
	# FollowsProfileService=true, so asserting the owning state on the text read *before* the replace could only
	# ever fail - measured 2026-12-22: "own=False follows=True" printed beside a run whose card resolved its
	# address and dialled exactly the four requests the cache model predicts. The product was right; the reader
	# was looking one line too early. What must hold after this block is that ONE key names the endpoint, and it
	# is the own-service one, or the fixture's address is dead weight (§9.1) - which is what is asserted.
	if ($text.Contains($follows)) { $text = $text.Replace($follows, $owns) }
	elseif (-not $text.Contains($owns)) { $text = $text.Replace("Enabled=true", "Enabled=true`n$owns") }
	pg_check ($text.Contains($owns) -and -not $text.Contains($follows)) "destination a owns its endpoint after the fixture writes it (own=$($text.Contains($owns)) follows=$($text.Contains($follows)))"
	if ($text -notmatch 'MultitrackVideoMaximumAggregateBitrateAuto') {
		$text = $text.Replace("[Stream-a]`n", "[Stream-a]`n$claim`n")
	}
	[System.IO.File]::WriteAllText($ini, $text)

	$ladder = Join-Path $PG.Work "t85-ladder-$Tag.json"
	[System.IO.File]::WriteAllText($ladder, $ladderText)
	$provLog = Join-Path $PG.Work "t85-provider-$Tag.log"
	$proc = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
		'-Port', $Port, '-Ladder', $ladder, '-Out', $seen, '-TimeoutSec', '220' -WindowStyle Hidden -PassThru `
		-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')

	$up = $false
	foreach ($try in 1..24) {
		Start-Sleep -Milliseconds 500
		try {
			$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$Port/health" -TimeoutSec 2
			$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
			if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $up = $true; break }
		} catch {}
	}
	if (-not $up) {
		Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
		return [pscustomobject]@{ Up = $false }
	}

	$shots = Join-Path $PG.Root "scratch\tmp\uishots\probe-t85-$Tag"
	if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
	New-Item -ItemType Directory -Force -Path $shots | Out-Null

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$env:OBS_PREGATE_UIPROBE = $shots
	$env:OBS_PREGATE_UISTEPS = $Steps
	# Two opens of Settings in one process is the whole point: the cache lives in the process, so a second
	# launch could never show it. The dialog is modal and closes itself (`close` is the script's last step),
	# so the second timer finds no dialog executing, and the quit lands 30 s after that one closed.
	$obs = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,settings@45,quit@85'
	Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

	$exited = pg_wait_self_exit $obs 170
	$exitCode = -1
	if ($exited) { try { $exitCode = $obs.ExitCode } catch { $exitCode = -1 } }
	else { try { $obs.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2
	Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name "t85-cache-$Tag"
	$logText = ''
	if ($log) { $logText = [System.IO.File]::ReadAllText($log.FullName) }

	$posts = 0
	if (Test-Path $seen) {
		$raw = ([System.IO.File]::ReadAllText($seen)).Trim()
		$posts = @($raw -split "`n" | Where-Object { $_.Trim() -ne '' }).Count
	}

	return [pscustomobject]@{
		Up = $true; Posts = $posts; Text = $logText; Exited = $exited; ExitCode = $exitCode
		# Counted from the list THIS phase ran, never from $scriptSteps: the control list carries an extra
		# `mtvcache:clear` before every committed key, so a shared total can never match and the assertion
		# scored "reached its last step (0 of 2)" over two chains that had both finished.
		StepTotal = $Steps.Split(',').Count
		Crashes = (pg_new_crashes $crashesBefore)
	}
}

# One field of one probe line, read the way the probe writes it: name='value'. The leading space is not
# cosmetic - `preview=` is a substring of `ladder_preview=`, and a reader that forgets the boundary reads the
# ladder's count as the preview's yes/no and calls a green tree red (AGENTS 8 rule 9: the witness is the value
# the assertion prints, so the case prints the line when a field does not match).
function Mtv-Field {
	param([string]$Line, [string]$Field)
	$m = [regex]::Match($Line, ' ' + [regex]::Escape($Field) + "='([^']*)'")
	return $m.Groups[1].Value
}

function Mtv-Lines {
	param([string]$LogText)
	return @([regex]::Matches($LogText, "(?m)^.*pregate-ui mtv: 'a' .*$") | ForEach-Object { $_.Value })
}

# Phase A runs the script as written; phase B inserts an `mtvcache:clear` in front of every committed key edit,
# which empties the cache under each ask. The two numbers are the case: 4 against 8 says the saved requests were
# saved by the cache, and not by a page that never intended to ask.
$a = Run-T85Phase -Tag 'cache' -Port $ports[0] -Steps $scriptSteps
pg_check $a.Up "phase A: the provider is served on 127.0.0.1:$($ports[0]) (bound and started by this case)"
if (-not $a.Up) { pg_verdict 't85-ladder-ask-cache'; exit $global:PGCODE }

$b = Run-T85Phase -Tag 'control' -Port $ports[1] -Steps $controlSteps
pg_check $b.Up "phase B: the provider is served on 127.0.0.1:$($ports[1]) (bound and started by this case)"
if (-not $b.Up) { pg_verdict 't85-ladder-ask-cache'; exit $global:PGCODE }

foreach ($phase in @(@{ Name = 'A'; R = $a }, @{ Name = 'B'; R = $b })) {
	$r = $phase.R
	pg_say "phase $($phase.Name): $($r.Posts) provider request(s), $($r.Text.Split("`n").Count) log lines"
	pg_check_shutdown -logText $r.Text -crashes $r.Crashes -exitCode $r.ExitCode -selfExited $r.Exited

	pg_check ($r.Text -match 'pregate-ui armed') "phase $($phase.Name): the UI probe armed"
	$runs = @([regex]::Matches($r.Text, "pregate-ui step: $($r.StepTotal)/$($r.StepTotal)")).Count
	pg_check ($runs -eq 2) "phase $($phase.Name): Settings opened twice and each run reached its last step ($runs of 2, $($r.StepTotal) steps)"
	$misses = @([regex]::Matches($r.Text, '(?m)^.*pregate-ui MISS: .*$'))
	foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
	pg_check ($misses.Count -eq 0) "phase $($phase.Name): every probe step found its widget ($($misses.Count) MISS)"
}

# The wire. Four reads per dialog ask the provider, and exactly one of them is the repeat of a claim already
# answered; the second dialog repeats all three, and dials nothing but its press.
pg_check ($a.Posts -eq 4) "with the cache: four requests for two dialogs (ask 1, ask 2, the repeat served, the press; then three repeats served and one press) - the provider saw $($a.Posts)"
pg_check ($b.Posts -eq 8) "with the cache emptied under every ask: the same script dials eight times - the four the cache saved were saved by the cache and by nothing else (the provider saw $($b.Posts))"

$la = Mtv-Lines $a.Text
$lb = Mtv-Lines $b.Text
pg_check ($la.Count -eq 10) "phase A read the card ten times, five per dialog ($($la.Count))"
pg_check ($lb.Count -eq 10) "phase B read the card ten times, five per dialog ($($lb.Count))"
if ($la.Count -ne 10 -or $lb.Count -ne 10) { pg_verdict 't85-ladder-ask-cache'; exit $global:PGCODE }

# One read of one probe line against the state the walk should have produced, naming the point it was taken at.
# A mismatch prints the whole line: a field that reads empty is a broken reader, not a broken widget
# (AGENTS 8 rule 9).
function Assert-Mtv {
	param([object[]]$Lines, [int]$Index, [hashtable]$Expect, [string]$When)
	$line = [string]$Lines[$Index]
	$bad = @()
	foreach ($k in @($Expect.Keys)) {
		$got = Mtv-Field -Line $line -Field $k
		if ($got -ne [string]$Expect[$k]) { $bad += "$k expected '$($Expect[$k])' got '$got'" }
	}
	pg_check ($bad.Count -eq 0) "$When ($($bad -join '; '))"
	if ($bad.Count -gt 0) { pg_say "  note  the line said: $($line.Trim())" }
}

# Dialog 1: nothing asked yet, then one ask, then two, then the repeat answered from memory, then the press.
Assert-Mtv $la 0 @{ asks = '0'; preview = 'no'; cache = '(none)' } 'A d1 at open: an unasked card holds no preview'
Assert-Mtv $la 1 @{ asks = '1'; preview = 'yes'; cache = 'miss'; ladder_preview = '2' } 'A d1 after the first committed key: nothing was stored, so the provider was asked'
Assert-Mtv $la 2 @{ asks = '2'; preview = 'yes'; cache = 'miss'; ladder_preview = '2' } 'A d1 after the second key: a different claim is a different question, and it goes out'
Assert-Mtv $la 3 @{ asks = '2'; preview = 'yes'; cache = 'hit'; ladder_preview = '2' } 'A d1 when the key came back to the first value: the same question answered from cache - asks must not move and the two renditions must still be on the card'
Assert-Mtv $la 4 @{ asks = '3'; preview = 'yes'; cache = 'forced' } 'A d1 after the press: a person asking is allowed to ask, whatever the cache holds'

# Dialog 2 - the number the user's report was about. New dialog, empty ledger, three automatic asks, and none
# of them left the process.
Assert-Mtv $la 5 @{ asks = '0'; preview = 'no'; cache = '(none)' } 'A d2 at open: the ledger belongs to the dialog, which is why the old guard could not survive a close'
Assert-Mtv $la 6 @{ asks = '0'; preview = 'yes'; cache = 'hit'; ladder_preview = '2' } 'A d2 after the first committed key: the process still remembers the answer - no request, same renditions'
Assert-Mtv $la 7 @{ asks = '0'; preview = 'yes'; cache = 'hit'; ladder_preview = '2' } 'A d2 after the second key'
Assert-Mtv $la 8 @{ asks = '0'; preview = 'yes'; cache = 'hit'; ladder_preview = '2' } 'A d2 after the third key'
Assert-Mtv $la 9 @{ asks = '1'; preview = 'yes'; cache = 'forced' } 'A d2 after the press: one request in the whole second dialog, and a hand asked for it'

# The control on the same reads: emptied under every ask, the same card and the same script dials every time.
Assert-Mtv $lb 0 @{ asks = '0'; cache = '(none)' } 'B d1 at open'
Assert-Mtv $lb 1 @{ asks = '1'; cache = 'miss' } 'B d1 after the first committed key'
Assert-Mtv $lb 2 @{ asks = '2'; cache = 'miss' } 'B d1 after the second key'
Assert-Mtv $lb 3 @{ asks = '3'; cache = 'miss' } 'B d1 when the key came back: emptied under it, the repeat asks again - the state A removed'
Assert-Mtv $lb 4 @{ asks = '4'; cache = 'forced' } 'B d1 after the press'
Assert-Mtv $lb 5 @{ asks = '0'; cache = '(none)' } 'B d2 at open'
Assert-Mtv $lb 6 @{ asks = '1'; cache = 'miss' } 'B d2 after the first committed key'
Assert-Mtv $lb 7 @{ asks = '2'; cache = 'miss' } 'B d2 after the second key'
Assert-Mtv $lb 8 @{ asks = '3'; cache = 'miss' } 'B d2 after the third key'
Assert-Mtv $lb 9 @{ asks = '4'; cache = 'forced' } 'B d2 after the press'

# The ledger and the wire agree: what the dialogs counted is what the provider received. This is the rule the
# cache must not break - a served answer is not a request, and the count the typing-burst gate reads is requests.
$asksA = [int](Mtv-Field -Line $la[4] -Field asks) + [int](Mtv-Field -Line $la[9] -Field asks)
pg_check ($asksA -eq $a.Posts) "phase A: the two dialogs counted $asksA requests between them and the provider received $($a.Posts)"
$asksB = [int](Mtv-Field -Line $lb[4] -Field asks) + [int](Mtv-Field -Line $lb[9] -Field asks)
pg_check ($asksB -eq $b.Posts) "phase B: the two dialogs counted $asksB requests between them and the provider received $($b.Posts)"

# A thing that happened is a thing the log says (AGENTS 9.14: a request the page did not honour is spoken),
# once per served ask and not once per rendition; and the cache counts itself through its own verb, which is the one
# number a dialog-scoped ledger can never produce.
$hitsA = @([regex]::Matches($a.Text, 'the ladder was answered from cache')).Count
pg_check ($hitsA -eq 4) "phase A: the log named every ask the cache served ($hitsA of 4)"
$hitsB = @([regex]::Matches($b.Text, 'the ladder was answered from cache')).Count
pg_check ($hitsB -eq 0) "phase B: nothing came from a cache that was emptied under every ask ($hitsB lines)"
$showsA = @([regex]::Matches($a.Text, "(?m)^.*pregate-ui mtvcache: 'show' entries='(\d+)' .*$"))
pg_check ($showsA.Count -eq 2) "phase A: the cache reported itself in both dialogs ($($showsA.Count) lines)"
if ($showsA.Count -eq 2) {
	pg_check ($showsA[0].Groups[1].Value -eq '2') "phase A: two answers are held for the two distinct claims, and that count outlives the dialog (entries=$($showsA[0].Groups[1].Value))"
	pg_check ($showsA[1].Groups[1].Value -eq '2') "phase A: the second dialog added nothing to the cache (entries=$($showsA[1].Groups[1].Value))"
}
$showsB = @([regex]::Matches($b.Text, "(?m)^.*pregate-ui mtvcache: 'show' entries='(\d+)' .*$"))
if ($showsB.Count) {
	pg_check ($showsB[0].Groups[1].Value -eq '1') "phase B: emptying under every ask leaves one entry where A left two (entries=$($showsB[0].Groups[1].Value))"
}

# And the credential still travels in the body of what the provider received (AGENTS 9.3; the censor's own work
# is t45's half, over the product's own builder).
$firstSeen = Join-Path $PG.Work 't85-seen-cache.txt'
if (Test-Path $firstSeen) {
	$rawLines = @(([System.IO.File]::ReadAllText($firstSeen)).Trim() -split "`n" | Where-Object { $_.Trim() -ne '' })
	if ($rawLines.Count -ge 2) {
		$first = $rawLines[0] | ConvertFrom-Json
		$last = $rawLines[-1] | ConvertFrom-Json
		pg_check ($first.authentication -eq $key1) 'the first ask carried the key the card had typed, in the request body'
		pg_check ($last.authentication -eq $key1) 'and so did the press the cache could have served and did not'
		pg_check ($last.service -eq 'IVS') "and the request still names the provider's service ($($last.service))"
	} else {
		pg_check $false "the provider recorded every request it received (got $($rawLines.Count))"
	}
} else {
	pg_check $false 'the provider wrote its request log'
}

pg_verdict 't85-ladder-ask-cache'
exit $global:PGCODE

