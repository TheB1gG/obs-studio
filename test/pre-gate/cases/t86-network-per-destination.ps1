# t86 - a destination's RTMP socket options come from **its own card**, and Settings > Advanced > Network stays
# the base every other connection reads.
#
# WHY THIS CASE EXISTS. The five options on Settings > Advanced > Network - which adapter the RTMP socket leaves
# by, which address family it prefers, dynamic bitrate, and the two Windows-only socket loops - were profile-wide:
# one page, one [Output] section, every connection of a session. A multi-destination session therefore could not
# send one destination out by one adapter and another out by the default route. And the fan-out carried the
# sharper half of the same bug: StartDestinationOutput's multitrack-session branch applied none of the five, so a
# Go-Live destination streamed with the plugin's own defaults while the page showed values and the log quoted them
# (AGENTS 9.14: a field whose value the creation path ignores is worse than a missing field - nothing ever fails).
#
# The feature is one switch per card - [Stream-<id>] NetworkOverride - under which the same five keys live in that
# destination's own section, and one resolver, StreamingDestinations::networkPolicy(id), that answers from the card
# when the switch is on and from [Output] when it is not. AdvancedOutput::ApplyNetworkSettings is the single place
# that writes them into the output, before obs_output_start(), because rtmp-stream.c reads them in its connect path.
#
# WHAT THIS CASE PINS DOWN, over three launches of one fixture:
#
#   A the base decides for the card that has no switch, and the card decides for the one that does. Destination a
#     carries no switch and binds nothing (its socket comes from [Output]); destination b's card asks for
#     TEST-NET-1 - 192.0.2.1, RFC 5737, routable nowhere - and runs as a **multitrack session**, the branch that
#     used to skip these settings entirely. Only b dies; a reaches live; the log carries the two per-connection
#     lines naming the two different deciding surfaces, which is the whole feature in one sentence each.
#   B the swap. The two bind values change hands and the outcome changes hands with them: a, still reading
#     [Output], cannot connect, and b, still reading its card, reaches live on a socket bound to 127.0.0.1. Same
#     profile, same ingest, same code - the only thing that moved is which surface decided. And the probe reads the
#     live output's own settings back (wire_bind=, wire_family=, wire_dyn=), which is the call rtmp-stream.c's
#     connect path makes, not a line this app chose to print (AGENTS 9.14: gate the artifact).
#   C the page writes what it shows. With the switch off, net:a prints its fields greyed and staged_* equal to
#     base_*; the probe ticks the switch, moves two of the five and Applies; the case then reads the **on-disk**
#     [Stream-a] section (AGENTS 9.5: the gate for a persisted key is the file, never the in-memory config).
#
# The two cards no session can reach are asserted in launch A as well, because a refusal that only exists in the
# log is half a refusal: a destination whose endpoint is srt:// hides all five rows and says the endpoint opens its
# own socket, and an rtmps:// destination that asks for the new socket loop says that connection always sends on
# the blocking path. Both are rtmp_custom services - the protocol comes from the URL scheme, which is exactly what
# the card asks (StreamingDestinations::serviceProtocol).
#
# Nothing here is killed: every launch ends on its own quit action, and pg_check_shutdown fails on any
# "were remaining" line (AGENTS 3b) or on a crash report newer than the launch.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
# A review window a human is looking at is not a stray. OBS_PREGATE_KEEP_PID carries its pid (comma-separated)
# when a single case is being driven next to one; the helper names what it left running on the record (AGENTS 9.10:
# a destructive helper declares what a caller may protect, and a flag it does not know is a bind-time failure).
$t86Keep = @()
if ($env:OBS_PREGATE_KEEP_PID) {
	$t86Keep = @($env:OBS_PREGATE_KEEP_PID -split '[,\s]+' | Where-Object { $_ } | ForEach-Object { [int]$_ })
}
pg_kill_strays -ExcludePid $t86Keep

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't86-network-per-destination'
	exit $global:PGCODE
}

$profile = 'pregate-t86'
$dir = Join-Path $PG.Profiles $profile
$TESTNET = '192.0.2.1'   # RFC 5737 TEST-NET-1: no host has this address, so bind() must refuse it

$session = pg_ingest_start 't86' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# The ingest runs for the WHOLE case, so its log accumulates across the three phases - and a wire read that
# scans the whole file is answered by whichever session got there first (AGENTS 9.11's rule for two publishers,
# here applied to two phases of one case). Measured on this case's first run: phase B failed "a, bound by the
# profile to the TEST-NET address, did not" while the app's own log said the opposite and was right - a never
# reached 'is live' and its socket line named the TEST-NET bind; the publishing line the check found belonged to
# phase A, where a was bound by default and did reach the ingest. So every wire read of a phase is now the
# delta since the mark that phase took before it launched OBS.
function Get-T86IngestText {
	$text = ''
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$text = $sr.ReadToEnd(); $sr.Dispose(); $fs.Dispose()
	} catch { pg_say "  note  the ingest log could not be read: $($_.Exception.Message)" }
	return $text
}

# How far the ingest had already written. Taken immediately before a phase launches its OBS, and handed back to
# Get-T86Ingest, so "did this session publish?" can only ever be answered by this phase's own connection.
function Get-T86IngestMark { return @((Get-T86IngestText) -split "`n").Count }

# The consequence the app log cannot carry on its own: which connection the ingest actually saw - as the lines
# this phase appended. The wanted path is the poll condition (up to 20 s), because mediamtx writes the publish
# line when the connection is established, not when OBS logs its own intent.
function Get-T86Ingest([string]$want, [int]$fromLine = 0) {
	$text = ''
	for ($i = 0; $i -lt 10; $i++) {
		$text = (@((Get-T86IngestText) -split "`n") | Select-Object -Skip $fromLine) -join "`n"
		if ($text -match [regex]::Escape("is publishing to path 'live/$want'")) { break }
		Start-Sleep -Seconds 2
	}
	return $text
}

# The ladder destination b carries, in the provider's own success shape (flat rows, no top-level status -
# AGENTS 3e). It exists for one reason: to put b on the multitrack-session branch. {stream_key} keeps it
# publishing to its own path so the ingest can be read per destination.
$ladderDoc = '{"audio_configurations":{"live":[{"channels":2,"codec":"aac","settings":{"bitrate":128},' +
	'"track_id":0}],"vod":[]},"encoder_configurations":[{"type":"obs_x264","width":640,"height":360,' +
	'"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],' +
	'"settings":{"bitrate":900,"keyint_sec":2,"rate_control":"CBR"}}],"ingest_endpoints":[{"protocol":"RTMP",' +
	'"url_template":"@INGEST@"}],"meta":{"config_id":"00000000-0000-0000-0000-000000000086",' +
	'"required_encode_resource_estimate_percent":5,"schema_version":"2025-01-25","service":"pregate"}}'

# --- the fixture ---------------------------------------------------------------------------------------------
# The five keys ride in two sections: [Output] is what Settings > Advanced > Network edits and what a card without
# the switch reads, [Stream-<id>] is the card's own answer. The case writes them directly rather than through the
# dialog so each phase's expectation is a fact it set itself; phase C is the one that exercises the write path.
function Set-T86Key {
	[CmdletBinding()]
	param([string]$Text, [string]$Section, [string]$Key, [string]$Value)

	$lines = @($Text -split "`n")
	$at = -1
	for ($i = 0; $i -lt $lines.Count; $i++) {
		if ($at -lt 0) {
			if ($lines[$i] -eq "[$Section]") { $at = $i }
			continue
		}
		if ($lines[$i].StartsWith('[')) { break }
		if ($lines[$i].StartsWith("$Key=")) { $lines[$i] = "$Key=$Value"; return ($lines -join "`n") }
	}
	if ($at -lt 0) {
		pg_check $false "the installed profile carries a [$Section] section to write $Key into"
		return $Text
	}
	$head = @($lines[0..$at])
	$tail = @()
	if ($at + 1 -lt $lines.Count) { $tail = @($lines[($at + 1)..($lines.Count - 1)]) }
	return (($head + @("$Key=$Value") + $tail) -join "`n")
}

function Get-T86Section([string]$Text, [string]$Section) {
	$lines = @($Text -split "`n")
	$inside = $false
	$got = @()
	foreach ($l in $lines) {
		if (-not $inside) { if ($l -eq "[$Section]") { $inside = $true }; continue }
		if ($l.StartsWith('[')) { break }
		$got += $l
	}
	return ($got -join "`n")
}

function Arm-T86Profile {
	[CmdletBinding()]
	param([string]$OutputBind, [string]$CardBind, [switch]$CardOn)

	# Re-installed every phase: OBS saves the profile as it closes, and a phase that read the file the previous
	# phase left behind would score the app's own save rather than the state this case armed (AGENTS 6).
	[void](pg_install_profile -Name $profile -Destinations 4 -SharedKbps 1500)
	[void](pg_install_collection -Name $profile)

	$ini = Join-Path $dir 'basic.ini'
	$t = [System.IO.File]::ReadAllText($ini)
	$t = Set-T86Key -Text $t -Section 'Output' -Key 'BindIP' -Value $OutputBind
	$t = Set-T86Key -Text $t -Section 'Output' -Key 'IPFamily' -Value 'IPv4+IPv6'
	$t = Set-T86Key -Text $t -Section 'Output' -Key 'DynamicBitrate' -Value 'false'
	$t = Set-T86Key -Text $t -Section 'Output' -Key 'NewSocketLoopEnable' -Value 'false'
	$t = Set-T86Key -Text $t -Section 'Output' -Key 'LowLatencyEnable' -Value 'false'

	# b is the card that decides for itself, and it runs as a multitrack session: the branch of
	# StartDestinationOutput that never called ApplyNetworkSettings until this feature.
	$doc = $ladderDoc.Replace('@INGEST@', "rtmp://127.0.0.1:$($session.port)/live/{stream_key}")
	$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'EnableMultitrackVideo' -Value 'true'
	$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'MultitrackVideoConfigOverride' -Value $doc
	if ($CardOn) {
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'NetworkOverride' -Value 'true'
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'BindIP' -Value $CardBind
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'IPFamily' -Value 'IPv4'
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'DynamicBitrate' -Value 'true'
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'NewSocketLoopEnable' -Value 'true'
		$t = Set-T86Key -Text $t -Section 'Stream-b' -Key 'LowLatencyEnable' -Value 'true'
	}

	# c and d never dial: their endpoint is the fact under test (an SRT listener reads none of the five, and an
	# rtmps:// path never takes the new socket loop), and a live attempt would spend the run waiting on hosts that
	# do not exist. They are built unconditionally, so a disabled card still answers every widget column.
	$t = Set-T86Key -Text $t -Section 'Stream-c' -Key 'Enabled' -Value 'false'
	$t = Set-T86Key -Text $t -Section 'Stream-c' -Key 'NetworkOverride' -Value 'true'
	$t = Set-T86Key -Text $t -Section 'Stream-d' -Key 'Enabled' -Value 'false'
	$t = Set-T86Key -Text $t -Section 'Stream-d' -Key 'NetworkOverride' -Value 'true'
	$t = Set-T86Key -Text $t -Section 'Stream-d' -Key 'NewSocketLoopEnable' -Value 'true'
	[System.IO.File]::WriteAllText($ini, $t)

	# The two endpoints, written after the install because pg_install_profile points every owned service at the
	# ingest. The URL scheme is what serviceProtocol() reads, and it is the only thing that decides the note.
	[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
		'{"type":"rtmp_custom","settings":{"server":"srt://127.0.0.1:9998","key":"pregate-c"}}')
	[System.IO.File]::WriteAllText((Join-Path $dir 'service_d.json'),
		'{"type":"rtmp_custom","settings":{"server":"rtmps://pregate.test:443/live","key":"pregate-d"}}')

	# Read the file back: a fixture whose write silently did not land is a green over nothing.
	$back = [System.IO.File]::ReadAllText($ini)
	pg_check ((Get-T86Section $back 'Output') -match "(?m)^BindIP=$([regex]::Escape($OutputBind))$") "[Output] BindIP is $OutputBind on disk"
	if ($CardOn) {
		$secB = Get-T86Section $back 'Stream-b'
		pg_check ($secB -match '(?m)^NetworkOverride=true$') '[Stream-b] carries the switch on disk'
		pg_check ($secB -match "(?m)^BindIP=$([regex]::Escape($CardBind))$") "[Stream-b] BindIP is $CardBind on disk"
		pg_check ($secB -match '(?m)^MultitrackVideoConfigOverride=') '[Stream-b] carries the ladder that puts it on the session branch'
	}
}

# --- one launch, with the probe armed ------------------------------------------------------------------------
function Run-T86Phase {
	[CmdletBinding()]
	param([string]$Tag, [string]$Steps, [string]$Actions)

	$logsBefore = pg_log_names
	$crashesBefore = pg_crash_names
	# The probe is armed for every phase: the net: verb's wire_* columns read the settings of a running output,
	# and a read-back path that never executes is a read-back path that was never measured. The two variables are
	# removed again below - they are inherited by every process this shell starts (AGENTS 6).
	$env:OBS_PREGATE_UIPROBE = $PG.Work
	if ($Steps) { $env:OBS_PREGATE_UISTEPS = $Steps }
	else { Remove-Item Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue }

	$proc = pg_start_obs -Profile $profile -Collection $profile -Actions $Actions
	$exited = pg_wait_self_exit $proc 190
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $null = $proc.Kill() } catch {}; Start-Sleep -Seconds 2 }
	Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	pg_save_log -Log $log -Name "t86-$Tag"
	if (-not $log) {
		pg_check $false "phase $Tag wrote a log file"
		return [pscustomobject]@{ text = ''; exited = $exited; exitCode = $exitCode; crashes = @(pg_new_crashes $crashesBefore) }
	}
	return [pscustomobject]@{
		text     = [System.IO.File]::ReadAllText($log.FullName)
		exited   = $exited
		exitCode = $exitCode
		crashes  = @(pg_new_crashes $crashesBefore)
	}
}

function Get-T86NetLine([string]$text, [string]$id) {
	$hits = @($text -split "`n" | Select-String -SimpleMatch -Pattern "pregate-ui net: '$id' protocol=")
	if (-not $hits.Count) { return '' }
	return $hits[-1].ToString().Trim()
}

# A field of a probe line, quoted or bare. Pulled out and printed in the failure message on purpose: an assertion
# that only says "no match" cannot be told apart from a broken reader (AGENTS 8 rule 9).
function Get-T86Field([string]$line, [string]$field) {
	if (-not $line) { return '' }
	$m = [regex]::Match($line, " $field='([^']*)'")
	if (-not $m.Success) { $m = [regex]::Match($line, " $field=([^ ]+)") }
	if ($m.Success) { return $m.Groups[1].Value }
	return ''
}

function Get-T86SocketLine([string]$text, [string]$name) {
	$hits = @($text -split "`n" |
			Select-String -SimpleMatch -Pattern "streaming connection '$name': socket options from")
	if (-not $hits.Count) { return '' }
	return $hits[-1].ToString().Trim()
}

# The five values the engine handed the output, read out of its one line per connection - the surface that decided
# and the six values, in the words the plugin will answer with.
function Get-T86SocketFields([string]$line) {
	return [pscustomobject]@{
		surface = $(if ($line -match 'from the destination card') { 'card' }
				elseif ($line -match 'from Settings > Advanced > Network') { 'profile' } else { '' })
		bind    = $(if ($line -match "bind_ip='([^']*)'") { $Matches[1] } else { '' })
		family  = $(if ($line -match "ip_family='([^']*)'") { $Matches[1] } else { '' })
		dyn     = $(if ($line -match 'dynamic bitrate (on|off)') { $Matches[1] } else { '' })
		optim   = $(if ($line -match 'network optimizations ([a-z]+)') { $Matches[1] } else { '' })
		pacing  = $(if ($line -match 'TCP pacing ([a-z]+)') { $Matches[1] } else { '' })
	}
}

# The cards are collapsed by default and a hidden row reports itself hidden, so every phase opens all four before
# it asks the verb anything (AGENTS 8 rule 3: assert the state on the widget that is actually shown). Built once,
# joined with -join ',' because the probe splits the step list on commas alone (AGENTS 8 rule 8).
$T86_OPEN = @('page:output', 'tab:0',
	'click:destinationExpander#0', 'click:destinationExpander#1',
	'click:destinationExpander#2', 'click:destinationExpander#3',
	'delay:1500',
	# A card collapses at TWO levels: the expander opens the card, and every DestinationSection inside it
	# joins the card shut by its own hand (registerCardSection(connectionSection, false) - AGENTS 9.19, the
	# closed state is applied at construction rather than by a signal, so nothing opens it for you). The
	# five network rows and the two grey lines that say where their values come from live in the card's
	# **Connection** section, so an expander click alone left all seven answering hidden: by ancestry, and
	# each display assertion measured the collapse instead of the page (this case's first run, 2026-12-11).
	'click:destConnectionToggle_a', 'click:destConnectionToggle_b',
	'click:destConnectionToggle_c', 'click:destConnectionToggle_d',
	'delay:600', 'delay:300')

# --- phase A: [Output] decides for a, the card decides for b ---------------------------------------------------
pg_say "`n== phase A: [Output] binds nothing, b's card asks for $TESTNET on the session branch =="
Arm-T86Profile -OutputBind 'default' -CardBind $TESTNET -CardOn

$stepsA = (($T86_OPEN + @('net:a', 'net:b', 'net:c', 'net:d', 'close')) -join ',')
# The mark goes down before the launch, so this phase's wire read sees only what its own connections appended.
$markA = Get-T86IngestMark
$A = Run-T86Phase -Tag 'A-base-and-card' -Steps $stepsA -Actions 'start@8,settings@18,stop@40,quit@52'
pg_check $A.exited 'phase A closed by itself (nothing was killed, so the shutdown path ran)'
pg_check_shutdown -logText $A.text -crashes $A.crashes -exitCode $A.exitCode -selfExited $A.exited

# The engine's one line per connection is the resolver's answer, and the pair of surfaces is the feature.
$lineA = Get-T86SocketLine $A.text 'Primary'
$lineB = Get-T86SocketLine $A.text 'Backup'
pg_say "  log   a: $lineA"
pg_say "  log   b: $lineB"
$fa = Get-T86SocketFields $lineA
$fb = Get-T86SocketFields $lineB
pg_check ($fa.surface -eq 'profile') "a carries no switch, so its five come from the profile page (said '$($fa.surface)')"
pg_check ($fa.bind -eq 'default') "a binds nothing, which is [Output]'s answer (bind_ip='$($fa.bind)')"
pg_check ($fb.surface -eq 'card') "b's five come from its card, on the session branch that used to apply none (said '$($fb.surface)')"
pg_check ($fb.bind -eq $TESTNET) "the plugin was handed the card's bind_ip (said '$($fb.bind)', wanted $TESTNET)"
pg_check ($fb.family -eq 'IPv4') "the card's family reached the connection (said '$($fb.family)')"
pg_check ($fb.dyn -eq 'on') "the card's dynamic bitrate reached the connection (said '$($fb.dyn)')"
pg_check ($fb.optim -eq 'on') "the card's network optimizations reached the connection (said '$($fb.optim)')"
pg_check ($fb.pacing -eq 'on') "the card's TCP pacing reached the connection (said '$($fb.pacing)')"

# What the plugin did with them. Nothing else in this run asks for either line: [Output] carries dynamic bitrate
# off and a bind of 'default', which rtmp-stream.c treats as no bind at all - so both can only be b's.
pg_check ($A.text -match 'Binding to IPv4') 'the RTMP plugin printed its bind line, which only a bound socket earns'
pg_check ($A.text -match 'Dynamic bitrate enabled') 'the RTMP plugin turned dynamic bitrate on, which only the card asked for'

# (The ingest readers - Get-T86IngestText / Get-T86IngestMark / Get-T86Ingest - sit beside the ingest launch at
# the top of the file, because a phase takes its mark before it launches OBS and PowerShell binds a function
# call only to a definition it has already executed.)

$ingestA = Get-T86Ingest 'pregate-a' $markA
pg_check ($ingestA -match "is publishing to path 'live/pregate-a'") 'a, bound by the profile, reached the ingest'
pg_check ($ingestA -notmatch "is publishing to path 'live/pregate-b'") 'b, bound by its card to a TEST-NET address, never reached the ingest'
pg_check ($A.text -match "destination 'Primary' is live") "a reached the frontend's 'is live' marker (AGENTS 9.15: the wire and the widget are both gated)"
pg_check ($A.text -notmatch "destination 'Backup' is live") "b never reached 'is live' - a refused bind must not look like a stream"
$upA = if ($A.text -match '(\d+) of (\d+) enabled destinations up') { "$($Matches[1]) of $($Matches[2])" } else { 'no such line' }
pg_check ($upA -eq '1 of 2') "phase A counted one connection of two enabled (the log said '$($upA)')"

# The four cards as the dialog shows them - the other half of the same decision. A card that follows the profile
# must be greyed and must name where its numbers come from; a card that overrides must be editable and must stop
# saying it (AGENTS 9.14).
$netA = Get-T86NetLine $A.text 'a'
$netB = Get-T86NetLine $A.text 'b'
$netC = Get-T86NetLine $A.text 'c'
$netD = Get-T86NetLine $A.text 'd'
foreach ($p in @(@('a', $netA), @('b', $netB), @('c', $netC), @('d', $netD))) {
	pg_say "  probe $($p[0]): $($p[1])"
	pg_check ($p[1] -ne '') "the net:$($p[0]) verb answered in phase A"
}

$aSource = Get-T86Field $netA 'source'
$aBind = Get-T86Field $netA 'bind'
$aSummary = Get-T86Field $netA 'summary_shown'
$aStaged = Get-T86Field $netA 'staged_bind'
$aBase = Get-T86Field $netA 'base_bind'
pg_check ($aSource -eq 'profile') "a's card states it follows the profile (source='$($aSource)')"
pg_check ($aBind -like '*:dis*') "a's fields are not editable while it follows the profile (bind widget '$($aBind)')"
pg_check ($aSummary -eq 'shown') "a's card names the page its values come from (summary_shown='$($aSummary)')"
pg_check ($aStaged -eq $aBase) "a's staged answer is the profile's answer, not its own (staged='$($aStaged)' base='$($aBase)')"

$bSource = Get-T86Field $netB 'source'
$bBind = Get-T86Field $netB 'bind'
$bSummary = Get-T86Field $netB 'summary_shown'
$bStaged = Get-T86Field $netB 'staged_bind'
$bBase = Get-T86Field $netB 'base_bind'
$bNote = Get-T86Field $netB 'note'
$bNoteShown = Get-T86Field $netB 'note_shown'
pg_check ($bSource -eq 'card') "b's card states it decides for itself (source='$($bSource)')"
pg_check ($bBind -like '*:en*') "b's fields are editable under its own switch (bind widget '$($bBind)')"
pg_check ($bSummary -eq 'hidden') "b stops pointing at the profile page once it answers (summary_shown='$($bSummary)')"
pg_check ($bStaged -eq $TESTNET -and $bBase -eq 'default') "the two views differ, which is the override existing (staged_bind='$($bStaged)' base_bind='$($bBase)')"
# The dynamic-bitrate note: the encoder behind the connection has the last word, and the card says so (9.14).
pg_check ($bNote -match 'dynamic bitrate|encoder') "b's card speaks the limit on what it asks for (note='$($bNote)')"
pg_check ($bNoteShown -eq 'shown') "and the sentence is visible, not merely set (note_shown='$($bNoteShown)')"

$cProto = Get-T86Field $netC 'protocol'
$cRows = Get-T86Field $netC 'rows'
$cNote = Get-T86Field $netC 'note'
$cNoteShown = Get-T86Field $netC 'note_shown'
pg_check ($cProto -match 'SRT') "the SRT endpoint is named by the service, not guessed (protocol='$($cProto)')"
pg_check ($cRows -notmatch 'shown') "an endpoint that reads none of the five is offered none of them (rows='$($cRows)')"
pg_check ($cNote -match 'socket' -and $cNoteShown -eq 'shown') "and the card says why, in the words the log uses (note='$($cNote)' shown='$($cNoteShown)')"

$dProto = Get-T86Field $netD 'protocol'
$dNote = Get-T86Field $netD 'note'
$dNoteShown = Get-T86Field $netD 'note_shown'
$dRows = Get-T86Field $netD 'rows'
pg_check ($dProto -match 'RTMPS') "the rtmps endpoint is named by its own URL scheme (protocol='$($dProto)')"
pg_check ($dNote -match 'blocking' -and $dNoteShown -eq 'shown') "an rtmps card that asks for the new socket loop says the plugin sends it down the blocking path (note='$($dNote)' shown='$($dNoteShown)')"
if ($IsWindows) {
	# The two Windows-only rows exist on this platform; off Windows they hide and the note names the platform.
	pg_check ($dRows -like '*shown,shown') "the two Windows-only rows are on the page on Windows (rows='$($dRows)')"
}
# The chain's LAST line, not its first: -match answers with the first match in a multi-line string, so this
# read "1/13" and called the phase's probe unfinished while all thirteen steps had run and answered (the same
# mistake AGENTS 8 rule 9 names for a script's own readers - the witness here is the pair of numbers printed
# into the message, which is how a bad reader is told apart from a bad run).
$probeA = 'never armed'; $probeADone = $false
$probeSteps = @([regex]::Matches($A.text, 'pregate-ui step: (\d+)/(\d+)'))
if ($probeSteps.Count) {
	$lastStep = $probeSteps[-1]
	$probeA = "$($lastStep.Groups[1].Value)/$($lastStep.Groups[2].Value)"
	$probeADone = ($lastStep.Groups[1].Value -eq $lastStep.Groups[2].Value)
}
pg_check $probeADone "the probe armed and ran its whole step list in phase A (last step $probeA)"
$missA = @($A.text -split "`n" | Select-String -SimpleMatch -Pattern 'pregate-ui MISS')
pg_check ($missA.Count -eq 0) "no probe step missed a widget in phase A ($($missA.Count) MISS lines)"

# --- phase B: the swap ---------------------------------------------------------------------------------------
# The two bind values change hands and the outcome changes hands with them. This is the phase that says the
# *surface* decides rather than the destination being lucky: same profile shape, same ingest, same binary - a now
# follows an [Output] that names an address no host has, and b now follows its own card, which names 127.0.0.1.
pg_say "`n== phase B: the swap - [Output] asks for $TESTNET, b's card asks for 127.0.0.1 =="
Arm-T86Profile -OutputBind $TESTNET -CardBind '127.0.0.1' -CardOn

$markB = Get-T86IngestMark
$B = Run-T86Phase -Tag 'B-swap' -Steps $stepsA -Actions 'start@8,settings@18,stop@40,quit@52'
pg_check $B.exited 'phase B closed by itself'
pg_check_shutdown -logText $B.text -crashes $B.crashes -exitCode $B.exitCode -selfExited $B.exited

$lineA2 = Get-T86SocketLine $B.text 'Primary'
$lineB2 = Get-T86SocketLine $B.text 'Backup'
pg_say "  log   a: $lineA2"
pg_say "  log   b: $lineB2"
$fa2 = Get-T86SocketFields $lineA2
$fb2 = Get-T86SocketFields $lineB2
pg_check ($fa2.surface -eq 'profile' -and $fa2.bind -eq $TESTNET) "a still reads the profile page, which now names $TESTNET (surface='$($fa2.surface)' bind='$($fa2.bind)')"
pg_check ($fb2.surface -eq 'card' -and $fb2.bind -eq '127.0.0.1') "b still reads its own card, which now names 127.0.0.1 (surface='$($fb2.surface)' bind='$($fb2.bind)')"

$ingestB = Get-T86Ingest 'pregate-b' $markB
pg_check ($ingestB -match "is publishing to path 'live/pregate-b'") 'b, bound by its card to 127.0.0.1, reached the ingest'
pg_check ($ingestB -notmatch "is publishing to path 'live/pregate-a'") 'a, bound by the profile to the TEST-NET address, did not'
pg_check ($B.text -match "destination 'Backup' is live") "b reached 'is live' on the card's bind"
pg_check ($B.text -notmatch "destination 'Primary' is live") "a never reached 'is live', so it was the profile's bind that stopped it"
$upB = if ($B.text -match '(\d+) of (\d+) enabled destinations up') { "$($Matches[1]) of $($Matches[2])" } else { 'no such line' }
pg_check ($upB -eq '1 of 2') "phase B counted the other connection of two (the log said '$($upB)')"

# The wire read-back: obs_output_get_settings() of the live connection, which is the call rtmp-stream.c makes when
# it opens. Card asked, engine wrote, plugin reads - three views, one probe line.
$netB2 = Get-T86NetLine $B.text 'b'
pg_say "  probe b: $netB2"
$wireState = Get-T86Field $netB2 'wire'
$wireBind = Get-T86Field $netB2 'wire_bind'
$wireFamily = Get-T86Field $netB2 'wire_family'
$wireDyn = Get-T86Field $netB2 'wire_dyn'
$wireOptim = Get-T86Field $netB2 'wire_optim'
$wirePacing = Get-T86Field $netB2 'wire_pacing'
pg_check ($wireState -match 'live|connecting') "the verb found b's running connection (wire='$($wireState)')"
pg_check ($wireBind -eq '127.0.0.1') "the output the plugin reads carries the card's bind (wire_bind='$($wireBind)')"
pg_check ($wireFamily -eq 'IPv4') "and the card's family (wire_family='$($wireFamily)')"
pg_check ($wireDyn -eq 'on') "and the card's dynamic bitrate (wire_dyn='$($wireDyn)')"
if ($IsWindows) {
	pg_check ($wireOptim -eq 'on' -and $wirePacing -eq 'on') "and the two Windows-only loops the card asked for (optim='$($wireOptim)' pacing='$($wirePacing)')"
}
$netA2 = Get-T86NetLine $B.text 'a'
$awire = Get-T86Field $netA2 'wire'
pg_check ($awire -match 'no connection') "a, refused at the bind, has no connection to report (wire='$($awire)')"

# --- phase C: what the page writes ---------------------------------------------------------------------------
# No session: this phase is the dialog's own write path, and Apply is the only thing that lands a staged edit in
# the profile. The gate is the **file**, because the profile is the interface between runs, harnesses and users
# (AGENTS 9.5). The card starts with no switch, so the tick the probe presses is a real transition (AGENTS 9.19).
pg_say "`n== phase C: the card's tick, two fields, and Apply =="
Arm-T86Profile -OutputBind 'default' -CardBind 'default'

$stepsC = (($T86_OPEN + @(
		'check:destNetOverride_a:1', 'delay:600',
		'combo:destNetFamily_a:IPv6', 'delay:600',
		'check:destNetDyn_a:1', 'delay:600',
		'net:a',
		'apply', 'delay:2500',
		'close'
	)) -join ',')
$C = Run-T86Phase -Tag 'C-apply-writes' -Steps $stepsC -Actions 'settings@8,quit@36'
pg_check $C.exited 'phase C closed by itself'
pg_check_shutdown -logText $C.text -crashes $C.crashes -exitCode $C.exitCode -selfExited $C.exited

$netC3 = Get-T86NetLine $C.text 'a'
pg_say "  probe a: $netC3"
$cSource = Get-T86Field $netC3 'source'
$cStagedBind = Get-T86Field $netC3 'staged_bind'
$cStagedFamily = Get-T86Field $netC3 'staged_family'
$cStagedDyn = Get-T86Field $netC3 'staged_dyn'
pg_check ($cSource -eq 'card') "the tick the probe pressed took the card over (source='$($cSource)')"
pg_check ($cStagedFamily -eq 'IPv6') "the family the probe picked is the staged answer (staged_family='$($cStagedFamily)')"
pg_check ($cStagedDyn -eq 'on') "the dynamic-bitrate tick the probe pressed is the staged answer (staged_dyn='$($cStagedDyn)')"
pg_check ($cStagedBind -eq 'default') "a field the probe never touched kept what the tick seeded (staged_bind='$($cStagedBind)')"
$missC = @($C.text -split "`n" | Select-String -SimpleMatch -Pattern 'pregate-ui MISS')
pg_check ($missC.Count -eq 0) "no probe step missed a widget in phase C ($($missC.Count) MISS lines)"

# The file, after the quit: [Stream-a] must carry the switch and the two moved values, and [Output] must be exactly
# where the fixture left it - a card that overrides never rewrites the base another card reads (AGENTS 9.1).
$after = [System.IO.File]::ReadAllText((Join-Path $dir 'basic.ini'))
$secA = Get-T86Section $after 'Stream-a'
pg_say "  file  [Stream-a]: $(($secA -split "`n" | Where-Object { $_ }) -join ' | ')"
pg_check ($secA -match '(?m)^NetworkOverride=true$') 'Apply wrote the switch into [Stream-a] on disk'
pg_check ($secA -match '(?m)^IPFamily=IPv6$') 'Apply wrote the family the probe picked into [Stream-a]'
pg_check ($secA -match '(?m)^DynamicBitrate=true$') 'Apply wrote the dynamic-bitrate tick into [Stream-a]'
pg_check ((Get-T86Section $after 'Output') -match '(?m)^BindIP=default$') 'the profile base is where the fixture left it: an override never rewrites [Output]'
$leakC = @($C.text -split "`n" | Select-String -SimpleMatch -Pattern 'were remaining')
pg_check ($leakC.Count -eq 0) "phase C freed every object it made ($($leakC.Count) 'were remaining' lines)"

pg_ingest_stop $session
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_verdict 't86-network-per-destination'
exit $global:PGCODE






