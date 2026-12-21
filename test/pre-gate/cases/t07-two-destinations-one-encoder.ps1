# t07 - two destinations, two different stream keys, one ingest: both paths must really be published, at
# the profile rate. Each card gets its own definition seeded from [AdvOut]/Encoder + streamEncoder.json
# (AGENTS 9.13), so the two paths match because the seed copies one source of truth - not because a single
# shared encode feeds them, which is the shape decision A retired on 2026-12-13.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays
pg_bitrate_case -Case 't07-two-destinations-one-encoder' -Destinations 2 -SharedKbps 1500 -SampleSeconds 15
pg_verdict 't07-two-destinations-one-encoder'
exit $global:PGCODE
