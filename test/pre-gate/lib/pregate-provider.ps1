<#
pregate-provider.ps1 - the provider a gate case asks for its encoder ladder.

A localhost HTTP server the case owns: the case picked the port by binding it (AGENTS 9.10 - a port the suite
wants may belong to a listener it must not kill), the case started this process, and the case stops that handle.
It answers:

  GET  /health   200 "ok"                - so a case can prove the listener is served before it launches OBS
  POST /ladder   200 + the ladder text   - the body of the request is appended to -Out as one JSON object per
                                           line, which is how the case proves what the client asked: the key is
                                           -Mode error / reject / silent answers the provider's refusal
                                           shapes instead: a status of 'error', a status the client
                                           does not know (StatusResult::Unknown), and an empty document.
                                           in the request body (GoLiveApi::PostData::authentication), and the
                                           ceilings, the canvases and the VOD-track flag are the claim the
                                           stream would send.

The response is the file named by -Ladder, served verbatim: the provider's document is the fixture's business,
not this script's. It exits on its own after -TimeoutSec, so a case that died leaves no listener behind.

  pwsh -NoProfile -File test/pre-gate/lib/pregate-provider.ps1 -Port 41913 -Ladder f.json -Out seen.txt
#>
param(
	[Parameter(Mandatory = $true)][int]$Port,
	[Parameter(Mandatory = $true)][string]$Ladder,
	[Parameter(Mandatory = $true)][string]$Out,
	[ValidateSet('ladder', 'error', 'reject', 'silent')][string]$Mode = 'ladder',
	# The flaky provider (t99): the first N ladder requests are answered with a 503 and nothing else, the
	# rest with the document. The ladder fetch retries itself (DownloadGoLiveConfigWithRetry,
	# MultitrackVideoOutput.cpp), so a start survives a provider that recovers - and refuses the destination
	# when it never does. A large -FailFirst is the provider that stays down.
	[int]$FailFirst = 0,
	# The slow provider (t100): sleep this many seconds inside the ladder request before answering - long
	# enough that the client's 5-second timeout fires and the session sits in Preparing while the case
	# exercises a Stop mid-fetch. The listener is single-threaded, so every retry queues behind the sleep
	# and the whole fan-out stays in the prepare phase, which is the state under test. -HoldAfter keeps the
	# first N requests fast (the session comes up live) and holds only the ones after it (the restart of a
	# connection inside the live session re-asks and is held); its default holds none.
	[int]$HoldSec = 0,
	[int]$HoldAfter = 2147483647,
	[int]$TimeoutSec = 180
)
$ErrorActionPreference = 'Stop'

$body = [System.IO.File]::ReadAllText($Ladder)
$listener = [System.Net.HttpListener]::new()
# The root prefix, and localhost as well as the loopback address: HttpListener matches a prefix by path
# *segment*, so a prefix of /ladder/ would not answer a client that posts to /ladder, and a client that
# resolves the name must reach the same listener. The dispatch below is what separates the two endpoints.
$listener.Prefixes.Add("http://127.0.0.1:$Port/")
$listener.Prefixes.Add("http://localhost:$Port/")
try {
	$listener.Start()
} catch {
	Write-Output "PROVIDER_BIND_FAILED $Port : $($_.Exception.Message)"
	exit 3
}
Write-Output "PROVIDER_UP $Port"
$deadline = (Get-Date).AddSeconds($TimeoutSec)
$seen = 0

while ((Get-Date) -lt $deadline -and $listener.IsListening) {
	$get = $listener.GetContextAsync()
	while (-not $get.AsyncWaitHandle.WaitOne(2000)) {
		if ((Get-Date) -ge $deadline) { break }
	}
	if (-not $get.IsCompleted) { continue }
	$ctx = $get.Result
	$req = $ctx.Request
	$res = $ctx.Response

	if ($req.Url.AbsolutePath -like '/health*') {
		# text/plain, deliberately: a response with no text content type reaches Invoke-WebRequest as a
		# byte array, and a readiness check that compares it to 'ok' fails on a listener that answered.
		$bytes = [System.Text.Encoding]::UTF8.GetBytes('ok')
		$res.ContentType = 'text/plain'
		$res.StatusCode = 200
		$res.OutputStream.Write($bytes, 0, $bytes.Length)
		$res.Close()
		continue
	}

	if ($req.Url.AbsolutePath -notlike '/ladder*') {
		# Nothing else is served. A client that asks a path the fixture does not have gets a 404, so the
		# case reports what arrived instead of the listener inventing an answer.
		Write-Output "PROVIDER_404 $($req.Url.AbsolutePath)"
		$res.StatusCode = 404
		$res.Close()
		continue
	}

	$reader = [System.IO.StreamReader]::new($req.InputStream, [System.Text.Encoding]::UTF8)
	$received = $reader.ReadToEnd()
	$reader.Close()
	$seen++
	[System.IO.File]::AppendAllText($Out, $received.Trim() + "`n")
	Write-Output "PROVIDER_POST $seen ($($received.Length) bytes)"

	if ($seen -le $FailFirst) {
		# The flaky half of the gate: a transport failure, not a refusal - the client's
		# ConfigRequestFailed path, the one the retries exist for.
		Write-Output "PROVIDER_FAIL $seen (503)"
		$res.StatusCode = 503
		$res.Close()
		continue
	}
	if ($HoldSec -gt 0 -and $seen -gt $HoldAfter) {
		Write-Output "PROVIDER_HOLD $seen (${HoldSec}s)"
		Start-Sleep -Seconds $HoldSec
	}

	$res.ContentType = 'application/json'
	if ($Mode -eq 'error') {
		# StatusResult::Error, with the provider's words and no renditions: the card shows the words
		# and calls nothing a ladder.
		$bytes = [System.Text.Encoding]::UTF8.GetBytes(
			'{"status":{"result":"error","html_en_us":"the provider refused: that shape is not available to this account"}}')
		$res.StatusCode = 200
	} elseif ($Mode -eq 'reject') {
		# The provider's rejection shape: status{result,html_en_us}, and no ladder (AGENTS 3e).
		$bytes = [System.Text.Encoding]::UTF8.GetBytes(
			'{"status":{"result":"Unavailable","html_en_us":"the provider declined this request"}}')
		$res.StatusCode = 200
	} elseif ($Mode -eq 'silent') {
		# An empty 200: a body that parses to nothing, which the client must refuse, not crash on.
		$bytes = [System.Text.Encoding]::UTF8.GetBytes('{}')
		$res.StatusCode = 200
	} else {
		$bytes = [System.Text.Encoding]::UTF8.GetBytes($body)
		$res.StatusCode = 200
	}
	$res.OutputStream.Write($bytes, 0, $bytes.Length)
	$res.Close()
}

$listener.Stop()
Write-Output "PROVIDER_DOWN seen=$seen"
