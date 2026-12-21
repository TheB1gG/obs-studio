#pragma once

#include <obs.hpp>
#include "EncoderPool.hpp" /* LadderOverrideRule: what a destination's pool says about the provider's ladder */
#include "MultitrackEncoderPool.hpp"

#include <util/config-file.h>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class QString;
class QWidget;
class QTimer;
struct MultitrackVideoRequestShape;

void StreamStartHandler(void *arg, calldata_t *);
void StreamStopHandler(void *arg, calldata_t *data);

void RecordingStartHandler(void *arg, calldata_t *data);
void RecordingStopHandler(void *arg, calldata_t *);

bool MultitrackVideoDeveloperModeEnabled();

/* The destination, as far as a multitrack-video session is concerned: the profile id (the pool's consumer
 * name, unique per destination) and the display name reduced to what an encoder object name can carry. Two
 * destinations of the same name are two consumers, so the id is what the sharing bookkeeping keys on. */
struct MultitrackDestinationIdentity {
	std::string id;
	std::string tag;
};

/* The destination half of a multitrack encoder object name (S0): the destination's display name reduced to
 * characters that are safe in a log line, a tooltip and a widget label, capped for the stats dock, falling
 * back to the destination id when nothing of the name survives (a non-ASCII name). Built here so the name the
 * session writes and the name a gate greps for are derived the same way. */
std::string MultitrackEncoderTag(const std::string &name, const std::string &fallback);

struct MultitrackVideoOutput {
public:
	~MultitrackVideoOutput();

	/* 'answer_from_document' is the ladder this session already has, and the whole answer for this start:
	 * a destination stopped and restarted **inside a live session** rebuilds its connection from it, so the
	 * restart asks the provider nothing (the provider is not deterministic across fetches - AGENTS 9.16, and a
	 * second answer reshapes the renditions the other connections are encoding on) and joins the encodes that
	 * already run. When it is set it outranks the address the service carries: the document IS the ladder.
	 * Measured 2026-11-24: without it such a restart published plainly - 2 tracks on the wire, the ladder on
	 * the card unasked (plan LATE-DESTINATION-JOIN, J1). */
	void PrepareStreaming(QWidget *parent, const char *service_name, obs_service_t *service,
			      const std::optional<std::string> &rtmp_url, const QString &stream_key,
			      const char *audio_encoder_id, std::optional<uint32_t> maximum_aggregate_bitrate,
			      std::optional<uint32_t> maximum_video_tracks, bool request_max_tracks,
			      std::optional<std::string> custom_config, obs_data_t *dump_stream_to_file_config,
			      size_t main_audio_mixer, std::optional<size_t> vod_track_mixer,
			      std::optional<bool> use_rtmps, std::optional<QString> extra_canvas,
			      const MultitrackVideoRequestShape &shape,
			      const MultitrackDestinationIdentity &destination,
			      const std::optional<std::string> &answer_from_document = std::nullopt,
			      int keyframe_interval_sec = 0, std::vector<LadderOverrideRule> ladder_overrides = {});

	signal_handler_t *StreamingSignalHandler();
	void StartedStreaming();
	void StopStreaming();
	bool HandleIncompatibleSettings(QWidget *parent, config_t *config, obs_service_t *service,
					bool &enableDynBitrate);

	// Applies safe changes from a custom Go-Live config JSON to the currently active stream without restarting it.
	// Fields that cannot be applied while running (codec, resolution, framerate, ...) are kept in the stored
	// config and take effect on the next start. The new config becomes the reference for future live applies.
	// Returns false when nothing was applied; *failure_reason then describes why (and the stream is untouched).
	bool ApplyConfigOverride(const std::string &custom_config_json, std::string *failure_reason);

	/* S0: what this session's ladder costs the encoder engine, captured from the ladder the session was
	 * built from - one video encoder object (one hardware encode session) per video rendition, per
	 * connection. The fan-out sums these over the session's destinations, which is the number the
	 * adapter's concurrent-session cap applies to. Valid once the session is prepared; zero-valued
	 * before that and after a stop. */
	struct EncoderBudget {
		size_t video = 0;
		size_t audio = 0;
		/* S1: the pool sets this session encodes on, with how many encoder objects each holds and how
		 * many connections share it. The fan-out adds the sets up by key, so a rendition set that three
		 * destinations joined is counted once - and that sum is what a hardware encoder's
		 * concurrent-session cap is spent against. */
		struct Set {
			std::string key;
			size_t objects = 0;
			size_t consumers = 1;
		};
		std::vector<Set> sets;
	};
	EncoderBudget GetEncoderBudget() const { return budget; }

	// Returns the original go-live API config JSON captured when this stream started (empty if none was fetched),
	// so the "None" dock source can re-apply it to a running stream without restarting.
	std::string GetGoLiveConfigJson();

	// The ladder document this session encodes right now, in the shape auto mode runs it: the reference the
	// live apply diffs against, and what a destination's restart inside a live session rebuilds from (J1).
	// Empty before a prepare and after the objects are taken.
	std::string ActiveLadderDocument();

	OBSOutputAutoRelease StreamingOutput()
	{
		const std::lock_guard current_lock{current_mutex};
		return current ? obs_output_get_ref(current->output_) : nullptr;
	}

	bool RestartOnError() { return restart_on_error; }
	void SetRestartOnError(bool enabled) { restart_on_error = enabled; }

	// Toggles the burned-in resolution/FPS debug overlay on all active canvases.
	// Safe to call at any time (no-op if no stream is active).
	void SetDebugOverlay(bool enabled, int corner, int size);

	/* S1: hand every pool lease this object holds back **now**, on the calling thread.
	 *
	 * The stop-signal path posts ReleaseOnMainThread to the main thread's queue, and a quit with a live
	 * session tears the app down before that queue is drained: measured 2026-11-23 with three live
	 * destinations (15 video + 1 shared audio), where no release ran at all, the pool kept every encoder
	 * object referenced, and libobs logged `16 encoder(s) were remaining` at obs_free_data() - which runs
	 * after obs_shutdown() unloaded the encoder plugins, the shape AGENTS §3b names and §9.16 binds.
	 *
	 * The destructor is the teardown that always runs, so it calls this. It is idempotent: after a normal
	 * stop the posted release has already cleared the lease list, and a second release of a lease the pool
	 * no longer lists is a no-op. */
	void ReleaseLeasesNow();

	/* Free the BPM (Broadcast Performance Metrics) data this session's output allocated, on the calling
	 * thread, and remove the packet callback that produced it.
	 *
	 * bpm.h states the contract: bpm_inject() allocates the per-track metrics on first use, and
	 * "deallocation must be done explicitly with bpm_destroy(), after the callback is removed". This file
	 * registers the callback on the session output in PrepareStreaming() and unregistered it only from the
	 * output's stop signal (StreamStopHandler) - so the one shape that never reaches it is the one t64 runs:
	 * quit with the session still live, where no stop signal fires and every track survives the process. The
	 * measured price is MAX_OUTPUT_VIDEO_ENCODERS blocks per output that ever injected a keyframe, plus the
	 * bpm_metrics array itself - 30 + 1 = the 31 live blocks t64 reported, three ladder destinations, with
	 * nothing else left in the count.
	 *
	 * Same rule as ReleaseLeasesNow(): the destructor is the teardown that always runs, the stop signal is
	 * only the prompt one. Idempotent - a normal stop has already removed the callback and destroyed the
	 * tracks (and taken `current` with it), removing a callback that is not registered and destroying an
	 * output the list does not name are both no-ops. A start that never delivered a packet allocated nothing
	 * to free, because the tracks are created inside the first keyframe's bpm_inject().
	 *
	 * Safe against an inject still in flight on the encode path: the packet-callback dispatch in
	 * obs-output.c (send_interleaved) holds the output's pkt_callbacks_mutex across the callback call, so the
	 * removal below does not return until no bpm_inject() is inside the data this frees - which is exactly
	 * why the order is removal first, destroy second, and is what mp4-output.c relies on too. */
	void ReleaseBpmNow();

private:
	struct OBSOutputObjects {
		OBSOutputAutoRelease output_;
		std::shared_ptr<obs_encoder_group_t> video_encoder_group_;
		std::vector<OBSEncoderAutoRelease> audio_encoders_;
		OBSServiceAutoRelease multitrack_video_service_;
		OBSSignal start_signal, stop_signal;
		std::vector<OBSCanvasAutoRelease> canvases;
		std::string config_json_;         // active go-live/custom config JSON (reference for live apply diffs)
		std::string go_live_config_json_; // original go-live API config, so "None" can revert a running stream

		/* S1: the pool entries this session's encoder objects live in, and the (key, consumer) pairs to
		 * hand back. Declared last on purpose: members are destroyed in reverse order, so the output -
		 * which holds its own references to these encoders - is released before the pool's references
		 * drop, and the release call in ReleaseOnMainThread runs before the objects are destroyed at
		 * all. That is the ordering AGENTS §3b demands of a create result: exactly one owner, handed
		 * over, destroyed after the consumer that encoded on it. */
		std::vector<std::pair<std::string, std::string>> pool_leases; // (key, consumer)
		std::vector<std::shared_ptr<MultitrackRenditionSet>> pool_sets;
		std::vector<std::string> videoKeys; // the pool key of each video track, in wire order (S3)
		std::string poolConsumer;           // the name this session is registered on the pool with
	};

	std::optional<OBSOutputObjects> take_current();
	std::optional<OBSOutputObjects> take_current_stream_dump();

	static void ReleaseOnMainThread(std::optional<OBSOutputObjects> objects);

	std::mutex current_mutex;
	std::optional<OBSOutputObjects> current;

	std::mutex current_stream_dump_mutex;
	std::optional<OBSOutputObjects> current_stream_dump;

	bool restart_on_error = false;
	uint8_t reconnect_attempts = 0;

	/* The streaming tab's central keyframe interval this session was prepared with (0 = each encoder keeps
	 * its own). Kept on the session because the live apply diffs a ladder's rendition keys, and a key computed
	 * with a different interval than the encodes were created with is a key that matches nothing: the
	 * apply would then refuse a change that moves nothing, or allow one that moves everything. */
	int keyframe_interval_sec = 0;

	/* The card's ladder overrides, as the pool wrote them for this destination (EncoderPool::ladderOverrides).
	 *
	 * WHY A SNAPSHOT ON THE SESSION. The prepare that builds the encoders runs on a pooled thread, so the pool
	 * itself is not readable there (a profile switch belongs to the main thread) - the rules are captured on the
	 * main thread and carried in, next to the central keyframe interval, for the same reason. They are kept for
	 * the life of the session because the live apply diffs rendition keys built with them: a key computed without the
	 * override of the encode that is really running is a key that matches nothing.
	 *
	 * The semantics of a rule (EncoderDef's modes): the provider's row is encoded with **the user's** codec and
	 * settings. `dedicated` puts the override in the rendition's sharing identity per destination, so each card of the
	 * override encodes a session of its own; `shared` puts it in the identity once, so the cards of one override
	 * share the encode that the first of them created - and a card that joins says out loud whose settings the
	 * wire carries (AGENTS 9.14). */
	std::vector<LadderOverrideRule> ladder_overrides;
	std::string ladder_override_destination; // the profile id of the destination these rules were read for

	/* The encode cost of the ladder this session was built from; see EncoderBudget. */
	EncoderBudget budget;

	// Live-resize staggering: resolution changes are applied one encoder at a time so that
	// concurrent NVENC sessions never reset on the shared encoder engine in the same tick
	// (simultaneous resets can trip a driver TDR / desync in-flight bitstream state).
	struct PendingResize {
		OBSEncoderAutoRelease encoder; // owns one ref (obs_output_get_video_encoder2 returns a borrowed ref)
		uint32_t width = 0;
		uint32_t height = 0;
	};
	std::vector<PendingResize> pending_resizes;
	QTimer *resize_stagger_timer = nullptr;

	void StartResizeStagger();
	void ApplyNextStaggeredResize();

	friend void StreamStartHandler(void *arg, calldata_t *data);
	friend void StreamStopHandler(void *arg, calldata_t *data);
	friend void RecordingStartHandler(void *arg, calldata_t *data);
	friend void RecordingStopHandler(void *arg, calldata_t *);
};

/* What one connection uploads from a provider document, counted at the rate its encodes can peak at.
 *
 * A ladder is the plan a multitrack-video connection encodes: one video encoder per rendition, the live
 * audio tracks, and the ladder's own VOD copy when the provider sends one. The card's cost line, its
 * ladder row's total, and the page's combined upload are all this one number, so it is computed here, off
 * the rendition the session really builds - the provider's row with the card's override merged by
 * `apply_ladder_override`, the same two steps `ladder_rendition_keys` walks to key the pool - and each rendition's
 * rate is the peak its control honours (`EncoderUploadBitrateKbps`), not its average: a bandwidth budget
 * built from VBR targets under-counts what the connection can put on the wire (AGENTS 9.14).
 *
 * Returns false when the document holds no video rendition, is empty, or cannot be parsed. The caller then
 * keeps the plain connection's cost: the card's ladder row already names a parse failure it met, so the
 * number is the only thing a broken document can leave behind. */
struct LadderUploadCost {
	long long videoKbps = 0;
	long long audioKbps = 0;
	size_t renditions = 0;
	std::vector<long long> renditionKbps; /* per rendition, in wire (track) order */
};
bool MultitrackVideoLadderUploadCost(const std::string &document, const std::vector<LadderOverrideRule> &overrides,
				     LadderUploadCost &out);

/* The rule one ladder row of a provider document takes - the create path's own matcher
 * (`ladder_override_for`, in the .cpp), reached from outside this file so the Normal / Res override pair
 * restates a running session's document with the same row-to-definition match a start uses (AGENTS 9.14:
 * one mechanism per computation). Null when no rule owns the row: that row keeps the provider's picture. */
const LadderOverrideRule *MultitrackVideoMatchLadderRow(const std::vector<LadderOverrideRule> &rules,
							const nlohmann::json &row);

/* The encoder-pool sharing key of one staged video definition, in exactly the form the stream-start fan-out
 * keys encoders by (ladder_rendition_keys -> rendition_identity) - so a surface that shows what a card encodes can
 * group encodes the way a running session will share them, and cannot drift from the rule that decides it
 * (AGENTS 9.16, 9.14: one mechanism per computation).
 *
 * The provider's ladder row is the thing the pool keys, and a definition mirrors that row verbatim
 * (StageLadderRenditions stores the entry's codec, size, rate, scaler and colour into the def), so building
 * the rendition from the definition's fields reproduces the session's key byte-for-byte: two cards that asked the
 * provider for the same rendition get two definitions whose key is equal, and they share one encoder at
 * start. The live picture claim is folded over the row exactly as apply_ladder_override folds rule->liveShape
 * (size, rate and filter), and the override tag follows ladder_override_tag - a mirror carries none, a shared
 * override carries the definition id, a dedicated one carries the definition and the card, which is what makes
 * a dedicated encode one per card in the grouping too. `canvas` is the canvas the rendition draws from (the
 * Settings page passes the main canvas, which is what the session looks up for canvas_index 0), and
 * `central_keyint` is the streaming tab's one keyframe interval.
 *
 * The key is an opaque string; only equality is meaningful, and it is meaningful against itself and against
 * what the session acquires on. */
std::string MultitrackVideoShareKeyForDef(const EncoderDef &def, obs_canvas_t *canvas, int central_keyint,
					  const std::string &cardId);
