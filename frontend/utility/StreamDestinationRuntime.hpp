#pragma once

#include <utility/MultitrackVideoOutput.hpp>

#include <obs.hpp>

#include <memory>
#include <optional>
#include <string>

/* Runtime state of one streaming destination.
 *
 * StreamingDestinations (slice 1) owns what is *stored*: the files and ini keys of a profile. This type
 * owns what is *running* for one of those entries: its service object, its output, the encoder group it
 * is fed by and the state machine the UI renders.
 *
 * Slice 2a keeps it as a mirror of the existing single-stream path, so nothing about today's behaviour
 * can change; slice 2b moves the real start/stop calls over to it and adds the per-destination delay and
 * reconnect state (Q14/Q15). A profile that has no destinations yet (the flag is off) is represented by
 * one unnamed runtime, which is what keeps the "n of N up" counters meaningful during the transition.
 */
class StreamDestinationRuntime {
public:
	/* Mirrors the points in the existing single-stream path where the UI learns that something changed;
	 * the names match the OBSBasic signal handlers so the two can be read side by side. */
	enum class State {
		Stopped,
		/* encoder/session setup, before the output is started */
		Preparing,
		/* output start called, not connected yet */
		Connecting,
		DelayStarting,
		Live,
		Stopping,
		DelayStopping,
		/* the output itself is retrying; today the retry lives inside the output */
		Reconnecting,
	};

	std::string id;      /* the immutable profile id; empty for the legacy single stream */
	std::string name;    /* display name, only for the UI and the logs */
	bool enabled = true; /* a disabled destination is never started */

	State state = State::Stopped;
	int reconnectAttempt = 0;

	/* Set when the skull button was pressed for this destination and cleared when its stop signal arrives.
	 * Per destination on purpose: the fork's kill path rewrites the stop code to success so that no failure
	 * dialog appears, and a kill of one destination must not silence the failure report of another. */
	bool killRequested = false;

	/* Filled in when the destination is actually started (slice 2b). */
	OBSService service;
	OBSOutput output;

	/* E5: a per-destination audio encoder, created when the card's audio bitrate override is set.
	 * Empty while the destination uses the profile's shared stream audio encoders. */
	OBSEncoder ownAudioEnc;

	/* The VOD copy of one mix, when this card names a VOD index the profile's shared archive encoder
	 * does not carry (the card's Twitch row states a track of its own). Attached after the connection's
	 * own mixes, so it lands on the next free wire slot and never on a slot another mix holds. */
	OBSEncoder ownVodEnc;

	/* E6: this destination's own multitrack-video session - its output, its negotiated encoder set and
	 * its key exchange are all per instance, so N destinations with a ladder of their own run N sessions
	 * at once (the class was already instance-scoped; what was singular was the ownership). Empty while
	 * the destination is not a multitrack-video destination or its session was refused. The flag is set
	 * when the preparation succeeds and cleared by the session's stop signal, so it describes the
	 * connection that is live right now. */
	std::unique_ptr<MultitrackVideoOutput> multitrackSession;
	bool multitrackActive = false;
	/* Has the prepare phase answered for this destination in this session? It runs once, at the session's
	 * start, for every destination that carries a ladder. A destination added to a session that is already
	 * up has never been through it: its card carries a ladder, its provider was never asked, and the plain
	 * branch of the connection builder published it as a normal RTMP stream (measured 2026-11-23 on a
	 * second Twitch card, whose restart logged "1 video encoder(s), 1 audio mix(es)" and nothing about a
	 * ladder). The flag separates "asked, and answered" - the plain connection is then the session's
	 * decision, and re-asking behind every reconnect would put a provider request in it - from "never
	 * asked", which is what the restart of such a connection has to fix. Set when the destination is handed
	 * to PrepareMultitrackSession(), cleared when the session ends. */
	bool multitrackPrepared = false;

	/* The ladder document this session answered with, kept for the life of the session. A destination that
	 * is stopped and restarted **inside a live session** rebuilds its connection from this, which is what
	 * keeps the restart a multitrack connection: the provider is asked once per session (the flag above),
	 * the provider answers differently every time (§9.16), and the renditions the other destinations encode are
	 * the ones this document names - so the restart uploads on them and joins their keyframe grid instead
	 * of publishing plainly. Cleared when the session ends, and by the destinations page's Apply for a
	 * connection that is not live, so a card the user edited re-asks its provider. */
	std::string multitrackDocumentJson;

	/* The live picture this **session** runs for this destination.
	 *
	 * Three states on purpose. `nullopt` = follow what the card's definitions author (EncoderDef::
	 * liveShapeOverride - the stored second rescale row). `true`/`false` = the choice the person at the
	 * main-controls pair made for the running session, which outranks the stored authorship for this
	 * connection and is forgotten when the session ends. That split is AGENTS 9.1: the definition file is
	 * the author of both pictures, the runtime is the owner of which one is armed - so a click at the
	 * controls never writes a profile, and a profile that was never touched still reads back untouched.
	 *
	 * The create path reads it too (AdvancedOutput::ResolveDestinationEncoder answers
	 * EncoderShapeRequest::fromLiveDef when it comes back true), so a destination stopped and restarted
	 * inside a live session keeps the picture the user picked instead of silently dropping back to the
	 * stored row. */
	std::optional<bool> liveShapeArmed;

	/* Why this connection is not up, in the words the card shows (S0). Set when the connection is refused
	 * - a prepare that answered with an error, a start that returned false, a stop that reported a failure
	 * code - and cleared when a start succeeds, so a reason never sits beside a live connection. The log
	 * has always named a refusal; the user reads the card, and "State: 8" answered nothing about the
	 * adapter's concurrent-session cap that killed the third destination on 2026-11-23. */
	std::string failureReason;

	/* The encoder group this destination is fed by, for the Q25 sharing rules and the Q37/Q40 consumer
	 * counting: "adv_stream_<id>", the group that encodes this destination's definition. The "shared"
	 * answer that named the profile's stream encoder is retired with the fallback (AGENTS 9.13) - no
	 * connection is fed by it, so nothing writes that string any more. Empty while the destination is
	 * not running, and for a multitrack-video session whose encoders the ingest negotiated itself. */
	std::string encoderGroupId;

	/* The encoder plugin id and the bitrate the encoder was started with - what the card's advisory line
	 * and the per-destination log line at start name. Empty / 0 while the destination is not running.
	 * Set once at start, cleared on stop: a restart re-reads the def, so the values are always those of
	 * the connection that is live right now. */
	std::string encoderName;
	long long appliedKbps = 0;

	/* A restart asked for while the connection is up. The connection's stop has been requested and the
	 * start belongs to that stop's signal, which is also the point where this destination's share of its
	 * encoder group has been released - serving it anywhere earlier would re-join a group whose old
	 * consumer is still counted. Cleared when it is served, when the destination is stopped on its own,
	 * and when the whole session is stopped: the user's Stop is the last word, not the restart. */
	bool restartPending = false;

	bool isLive() const { return state == State::Live || state == State::DelayStarting; }
	bool isRunning() const { return state != State::Stopped; }

	const char *stateName() const;
};
