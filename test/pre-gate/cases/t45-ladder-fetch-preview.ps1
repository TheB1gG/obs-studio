# t45 - a destination card asks its provider for a ladder and shows the answer as a preview, over the wire.
#
# The provider is a localhost HTTP listener the case owns: the port was claimed by binding it (AGENTS 9.10 - a
# port the suite wants may belong to a listener it must not kill), the process was started by this case, and the
# case stops that handle. Nothing here streams, so no ingest is involved.
#
# What it pins down:
#   - the address on the card is what is asked: the destination's own service file carries
#     multitrack_video_configuration_url, and the listener that answers is the one on the port this case chose -
#     no global override, no built-in service (AGENTS 9.1);
#   - the request is built from the destination's stored claim keys, the same ones the prepare path reads
#     (constructMultitrackClaim): the fixture writes a size and a frame-rate claim into [Stream-a], and the body
#     the provider received carries exactly those numbers. A preview built from a second copy of that read would
#     describe a different machine than the one the stream plans against (GoLiveAPI_PostData.hpp);
#   - the key travels in the request body and never in a log line: the listener receives
#     PostData::authentication == the fixture key, the OBS log carries the request with that field censored, and
#     the key string appears nowhere in the log (AGENTS 9.3, AGENTS 8 rule 8);
#   - the answer is the provider's document, rendered as a preview: the card's ladder line names the renditions, the
#     provider's config id, and that it is a preview (AGENTS 9.4: the document, not a summary of the struct);
#   - nothing was created and nothing applied: the profile's encoder files are byte-identical after the run, and
#     the dialog ends on Cancel (invariant 13);
#   - the page is not rebuilt under the fetch: the probe's step chain runs its last step, which happens after
#     the answer lands. A rebuild on completion would stop the chain the way a staged edit does
#     (scratch/plan/SLICE5-MTV-LOOK.md), and the run would end without its verdicts;
#   - OBS quits by itself and frees every object it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't45-ladder-fetch-preview'
	exit $global:PGCODE
}

# A port this case can bind. Named in full on a failure, with no kill: the answer to "is this ours?" is no
# (AGENTS 9.10), so the case moves and says so.
$port = 0
foreach ($cand in 41913..41932) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41913-41932 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't45-ladder-fetch-preview'; exit $global:PGCODE }

$profile = 'pregate-t45'
$key = 'pregate-t45-stream-key'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile

# The endpoint of the destination that asks: destination a follows the profile's service, so its address lives
# in service.json - the file the card's own field writes for a destination that owns its endpoint.
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"' + $key +
	'","multitrack_video_configuration_url":"http://127.0.0.1:' + $port + '/ladder"}}'))

# The claim this destination asks with - the [Stream-a] keys PrepareMultitrackSession reads. The card must send
# these numbers and not the app's real canvas: that shared read is what this round is about.
$ini = Join-Path $dir 'basic.ini'
$claim = @(
	'MultitrackVideoRequestSizeAuto=false',
	'MultitrackVideoRequestCanvasWidth=1920',
	'MultitrackVideoRequestCanvasHeight=1080',
	'MultitrackVideoRequestOutputWidth=1280',
	'MultitrackVideoRequestOutputHeight=720',
	'MultitrackVideoRequestFpsAuto=false',
	'MultitrackVideoRequestFps=60',
	'MultitrackVideoRequestFpsDenominator=1',
	# The fixture template carries no Auto keys, and an unset Auto reads false - which sends a ceiling of 0.
	# Ticked to true here, so the assertion that follows has a state to score: ask without a cap.
	'MultitrackVideoMaximumAggregateBitrateAuto=true',
	'MultitrackVideoMaximumVideoTracksAuto=true'
) -join "`n"
$claim += "`n"
[System.IO.File]::WriteAllText($ini, ([System.IO.File]::ReadAllText($ini)).Replace("[Stream-a]`n", "[Stream-a]`n$claim"))

# The provider's answer, in the success shape (schema 2025-01-25: flat rows, no top-level status - a status
# object is the provider's rejection shape, AGENTS 3e). The bitrates are what the card's line has to show.
$ladder = Join-Path $PG.Work 't45-ladder.json'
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
  "meta": { "config_id": "pregate-t45-cfg", "required_encode_resource_estimate_percent": 42,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText)
$seen = Join-Path $PG.Work 't45-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue

# The files the app must leave alone: a preview is a preview (invariant 13). The dialog ends on Cancel, so no
# staged value is written either.
$guard = @('streamEncoder.json', 'encoders.json') | Where-Object { Test-Path (Join-Path $dir $_) }
$before = @{}
foreach ($f in $guard) { $before[$f] = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash }

$provLog = Join-Path $PG.Work 't45-provider.log'
$prov = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
	'-Port', $port, '-Ladder', $ladder, '-Out', $seen -WindowStyle Hidden -PassThru `
	-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
$up = $false
foreach ($try in 1..24) {
	Start-Sleep -Milliseconds 500
	try {
		$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
		# A listener that answers with no text content type answers in bytes; decode before comparing,
		# so a live provider is never read as a dead one.
		$body = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
		if ($r.StatusCode -eq 200 -and $body -eq 'ok') {
			$up = $true
			break
		}
	} catch {}
}
pg_check $up "the provider is served on 127.0.0.1:$port (bound by this case, started by this case)"
if (-not $up) {
	# Read the witness before guessing: the listener says why it is not answering.
	foreach ($l in (Get-Content $provLog, ($provLog + '.err') -Tail 6 -ErrorAction SilentlyContinue)) {
		pg_say "  provider: $l"
	}
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_verdict 't45-ladder-fetch-preview'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t45'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# The card is opened, its fetch button clicked, and the labels read after the answer had time to land (a
# localhost round trip; the settle window is the probe's, not the network's).
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:1500',
	'label:destMtvFetch_a:before', 'label:destMtvNote_a:before',
	'click:destMtvFetch_a', 'delay:7000',
	'label:destMtvNote_a:preview', 'label:destMtvFetchStatus_a:preview',
	'mtvbody:a', 'mtv:a',
	'delay:300',   # the 7 s settle window above sets the gap for every later step: put the probe's own back
	'geom:preview', 'grab:preview',
	# Round 105's two body inspectors, on the GoLive API header line since round 106. They are widgets,
	# so they are scored as
	# widgets - the mtv: line says whether each is shown, whether it is live, and whether its window is
	# open; the view is then read through the probe's text reader, which prints the masked body and
	# refuses to print anything at all while the window's Reveal button is down. The whole-log key check
	# at the bottom of this case is what turns that refusal from an intention into a gate (AGENTS 8 rule 8).
	'click:destinationGoLivePost_a', 'delay:800',
	'find:destinationGoLiveBody_a_post:postwin',
	'label:destinationGoLiveBodyHeader_a_post:posthdr',
	'label:destinationGoLiveBodyView_a_post:postmasked',
	'mtv:a',
	'click:destinationGoLiveBodyReveal_a_post', 'delay:600',
	'label:destinationGoLiveBodyView_a_post:postrevealed',
	'click:destinationGoLiveBodyReveal_a_post', 'delay:600',
	'click:destinationGoLiveResponse_a', 'delay:800',
	'find:destinationGoLiveBody_a_response:respwin',
	'label:destinationGoLiveBodyHeader_a_response:resphdr',
	'label:destinationGoLiveBodyView_a_response:respbody',
	'mtv:a',
	'win:dialog', 'close'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# The quit has to wait for the probe's own chain to end, or it lands inside the Settings dialog and dies
# there: measured 2026-12-22, this case's 34 steps ran from t+3.2 s to `pregate-ui done` at t+63.2 s, while the
# quit fired at t+60 - OBSBasic::closeEvent refuses a close while a modal dialog runs (§9.10), and a refused
# close is correctly NOT remembered (remembering it would quit the app under a user who just closed their
# dialog). The log ended at `done` with no shutdown line at all, and the runner killed a process that was only
# waiting for a close that would never come. t42 documents the same shape with the same cure: give the chain
# room, then ask. The wait budget covers the new deadline plus the real shutdown.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@85'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue   # the handle this case launched (AGENTS 9.10)

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't45-fetch'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't45-ladder-fetch-preview'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# The probe ran. A step script that never armed, or one that stopped early, is a run that measured nothing.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount) - the fetch's completion did not rebuild the page"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every probe step found its widget ($($misses.Count) MISS)"

# The requests, split by the channel that sent them (pg_ladder_asks): the page asked this card's provider on
# its own once for a claim that never moved, and this case then pressed Fetch once - a press runs neither the
# same-question skip nor the floor (AGENTS 9.14), so the provider correctly sees two, and each is accounted
# for rather than lumped into one number that could not tell a flood from a press.
$raw = ''
if (Test-Path $seen) { $raw = ([System.IO.File]::ReadAllText($seen)).Trim() }
pg_ladder_asks -LogText $text -Id 'a' -ProviderRaw $raw -Presses 1 -Auto 1 -Retries 0 -Label 'card a'
if ($raw -ne '') {

	$body = ($raw -split "`n")[0] | ConvertFrom-Json
	pg_check ($body.service -eq 'IVS') "the request names the provider's service ($($body.service))"
	pg_check ($body.schema_version -eq '2025-01-25') "and the schema version ($($body.schema_version))"
	pg_check ($body.authentication -eq $key) 'the stream key is in the request body (PostData::authentication)'
	$cv = $body.preferences.canvases[0]
	pg_check ($cv.canvas_width -eq 1920 -and $cv.canvas_height -eq 1080) `
		"the card asked with the destination's canvas claim, 1920x1080 ($($cv.canvas_width)x$($cv.canvas_height))"
	pg_check ($cv.width -eq 1280 -and $cv.height -eq 720) `
		"and with its picture claim, 1280x720 ($($cv.width)x$($cv.height)) - the keys the prepare path reads"
	pg_check ($cv.framerate.numerator -eq 60 -and $cv.framerate.denominator -eq 1) `
		"and its frame-rate claim, 60/1 ($($cv.framerate.numerator)/$($cv.framerate.denominator))"
		# The serialiser writes an absent std::optional as null, so "no ceiling" is a null value in the
		# body and not a missing property: the Auto flag asks the provider without a cap.
		pg_check ($null -eq $body.preferences.maximum_aggregate_bitrate) 'no aggregate ceiling in the request'
		pg_check ($null -eq $body.preferences.maximum_video_tracks) 'no video-track ceiling in the request'
}

# The answer, on the card, as a preview.
# The verb's answer line, not the trace line for the verb: the trace names the widget and the tag, and
# carries no wording, so a regex that matches it scores a line that says nothing. Two label lines exist for
# the note (the before and the preview); the last one is the state after the fetch.
#
# The capture spans the print's continuation lines: the probe prints text='…' full='…' as one record, and B2
# appends a staged row to the note, so the label's text carries a newline and the print breaks across physical
# log lines - which puts `full=` (the tooltip, the per-rendition document) on a line that does not start the record.
# A per-line regex measures the visible row and misses the settings, so it scored a green for a label whose
# tooltip it never read.
$noted = @([regex]::Matches($text, "(?s)pregate-ui label: 'destMtvNote_a' text='.*?visible='(?:yes|no)'"))
$line = if ($noted.Count) { $noted[$noted.Count - 1].Value } else { '' }
pg_check ($line -match '1280x720@60') "the first rendition the provider sent is on the card's ladder line"
if ($line -match '852x480@60') {
	pg_say '  note  the second rendition is in the line as the probe reads it'
} else {
	pg_say '  note  the second rendition is past the elision of the label (687 px measured): the row is asserted on its'
	pg_say '  note  marker and first rendition, and on the tooltip that carries the provider settings below'
}
# The tooltip is the per-rendition document: the provider's own encoder keys, in the provider's names (AGENTS 9.4).
pg_check ($line -match 'keyint_sec=2') 'the rendition carries the provider encoder settings, verbatim'
if ($line -match 'config pregate-') {
	pg_say '  note  the provider config id is in the line as the probe reads it'
} else {
	pg_say '  note  the config id is past the label elision (687 px measured); the ingest URL carries it as clientConfigId'
}
# The marker is the row's last segment; it renders only when the locale value is quoted (the .ini format quotes
# its values, and an unquoted one reads up to the first space - measured 2026-11-21: "fetched").
pg_check ($line -match 'fetched preview') 'the line says it is a preview, not a plan the stream runs'
$status = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvFetchStatus_a' text='.*$").Value
pg_check ($status -match "text=''") "the fetch reported no failure ($($status.Trim()))"

# The request left the app - exactly one, and this is the line that means it. The bodies used to be printed
# here at info (a 1.4 KB request line and a 199-line pretty response per fetch, which is what made one dialog
# open cost 741 log lines); they are on DEBUG now, so the two halves of the old check read their own product
# surfaces instead: the provider's file for what arrived (above) and the probe's mtvbody: verb - the fetch's
# own builder through the logger's own censor - for what the log would have shown.
$reqLine = [regex]::Match($text, '(?m)^.*go live: request -> .*$')
pg_check $reqLine.Success 'the request the card sent is named in the log'
pg_check ($reqLine.Value -match [regex]::Escape("http://127.0.0.1:$port/ladder")) 'and it names the address this case owns'
$ansLine = [regex]::Match($text, '(?m)^.*go live: answer for .*$')
pg_check $ansLine.Success 'the answer is summarised on one line instead of 199'
if ($ansLine.Success) {
	pg_check ($ansLine.Value -match 'video rendition\(s\)') "the summary counts the provider's renditions ($($ansLine.Value.Trim()))"
}

# The key never reaches the log, and the credential's two homes are both measured: it is in the request body
# (asserted above from the provider's own record), it is CENSORED in anything the app prints, and the address
# carries none of it (AGENTS 9.3).
$bodyLine = [regex]::Match($text, "(?m)^.*pregate-ui mtvbody: 'a' .*$")
pg_check $bodyLine.Success 'the probe built the request this card would send'
if ($bodyLine.Success) {
	pg_check ($bodyLine.Value -match "authentication_field='yes'") 'the logged body carries the authentication field'
	pg_check ($bodyLine.Value -match "authentication_value='censored'") 'and the key in it is censored (AGENTS 9.3)'
	pg_check ($bodyLine.Value -match "address_carries_key='no'") 'and the address carries no credential (AGENTS 9.3)'
}

# -- round 105/106: the two body inspectors on the GoLive API header line ----------------------------
# What the user asked for, scored on the widget channel rather than off a code path (AGENTS 8 rule 2):
# a button that exists but opens nothing, or opens a window holding the wrong document, is the failure
# this block exists to catch. mtv: is read after each window opens, so post_win= / response_win= prove
# the click did something; the two view reads of the POST window prove the censoring both ways - the
# masked body printed, and nothing at all printed once Reveal is down.
$mtvs = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: 'a' .*$"))
$mtvLast = if ($mtvs.Count) { $mtvs[$mtvs.Count - 1].Value } else { '' }
pg_check ($mtvLast -match "post_btn='shown:en'") 'Show POST data sits on the GoLive API header line and is live'
pg_check ($mtvLast -match "response_btn='shown:en'") 'Show response data sits beside it and is live once answered'
pg_check ($mtvLast -match "post_win='open'") 'the POST window opened under the click'
pg_check ($mtvLast -match "response_win='open'") 'and the RESPONSE window opened beside it'

$postHdr = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destinationGoLiveBodyHeader_a_post' text='.*$").Value
pg_check ($postHdr -match 'the request this card would send now') "the POST window says what it shows ($($postHdr.Trim()))"
$respHdr = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destinationGoLiveBodyHeader_a_response' text='.*$").Value
pg_check ($respHdr -match 'the answer the provider gave') 'the RESPONSE window says what it shows'
pg_check ($respHdr -match 'fetched from the provider') 'and names the provider as its source, not the cache'

$postLines = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'destinationGoLiveBodyView_a_post' text='.*$") |
	ForEach-Object { $_.Value })
pg_check ($postLines.Count -ge 2) "the POST view was read twice - masked, then revealed ($($postLines.Count) read(s))"
if ($postLines.Count -ge 2) {
	pg_check ($postLines[0] -match '"authentication"') 'masked, it carries the authentication field of the request'
	pg_check ($postLines[0] -match 'CENSORED') 'with the key masked in its place (AGENTS 9.3)'
	pg_check ($postLines[0] -match '"canvas_width": 1920') 'and the claim of the card, prettified with its indentation'
	pg_check ($postLines[-1] -match 'masked: the body is revealed on screen') `
		'revealed, the probe prints nothing of the body at all (AGENTS 8 rule 8)'
}
$respBody = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destinationGoLiveBodyView_a_response' text='.*$").Value
pg_check ($respBody -match '"encoder_configurations"') 'the RESPONSE window shows the document the provider sent'
pg_check ($respBody -match '"keyint_sec": 2') 'verbatim, provider encoder settings included (AGENTS 9.4)'
pg_check ($respBody -match '"config_id": "pregate-t45-cfg"') 'down to the config id this case served'

pg_check ($text -notmatch [regex]::Escape($key)) 'the stream key appears nowhere in the log (AGENTS 9.3)'

# Nothing created, nothing applied.
$drift = @()
foreach ($f in $guard) {
	if ((Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash -ne $before[$f]) { $drift += $f }
}
pg_check ($drift.Count -eq 0) "no profile encoder file changed: a preview creates no def ($($drift -join ', '))"
# OBS rewrote the profile on a normal close; the claim keys it read are the case's fixture, so they are still
# there - which is the proof they are real keys of the destination and not lines the app ignored.
$kept = [System.IO.File]::ReadAllText($ini)
pg_check ($kept -match 'MultitrackVideoRequestCanvasWidth=1920') 'the canvas claim key is in the profile the app rewrote'
pg_check ($kept -match 'MultitrackVideoRequestFps=60') 'and the frame-rate claim key is'

pg_verdict 't45-ladder-fetch-preview'
exit $global:PGCODE

