#pragma once

#include <utility/MultitrackVideoOutput.hpp>

#include <obs.hpp>
#include <util/dstr.hpp>

#include <future>
#include <string>
#include <string_view>
#include <vector>

#define RTMP_PROTOCOL "rtmp"
#define SRT_PROTOCOL "srt"
#define RIST_PROTOCOL "rist"

class OBSBasic;

using SetupStreamingContinuation_t = std::function<void(bool)>;

/* Why the profile's recorder cannot be built, as facts rather than as a sentence - because the two
 * channels that have to explain it read different halves of it.
 *
 * The log gets every fact, the pool's id included: a session is read afterwards from its file, and the id
 * is what identifies a def across encoders.json and the reference file (AGENTS 9.11). The dialog gets none
 * of the ids. A 32-hex key names no track, no recording and no control, so a person standing at the Record
 * button cannot act on it - the first version of this refusal printed exactly that and came back as a
 * report ("some encoder def is referenced and then a ID but as used I have no idea what that ID is telling
 * me", 2026-12-05). OBSBasic::StartRecording renders one translated sentence from these fields, naming the
 * recording by the name the person gave it on the Recordings page and the track by its position on the
 * wire, and pointing at the page that fixes it (AGENTS 9.14: a refusal is spoken - and spoken means in the
 * words the surface has, not the words the storage has). */
struct RecordingRefusal {
	enum class Reason {
		None,
		RefsUnreadable,     /* the reference file exists but cannot be used: unreadable, unknown version */
		PoolUnreadable,     /* encoders.json cannot be used, so no def can be found at all */
		MissingDef,         /* a track names a def the pool no longer carries - the dangling id */
		EncoderCreateFailed /* the def resolved, and the encoder it names could not be created */
	};
	Reason reason = Reason::None;
	std::string cardId = "1"; /* the [Recording-<cardId>] section the card is stored in */
	std::string cardName;     /* its Name key; empty = the Recordings page's own default for that card */
	bool audioTrack = false;  /* which list of the reference file held the id */
	size_t trackIndex = 0;    /* 0-based within that list = the wire slot (AGENTS 9.13) */
	std::string defId;        /* the pool's key - log only, never a dialog */
	std::string defLabel;     /* what the def is called, when the pool still has it */
	std::string encoderType;  /* the plugin id whose create failed */
	std::string refsFile;     /* "recording_encoder.json", or the card's own reference file */
	std::string detail;       /* the reader's own message (parse/load error) - log only */

	explicit operator bool() const { return reason != Reason::None; }
};

struct BasicOutputHandler {
	OBSOutputAutoRelease fileOutput;
	OBSOutputAutoRelease streamOutput;
	OBSOutputAutoRelease replayBuffer;
	OBSOutputAutoRelease virtualCam;
	bool streamingActive = false;
	bool recordingActive = false;
	bool delayActive = false;
	bool replayBufferActive = false;
	bool virtualCamActive = false;
	OBSBasic *main;

	/* E6: the multitrack-video sessions are per destination - each runtime entry owns its instance, and
	 * the handler asks the primary entry for the output its own stream-output slot serves. */
	OBSOutputAutoRelease StreamingOutput() const;

	obs_view_t *virtualCamView = nullptr;
	video_t *virtualCamVideo = nullptr;
	obs_scene_t *vCamSourceScene = nullptr;
	obs_sceneitem_t *vCamSourceSceneItem = nullptr;

	std::string outputType;
	std::string lastError;

	std::string lastRecordingPath;

	OBSSignal startRecording;
	OBSSignal stopRecording;
	OBSSignal startReplayBuffer;
	OBSSignal stopReplayBuffer;
	OBSSignal startStreaming;
	OBSSignal stopStreaming;
	OBSSignal startVirtualCam;
	OBSSignal stopVirtualCam;
	OBSSignal deactivateVirtualCam;
	OBSSignal streamDelayStarting;
	OBSSignal streamStopping;
	OBSSignal recordStopping;
	OBSSignal recordFileChanged;
	OBSSignal replayBufferStopping;
	OBSSignal replayBufferSaved;

	/* The primary connection's four signals (streamDelayStarting, streamStopping, startStreaming,
	 * stopStreaming) have to be homed on the output this session's StartStreaming() starts. For a
	 * destination whose connection is a multitrack-video session that is the session's own output, not the
	 * handler's adv_stream object - and a signal left pointing at the object that never runs keeps the
	 * whole UI machine behind it deaf: the status bar stays at "Connecting", the Stop control stays dead,
	 * the tray entry, the stats row and the elapsed-time title never move. Home them per start
	 * (RetargetPrimaryConnectionSignals), and release them when that connection's stop report has been
	 * handed to the frontend (ReleasePrimaryConnectionSignals): a session output dies with its session, and
	 * a signal handler holding it keeps the output registered past obs_free_data() - AGENTS 3b's shape. */
	bool primaryConnectionIsSession = false;
	void RetargetPrimaryConnectionSignals(obs_output_t *output);
	void ReleasePrimaryConnectionSignals();

	BasicOutputHandler(OBSBasic *main_);

	virtual ~BasicOutputHandler() {};

	virtual std::shared_future<void> SetupStreaming(obs_service_t *service,
							SetupStreamingContinuation_t continuation) = 0;
	virtual bool StartStreaming(obs_service_t *service) = 0;
	virtual bool StartRecording() = 0;
	virtual bool StartReplayBuffer() { return false; }
	virtual bool StartVirtualCam();
	virtual void StopStreaming(bool force = false) = 0;
	virtual void StopRecording(bool force = false) = 0;
	virtual void StopReplayBuffer(bool force = false) { (void)force; }
	virtual void StopVirtualCam();
	virtual bool StreamingActive() const = 0;
	virtual bool RecordingActive() const = 0;
	/* True while the session's first destination was refused (broken encoder references) and its output
	 * therefore never started. Only the advanced handler knows that state; a refusal there is per
	 * destination, so the session can be alive on its other connections. */
	virtual bool PrimaryRefused() const { return false; }
	/* Why the profile's own recorder cannot be built, unset while it can - the recording side of
	 * PrimaryRefused(). A reference that names a definition this profile does not have is a state a person
	 * can reach by editing the profile's files, so it is a value the handler carries and never an exception
	 * that leaves the constructor: that constructor runs inside a Qt slot, and an exception escaping an
	 * event handler is std::terminate. The Record button asks and says the reason out loud (AGENTS 9.14). */
	virtual RecordingRefusal RecordingRefusalInfo() const { return {}; }
	/* One consumer of a shared encoder group has left (a destination's connection stopped): the group is
	 * destroyed when its last consumer goes. Idempotent per destination, so a stop reported twice - or a
	 * stop that lands after the session already tore the groups down - changes nothing. */
	virtual void ReleaseSharedGroupConsumer(std::string_view destId) { (void)destId; }
	/* The shared encoder groups that are running right now: what each one encodes and who is fed by it.
	 * The settings page compares a staged def edit against this before writing - a keyint/codec change on
	 * a group that is live is refused with its consumers named (the E2 hard tier), because the grid and
	 * the codec are what every consumer of the group depends on. */
	struct SharedEncoderGroupInfo {
		std::string defId;
		std::vector<std::string> destinationNames;
		int keyintSec = 0;
		std::string codecType;
		unsigned int scaledCx = 0;
		unsigned int scaledCy = 0;
	};
	virtual std::vector<SharedEncoderGroupInfo> SharedEncoderGroups() const { return {}; }
	/* Slice 2b: the extra destination outputs of an advanced session. Since Q13 the session is the set of
	 * its connections, not its first one: a connection that goes down on its own leaves the others
	 * uploading, and the session ends when the last one does. */
	virtual void StopExtraDestinations(bool force) { (void)force; }
	virtual size_t ActiveExtraDestinations() const { return 0; }
	/* One connection of the session addressed by destination id: stopped on its own, or brought back while
	 * the rest of the session keeps running (the per-destination stop and restart actions). The defaults
	 * cover output modes that only ever have the one stream connection. */
	virtual void StopDestination(std::string_view id, bool force)
	{
		(void)id;
		(void)force;
	}
	virtual bool StartDestination(std::string_view id)
	{
		(void)id;
		return false;
	}
	/* B25: the recording flag is a session-level answer, so it is derived from the live set and not
	 * written from one caller's view (AGENTS 9.15). The primary recorder's start/stop handlers report
	 * their own output here; a handler that runs further recordings re-answers for all of them,
	 * because the primary's stop is not the end of a recording while another file is still open. */
	virtual void SetRecordingLiveness(bool primaryActive);
	/* A pause reaches the profile's recorder, and nothing else. A handler that runs more than one
	 * recording says so out loud instead of letting the user believe every file paused (AGENTS 9.14). */
	virtual void NoteRecordingPauseToggled(bool paused) { (void)paused; }
	virtual bool ReplayBufferActive() const { return false; }
	virtual bool VirtualCamActive() const;

	virtual void Update() = 0;
	virtual void SetupOutputs() = 0;

	virtual void UpdateVirtualCamOutputSource();
	virtual void DestroyVirtualCamView();
	virtual void DestroyVirtualCameraScene();

	inline bool Active() const
	{
		return streamingActive || recordingActive || delayActive || replayBufferActive || virtualCamActive ||
		       AnyMultitrackSessionActive();
	}

	/* The one owner of the "is a stream running" answer (Q13: a stream is the whole session, so the flag
	 * goes down with its LAST connection, not with its first). Two places can see that set go empty and
	 * both call this: the primary connection's stop handler (OBSStopStreaming) and an extra destination's
	 * stop report (OBSBasic::NoteDestinationStopped) - the primary's handler cannot know that an extra is
	 * the last one left, and an extra's report cannot know it about the primary. Written by hand in one
	 * place it goes stale: a flag left true keeps OBSBasic::ResetVideo(), the close and profile-switch
	 * guards, the status bar and the websocket believing a session is up. */
	void SyncStreamFlagWithSession();

	/* E6: true while any destination's multitrack-video session is prepared and live. The base handler
	 * has no sessions; the advanced one counts its runtime entries. */
	virtual bool AnyMultitrackSessionActive() const { return false; }

protected:
	/* The one writer of the `recording_active` global (declared in the frontend's own translation-unit
	 * world, which a derived handler's file cannot see). Keeping the write here means the derived
	 * class that re-derives the ANSWER (SetRecordingLiveness) cannot let the member and the global
	 * part company - the pair is what the websocket and libobs's own stats read. */
	void UpdateRecordingFlag(bool active);
	void SetupAutoRemux(const char *&container);
	std::string GetRecordingFilename(const char *path, const char *container, bool noSpace, bool overwrite,
					 const char *format, bool ffmpeg);
	/* E6: prepare one destination's multitrack-video session - its own instance in its own runtime
	 * entry, fed from its own service and its own ladder request parameters (the [Stream-<id>] keys
	 * with the [Stream1] fallback), on a worker thread. The continuation runs on the main thread with
	 * true when the session is prepared (multitrackActive set), false when it was refused for this
	 * destination - the refusal names the destination in the log and never blocks the rest of the
	 * session (E6a: no modal during Start). */
	std::shared_future<void>
	PrepareMultitrackSession(const std::string &destId, const std::function<void(bool)> &done,
				 const std::optional<std::string> &answer_from_document = std::nullopt);
	/* 'answer_from_document' (plan LATE-DESTINATION-JOIN, J1): rebuild the session from the ladder document
	 * this session already answered with, asking the provider nothing. The runtime entry carries the
	 * document, and a successful prepare captures the answer back into it - so the next restart of this
	 * connection has one, and a card the user edited (Apply clears it) re-asks. */
	/* E6: the stream dump of one destination's multitrack-video session: the destination's own
	 * [Stream-<id>] MultitrackVideoStreamDumpEnabled/Path/AsMP4 values with the profile-wide
	 * [Stream1] ones as the fallback, which is what every destination without a card setting uses.
	 * Null when this destination wants no copy. */
	OBSDataAutoRelease GenerateMultitrackVideoStreamDumpConfig(std::string_view destId);
};

BasicOutputHandler *CreateAdvancedOutputHandler(OBSBasic *main);

void OBSStreamStarting(void *data, calldata_t *params);
void OBSStreamStopping(void *data, calldata_t *params);
void OBSStartStreaming(void *data, calldata_t *params);
void OBSStopStreaming(void *data, calldata_t *params);
void OBSStartRecording(void *data, calldata_t *params);
void OBSStopRecording(void *data, calldata_t *params);
void OBSRecordStopping(void *data, calldata_t *params);
void OBSRecordFileChanged(void *data, calldata_t *params);
void OBSStartReplayBuffer(void *data, calldata_t *params);
void OBSStopReplayBuffer(void *data, calldata_t *params);
void OBSReplayBufferStopping(void *data, calldata_t *params);
void OBSReplayBufferSaved(void *data, calldata_t *params);

inline bool can_use_output(const char *prot, const char *output, const char *prot_test1,
			   const char *prot_test2 = nullptr)
{
	return (strcmp(prot, prot_test1) == 0 || (prot_test2 && strcmp(prot, prot_test2) == 0)) &&
	       (obs_get_output_flags(output) & OBS_OUTPUT_SERVICE) != 0;
}

const char *GetStreamOutputType(const obs_service_t *service);

inline bool ServiceSupportsVodTrack(const char *service)
{
	static const char *vodTrackServices[] = {"Twitch"};

	for (const char *vodTrackService : vodTrackServices) {
		if (astrcmpi(vodTrackService, service) == 0)
			return true;
	}

	return false;
}

void clear_archive_encoder(obs_output_t *output, const char *expected_name);
