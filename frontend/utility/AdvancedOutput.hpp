#pragma once

#include "BasicOutputHandler.hpp"
#include "EncoderPool.hpp"

#include <utility/StreamingDestinations.hpp>

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct AdvancedOutput : BasicOutputHandler {
	OBSEncoder streamAudioEnc;
	OBSEncoder streamArchiveEnc;
	OBSEncoder streamTrack[MAX_AUDIO_MIXES];
	OBSEncoder recordTrack[MAX_AUDIO_MIXES];
	OBSEncoder videoStreaming;
	OBSEncoder videoRecording;

	bool ffmpegOutput;
	bool ffmpegRecording;
	bool useStreamEncoder;
	bool useStreamAudioEncoder;
	bool usesBitrate = false;

	AdvancedOutput(OBSBasic *main_);
	/* Clears the alive token: see `alive` below. The continuation of a ladder asked for by the restart of
	 * one destination reads it, and this handler can be gone long before that answer lands. */
	~AdvancedOutput() override;

	inline void UpdateStreamSettings();
	inline void UpdateRecordingSettings();
	inline void UpdateAudioSettings();
	virtual void Update() override;

	/* The VOD copy of one mix is answered per destination by StreamingDestinations::vodTrackMixerIdx()
	 * and attached by AttachStreamEncoders, at the wire slot after the tracks a connection carries. The
	 * profile-wide pair this page used to own (VodTrackMixerIdx/SetupVodTrack) is retired: a card's
	 * number read from the profile, and a copy attached at the constant index 1, which is the second
	 * mix's slot on a connection that carries two. */

	/* The audio encoder one destination owns, created on first need and kept by that destination's
	 * runtime: the card named a number the profile's shared per-mix encoders cannot serve, so the
	 * connection gets an encoder of its own and the choice changes nothing any other destination
	 * uploads (the shape E5 set for the audio-bitrate override). This is why AttachStreamEncoders - and
	 * not the handler's own SetupStreaming - is where a connection's audio is wired: one rule per
	 * connection, the card's answer read per connection (AGENTS 9.1).
	 *
	 * mixer_idx is 1..6 and vod selects which runtime member carries the object - a destination's
	 * single-mix encoder and its VOD copy live apart, and both die with the runtime entry. Created into
	 * an auto-release wrapper and handed over, never assigned from the create call (AGENTS 3b).
	 *
	 * There is no bitrate parameter: the encoder takes the profile's own number for the mix it uploads.
	 * The per-destination audio bitrate override that used to feed one is retired (2026-12-15), and a
	 * parameter every caller passes 0 to is the decoration §3a asks to take out of the signature. */
	obs_encoder_t *EnsureDestinationAudioEncoder(const std::string &destId, int mixer_idx, bool vod);

	inline void SetupStreaming();
	inline void SetupRecording();
	inline void SetupFFmpeg();
	void SetupOutputs() override;
	int GetAudioBitrate(size_t i, const char *id) const;

	virtual std::shared_future<void> SetupStreaming(obs_service_t *service,
							SetupStreamingContinuation_t continuation) override;
	virtual bool StartStreaming(obs_service_t *service) override;
	virtual bool StartRecording() override;
	virtual bool StartReplayBuffer() override;
	virtual void StopStreaming(bool force) override;
	virtual void StopRecording(bool force) override;
	virtual void StopReplayBuffer(bool force) override;
	virtual bool StreamingActive() const override;
	/* True while the session's first destination was refused (broken encoder references) and its output
	 * therefore never started: the stop path must not touch an output that has no state of its own. */
	bool PrimaryRefused() const override;
	/* E6: true while any destination's multitrack-video session is prepared and live. */
	bool AnyMultitrackSessionActive() const override;
	virtual bool RecordingActive() const override;
	RecordingRefusal RecordingRefusalInfo() const override;
	virtual bool ReplayBufferActive() const override;
	bool allowsMultiTrack();

	/* Slice 2b: the destinations after the first one. The first enabled destination keeps using the
	 * existing streamOutput, which leaves the recording, delay and multitrack-video code untouched while
	 * the loop is built; every other destination gets its own output object on top of the same encoders.
	 * Sharing an encoder costs upload, not encoding, so this is about the connection, not the media -
	 * unless a destination asked for a picture rate of its own, in which case it gets an encoder of its
	 * own too and the destinations without an override keep sharing the profile's one. */
	struct ExtraDestinationStream {
		std::string id;
		std::string name;
		OBSBasic *owner = nullptr;
		OBSService service;
		OBSOutput output; /* released when the entry goes away */
		/* The video encoder this connection uploads - the encoder of the definition its card names
		 * (Q25's rule: one encoder per definition, not one per connection). It used to stay empty while
		 * the entry was fed by the profile's shared stream encoder; that state is retired (AGENTS 9.13),
		 * so a running connection always holds one. It lives as long as the entry: releasing it is what
		 * stops the encoder being fed frames. */
		OBSEncoder videoEncoder;
		/* B11: the video slots past the first. A destination that names N defs in its reference file
		 * uploads N video tracks on the one connection, and each slot is its own encoder object - the
		 * pool's own rule (StreamingDestinations::encoderUse: "one def on two slots is two encoder
		 * objects and two encode passes"), so two slots of one def are two encode passes while two
		 * *cards* naming that def still share one object (E2). The group key and the consumer key
		 * carry the slot ("<id>#2"), so a slot is released on the key it joined.
		 * Empty for a destination that names one slot or none. */
		std::vector<OBSEncoder> extraVideoEncoders;
		/* The def whose shared encoder group this entry consumes - empty only for a resolution built
		 * without a def, which the creation half's belt still serves. Releasing it
		 * on stop is what lets the group die with its last consumer (E2). */
		std::string sharedDefId;
		OBSSignal stopSignal;
		OBSSignal startSignal;
		OBSSignal reconnectSignal;
		OBSSignal reconnectSuccessSignal;
		/* Set once the output has been started and cleared by its stop signal: an output that is still
		 * connecting has to be stopped just as much as one that is already uploading. Written by the
		 * output's own thread, read by the GUI thread - same arrangement as the handler flags in
		 * BasicOutputHandler. */
		bool stopPending = false;
	};

	std::vector<std::unique_ptr<ExtraDestinationStream>> extraStreams;
	/* The service of the first connection of the session, resolved through the destination engine and kept
	 * here while the session runs: the runtime entry of that destination holds a borrowed pointer to it, just
	 * like the extra destinations' own wrappers do. */
	OBSService primaryConnectionService;
	/* The video encoder of that first connection when its destination overrides the profile's bitrate. The
	 * shared encoder is deliberately left at the profile's number, because every destination without an
	 * override is fed by it; so the primary connection needs an encoder of its own instead of a retuned
	 * shared one. Recreated with the session, like the output it is attached to. */
	OBSEncoder primaryVideoEncoder;
	/* Set when the first destination's encoder resolution refuses: its output is then never started, the
	 * session lives on its extra destinations alone, and the stop path skips the handler's output. Reset by
	 * every SetupStreaming, so it describes the session that is being set up or running. */
	bool primaryRefused = false;

	/* B12: the pool def the recorder encodes with - empty while the recorder is fed by the legacy shape
	 * ([AdvOut] RecEncoder + recordEncoder.json). Set from recording_encoder.json at construction, and
	 * UpdateRecordingSettings re-resolves it, so a def edited in the settings dialog reaches a running
	 * recorder the way every other encoder setting does. */
	std::string recordingDefId;

	/* Why the recorder cannot be built, empty while it can: set by the constructor's refuseRecording()
	 * instead of throwing, because an exception leaving that constructor escapes into a Qt slot and
	 * terminates the process (measured 2026-12-05, where it also left the profile unbootable). While it is
	 * set no recording encoder exists, and StartRecording refuses - the facts behind that refusal are this
	 * struct, and the two channels that speak it (the log line, the Record button's dialog) render it
	 * each in its own vocabulary. */
	RecordingRefusal recordingRefusal;

	/* B13: the recorder's further video tracks. recording_encoder.json's `video` list is positional
	 * (EncoderRefs, AGENTS 9.13): entry 0 is `videoRecording` at slot 0, entry i is
	 * recordingVideoTracks[i-1] at slot i, and the helper's argv and the muxer's track order follow
	 * that same order (obs-ffmpeg-mux.c). One def is one bitstream, so one entry is one encoder
	 * object - there is no way to state "slot 1 shared, slot 2 named" on the wire, and a hole in the
	 * list is refused by the helper rather than compacted into a renumbered track.
	 *
	 * The shapes are snapshots taken at construction, not reads of the pool: the pool belongs to the
	 * profile the main thread is standing on, and these describe encoders that already exist (the
	 * same reason EncoderPool.hpp gives for its override snapshots). Empty when the recorder follows
	 * the legacy shape, which keeps the single-track path byte-for-byte what it was. */
	std::vector<OBSEncoder> recordingVideoTracks;
	std::vector<EncoderShapeRequest> recordingVideoShapes;
	/* The frame-sync view the tracks above share: one anchor for their keyframes, which is what lets
	 * one file carry them (obs_output.c's check_encoder_group_keyframe_alignment reads the view off
	 * the packet). Created with the handler, named on the output before it starts, and gone when the
	 * handler is - a recording is not re-keyed while it runs. */
	std::shared_ptr<obs_encoder_group_t> recordingVideoGroup;

	/* Attach the tracks above to fileOutput and name their view. Refuses, in the log and with the
	 * reason, when the container cannot carry more than one video stream or when the replay buffer
	 * shares the primary encoder - see SetupRecording for both. */
	void AttachRecordingVideoTracks(const struct obs_video_info &ovi);
	/* One recording track's size, scaler and frame-rate divisor: the definition's when it names them, the
	 * session's otherwise - through the two functions the streaming paths use, so a def cannot become two
	 * encoders depending on which consumer built it (AGENTS 9.14). Nothing folds in from [AdvOut]: the
	 * retired rescale family is documented at EncoderShapeSource in EncoderPool.hpp. */
	void ApplyRecordingVideoShape(obs_encoder_t *encoder, size_t slot, const struct obs_video_info &ovi);
	// the retired fallbacks argument: nothing folds in a profile value any more

	/* B25: recordings beyond the profile's own.
	 *
	 * WHAT ONE RECORDING IS. Its own output object, its own file, its own video slot list and its own
	 * audio tracks, and - the part that has already cost this fork a stream the user could not stop
	 * (AGENTS 9.15) - its own signal homes on that one output. The profile's recorder keeps every home
	 * it has always had (the status bar, the elapsed timer, the mix-down VU, the chapters, the frontend
	 * API's "the recording output"), so a single-recording session is byte-for-byte what it was; a
	 * further recording is stated in the profile and reads as its own line in the log.
	 *
	 * WHERE IT COMES FROM. A `[Recording-<id>]` section of the profile, id 2..MAX_EXTRA_RECORDINGS:
	 * Name, Enabled (absent = on, the EnableMultitrackVideo idiom), Format (the AdvOut/RecFormat2
	 * vocabulary), FilePath and FileName (empty = the profile's own), FileNameWithoutSpace, Tracks (the
	 * same audio mixer bitmask as AdvOut/RecTracks) and the split-file keys. The video tracks come from
	 * `recording_<id>_encoder.json` in the pool's reference shape (EncoderPool::loadRefs), where the
	 * array position is the wire slot (AGENTS 9.13). A recording that names no reference file shares
	 * the profile's recording encoder - one encode, two files - the bargain the recorder keeps; a
	 * streaming destination makes no such bargain with the profile's stream encoder (AGENTS 9.13).
	 *
	 * RECORDING 1 IS A CARD TOO, AND ITS FILE LIVES IN TWO FILES. It carries the same Name / Enabled /
	 * FileName keys in `[Recording-1]` that the extras carry (its reference file,
	 * `recording_1_encoder.json`, has always been there), but its container, folder and file-name
	 * spacing stay `[AdvOut] RecFormat2 / RecFilePath / RecFileNameWithoutSpace`, because that family is
	 * what the replay buffer (StartReplayBuffer) and the missing-files check (ScreenshotObj.cpp) read -
	 * one value, one home (AGENTS 9.1), and the card on the Recordings page is that home's only editor
	 * since the tab's own rows for them were retired. Its file name is the exception: an empty
	 * `[Recording-1] FileName` means "the profile's", i.e. `[Output] FilenameFormatting`, which is what
	 * the page's one shared file-name field used to decide alone.
	 *
	 * THE CARD IS NOT THE ENGINE. A card is a promise that its number reaches a wire (AGENTS 9.2, 9.14),
	 * and each of these keys is read where the recording is built; a key no reader has is a widget that
	 * must not be built, not a feature that is nearly finished.
	 */
	/* The containers that carry more than one video stream - the question the Recordings page asks before it
	 * lets a card show a second track, and the recorder asks before it writes one (AGENTS 9.14). */
	static bool FormatCarriesVideoTracks(const char *format);

	static constexpr int MAX_EXTRA_RECORDINGS = 8;

	struct ExtraRecording {
		std::string id;   /* the ini suffix ("2".."8") and the reference file's suffix */
		std::string name; /* the display name; never a lookup key, so a rename touches nothing */
		std::string format;
		std::string filePath; /* empty = the profile's AdvOut/RecFilePath */
		std::string fileName; /* empty = [Output] FilenameFormatting */
		uint32_t mixers = 0;  /* the audio bitmask; a def-fed track list leaves it unused */
		bool noSpace = false;
		bool splitFile = false;
		std::string splitFileType;
		int splitFileTime = 0;
		int splitFileSize = 0;
		AdvancedOutput *owner = nullptr;

		/* The declaration order below is the teardown order reversed, and it is not arbitrary:
		 * obs_encoder_group_destroy releases the view's members and takes the view out of their
		 * lists, so the view has to go before the encoders that name it, and the output - which
		 * holds the view's raw pointer and references on the encoders - before the view (AGENTS 3b).
		 * Signals first: disconnecting is what makes releasing anything else safe. */
		std::vector<OBSEncoder> video;
		std::vector<OBSEncoder> audio;
		std::shared_ptr<obs_encoder_group_t> group;
		OBSOutput output;
		OBSSignal startSignal;
		OBSSignal stopSignal;
		OBSSignal stoppingSignal;
		OBSSignal fileChangedSignal;

		/* True from the moment a stop was issued until the output reports it: an output that is
		 * still winding down has to be counted as live just as much as one that is writing (the
		 * ExtraDestinationStream arrangement, and the reason a stale entry cannot be mistaken for
		 * a live one). */
		bool stopPending = false;
	};

	std::vector<std::unique_ptr<ExtraRecording>> extraRecordings;

	bool StartExtraRecordings();
	void StopExtraRecordings(bool force);
	bool PrepareExtraRecording(ExtraRecording &rec);
	bool AnyExtraRecordingLive() const;
	size_t LiveRecordingCount() const;
	void RefreshRecordingLiveness();
	void SetRecordingLiveness(bool primaryActive) override;
	void NoteRecordingPauseToggled(bool paused) override;
	static void ExtraRecordingStarted(void *data, calldata_t *params);
	static void ExtraRecordingStopping(void *data, calldata_t *params);
	static void ExtraRecordingStopped(void *data, calldata_t *params);
	static void ExtraRecordingFileChanged(void *data, calldata_t *params);

	/* One encoder object serving every destination that names the same def: the pool shares the settings
	 * (E1), and this is what makes two cards naming one def pay for one encode pass instead of two (D12 = (c)
	 * at card level - a def on two slots of one card is still two objects, but two cards on one def are one).
	 * consumers is the set of destination ids, so a stop-and-restart of one of them re-joins the group
	 * instead of creating a second object, and the group dies with its last consumer (AGENTS §3b: the group's
	 * member is the only standing reference; every connection's wrapper adds its own while it is attached).
	 * The snapshot values are what the settings page compares a staged def edit against while the group is
	 * running - keyint and codec are the hard-refusal tier (E2), because the grid and the codec are what
	 * every consumer of the group depends on. */
	struct SharedEncoderGroup {
		OBSEncoder encoder;
		std::string groupName;
		std::set<std::string> consumers;
		int keyintSec = 0;
		std::string codecType;
		unsigned int scaledCx = 0;
		unsigned int scaledCy = 0;
	};
	std::map<std::string, SharedEncoderGroup> sharedGroups_;

	size_t StartExtraDestinations();
	void StopExtraDestinations(bool force) override;
	size_t ActiveExtraDestinations() const override;
	/* One connection of the session by destination id: stop it alone, or bring it back while the rest of
	 * the session keeps running. */
	void StopDestination(std::string_view id, bool force) override;
	bool StartDestination(std::string_view id) override;

private:
	/* Build one destination's output and start it: the fan-out and the restart of a single destination need
	 * exactly the same thing. */
	bool StartDestinationOutput(const StreamingDestination &dest);
	/* Whether this handler instance is still the live one. The restart of a destination that carries a
	 * ladder asks its provider for that ladder, and the answer lands on the GUI thread seconds later - by
	 * which time the user may have stopped the session, and stopping it destroys this handler with it. The
	 * continuation reads the token and starts nothing once it is false, so a late answer never runs
	 * through a dangling `this`. */
	std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
	/* The two halves of "what every connection of the session gets", shared with the handler's own primary
	 * output so the first connection cannot be configured differently from the ones behind it. The video
	 * encoder is the one this connection uploads: the shared stream encoder when the caller passes none.
	 * E5: destId names the destination for per-destination audio; empty for the primary (shared) path. */
	void AttachStreamEncoders(obs_output_t *output, obs_encoder_t *videoEncoder = nullptr,
				  const std::string &destId = {},
				  const std::vector<OBSEncoder> &extraVideoEncoders = {});
	/* The five RTMP socket options of one connection, resolved through the card that owns it:
	 * StreamingDestinations::networkPolicy() answers the destination's own values while its card carries the
	 * override and the profile-wide [Output] values - what Settings > Advanced > Network edits - otherwise.
	 * One read, one writer, so the card, the grey summary line on the card, and the bytes on the wire cannot
	 * disagree about which surface decided (AGENTS 9.1).
	 *
	 * `dynBitrateOverride` is the one answer a caller may force: the primary passes the value its service veto
	 * already adjusted (MultitrackVideoOutput::HandleIncompatibleSettings can turn dynamic bitrate off for a
	 * service that cannot carry it), and nullopt means "resolve it like the other four".
	 *
	 * Must be called before obs_output_start(): the RTMP plugin reads these from the output's settings inside
	 * init_connect(), which runs once when the connection opens (obs_output_update only stores them), so an
	 * update after the start is a value the wire never sees.
	 *
	 * `destName` exists for the log line. The plugin prints its own decisions ("Binding to IPv4", "Dynamic
	 * bitrate enabled", "Disabling network optimizations, not compatible with RTMPS") without naming a
	 * destination, so in a session of several connections this frontend line is the only thing that says which
	 * card decided what (AGENTS 9.11: a session has to be readable from its log). */
	void ApplyNetworkSettings(obs_output_t *output, const std::string &destId, const std::string &destName,
				  std::optional<bool> dynBitrateOverride = std::nullopt);
	/* The socket options plus the profile's delay state, which is what a plain connection gets. A
	 * multitrack-video session is not handed the delay here: the session owns the timing of that connection,
	 * and folding the profile's delay into it is a separate question from the socket options - which is why the
	 * session path calls ApplyNetworkSettings directly instead of widening this one. */
	void ApplyConnectionSettings(obs_output_t *output, const std::string &destId, const std::string &destName,
				     std::optional<bool> dynBitrateOverride = std::nullopt);
	/* What one destination's video encoder must be, decided before anything is created: the definition it
	 * encodes, the encoder id and the settings it starts from - already carrying the destination's bitrate
	 * and the limits of the service it uploads to - and what had to be said about it when the resolution was
	 * made. The resolver owns every question of "which encoder carries this destination"; building the
	 * object is the creation half's only job.
	 *
	 * There is no "shared with the profile" answer any more (AGENTS 9.13): a card that names no definition is
	 * refused by the resolver, never redirected onto the profile's stream encoder. */
	struct DestinationEncoderResolution {
		/* False when the destination cannot be started at all on an encoder: the pool is unusable or
		 * a reference names no def. refusal carries the reason with the id named - a refused
		 * destination never falls back to the shared encoder silently. */
		bool ok = true;
		std::string refusal;

		std::string encoderId;
		/* The pool def this resolution encodes. Every resolution the resolver builds names one, because
		 * a card that names none is refused above; an empty id is the belt for a resolution built by
		 * hand, which the creation half still makes an encoder of its own for. Two destinations naming
		 * the same id share one encoder object (E2); the id is what the group registry is keyed by. */
		std::string defId;
		OBSData settings;
		long long requestedKbps = 0;
		/* B1: the picture shape the def names for this slot - the rendition's size, scaler, frame
		 * rate and picture preferences. The empty default means "the profile's rescale", which is
		 * exactly what the path did before a def could name a shape: a def without width/height
		 * changes nothing. It rides on the resolution because the resolver is the half that read
		 * the def and the creation half is the one that owns an encoder object to apply it to. */
		EncoderShapeRequest shape;
		/* Which of the definition's two picture halves `shape` was read from: the resolver decided it
		 * through LiveShapeArmedForDef, and the creation half names it in the log, so a session says which
		 * row armed its picture (AGENTS 9.11: a run has to be readable from its log, and the size alone
		 * cannot tell the card's normal rescale row from its live-override row - the two are pictures a
		 * person chose on purpose, different in every byte they upload). Meaningful only together with a
		 * defId: a legacy resolution without a def takes the profile's settings and names no half. */
		bool shapeFromLiveOverride = false;
		/* One line per thing the resolution had to flag at the moment it was made: logged where it is
		 * collected, and kept so a later step can show it without re-deriving it. */
		std::vector<std::string> warnings;
		/* B11: the video slots past the first, each a resolution of its own. A destination's reference
		 * file names a **list** of video defs, and the list is the number of video tracks that go up on
		 * its one connection - so every slot is resolved, refused, and built on its own, and a slot that
		 * cannot be resolved refuses the destination (half the tracks the card asked for is not a
		 * connection the card configured). The defId of an extra carries its slot ("<def>#2"), because
		 * one def on two slots is two encoder objects. */
		std::vector<DestinationEncoderResolution> extraSlots;
	};

	DestinationEncoderResolution ResolveDestinationEncoder(const std::string &id, const std::string &display_name,
							       obs_service_t *service);
	/* Build the encoder object a resolution names and configure it the way the shared one is configured.
	 * Returns empty when the object could not be built, after saying why; the configuration-level reasons
	 * were already said by the resolver. */
	OBSEncoder CreateDestinationVideoEncoder(const DestinationEncoderResolution &resolution, const std::string &id,
						 const std::string &display_name);
	/* The creation half with E2's sharing on top: a resolution that names a def joins (or starts) the
	 * shared encoder group of that def - one encoder object for every destination naming it - while a
	 * resolution without a def keeps the legacy shape, an encoder of its own named after the destination.
	 * Returns empty when the object could not be built; the group is left without the consumer then. */
	OBSEncoder AcquireSharedEncoder(const DestinationEncoderResolution &resolution, const std::string &id,
					const std::string &display_name);
	/* B11: the whole video slot list of one destination, as encoder objects in wire order: slot 0 under the
	 * plain id (so a single-slot destination is exactly what it was before), each extra slot under
	 * "<id>#<slot>" - the group key, the object name and the consumer key all carry it, which is what lets
	 * ReleaseSharedGroupConsumer(id) hand every slot back on the key it joined. Returns empty when a slot
	 * could not be built, after releasing what was built, so a refused destination leaves no encoder
	 * registered (AGENTS 3b: a leaked encoder is read out of an unloaded plugin at obs_free_data). */
	std::vector<OBSEncoder> AcquireSlotEncoders(const DestinationEncoderResolution &resolution,
						    const std::string &id, const std::string &display_name);
	/* The primary connection's slots past the first (the fan-out keeps its own on its entry). */
	std::vector<OBSEncoder> primaryExtraVideoEncoders;
	void ReleaseSharedGroupConsumer(std::string_view destId) override;
	void DestroyAllSharedGroups();
	std::vector<BasicOutputHandler::SharedEncoderGroupInfo> SharedEncoderGroups() const override;
	/* Record which encoder group feeds this destination - "adv_stream_<id>", per the runtime's contract -
	 * at the moment the resolution is made, so the Q25 sharing rules and consumer counting can read it
	 * before the connection is up. */
	void SetRuntimeEncoderGroup(const std::string &id, const DestinationEncoderResolution &resolution);

	/* E9: apply a changed def's settings to a running video encoder with the per-field verb.
	 * Classifies each changed field as live (immediate), staged (next keyframe boundary), or
	 * deferred (next restart) and applies it with the matching libobs mechanism. Returns one
	 * line per changed field naming its verb, for the card's chip and the log. */
	std::vector<std::string> ApplyEncoderDefChange(obs_encoder_t *encoder, obs_data_t *newSettings) const;
};
