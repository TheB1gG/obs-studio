# t77 - the audio-track row of a destination card: the shape the endpoint answers, and the numbers the
# connection is built from (round 100).
#
# Why this case exists. The audio-track choice lived on the advanced Output page for the whole profile
# (`advStreamTrackWidget`: the radio page `advOutTrack1..6` for one mix, the checklist page
# `advOutMultiTrack1..6` for several, the page chosen by SwapMultiTrack; plus the Twitch VOD row that
# UpdateVodTrackSetting builds). A session is a page of endpoints now, and one profile-wide number cannot
# say "mix 3 to Twitch, mixes 1+2+6 to my own server". The row moved to the card ([Stream-<id>]
# AudioTrackIndex / AudioTracks / VodTrackEnabled / VodTrackIndex, with the profile's [AdvOut] values as the
# fallback), and the engine reads it per connection: AdvancedOutput::AttachStreamEncoders, and
# PrepareMultitrackSession through constructMultitrackClaim.
#
# What it pins down, from the widgets and the model line (the wire is t49's half):
#   * the SHAPE follows the endpoint: a built-in provider gets the single-choice radio row, a hand-typed
#     endpoint (rtmp_custom) gets the six checkboxes, a provider that is not Twitch gets the radios and no VOD
#     row, and the Twitch card gets the VOD row (AGENTS 3e: the tracks are the endpoint's own support, not the
#     provider API's, so nothing on this row is gated on the GoLive tick);
#   * the row sits BETWEEN the endpoint's provider row and the stream key, scored on the Service section's
#     layout order and not on rects (a collapsing card body freezes the rects of the rows it hides - AGENTS
#     9.18, the rule round 99 wrote);
#   * the radio row is exclusive: picking 3 leaves 1 unchecked, and the model says mix 3;
#   * the checklist answers as a set: ticking 1, 2 and 6 stages that mask, and the card's audio count is 3;
#   * the VOD copy switches and moves, and the model line names the copy the connection will upload;
#   * every edit restates IN PLACE: the step chain reaches its last step with no MISS, which is what stops the
#     next change from putting the page rebuild behind a card control (AGENTS 9.12).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't77-audio-tracks-card'
	exit $global:PGCODE
}

$profile = 'pregate-t77-audio'
[void](pg_install_profile -Name $profile -Destinations 3)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# The profile's answers, in the shape the advanced audio page writes them: one mix (TrackIndex=1), no mix list,
# and a VOD copy of mix 2 switched on. A card that writes nothing of its own has to show exactly these numbers:
# the selected control carries them, and the model line states whose they are (`audio_own='mix=no,...'`,
# AGENTS 9.11). The sentence that used to sit under the rows said the same in words and is retired (round 117).
[System.IO.File]::AppendAllText((Join-Path $dir 'basic.ini'),
	"`n[AdvOut]`nTrackIndex=1`nStreamMultiTrackAudioMixes=0`nVodTrackEnabled=true`nVodTrackIndex=2`nTrack1Bitrate=160`nTrack2Bitrate=128`nTrack3Bitrate=128`nTrack6Bitrate=96`n")

# a: follows the profile's service, which names the built-in Twitch provider - the radio row and the VOD row.
# b: a hand-typed server - the checklist, and no VOD row (the developer switch is off, the config's default).
# c: a built-in provider that is not Twitch - the radio row, no VOD row.
# The built-in files are written the way the app writes them (t47's shape): the provider name and
# "server":"auto", so rtmp-common.c resolves the ingest and the protocol from services.json itself. A
# hand-pasted server and protocol in that file is a description the plugin was not written to read, and it
# took the Settings dialog down (Crash 2026-11-29 17-29-19, fixed in ResetEncoders).
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	'{"type":"rtmp_common","settings":{"service":"Twitch","server":"auto","key":"pregate-t77-a"}}')
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:1/live","key":"pregate-t77-b"}}')
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	'{"type":"rtmp_common","settings":{"service":"YouTube - by Google","server":"auto","key":"pregate-t77-c"}}')

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t77'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$steps = @(
	'page:output', 'tab:0',
	# a: the built-in Twitch provider. A card's body is laid out only once it is opened, so the shape is
	# measured on an open card - the page's own contract, the way a user reaches it.
	'click:destinationExpander#0', 'delay:600',
	'label:destAudioLabel_a',
	# the item order of the section body, for the placement question (AGENTS 9.18)
	'layout:destServiceSection_a:audio-order',
	'label:destAudioTrack_a_1', 'label:destAudioTrack_a_3', 'label:destAudioVodEnable_a',
	'mtv:a',
	# the single-choice row: 3 goes on, 1 goes off, and the model moves with it
	'click:destAudioTrack_a_3', 'delay:600',
	'label:destAudioTrack_a_1', 'label:destAudioTrack_a_3', 'mtv:a',
	# the VOD row: off, on, and a copy of a fifth mix
	'click:destAudioVodEnable_a', 'delay:600', 'mtv:a',
	'click:destAudioVodEnable_a', 'delay:600',
	'click:destAudioVod_a_5', 'delay:600',
	'label:destAudioVod_a_5', 'label:destAudioVod_a_2', 'mtv:a',
	# b: the hand-typed endpoint. The checklist is the shape, and the mask is the answer. The shape itself
	# is read from the mtv: line (its audio_*_row fields report shown/hidden/absent of the row containers),
	# which is the channel of the widget's own state - a GEOM dump of a hidden row is a rect of the past.
	'click:destinationExpander#1', 'delay:600',
	'mtv:b',
	'click:destAudioCheck_b_1', 'delay:400', 'click:destAudioCheck_b_2', 'delay:400',
	'click:destAudioCheck_b_6', 'delay:600',
	'label:destAudioCheck_b_1', 'label:destAudioCheck_b_3', 'mtv:b',
	# c: a built-in provider that is not Twitch. Radios, and no VOD row.
	'click:destinationExpander#2', 'delay:600',
	'mtv:c',
	'win:audio-cards', 'close'
) -join ','
$stepsRun = ($steps.Split(',')).Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# settings@3 opens the dialog; quit@110 runs the real shutdown after the steps (AGENTS 3, 6)
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@110'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 175
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't77-audio'
if (-not $log) { pg_check $false 'OBS wrote a log file'; pg_verdict 't77-audio-tracks-card'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") `
	"the step script ran through its last step ($stepsRun steps) - a card control that rebuilt the page would end the chain (AGENTS 9.12)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) "no probe step missed its widget ($($misses.Count): $(@($misses | ForEach-Object { $_.Value }) -join ' | '))"


# ---- the placement: between the provider row and the stream key ------------------------------
# The Service section's item order, scored the way AGENTS 9.18 says: a layout's item order is the placement,
# and the rects of a card's collapsing sections are not (round 99 measured a 354 px gap between neighbours
# in one layout, on a tree whose layout was right).
$order = @([regex]::Matches($text, "(?m)^.*pregate-ui layout: audio-order '([^']*)' #(\d+) \S+ '([^']*)'") |
	ForEach-Object { [pscustomobject]@{parent = $_.Groups[1].Value; idx = [int]$_.Groups[2].Value;
			name = $_.Groups[3].Value} })
$body = 'destServiceBody_a'
function pg_idx([string]$n) {
	$it = $order | Where-Object { $_.parent -eq $body -and $_.name -eq $n } | Select-Object -First 1
	if ($it) { return [int]$it.idx }
	return -1
}
$sv = pg_idx 'destServiceServerBody_a'
$al = pg_idx 'destAudioLabel_a'
$ar = pg_idx 'destAudioRow_a'
$kb = pg_idx 'destServiceKeyBody_a'
pg_check ($sv -ge 0 -and $al -ge 0 -and $ar -ge 0 -and $kb -ge 0) `
	"the section body names the server rows, the audio label, the audio row and the key row ($($order.Count) item(s), body '$body')"
pg_say "  note  card a's section body: server rows #$sv, audio label #$al, audio row #$ar, key row #$kb"
pg_check ($sv -ge 0 -and $sv -lt $al -and $al -lt $ar -and $ar -lt $kb) `
	"the audio rows sit under the endpoint rows and above the stream key (#$sv, #$al, #$ar, #$kb)"

# ---- the radio row is exclusive, in the widget channel ---------------------------------------
function pg_checked([string]$name, [int]$nth = 0) {
	$lines = @([regex]::Matches($text, "(?m)^.*pregate-ui label: '$name' \S[^\r\n]*") | ForEach-Object { $_.Value.Trim() })
	if ($lines.Count -le $nth) { return '' }
	return [regex]::Match($lines[$nth], "checked='([^']*)'").Groups[1].Value
}
pg_check ((pg_checked 'destAudioTrack_a_1' 0) -eq 'yes') "the card opens on the profile's mix 1 (checked='$(pg_checked 'destAudioTrack_a_1' 0)')"
pg_check ((pg_checked 'destAudioTrack_a_1' 1) -eq 'no') "picking 3 left 1 unchecked (checked='$(pg_checked 'destAudioTrack_a_1' 1)')"
pg_check ((pg_checked 'destAudioTrack_a_3' 1) -eq 'yes') "and 3 is the box that is checked (checked='$(pg_checked 'destAudioTrack_a_3' 1)')"
pg_check ((pg_checked 'destAudioVodEnable_a' 0) -eq 'yes') "the Twitch card opens with the VOD copy on, the profile's answer (checked='$(pg_checked 'destAudioVodEnable_a' 0)')"
pg_check ((pg_checked 'destAudioVod_a_5' 0) -eq 'yes') "and the copy moved to mix 5 when the row picked it (checked='$(pg_checked 'destAudioVod_a_5' 0)')"
pg_check ((pg_checked 'destAudioVod_a_2' 0) -eq 'no') "the number it came from is unchecked - one choice per row (checked='$(pg_checked 'destAudioVod_a_2' 0)')"
pg_check ((pg_checked 'destAudioCheck_b_1' 0) -eq 'yes') "the hand-typed card's first box is ticked by its click (checked='$(pg_checked 'destAudioCheck_b_1' 0)')"
pg_check ((pg_checked 'destAudioCheck_b_3' 0) -eq 'no') "and a box nobody ticked stays unticked (checked='$(pg_checked 'destAudioCheck_b_3' 0)')"


# ---- the model line: every number the connection is wired from -------------------------------
# `mtv:<id>` prints the model behind the widgets, so a control that only moved a widget cannot pass (the
# rule the ladder rows use, and the half that separates "the card shows 3" from "the session uploads 3").
$mtv = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '[a-c]' .*$") | ForEach-Object { $_.Value.Trim() })
function pg_mtv([string]$id, [int]$nth, [string]$field) {
	$lines = @($mtv | Where-Object { $_ -match "mtv: '$id' " })
	if ($lines.Count -le $nth) { return '' }
	return [regex]::Match($lines[$nth], "$field='([^']*)'").Groups[1].Value
}
pg_check ($mtv.Count -ge 7) "the cards' model line was read through the run ($($mtv.Count) times)"
pg_say "  note  a's audio state at open: shape=$(pg_mtv 'a' 0 'audio_shape') mix=$(pg_mtv 'a' 0 'audio_mix') mask=$(pg_mtv 'a' 0 'audio_mask') vod=$(pg_mtv 'a' 0 'audio_vod') own=$(pg_mtv 'a' 0 'audio_own')"
pg_check ((pg_mtv 'a' 0 'audio_shape') -eq 'radios') "the provider card's model shape is the radio row ($(pg_mtv 'a' 0 'audio_shape'))"
pg_check ((pg_mtv 'a' 0 'audio_mix') -eq '1') "and it opens on the profile's mix ($(pg_mtv 'a' 0 'audio_mix'))"
pg_check ((pg_mtv 'a' 0 'audio_own') -match 'mix=no') "the card has written nothing, so the number is the profile's ($(pg_mtv 'a' 0 'audio_own'))"
pg_check ((pg_mtv 'a' 1 'audio_mix') -eq '3') "the radio click moved the model to mix 3 ($(pg_mtv 'a' 1 'audio_mix'))"
pg_check ((pg_mtv 'a' 1 'audio_own') -match 'mix=yes') "and the card owns that answer now ($(pg_mtv 'a' 1 'audio_own'))"
pg_check ((pg_mtv 'a' 1 'audio_mask') -eq '(none)') "a card that picked one mix uploads one mix, not the profile's list ($(pg_mtv 'a' 1 'audio_mask'))"
pg_check ((pg_mtv 'a' 2 'audio_vod') -match 'on=no') "un-ticking the VOD box switched the copy off ($(pg_mtv 'a' 2 'audio_vod'))"
pg_check ((pg_mtv 'a' 3 'audio_vod') -match 'idx=5') "and the row's number is the copy's mix ($(pg_mtv 'a' 3 'audio_vod'))"
pg_check ((pg_mtv 'a' 3 'audio_vod') -match 'copy=5') "the number the wire gets is the same one ($(pg_mtv 'a' 3 'audio_vod'))"
pg_check ((pg_mtv 'a' 0 'audio_tracks') -eq '2') "the Twitch card counts its mix plus the VOD copy on the cost line ($(pg_mtv 'a' 0 'audio_tracks'))"
pg_check ((pg_mtv 'a' 0 'audio_row') -eq 'shown') "the row is on the card, not behind a collapsed section ($(pg_mtv 'a' 0 'audio_row'))"
pg_check ((pg_mtv 'b' 0 'audio_shape') -eq 'checks') "the hand-typed card's model shape is the checklist ($(pg_mtv 'b' 0 'audio_shape'))"
pg_check ((pg_mtv 'b' 0 'audio_mask') -eq '(none)') "it opens on the profile's empty mix list ($(pg_mtv 'b' 0 'audio_mask'))"
pg_check ((pg_mtv 'b' 1 'audio_mask') -eq '1+2+6') "ticking 1, 2 and 6 staged that set ($(pg_mtv 'b' 1 'audio_mask'))"
pg_check ((pg_mtv 'b' 1 'audio_tracks') -eq '3') "and the card's audio count is the three tracks it will upload ($(pg_mtv 'b' 1 'audio_tracks'))"
pg_check ((pg_mtv 'b' 0 'audio_vod') -match 'avail=no') "a hand-typed endpoint takes no VOD copy without the developer switch ($(pg_mtv 'b' 0 'audio_vod'))"
pg_check ((pg_mtv 'c' 0 'audio_shape') -eq 'radios') "the other provider's shape is the radio row ($(pg_mtv 'c' 0 'audio_shape'))"
pg_check ((pg_mtv 'c' 0 'audio_vod') -match 'avail=no') "and it has no VOD row ($(pg_mtv 'c' 0 'audio_vod'))"
pg_check ((pg_mtv 'c' 0 'audio_mix') -eq '1') "it follows the profile's mix, its card writes nothing ($(pg_mtv 'c' 0 'audio_mix'), $(pg_mtv 'c' 0 'audio_own'))"

# ---- the shape, on the widgets ---------------------------------------------------------------
# The row containers' own visibility, read from the model line the probe prints (its audio_radio_row /
# audio_check_row / audio_vod_row fields answer shown | hidden | absent). Both shapes are BUILT for every
# card and the restatement shows the one the endpoint answers (AGENTS 9.2), so "hidden" is the answer that
# says this card does not offer that row today, and "absent" the answer that says the card never built it -
# the distinction the first cut of this case could not make, because it read the geometry of rows of a
# section that collapses (AGENTS 9.18).
# The values go into variables first: a message that interpolates a call with quoted arguments inside
# parentheses loses the message's own quotes, and the first cut printed () for every one of these lines.
$sA = pg_mtv 'a' 0 'audio_radio_row'
$cA = pg_mtv 'a' 0 'audio_check_row'
$vA = pg_mtv 'a' 0 'audio_vod_row'
$sB = pg_mtv 'b' 0 'audio_radio_row'
$cB = pg_mtv 'b' 0 'audio_check_row'
$vB = pg_mtv 'b' 0 'audio_vod_row'
$sC = pg_mtv 'c' 0 'audio_radio_row'
$vC = pg_mtv 'c' 0 'audio_vod_row'
$whyB = pg_mtv 'b' 0 'audio_vod_refusal'
pg_check ($sA -eq 'shown') "the Twitch card shows the single-choice track row (state $sA)"
pg_check ($cA -eq 'hidden') "and not the checklist (state $cA)"
pg_check ($vA -eq 'shown') "and the Twitch VOD row (state $vA)"
pg_check ($sB -eq 'hidden') "the hand-typed card hides the single-choice row (state $sB)"
pg_check ($cB -eq 'shown') "and shows the checklist (state $cB)"
pg_check ($vB -eq 'hidden') "and no VOD row, because its endpoint takes no copy (state $vB)"
pg_check ($sC -eq 'shown') "a provider that is not Twitch gets the single-choice row (state $sC)"
pg_check ($vC -eq 'hidden') "and no VOD row (state $vC)"

# The refusal in words, next to the numbers: five states answer "no copy", and a card behind a developer
# switch cannot tell them apart from the window (AGENTS 9.14). The words carry no apostrophe, because the
# probe quotes a field with one and an apostrophe truncates the value (measured: 'the endpoint').
pg_check ($whyB -eq 'the service of this endpoint takes no VOD copy') "the hand-typed card names why it takes no copy (why: $whyB)"
pg_check ($text -match "mtv: 'a' .*audio_vod_refusal=''") 'the Twitch card, whose copy went up, names no refusal'
# ---- the retired line, and the facts that outlived it ---------------------------------------
# The sentence under the audio rows is gone (the user's call of 2026-12-01: "remove the text under the audio
# tracks"). Its facts did not move with it, because they were never only in words: the mix and the mask are the
# six controls above, and the numbers the connection is wired from are the probe's model line - every
# assertion in the two sections above already reads `audio_mix`, `audio_mask`, `audio_own`, `audio_vod` and
# `audio_vod_refusal`, and the endpoint's own one-section limit has its separate line (`destTrackInfo_<id>`,
# AGENTS 3e). What is scored here is the retirement itself (AGENTS 9.5: a retired thing sweeps its keys), so a
# re-added label cannot come back as a duplicate of the widgets.
$noteLines = @([regex]::Matches($text, "(?m)^.*destAudioNote.*$"))
pg_check ($noteLines.Count -eq 0) "nothing on the page names the retired audio line ($($noteLines.Count) log lines)"
pg_check (-not ($text -match "audio_note='")) "and the probe's model line carries no audio_note field"

pg_verdict 't77-audio-tracks-card'
exit $global:PGCODE

