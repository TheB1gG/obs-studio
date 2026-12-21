#include "AdvancedOutput.hpp"

#include <utility/EncoderPool.hpp>
#include <utility/audio-encoders.hpp>
#include <utility/StartMultiTrackVideoStreamingGuard.hpp>
#include <utility/MultitrackVideoOutput.hpp>
#include <widgets/OBSBasic.hpp>

#include <qt-wrappers.hpp>

#include <algorithm>

using namespace std;

extern bool EncoderAvailable(const char *encoder);

static bool AdvTrackVBRActive(config_t *config, size_t track)
{
	string key = "Track";
	key += to_string(track + 1);
	key += "BitrateMode";
	if (strcmp(config_get_string(config, "AdvOut", key.c_str()), "VBR") != 0)
		return false;

	return EncoderAvailable("CoreAudio_AAC");
}

static int AdvTrackQualityTarget(config_t *config, size_t track)
{
	string key = "Track";
	key += to_string(track + 1);
	key += "QualityTarget";
	int quality = (int)config_get_int(config, "AdvOut", key.c_str());
	if (quality < 0)
		quality = 0;
	if (quality > 127)
		quality = 127;
	return quality;
}

/* The containers this build records more than one video stream into. THE ONE PREDICATE for that question: the
 * recorder refuses with it at start (a second track into anything else is dropped, with a warning naming the first
 * one written), and the Recordings page warns with it while the user is still editing - two spellings of the same
 * rule is how a page comes to promise a track the session will not write (AGENTS 9.14: one mechanism per
 * computation, and the refusal spoken). */
bool AdvancedOutput::FormatCarriesVideoTracks(const char *format)
{
	if (!format)
		return false;
	return strcmp(format, "mkv") == 0 || strcmp(format, "hybrid_mp4") == 0 || strcmp(format, "hybrid_mov") == 0;
}

static OBSData GetDataFromJsonFile(const char *jsonFile)
{
	const OBSBasic *basic = OBSBasic::Get();

	const OBSProfile &currentProfile = basic->GetCurrentProfile();

	const std::filesystem::path jsonFilePath = currentProfile.path / std::filesystem::u8path(jsonFile);

	OBSDataAutoRelease data = nullptr;

	if (!jsonFilePath.empty()) {
		BPtr<char> jsonData = os_quick_read_utf8_file(jsonFilePath.u8string().c_str());

		if (!!jsonData) {
			data = obs_data_create_from_json(jsonData);
		}
	}

	if (!data) {
		data = obs_data_create();
	}

	return data.Get();
}

static void ApplyEncoderDefaults(OBSData &settings, const obs_encoder_t *encoder)
{
	OBSData dataRet = obs_encoder_get_defaults(encoder);
	obs_data_release(dataRet);

	if (!!settings)
		obs_data_apply(dataRet, settings);
	settings = std::move(dataRet);
}

#define ADV_ARCHIVE_NAME "adv_archive_audio"

#ifdef __APPLE__
static void translate_macvth264_encoder(const char *&encoder)
{
	if (strcmp(encoder, "vt_h264_hw") == 0) {
		encoder = "com.apple.videotoolbox.videoencoder.h264.gva";
	} else if (strcmp(encoder, "vt_h264_sw") == 0) {
		encoder = "com.apple.videotoolbox.videoencoder.h264";
	}
}
#endif

/* The alive token goes false in this body - before any member of the handler is released - which is what
 * tells a continuation of a ladder request that its handler is gone (see `alive`). */
AdvancedOutput::~AdvancedOutput()
{
	alive->store(false);

	/* A recording still live here never got its close: force it so the file gets its trailer, then let
	 * the entries go - their encoders, their frame-sync views and their outputs all have to be released
	 * while the plugins that made them are still loaded (AGENTS 3b's quit-with-a-live-session crash, and
	 * 9.16's release-in-the-destructor rule). */
	for (auto &entry : extraRecordings) {
		if (entry->output && obs_output_active(entry->output))
			obs_output_force_stop(entry->output);
	}
	extraRecordings.clear();
}

AdvancedOutput::AdvancedOutput(OBSBasic *main_) : BasicOutputHandler(main_)
{
	const char *recType = config_get_string(main->Config(), "AdvOut", "RecType");
	const char *streamEncoder = config_get_string(main->Config(), "AdvOut", "Encoder");
	const char *streamAudioEncoder = config_get_string(main->Config(), "AdvOut", "AudioEncoder");
	const char *recordEncoder = config_get_string(main->Config(), "AdvOut", "RecEncoder");
	const char *recAudioEncoder = config_get_string(main->Config(), "AdvOut", "RecAudioEncoder");
	const char *recFormat = config_get_string(main->Config(), "AdvOut", "RecFormat2");
#ifdef __APPLE__
	translate_macvth264_encoder(streamEncoder);
	translate_macvth264_encoder(recordEncoder);
#endif

	ffmpegOutput = astrcmpi(recType, "FFmpeg") == 0;
	ffmpegRecording = ffmpegOutput && config_get_bool(main->Config(), "AdvOut", "FFOutputToFile");
	useStreamEncoder = astrcmpi(recordEncoder, "none") == 0;
	useStreamAudioEncoder = astrcmpi(recAudioEncoder, "none") == 0;

	OBSData streamEncSettings = GetDataFromJsonFile("streamEncoder.json");
	OBSData recordEncSettings = GetDataFromJsonFile("recordEncoder.json");
	/* B12: the settings of the pool def the recorder encodes with - alive for the whole constructor,
	 * because the rate-control read below may come from it. Null while the recorder is legacy. */
	OBSDataAutoRelease recordingDefSettings;

	if (ffmpegOutput) {
		fileOutput = obs_output_create("ffmpeg_output", "adv_ffmpeg_output", nullptr, nullptr);
		if (!fileOutput)
			throw "Failed to create recording FFmpeg output "
			      "(advanced output)";
	} else {
		bool useReplayBuffer = config_get_bool(main->Config(), "AdvOut", "RecRB");
		if (useReplayBuffer) {
			OBSDataAutoRelease hotkey;
			const char *str = config_get_string(main->Config(), "Hotkeys", "ReplayBuffer");
			if (str)
				hotkey = obs_data_create_from_json(str);
			else
				hotkey = nullptr;

			replayBuffer = obs_output_create("replay_buffer", Str("ReplayBuffer"), nullptr, hotkey);

			if (!replayBuffer)
				throw "Failed to create replay buffer output "
				      "(simple output)";

			signal_handler_t *signal = obs_output_get_signal_handler(replayBuffer);

			startReplayBuffer.Connect(signal, "start", OBSStartReplayBuffer, this);
			stopReplayBuffer.Connect(signal, "stop", OBSStopReplayBuffer, this);
			replayBufferStopping.Connect(signal, "stopping", OBSReplayBufferStopping, this);
			replayBufferSaved.Connect(signal, "saved", OBSReplayBufferSaved, this);
		}

		const char *mux = "ffmpeg_muxer";
		if (strcmp(recFormat, "hybrid_mp4") == 0)
			mux = "mp4_output";
		else if (strcmp(recFormat, "hybrid_mov") == 0)
			mux = "mov_output";

		fileOutput = obs_output_create(mux, "adv_file_output", nullptr, nullptr);
		if (!fileOutput)
			throw "Failed to create recording output "
			      "(advanced output)";

		/* B12: the recorder is a consumer of the encoder pool, and the reference file is read FIRST -
		 * before the legacy [AdvOut] RecEncoder branch below, and independently of it. A file that names a
		 * def makes that def's codec and settings what gets recorded, verbatim, and recordEncoder.json
		 * stops being read for the video: that is where the drift between "what I stream" and "what I
		 * record" used to come from. A file that exists but cannot be used refuses by name, because
		 * falling back to the legacy recorder would silently change what gets recorded.
		 *
		 * The resolution used to sit inside the !useStreamEncoder branch, which let the legacy key outrank
		 * the card: a profile whose [AdvOut] RecEncoder said "none" - the profile's own default,
		 * OBSBasic.cpp:868 - and whose card named a video definition recorded the stream's encoder while
		 * its card showed a definition and no log line ever named the def. That is §9.14's number the page
		 * states and the stream does not carry. The card's claim now decides, and the key answers only for
		 * the state the card does not claim: no definition named. */
		const std::filesystem::path profileDir = main->GetCurrentProfile().path;
		EncoderPool pool;
		pool.load(profileDir);
		const EncoderRefs recRefs = EncoderPool::loadRefs(profileDir, "recording_encoder.json");

		/* A reference this profile cannot honour is a value the recorder carries, never an exception that
		 * leaves this constructor: the constructor runs inside a Qt slot (Settings Apply, the profile
		 * switch, OBSInit), and Qt's own verdict on an exception escaping an event handler is std::terminate.
		 * Measured 2026-12-05 - the throw that used to sit here killed the app in the middle of the Settings
		 * dialog ("Qt has caught an exception thrown from an event handler"), and because
		 * recording_encoder.json had already been written, every later launch of that profile died the same
		 * way just after "==== Startup complete". A recorder the card cannot honour now refuses at
		 * StartRecording, by name, with the application alive (AGENTS 9.14), and the encoders this branch
		 * could not make stay unmade - a half-wired recorder must not write a file with no video track in
		 * it. */
		const auto refuseRecording = [this](RecordingRefusal refusal) {
			/* The log channel of the refusal: every fact, in the words the extra recording cards already
			 * use (PrepareExtraRecording) - the recording by the name the person typed for it,
			 * which track of it is broken, and the pool key that proves it (AGENTS 9.11: a
			 * session is read afterwards from its log). The dialog reads this same struct and
			 * renders one translated sentence with none of these identifiers in it
			 * (OBSBasic::StartRecording): an id and a file name are the storage's vocabulary,
			 * not the window's. */
			if (refusal.cardName.empty()) {
				const char *named = config_get_string(main->Config(),
								      ("Recording-" + refusal.cardId).c_str(), "Name");
				if (named && *named)
					refusal.cardName = named;
			}
			const std::string card = refusal.cardName.empty() ? ("Recording " + refusal.cardId)
									  : refusal.cardName;
			const char *track = refusal.audioTrack ? "audio track" : "video track";
			switch (refusal.reason) {
			case RecordingRefusal::Reason::RefsUnreadable:
				blog(LOG_ERROR,
				     "recording refused: recording '%s' [%s]: its encoder reference (%s) cannot be "
				     "used (%s) - the recording could not be built",
				     card.c_str(), refusal.cardId.c_str(), refusal.refsFile.c_str(),
				     refusal.detail.c_str());
				break;
			case RecordingRefusal::Reason::PoolUnreadable:
				blog(LOG_ERROR,
				     "recording refused: recording '%s' [%s]: the profile's encoder list (%s) cannot "
				     "be read (%s) - the recording could not be built",
				     card.c_str(), refusal.cardId.c_str(), EncoderPool::fileName,
				     refusal.detail.c_str());
				break;
			case RecordingRefusal::Reason::MissingDef:
				blog(LOG_ERROR,
				     "recording refused: recording '%s' [%s]: its %s %zu names an encoder that is no "
				     "longer in the profile's encoder list (def '%s' of %s, referenced by %s) - the "
				     "recording could not be built",
				     card.c_str(), refusal.cardId.c_str(), track, refusal.trackIndex + 1,
				     refusal.defId.c_str(), EncoderPool::fileName, refusal.refsFile.c_str());
				break;
			case RecordingRefusal::Reason::EncoderCreateFailed:
				blog(LOG_ERROR,
				     "recording refused: recording '%s' [%s]: its %s %zu could not be created from "
				     "def '%s' (%s) - the recording could not be built",
				     card.c_str(), refusal.cardId.c_str(), track, refusal.trackIndex + 1,
				     refusal.defLabel.empty() ? refusal.defId.c_str() : refusal.defLabel.c_str(),
				     refusal.encoderType.c_str());
				break;
			case RecordingRefusal::Reason::None:
				break;
			}
			recordingRefusal = refusal;
			videoRecording = nullptr;
			recordingVideoTracks.clear();
			recordingVideoShapes.clear();
			recordingDefId.clear();
			/* The readers that follow - the rate control at the end of this constructor and Update - then
			 * answer for the legacy shape, which is the only one whose encoders exist. That is not the
			 * silent fallback the note above refuses: StartRecording refuses before any of them can
			 * encode a frame. */
			useStreamEncoder = true;
		};

		std::vector<const EncoderDef *> video;
		std::vector<const EncoderDef *> audio;
		bool resolved = false;
		if (!recRefs.error.empty()) {
			RecordingRefusal refusal;
			refusal.reason = RecordingRefusal::Reason::RefsUnreadable;
			refusal.refsFile = "recording_encoder.json";
			refusal.detail = recRefs.error;
			refuseRecording(refusal);
		} else if (recRefs.present && !recRefs.video.empty()) {
			std::string err;
			/* Where the broken reference sits, so the refusal can name the track instead of the key. */
			EncoderRefFault fault;
			resolved = pool.usable() && EncoderPool::resolve(pool, recRefs, &video, &audio, &err, &fault);
			if (!resolved) {
				RecordingRefusal refusal;
				refusal.refsFile = "recording_encoder.json";
				if (pool.usable()) {
					/* The track the id sits in, named the way the card names it; the id
					 * itself goes only to the log, where a key can be looked up. */
					refusal.reason = RecordingRefusal::Reason::MissingDef;
					refusal.defId = fault.id;
					refusal.audioTrack = fault.list[0] == 'a';
					refusal.trackIndex = fault.index;
					refusal.detail = err;
				} else {
					/* Nothing can be found at all, so blaming a track for a file this
					 * build cannot read would point the person at the wrong row. */
					refusal.reason = RecordingRefusal::Reason::PoolUnreadable;
					refusal.detail = pool.loadError();
				}
				refuseRecording(refusal);
			}
		}

		if (resolved) {
			/* The card's claim decides, and the legacy key answers only the state the card does not
			 * claim. Flipping useStreamEncoder here is not a silent reversal: every reader of it below -
			 * SetupRecording's attach, the extras' shared encoder, the rate control, the settings refresh -
			 * then follows the definition, and the B12 line at the create names the encoder that runs. A
			 * profile whose [AdvOut] RecEncoder says "none" while its card names a definition is the card
			 * being honoured, which is what that row states on screen (§9.14).
			 *
			 * Gating a sentence here on config_has_user_value("AdvOut","RecEncoder") was tried in this
			 * round and removed: the body is config_find_item(config->sections, ...), and it answered true
			 * for a key that is not in the file at all (measured 2026-12-04, after the migration had swept
			 * it and saved the profile without it), so the line came back on every session - the noise
			 * §9.16's log rule rejects, standing on a test §9.5 already says reads wrong. */
			useStreamEncoder = false;

			const EncoderDef *def = video.front();
			recordingDefSettings = EncoderPool::settingsData(*def);
			/* The create reference goes into an auto-release wrapper, and the assignment
				 * takes the reference the member will hold (AGENTS 3b). What this replaces released
				 * videoRecording by hand and then assigned into it: OBSSafeRef::operator= releases
				 * the value it is replacing, so the encoder was freed once and released a second
				 * time inside the assignment - c0000005 in obs_encoder_release at the first
				 * recording whose reference file named a def (the crash report of gate t80). */
			OBSEncoderAutoRelease defEncoder = obs_video_encoder_create(
				def->type.c_str(), "advanced_video_recording", recordingDefSettings, nullptr);
			if (!defEncoder) {
				RecordingRefusal refusal;
				refusal.reason = RecordingRefusal::Reason::EncoderCreateFailed;
				refusal.refsFile = "recording_encoder.json";
				refusal.defId = def->id;
				refusal.defLabel = def->label;
				refusal.encoderType = def->type;
				refuseRecording(refusal);
				video.clear();
			} else {
				videoRecording = defEncoder.Get();
				recordingDefId = def->id;
				blog(LOG_INFO,
				     "recording encoder: recording_encoder.json names pool def '%s' (%s) - "
				     "recordEncoder.json is not read for the video",
				     def->label.c_str(), def->type.c_str());

				/* B13: the rest of the list are this recorder's further video tracks. One def
				 * is one bitstream, so one entry is one encoder object, and the entry's
				 * position is the wire slot (AGENTS 9.13) - the number the muxer's track order
				 * and the helper's argv both follow. Slot 0 keeps the name the Stats dock and
				 * the bpm SEI derive, so a multi-track recording still has the track a single
				 * track recording always had. */
				recordingVideoShapes.push_back(EncoderShapeRequest::fromDef(*def));
			}
			for (size_t i = 1; i < video.size(); i++) {
				const EncoderDef &trackDef = *video[i];

				/* The prefix is 25 characters and a size_t is up to 20 digits plus the NUL - 46
				 * bytes, which is why this is 64 and not the 40 that made gcc stop the Linux build
				 * with -Werror=format-truncation ("writing between 1 and 19 bytes into a region
				 * of size 15"): the number was squeezed into what the prefix left behind.
				 * MSVC never reports it, so the Windows build was green on a buffer that
				 * cannot hold its own worst case. */
				char trackName[64];
				snprintf(trackName, sizeof(trackName), "advanced_video_recording_%zu", i + 1);

				OBSDataAutoRelease trackSettings = EncoderPool::settingsData(trackDef);
				if (!trackSettings)
					trackSettings = obs_data_create();

				/* The create reference goes into the wrapper and the wrapper is what
					 * the vector copies - so the entry owns exactly one reference
					 * (AGENTS 3b). */
				OBSEncoderAutoRelease created = obs_video_encoder_create(
					trackDef.type.c_str(), trackName, trackSettings, nullptr);
				if (!created) {
					RecordingRefusal refusal;
					refusal.reason = RecordingRefusal::Reason::EncoderCreateFailed;
					refusal.refsFile = "recording_encoder.json";
					refusal.defId = trackDef.id;
					refusal.defLabel = trackDef.label;
					refusal.encoderType = trackDef.type;
					refusal.trackIndex = i;
					refuseRecording(refusal);
					break;
				}

				recordingVideoTracks.push_back(created.Get());
				recordingVideoShapes.push_back(EncoderShapeRequest::fromDef(trackDef));

				blog(LOG_INFO,
				     "recording encoder: video track %zu is pool def '%s' (%s); it is "
				     "attached at slot %zu of the recording output and shaped by the "
				     "definition's own size and frame rate",
				     i + 1, trackDef.label.c_str(), trackDef.type.c_str(), i);
			}
		} else if (!useStreamEncoder) {
			/* The legacy recorder: the card names no definition, so [AdvOut] RecEncoder and
				 * recordEncoder.json answer - the pair migrateProfileRecorderToOwnDef turns into a
				 * definition on the next load. Which of the two a recording runs on is said here,
				 * because a session is read afterwards from its log (AGENTS 9.11). */
			videoRecording = obs_video_encoder_create(recordEncoder, "advanced_video_recording",
								  recordEncSettings, nullptr);
			if (!videoRecording) {
				RecordingRefusal refusal;
				refusal.reason = RecordingRefusal::Reason::EncoderCreateFailed;
				refusal.refsFile = "recordEncoder.json";
				refusal.encoderType = recordEncoder ? recordEncoder : "none";
				refuseRecording(refusal);
			} else {
				obs_encoder_release(videoRecording);
				blog(LOG_INFO,
				     "recording encoder: no definition is named, so the recorder encodes with the"
				     " profile's own recording encoder (%s) and the settings recordEncoder.json"
				     " carries",
				     recordEncoder);
			}
		}
	}

	/* The profile's shared streaming encoder: every destination without an override uploads on this one, so
	 * the streaming tab's central keyframe interval applies here too (EncoderPool.hpp). */
	ApplyStreamingKeyframeInterval(streamEncSettings, StreamingKeyframeIntervalSec(main->Config()));
	videoStreaming = obs_video_encoder_create(streamEncoder, "advanced_video_stream", streamEncSettings, nullptr);
	if (!videoStreaming)
		throw "Failed to create streaming video encoder "
		      "(advanced output)";
	obs_encoder_release(videoStreaming);

	/* The rate control the recorder encodes with: the pool def's when it is active (B12), the legacy
	 * file's otherwise. */
	const char *rate_control = useStreamEncoder
					   ? obs_data_get_string(streamEncSettings, "rate_control")
					   : (recordingDefSettings
						      ? obs_data_get_string(recordingDefSettings.Get(), "rate_control")
						      : obs_data_get_string(recordEncSettings, "rate_control"));
	if (!rate_control)
		rate_control = "";
	usesBitrate = astrcmpi(rate_control, "CBR") == 0 || astrcmpi(rate_control, "VBR") == 0 ||
		      astrcmpi(rate_control, "ABR") == 0;

	for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
		char name[19];
		snprintf(name, sizeof(name), "adv_record_audio_%d", i);

		recordTrack[i] = obs_audio_encoder_create(useStreamAudioEncoder ? streamAudioEncoder : recAudioEncoder,
							  name, nullptr, i, nullptr);

		if (!recordTrack[i]) {
			throw "Failed to create audio encoder "
			      "(advanced output)";
		}

		obs_encoder_release(recordTrack[i]);

		snprintf(name, sizeof(name), "adv_stream_audio_%d", i);
		streamTrack[i] = obs_audio_encoder_create(streamAudioEncoder, name, nullptr, i, nullptr);

		if (!streamTrack[i]) {
			throw "Failed to create streaming audio encoders "
			      "(advanced output)";
		}

		obs_encoder_release(streamTrack[i]);
	}

	std::string id;
	int streamTrackIndex = config_get_int(main->Config(), "AdvOut", "TrackIndex") - 1;
	streamAudioEnc =
		obs_audio_encoder_create(streamAudioEncoder, "adv_stream_audio", nullptr, streamTrackIndex, nullptr);
	if (!streamAudioEnc)
		throw "Failed to create streaming audio encoder "
		      "(advanced output)";
	obs_encoder_release(streamAudioEnc);

	id = "";
	int vodTrack = config_get_int(main->Config(), "AdvOut", "VodTrackIndex") - 1;
	streamArchiveEnc = obs_audio_encoder_create(streamAudioEncoder, ADV_ARCHIVE_NAME, nullptr, vodTrack, nullptr);
	if (!streamArchiveEnc)
		throw "Failed to create archive audio encoder "
		      "(advanced output)";
	obs_encoder_release(streamArchiveEnc);

	startRecording.Connect(obs_output_get_signal_handler(fileOutput), "start", OBSStartRecording, this);
	stopRecording.Connect(obs_output_get_signal_handler(fileOutput), "stop", OBSStopRecording, this);
	recordStopping.Connect(obs_output_get_signal_handler(fileOutput), "stopping", OBSRecordStopping, this);
	recordFileChanged.Connect(obs_output_get_signal_handler(fileOutput), "file_changed", OBSRecordFileChanged,
				  this);
}

void AdvancedOutput::UpdateStreamSettings()
{
	bool applyServiceSettings = config_get_bool(main->Config(), "AdvOut", "ApplyServiceSettings");
	bool dynBitrate = config_get_bool(main->Config(), "Output", "DynamicBitrate");
	const char *streamEncoder = config_get_string(main->Config(), "AdvOut", "Encoder");

	OBSData settings = GetDataFromJsonFile("streamEncoder.json");
	ApplyEncoderDefaults(settings, videoStreaming);

	/* R3: the service no longer rewrites encoder settings. The value the user typed is the
	 * value that reaches the encoder; the service's ceiling is printed as advice, not applied. */
	if (applyServiceSettings) {
		int maxVideoBitrate = 0;
		int maxAudioBitrate = 0;
		obs_service_get_max_bitrate(main->GetService(), &maxVideoBitrate, &maxAudioBitrate);

		const long long bitrate = obs_data_get_int(settings, "bitrate");
		std::string videoLimit = maxVideoBitrate > 0 ? std::to_string(maxVideoBitrate) : "none";
		std::string audioLimit = maxAudioBitrate > 0 ? std::to_string(maxAudioBitrate) : "none";

		blog(LOG_INFO,
		     "stream encoder '%s': service advises video <= %s kb/s, audio <= %s kb/s "
		     "(configured: %lld kb/s; the typed value is encoded as-is)",
		     streamEncoder ? streamEncoder : "(none)", videoLimit.c_str(), audioLimit.c_str(), bitrate);
	}

	/* E12: the DynamicBitrate+NVENC combination no longer silently disables the user's lookahead. The
	 * def's settings reach the encoder verbatim; the interaction is a warning, not a rewrite.
	 *
	 * The value read here is the profile's, and it is the right one to read: this line is about the **shared**
	 * stream encoder - the one every connection without an encoder of its own is fed by, and the one no card
	 * can decide differently. A destination whose card overrides the socket options is reported per connection
	 * and names the card (ResolveDestinationEncoder), so the pair covers both shapes without either line
	 * contradicting the other. */
	if (dynBitrate && strstr(streamEncoder, "nvenc") != nullptr) {
		blog(LOG_WARNING,
		     "stream encoder '%s': dynamic bitrate is on in the profile (Settings > Advanced > Network) and "
		     "the encoder is NVENC - dynamic bitrate works best with lookahead disabled, but the configured "
		     "settings are left as-is",
		     streamEncoder ? streamEncoder : "(none)");
	}

	/* No frame-rate divisor comes from the profile any more: the retired [AdvOut] StreamFpsDivisor used to
	 * divide the shared stream encoder's rate here, driven by the hidden advOutStreamFps combo. A track
	 * that wants a lower rate names it on its definition (EncoderShapeRequest), on the row the page shows. */

	/* The streaming tab's central keyframe interval, re-applied on every settings update: the profile's
	 * shared encoder is built once when the handler is created, so a value the user changes on the page
	 * reaches the running encoder here - a number the page states has to reach the encoder that runs
	 * (AGENTS 9.14). */
	ApplyStreamingKeyframeInterval(settings, StreamingKeyframeIntervalSec(main->Config()));

	obs_encoder_update(videoStreaming, settings);
	/* No rescale from the profile either. See EncoderShapeSource in EncoderPool.hpp for the retired
	 * [AdvOut] RescaleRes / RescaleFilter pair - how a combo the page hides froze the Video page's output
	 * size into the profile, and why nothing reads it. The shared encoder encodes the frame the pipeline
	 * hands it, which is the size the Video page states. */
}

inline void AdvancedOutput::UpdateRecordingSettings()
{
	OBSData settings = GetDataFromJsonFile("recordEncoder.json");

	/* B12: a recorder that encodes from a pool def re-resolves it here, so a def edited in the settings
	 * dialog reaches a running recorder. A def that can no longer be resolved keeps the encoder at its
	 * current settings and names the reason - killing a live recording over an unresolvable file would
	 * be a worse lie than continuing. */
	if (!recordingDefId.empty()) {
		const std::filesystem::path profileDir = main->GetCurrentProfile().path;
		EncoderPool pool;
		pool.load(profileDir);
		const EncoderRefs recRefs = EncoderPool::loadRefs(profileDir, "recording_encoder.json");

		std::vector<const EncoderDef *> video;
		std::vector<const EncoderDef *> audio;
		std::string err;
		if (pool.usable() && recRefs.present && !recRefs.video.empty() &&
		    EncoderPool::resolve(pool, recRefs, &video, &audio, &err)) {
			const EncoderDef *def = video.front();
			OBSDataAutoRelease defSettings = EncoderPool::settingsData(*def);
			if (defSettings)
				settings = defSettings;
		} else {
			blog(LOG_WARNING,
			     "recording encoder: pool def '%s' can no longer be resolved (%s) - the recorder "
			     "keeps its current settings",
			     recordingDefId.c_str(), recRefs.error.empty() ? err.c_str() : recRefs.error.c_str());
		}
	}

	/* The retired [AdvOut] RecFpsDivisor divided the recorder's rate here, from the hidden advOutRecFps
	 * combo; nothing divides an encode that its definition did not ask to be divided. */

	obs_encoder_update(videoRecording, settings);

	/* No live rescale from a hidden key. This block re-applied [AdvOut] RecRescaleRes / RecRescaleFilter to
	 * the running recorder on every settings update, so a value frozen in the profile could resize a
	 * recording mid-file with no row on any page naming it - the least visible form of the retired family,
	 * and the one an encoder cannot recover from mid-stream. A recording's shape comes from its
	 * definitions, applied once when its encoders are built (ApplyRecordingVideoShape). */
}

void AdvancedOutput::Update()
{
	UpdateStreamSettings();
	if (!useStreamEncoder && !ffmpegOutput)
		UpdateRecordingSettings();
	UpdateAudioSettings();
}

inline bool AdvancedOutput::allowsMultiTrack()
{
	const char *protocol = nullptr;
	obs_service_t *service_obj = main->GetService();
	protocol = obs_service_get_protocol(service_obj);
	if (!protocol)
		return false;
	/* One rule for the whole tree, and RTMP is inside it: this fork's muxer writes the enhanced-RTMP
	 * multitrack audio packets (flv-mux.c, rtmp-stream.h's audio_headers[]), which is what a
	 * multitrack-video session publishes over one RTMP connection today. The answer is about the wire,
	 * not about the provider - the GoLive API is a separate feature (AGENTS 3e) - and a caller that
	 * attaches encoders to one destination's output must ask about that destination's endpoint, which
	 * is what AttachStreamEncoders() does; this form answers for the handler's own connection and for
	 * the per-mix audio encoders' settings (UpdateAudioSettings). */
	return StreamingDestinations::protocolAllowsMultiTrackAudio(protocol);
}

inline void AdvancedOutput::SetupStreaming()
{
	/* Nothing is parsed out of [AdvOut] here any more: the retired rescale family used to decide this
	 * connection's size and scaler from the hidden combos (EncoderShapeSource in EncoderPool.hpp). */
	/* The encoders this connection carries are wired by the one rule every connection follows:
	 * AttachStreamEncoders reads THIS destination's card - its mix list, its single mix, its VOD copy -
	 * with the profile's [AdvOut] values behind it, and creates an encoder of the destination's own when
	 * the card names a number the shared encoders are not fed from.
	 *
	 * This page used to keep a second copy of that rule (the profile-wide mask read here, the single
	 * encoder of the profile's mixer, the archive encoder attached at a fixed index 1 in
	 * SetupVodTrack), and the two copies disagreed the moment a card chose anything: the primary
	 * connection uploaded the profile's audio while its own card stated a track, and a VOD copy landed
	 * on the wire slot of the second mix and overwrote it. One mechanism, one witness line in the log
	 * (AGENTS 9.14). */
	AttachStreamEncoders(streamOutput.Get());

	/* The shared stream encoder is neither resized nor re-divided from [AdvOut] here: its shape is the
	 * session's, unless the destination's definition names one - the row the card edits. */
	/* E12: obs_service_apply_encoder_settings removed. The user's settings reach the encoder
	 * verbatim; §8 contract settings (repeat_headers, ADTS) are applied by the service plugin
	 * itself during output creation, not through this mutator. */
}

inline void AdvancedOutput::SetupRecording()
{
	const char *path = config_get_string(main->Config(), "AdvOut", "RecFilePath");
	const char *mux = config_get_string(main->Config(), "AdvOut", "RecMuxerCustom");
	int tracks;

	const char *recFormat = config_get_string(main->Config(), "AdvOut", "RecFormat2");

	bool is_fragmented = strncmp(recFormat, "fragmented", 10) == 0;
	bool flv = strcmp(recFormat, "flv") == 0;

	if (flv)
		tracks = config_get_int(main->Config(), "AdvOut", "FLVTrack");
	else
		tracks = config_get_int(main->Config(), "AdvOut", "RecTracks");

	OBSDataAutoRelease settings = obs_data_create();
	int idx = 0;

	/* Hack to allow recordings without any audio tracks selected. It is no
	 * longer possible to select such a configuration in settings, but legacy
	 * configurations might still have this configured and we don't want to
	 * just break them. */
	if (tracks == 0)
		tracks = config_get_int(main->Config(), "AdvOut", "TrackIndex");

	if (useStreamEncoder) {
		obs_output_set_video_encoder(fileOutput, videoStreaming);
		if (replayBuffer)
			obs_output_set_video_encoder(replayBuffer, videoStreaming);
	} else {
		/* Every track is shaped by its definition, and a track whose definition names no shape takes
		 * the session: the frame the pipeline produces, at the session's rate. The profile's retired
		 * [AdvOut] rescale family used to be the fallback on this line (EncoderShapeSource in
		 * EncoderPool.hpp says how a hidden combo froze a size into the profile and why nothing reads
		 * it now). A card that printed "profile size" while this applied a number was the decorative
		 * value with the sign flipped, and it goes with the tier (AGENTS 9.14). */

		struct obs_video_info ovi = {0};
		obs_get_video_info(&ovi);

		ApplyRecordingVideoShape(videoRecording, 0, ovi);

		obs_output_set_video_encoder(fileOutput, videoRecording);
		if (replayBuffer)
			obs_output_set_video_encoder(replayBuffer, videoRecording);

		AttachRecordingVideoTracks(ovi);
	}

	if (!flv) {
		for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
			if ((tracks & (1 << i)) != 0) {
				obs_output_set_audio_encoder(fileOutput, recordTrack[i], idx);
				if (replayBuffer)
					obs_output_set_audio_encoder(replayBuffer, recordTrack[i], idx);
				idx++;
			}
		}
	} else if (flv && tracks != 0) {
		obs_output_set_audio_encoder(fileOutput, recordTrack[tracks - 1], idx);

		if (replayBuffer)
			obs_output_set_audio_encoder(replayBuffer, recordTrack[tracks - 1], idx);
	}

	// Use fragmented MOV/MP4 if user has not already specified custom movflags
	if (is_fragmented && (!mux || strstr(mux, "movflags") == NULL)) {
		string mux_frag = "movflags=frag_keyframe+empty_moov+delay_moov";
		if (mux) {
			mux_frag += " ";
			mux_frag += mux;
		}
		obs_data_set_string(settings, "muxer_settings", mux_frag.c_str());
	} else {
		if (is_fragmented)
			blog(LOG_WARNING, "User enabled fragmented recording, "
					  "but custom muxer settings contained movflags.");
		obs_data_set_string(settings, "muxer_settings", mux);
	}

	obs_data_set_string(settings, "path", path);
	obs_output_update(fileOutput, settings);
	if (replayBuffer)
		obs_output_update(replayBuffer, settings);
}

void AdvancedOutput::ApplyRecordingVideoShape(obs_encoder_t *encoder, size_t slot, const struct obs_video_info &ovi)
{
	if (!encoder)
		return;

	if (slot >= recordingVideoShapes.size()) {
		/* The legacy recorder: no definition behind this slot, so nothing asks for a resize and the
		 * encoder takes the frame the pipeline produces at the session's rate - which is what
		 * "record what you see" means. The profile's retired rescale pair used to be applied here. */
		obs_encoder_set_scaled_size(encoder, 0, 0);
		obs_encoder_set_frame_rate_divisor(encoder, 1);
		return;
	}

	const EncoderShapeRequest &shape = recordingVideoShapes[slot];

	/* Both calls are the streaming path's own: the scaled size and scaler, the definition's
	 * preferred format/colour when it names them, and the divisor that divides the session's
	 * frame rate. The above-canvas warning they print is the sentence the log already carries
	 * for the same request made from a card. */
	ApplyEncoderShapeSize(encoder, shape, ovi);
	obs_encoder_set_frame_rate_divisor(encoder, EncoderShapeFrameRateDivisor(ovi, shape));
}

void AdvancedOutput::AttachRecordingVideoTracks(const struct obs_video_info &ovi)
{
	if (recordingVideoTracks.empty())
		return;

	const size_t tracks = recordingVideoTracks.size() + 1;
	const char *recFormat = config_get_string(main->Config(), "AdvOut", "RecFormat2");

	/* The container decides whether more than one video stream fits. Matroska and the hybrid
	 * MP4/MOV do: mp4_output/mov_output carry OBS_OUTPUT_MULTI_TRACK_VIDEO, and mp4_mux_create
	 * walks the encoder slots and builds one track per encoder. The ffmpeg muxer now writes one
	 * stream per track it is given as well, but a recording that quietly became one track is the
	 * failure this check exists to prevent, so the list is offered only where the file is known
	 * to carry it. The Recording page states the same rule before Apply (AdvOutRecCheckWarnings). */
	const bool containerCarriesIt = strcmp(recFormat, "mkv") == 0 || strcmp(recFormat, "hybrid_mp4") == 0 ||
					strcmp(recFormat, "hybrid_mov") == 0;
	if (!containerCarriesIt) {
		blog(LOG_WARNING,
		     "recording: %zu video tracks are configured and '%s' is not a container this build "
		     "records them into - writing the first track only. Choose MKV, hybrid MP4 or hybrid "
		     "MOV to record all %zu.",
		     tracks, recFormat, tracks);
		return;
	}

	if (replayBuffer) {
		/* The replay buffer shares the recorder's first track, and a frame-sync view is ready
		 * only once every member has started: a primary encoder grouped with tracks nothing has
		 * started delivers nothing, so the buffer would sit empty forever. A refusal the user
		 * reads beats a buffer that never fills, and the Recording page says the same thing. */
		blog(LOG_WARNING,
		     "recording: %zu video tracks and the replay buffer cannot run together - the replay "
		     "buffer shares the recorder's first track, whose frames a frame-sync view holds back "
		     "until every track has started. Writing the first track only; disable the replay "
		     "buffer to record all %zu.",
		     tracks, tracks);
		return;
	}

	if (ovi.base_width == 0 || ovi.base_height == 0) {
		blog(LOG_WARNING,
		     "recording: no video mode to shape %zu video track(s) against - writing the first "
		     "track only",
		     tracks);
		return;
	}

	recordingVideoGroup =
		std::shared_ptr<obs_encoder_group_t>(obs_encoder_group_create(), obs_encoder_group_destroy);
	if (!recordingVideoGroup) {
		blog(LOG_WARNING,
		     "recording: the frame-sync view of %zu video track(s) could not be created - writing "
		     "the first track only",
		     tracks);
		return;
	}

	/* Members first, then their wire slots, then the view named on the output - all of it before
	 * the output starts, which is what obs_encoder_set_group (an active encoder, or a group whose
	 * members already started, is refused) and obs_output_set_encoder_group both require. Every
	 * refusal clears the slots and drops the view: a group's destroy releases its members and
	 * takes itself out of their view lists, so nothing is left naming a freed object. */
	if (!obs_encoder_set_group(videoRecording, recordingVideoGroup.get())) {
		blog(LOG_WARNING, "recording: the first video track could not join the frame-sync view - writing the "
				  "first track only");
		recordingVideoGroup.reset();
		return;
	}

	for (size_t i = 0; i < recordingVideoTracks.size(); i++) {
		/* The media first: an encoder attached to an output does not inherit a video source from
		 * it, and SetupOutputs names the main canvas only for the handler's own members
		 * (videoStreaming, videoRecording). Without this the encoder initialises with no media and
		 * the recording never starts writing (measured on the first run of gate t80: every track-1
		 * log line present, no file). */
		obs_encoder_set_video(recordingVideoTracks[i], obs_get_video());

		ApplyRecordingVideoShape(recordingVideoTracks[i], i + 1, ovi);

		if (!obs_encoder_set_group(recordingVideoTracks[i], recordingVideoGroup.get())) {
			blog(LOG_WARNING,
			     "recording: video track %zu could not join the frame-sync view - writing the "
			     "first track only",
			     i + 2);
			for (size_t j = 0; j < recordingVideoTracks.size(); j++)
				obs_output_set_video_encoder2(fileOutput, nullptr, j + 1);
			recordingVideoGroup.reset();
			return;
		}

		/* The slot is the wire position: the track's index in recording_encoder.json is the
		 * stream it becomes in the file (AGENTS 9.13). */
		obs_output_set_video_encoder2(fileOutput, recordingVideoTracks[i], i + 1);
	}

	if (!obs_output_set_encoder_group(fileOutput, recordingVideoGroup.get())) {
		blog(LOG_WARNING, "recording: the frame-sync view could not be named on the recording output - writing "
				  "the first track only");
		for (size_t j = 0; j < recordingVideoTracks.size(); j++)
			obs_output_set_video_encoder2(fileOutput, nullptr, j + 1);
		recordingVideoGroup.reset();
		return;
	}

	blog(LOG_INFO,
	     "recording: %zu video track(s) into one file on one frame-sync view - their keyframes land on "
	     "one anchor, which is what lets the muxer release every track from the same frame",
	     tracks);
}

inline void AdvancedOutput::SetupFFmpeg()
{
	const char *url = config_get_string(main->Config(), "AdvOut", "FFURL");
	int vBitrate = config_get_int(main->Config(), "AdvOut", "FFVBitrate");
	int gopSize = config_get_int(main->Config(), "AdvOut", "FFVGOPSize");
	bool rescale = config_get_bool(main->Config(), "AdvOut", "FFRescale");
	const char *rescaleRes = config_get_string(main->Config(), "AdvOut", "FFRescaleRes");
	const char *formatName = config_get_string(main->Config(), "AdvOut", "FFFormat");
	const char *mimeType = config_get_string(main->Config(), "AdvOut", "FFFormatMimeType");
	const char *muxCustom = config_get_string(main->Config(), "AdvOut", "FFMCustom");
	const char *vEncoder = config_get_string(main->Config(), "AdvOut", "FFVEncoder");
	int vEncoderId = config_get_int(main->Config(), "AdvOut", "FFVEncoderId");
	const char *vEncCustom = config_get_string(main->Config(), "AdvOut", "FFVCustom");
	int aBitrate = config_get_int(main->Config(), "AdvOut", "FFABitrate");
	int aMixes = config_get_int(main->Config(), "AdvOut", "FFAudioMixes");
	const char *aEncoder = config_get_string(main->Config(), "AdvOut", "FFAEncoder");
	int aEncoderId = config_get_int(main->Config(), "AdvOut", "FFAEncoderId");
	const char *aEncCustom = config_get_string(main->Config(), "AdvOut", "FFACustom");

	OBSDataArrayAutoRelease audio_names = obs_data_array_create();

	for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
		string cfg_name = "Track";
		cfg_name += to_string((int)i + 1);
		cfg_name += "Name";

		const char *audioName = config_get_string(main->Config(), "AdvOut", cfg_name.c_str());

		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "name", audioName);
		obs_data_array_push_back(audio_names, item);
	}

	OBSDataAutoRelease settings = obs_data_create();

	obs_data_set_array(settings, "audio_names", audio_names);
	obs_data_set_string(settings, "url", url);
	obs_data_set_string(settings, "format_name", formatName);
	obs_data_set_string(settings, "format_mime_type", mimeType);
	obs_data_set_string(settings, "muxer_settings", muxCustom);
	obs_data_set_int(settings, "gop_size", gopSize);
	obs_data_set_int(settings, "video_bitrate", vBitrate);
	obs_data_set_string(settings, "video_encoder", vEncoder);
	obs_data_set_int(settings, "video_encoder_id", vEncoderId);
	obs_data_set_string(settings, "video_settings", vEncCustom);
	obs_data_set_int(settings, "audio_bitrate", aBitrate);
	obs_data_set_string(settings, "audio_encoder", aEncoder);
	obs_data_set_int(settings, "audio_encoder_id", aEncoderId);
	obs_data_set_string(settings, "audio_settings", aEncCustom);

	if (rescale && rescaleRes && *rescaleRes) {
		int width;
		int height;
		int val = sscanf(rescaleRes, "%dx%d", &width, &height);

		if (val == 2 && width && height) {
			obs_data_set_int(settings, "scale_width", width);
			obs_data_set_int(settings, "scale_height", height);
		}
	}

	obs_output_set_mixers(fileOutput, aMixes);
	obs_output_set_media(fileOutput, obs_get_video(), obs_get_audio());
	obs_output_update(fileOutput, settings);
}

static inline void SetEncoderName(obs_encoder_t *encoder, const char *name, const char *defaultName)
{
	obs_encoder_set_name(encoder, (name && *name) ? name : defaultName);
}

inline void AdvancedOutput::UpdateAudioSettings()
{
	int streamTrackIndex = config_get_int(main->Config(), "AdvOut", "TrackIndex");
	int vodTrackIndex = config_get_int(main->Config(), "AdvOut", "VodTrackIndex");
	const char *audioEncoder = config_get_string(main->Config(), "AdvOut", "AudioEncoder");
	const char *recAudioEncoder = config_get_string(main->Config(), "AdvOut", "RecAudioEncoder");

	bool is_multitrack_output = allowsMultiTrack();

	OBSDataAutoRelease settings[MAX_AUDIO_MIXES];

	for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
		string cfg_name = "Track";
		cfg_name += to_string((int)i + 1);
		cfg_name += "Name";
		const char *name = config_get_string(main->Config(), "AdvOut", cfg_name.c_str());

		string def_name = "Track";
		def_name += to_string((int)i + 1);
		SetEncoderName(recordTrack[i], name, def_name.c_str());
		SetEncoderName(streamTrack[i], name, def_name.c_str());
	}

	for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
		int track = (int)(i + 1);
		settings[i] = obs_data_create();

		bool vbr_active = AdvTrackVBRActive(main->Config(), i);
		int quality_target = vbr_active ? AdvTrackQualityTarget(main->Config(), i) : 0;

		const char *rec_id = useStreamAudioEncoder ? audioEncoder : recAudioEncoder;
		if (vbr_active && strcmp(rec_id, "CoreAudio_AAC") == 0) {
			obs_data_set_bool(settings[i], "vbr", true);
			obs_data_set_int(settings[i], "quality_target", quality_target);
		} else {
			obs_data_set_int(settings[i], "bitrate", GetAudioBitrate(i, recAudioEncoder));
		}

		obs_encoder_update(recordTrack[i], settings[i]);

		if (vbr_active && strcmp(audioEncoder, "CoreAudio_AAC") == 0) {
			obs_data_set_bool(settings[i], "vbr", true);
			obs_data_set_int(settings[i], "quality_target", quality_target);
		} else {
			obs_data_set_int(settings[i], "bitrate", GetAudioBitrate(i, audioEncoder));
		}

		if (!is_multitrack_output) {
			/* R3: service no longer rewrites audio encoder settings */

			if (track == streamTrackIndex)
				obs_encoder_update(streamAudioEnc, settings[i]);
			if (track == vodTrackIndex)
				obs_encoder_update(streamArchiveEnc, settings[i]);
		} else {
			obs_encoder_update(streamTrack[i], settings[i]);
		}
	}
}

void AdvancedOutput::SetupOutputs()
{
	obs_encoder_set_video(videoStreaming, obs_get_video());
	if (videoRecording)
		obs_encoder_set_video(videoRecording, obs_get_video());
	for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
		obs_encoder_set_audio(streamTrack[i], obs_get_audio());
		obs_encoder_set_audio(recordTrack[i], obs_get_audio());
	}
	obs_encoder_set_audio(streamAudioEnc, obs_get_audio());
	obs_encoder_set_audio(streamArchiveEnc, obs_get_audio());

	SetupStreaming();

	if (ffmpegOutput)
		SetupFFmpeg();
	else
		SetupRecording();
}

int AdvancedOutput::GetAudioBitrate(size_t i, const char *id) const
{
	/* The read is the shared one (audio-encoders.hpp): the definitions pane names this exact number on the
	 * row that mirrors a profile audio track, and a second spelling here would let the row and the encoder
	 * disagree about what a track costs (AGENTS 9.14: one mechanism per computation). */
	return ProfileTrackAudioBitrate(main->Config(), i, id);
}

/* The VOD copy of one mix, retired here.
 *
 * This pair used to answer the question for the handler's own connection from the profile-wide [AdvOut]
 * keys: VodTrackMixerIdx() decided "is there a copy", and SetupVodTrack() attached the profile's
 * streamArchiveEnc at wire index 1. Two things were wrong with that once a destination carries a card of
 * its own. The rule was the profile's, so a card that named a VOD track - or refused one - was answered by
 * a number on another page (AGENTS 9.1). And the slot was the constant 1, which is the wire position of the
 * SECOND mix the moment a connection carries two: the copy overwrote that mix and the mix never went up.
 *
 * Both questions now have one home: StreamingDestinations::vodTrackMixerIdx(id) answers "which mix is
 * copied, and is there a copy at all" per destination (the service's support, the card's own key with the
 * profile's behind it, the developer switch for a hand-typed endpoint, and a range guard - the comparison
 * here let an index the profile never wrote through as `0 - 1` of a signed int into a std::optional<size_t>,
 * which is a mixer of SIZE_MAX), and AdvancedOutput::AttachStreamEncoders attaches it after the tracks the
 * connection carries. The keys stay read - the advanced Output page is their surface for a profile-wide
 * answer, and a card that wrote nothing follows them (AGENTS 9.11). */

/* S0: the encode cost of the whole fan-out, stated once every destination's session has been prepared.
 *
 * A multitrack-video destination encodes the ladder it was handed: one encoder object per video rendition,
 * and an object is what a hardware encoder opens a session on - so a five-rendition ladder is five encode sessions,
 * and N destinations with a ladder of their own pay N times that. The adapter's concurrent-session cap applies
 * to the sum, and the sum was nowhere in the log: measured 2026-11-23, three Twitch cards with a five-rendition
 * ladder each asked for 15 sessions on an adapter that grants 12, the third destination died at
 * NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY ("Too many concurrent sessions"), and the arithmetic was readable only by
 * counting NVENC init blocks in a text editor.
 *
 * Renditions shared between destinations (the encoder pool) are counted once, which is why the line separates the
 * objects it created from the objects it joined. */
static void LogMultitrackEncoderBudget(OBSBasic *main, const std::vector<std::string> &ids)
{
	if (!main)
		return;

	size_t video = 0;
	size_t audio = 0;
	size_t prepared = 0;
	size_t distinctTotal = 0;
	std::map<std::string, size_t> objectsBySet; // pool key -> encoder objects of that set

	for (const std::string &id : ids) {
		StreamDestinationRuntime *runtime = main->RuntimeForId(id);
		if (!runtime || !runtime->multitrackSession)
			continue;
		const MultitrackVideoOutput::EncoderBudget budget = runtime->multitrackSession->GetEncoderBudget();
		if (!budget.video && !budget.audio)
			continue;
		video += budget.video;
		audio += budget.audio;
		prepared++;
		/* S1: several destinations that encode the same ladder shape share one set of encoder objects, so
		 * the set is counted once here. `video + audio` is what the fan-out named before sharing; the sum
		 * over distinct sets is what the adapter's concurrent-session cap is spent against, and the
		 * difference is what the pool saved. */
		for (const auto &set : budget.sets)
			objectsBySet[set.key] = set.objects;
	}

	if (!video && !audio)
		return;

	const size_t total = video + audio;
	for (const auto &entry : objectsBySet)
		distinctTotal += entry.second;
	const size_t shared = total > distinctTotal ? total - distinctTotal : 0;

	if (shared) {
		blog(LOG_INFO,
		     "multitrack-video fan-out: %zu destination(s) name %zu video and %zu audio encoder object(s) "
		     "= %zu encode session(s) before sharing; they encode %zu distinct rendition set(s), so this "
		     "session runs %zu encode session(s) - %zu object(s) are encoded once and uploaded by several "
		     "connections. A hardware encoder caps concurrent sessions against that sum.",
		     prepared, video, audio, total, objectsBySet.size(), distinctTotal, shared);
	} else {
		blog(LOG_INFO,
		     "multitrack-video fan-out: %zu destination(s) pay for %zu video and %zu audio encoder object(s) "
		     "= %zu encode session(s) for this session; no two destinations encode the same ladder shape, so "
		     "nothing is shared. A hardware encoder caps concurrent sessions, and each video rendition of a "
		     "ladder is one of them",
		     prepared, video, audio, total);
	}
}

std::shared_future<void> AdvancedOutput::SetupStreaming(obs_service_t *service,
							SetupStreamingContinuation_t continuation)
{
	primaryRefused = false;

	/* A new session starts from a clean group state: whatever the previous session's stop signals have
	 * reported by now, nothing of its encoder objects may survive into this one. */
	DestroyAllSharedGroups();

	if (!useStreamEncoder || (!ffmpegOutput && !obs_output_active(fileOutput))) {
		UpdateStreamSettings();
	}

	UpdateAudioSettings();

	if (!Active())
		SetupOutputs();

	Auth *auth = main->GetAuth();
	if (auth)
		auth->OnStreamConfig();

	/* --------------------- */

	const char *type = GetStreamOutputType(service);
	if (!type) {
		continuation(false);
		return StartMultitrackVideoStreamingGuard::MakeReadyFuture();
	}

	auto handle_multitrack_video_result = [=](std::optional<bool> multitrackVideoResult) {
		if (multitrackVideoResult.has_value())
			return multitrackVideoResult.value();

		/* XXX: this is messy and disgusting and should be refactored */
		if (outputType != type) {
			streamDelayStarting.Disconnect();
			streamStopping.Disconnect();
			startStreaming.Disconnect();
			stopStreaming.Disconnect();

			streamOutput = obs_output_create(type, "adv_stream", nullptr, nullptr);
			if (!streamOutput) {
				blog(LOG_WARNING,
				     "Creation of stream output type '%s' "
				     "failed!",
				     type);
				return false;
			}

			streamDelayStarting.Connect(obs_output_get_signal_handler(streamOutput), "starting",
						    OBSStreamStarting, this);
			streamStopping.Connect(obs_output_get_signal_handler(streamOutput), "stopping",
					       OBSStreamStopping, this);

			startStreaming.Connect(obs_output_get_signal_handler(streamOutput), "start", OBSStartStreaming,
					       this);
			stopStreaming.Connect(obs_output_get_signal_handler(streamOutput), "stop", OBSStopStreaming,
					      this);

			outputType = type;
		}

		/* The first connection of a session is a destination like the ones behind it, so its card can ask
		 * for a picture rate of its own too. It gets a second encoder rather than a retuned shared one,
		 * because every destination without an override is fed by the shared encoder and must keep
		 * uploading what the profile says.
		 *
		 * This runs only on the plain-output path: a multitrack-video session returns from its own
		 * result handler above and never reaches here, so no encoder is created for a connection the
		 * ingest negotiated by itself. If building one fails the session still starts on the shared
		 * encoder with the reason in the log - failing a whole session over an optional override of the
		 * first connection is worse than a session that says what it actually uploaded. */
		primaryVideoEncoder = nullptr;
		/* B11: the primary connection's extra slots go back with it - the wrappers release, and the
		 * group bookkeeping is released by ReleaseSharedGroupConsumer on the slot-qualified keys. */
		primaryExtraVideoEncoders.clear();
		if (const StreamDestinationRuntime *primary = main->PrimaryRuntime(); primary && !primary->id.empty()) {
			DestinationEncoderResolution resolution =
				ResolveDestinationEncoder(primary->id, primary->name, service);
			if (!resolution.ok) {
				/* A broken reference is not an optional override: starting this connection on the
				 * shared encoder would silently encode something the card did not configure. The
				 * refusal stays with this destination, though - its output is never started and its
				 * runtime goes back to stopped, while the rest of the session goes up on its own
				 * outputs. Only a session with nothing left in it fails (StartStreaming). */
				blog(LOG_WARNING, "streaming destination '%s' not started: %s", primary->name.c_str(),
				     resolution.refusal.c_str());
				primaryRefused = true;
				if (StreamDestinationRuntime *refused = main->RuntimeForId(primary->id)) {
					refused->state = StreamDestinationRuntime::State::Stopped;
					refused->output = nullptr;
					refused->service = nullptr;
					refused->encoderGroupId.clear();
				}
			} else {
				SetRuntimeEncoderGroup(primary->id, resolution);
				/* Every destination acquires its own slot encoders: the resolver refuses a card
				 * that names no definition, so a resolution that reached here always names an
				 * encoder - the ok test is the belt, not a branch with a second half (AGENTS 9.13). */
				if (resolution.ok) {
					/* B11: the whole slot list, so a card that names two video defs uploads
					 * two video tracks on this one connection. */
					auto primary_encoders =
						AcquireSlotEncoders(resolution, primary->id, primary->name);
					if (primary_encoders.empty())
						return false;
					primaryVideoEncoder = primary_encoders[0];
					primaryExtraVideoEncoders.assign(primary_encoders.begin() + 1,
									 primary_encoders.end());
				}
			}
		}

		AttachStreamEncoders(streamOutput, primaryVideoEncoder, {}, primaryExtraVideoEncoders);

		return true;
	};

	/* E6: multitrack video is per destination. Every enabled destination that has a ladder to ask for
	 * prepares its own session - its own instance in its own runtime entry, fed from its own service and
	 * its own ladder request parameters - and a failure refuses that destination alone, never the rest of
	 * the session. Destinations without a ladder keep the plain-connection paths: the handler's own output
	 * when they are the primary one, an extra stream otherwise.
	 *
	 * The ladder is the switch (AGENTS 9.1): what makes a session is the address the card carries - the
	 * service setting the provider ships, which is the one GoLiveAPI_Network.cpp dials - or, in developer
	 * mode, a hand-authored ladder file of the destination's own, or the profile's ladder document.
	 *
	 * Above that gate sits the card's "Enable GoLive API" tick, per destination: [Stream-<id>]
	 * EnableMultitrackVideo, the key this list used to be gated by. It is read again because the checkbox
	 * that writes it exists again, and it defaults to on, so a destination whose card never touched the
	 * tick answers exactly as the ladder alone did - the address stays the switch for every profile that
	 * predates the checkbox. What the tick is not is **global**: one bool across a page of destinations
	 * cannot name the several ladders the page asks for, which is the shape the launch-time override was
	 * removed for. The ladder's video-track count is what decides how many tracks go on the
	 * wire, and a provider that stays silent through the retries refuses the connection - the
	 * plain-settings fallback that used to answer here was removed on the user's call of 2026-12-17
	 * (MultitrackVideoOutput.cpp retries the request; the refusal is spoken below). */
	const StreamingDestinations &destinations = main->Destinations();
	const bool developer_mode = MultitrackVideoDeveloperModeEnabled();

	std::vector<std::string> multitrackIds;
	for (const auto &dest : destinations.destinations()) {
		if (!dest.enabled)
			continue;
		if (!destinations.hasMultitrackLadder(dest.id, developer_mode)) {
			/* Name the tick, and name it only where it changed the outcome. A destination that carries a
			 * ladder whose card switched the API off made a decision the stream obeys, and a plain publish
			 * that reads like a refused fetch sends the next reader hunting for a provider answer that was
			 * never asked (AGENTS 9.11: the session has to be readable from its log). A destination with
			 * no ladder at all needs no line: that is what a plain stream looks like, every run. */
			if (!destinations.multitrackEnabled(dest.id) &&
			    destinations.multitrackLadderSourcePresent(dest.id, developer_mode))
				blog(LOG_INFO,
				     "streaming destination '%s': a plain connection - the GoLive API is switched off "
				     "on its card, its ladder is not asked",
				     dest.name.c_str());
			continue;
		}

		/* Name the decision in the session log: the address is the thing the card was filled in
		 * with, a ladder document says so by its own name, and a session that fetches nothing (a
		 * ladder file) says that too. Three sources, one line, so a run never has to be guessed at. */
		const std::string address = destinations.multitrackLadderAddress(dest.id);
		const std::string document = destinations.multitrackLadderDocument(dest.id);
		std::string ladder = address;
		if (ladder.empty())
			ladder = !document.empty() ? "the profile's own document (no provider address)"
						   : "file (no provider address)";
		blog(LOG_INFO, "streaming destination '%s': a multitrack-video session, ladder %s", dest.name.c_str(),
		     ladder.c_str());
		multitrackIds.push_back(dest.id);
	}

	if (multitrackIds.empty()) {
		continuation(handle_multitrack_video_result(std::nullopt));
		return StartMultitrackVideoStreamingGuard::MakeReadyFuture();
	}

	const StreamDestinationRuntime *primary = main->PrimaryRuntime();
	const bool primaryIsMultitrack =
		primary && std::find(multitrackIds.begin(), multitrackIds.end(), primary->id) != multitrackIds.end();

	/* The handler's own output serves the primary connection while that destination is not a
	 * multitrack-video session; a primary whose session was refused falls back to it as well. */
	if (!primaryIsMultitrack)
		handle_multitrack_video_result(std::nullopt);

	/* The guard completes the returned future when it dies, so it has to outlive every session's done
	 * callback: each callback keeps a copy of it, and the last one to run drops the final reference, which
	 * is what completes the setup. */
	auto guard = std::make_shared<StartMultitrackVideoStreamingGuard>();
	auto remaining = std::make_shared<size_t>(multitrackIds.size());
	/* The ids, for the last callback to read: the budget line states what the whole fan-out costs, and it
	 * can only be written once every session has answered. */
	auto preparedIds = std::make_shared<std::vector<std::string>>(multitrackIds);
	/* Named into a local, because a lambda capture list cannot name the member `main` (it is `this->main`),
	 * and the budget line asks the app for the runtimes of the destinations that just answered. */
	OBSBasic *owner = main;
	for (const std::string &destId : multitrackIds) {
		/* This destination is now answered for this session: the restart of its connection must not ask
		 * its provider a second time, and "answered" is exactly the state that restart checks (see
		 * StartDestination). */
		if (StreamDestinationRuntime *entry = main->RuntimeForId(destId))
			entry->multitrackPrepared = true;

		PrepareMultitrackSession(destId, [this, alive = alive, continuation, primary, remaining, guard, destId,
						  preparedIds, owner](bool prepared) mutable {
			/* The answer lands on the GUI thread seconds after the request; the handler was retired in that window; the token is held BY VALUE (the capture keeps the
						 * atomic on the heap alive), so this read is safe even then and answers are dropped whole.
						 * The 2026-12-17 t100 crash in this chain had a deeper cause - the StartStreaming
						 * continuation captured its locals by reference and ran on a dead stack - fixed at its owner
						 * (finish_stream_setup, OBSBasic_Streaming.cpp); the ladder retries had widened that async
						 * window from milliseconds to seconds. The restart continuation
						 * applies this exact rule (AGENTS 9.15); the start fan-out must too. Nothing awaits
						 * the future on the way out, so dropping the answer is the whole teardown. */
			if (!alive->load())
				return;
			/* The fetch has already been retried (the provider is asked four
						  * times in all - MultitrackVideoOutput.cpp). The user's call of
						  * 2026-12-17 removed the plain-settings fallback, so a destination
						  * whose ladder did not arrive is refused, not published as a plain
						  * connection. An extra is refused by StartDestinationOutput below,
						  * which owns its runtime entry; the primary takes the refusal here,
						  * because letting handle_multitrack_video_result(std::nullopt) run
						  * would create and start the handler's own adv_stream on the
						  * profile's encoder and the profile's key - the exact state that was
						  * removed (AGENTS 9.11: a refused multitrack session must not read as
						  * a plain stream). The primaryRefused machinery is the refusal the
						  * start flow already carries: no first connection, the session lives
						  * on what came up, and a session with nothing in it fails. */
			if (!prepared) {
				blog(LOG_WARNING,
				     "streaming destination '%s' is refused: its ladder did not "
				     "arrive, and a ladder card is not published as a plain "
				     "connection",
				     destId.c_str());
				if (primary && destId == primary->id) {
					primaryRefused = true;
					if (StreamDestinationRuntime *refused = owner->RuntimeForId(destId)) {
						refused->state = StreamDestinationRuntime::State::Stopped;
						refused->output = nullptr;
						refused->service = nullptr;
						refused->encoderGroupId.clear();
					}
				}
			}
			if (--*remaining == 0) {
				LogMultitrackEncoderBudget(owner, *preparedIds);
				continuation(true);
				guard.reset();
			}
		});
	}

	return guard->GetFuture();
}

/* The one answer to "which encoder carries this destination", decided before anything is created.
 *
 * The pool's reference file decides first: a destination that names defs encodes what the defs say,
 * verbatim - no defaults from the shared encoder, no service rewrite, because every consumer of a def
 * reads the same bytes and a merged number would be a value the engine does not carry. A reference
 * that cannot be resolved refuses to start with the id named; there is no fallback to the shared
 * encoder, which would silently change what gets encoded.
 *
 * There is no second answer: a destination that names no definition is refused, naming the id. The
 * profile's stream encoder is not a track any connection can be handed (AGENTS 9.13, decision A completed
 * 2026-12-13), and the load pass gives every card a definition seeded from it - so the state this used to
 * serve, a whole connection uploading the profile's one encode while its card could neither see nor edit
 * that encoder, cannot be reached. The creation half then only builds the object the resolution names,
 * which is what keeps the two call sites - the primary connection and the fan-out - from drifting apart. */
AdvancedOutput::DestinationEncoderResolution AdvancedOutput::ResolveDestinationEncoder(const std::string &id,
										       const std::string &display_name,
										       obs_service_t *service)
{
	DestinationEncoderResolution resolution;

	const StreamingDestinations &destinations = main->Destinations();

	const EncoderRefs refs = destinations.encoderRefs(id);
	if (!refs.error.empty()) {
		resolution.ok = false;
		resolution.refusal = "its encoder references cannot be read: " + refs.error;
		return resolution;
	}
	if (refs.present && !refs.video.empty()) {
		const EncoderPool &pool = destinations.encoderPool();
		if (!pool.usable()) {
			resolution.ok = false;
			resolution.refusal = "the encoder pool is unusable: " + pool.loadError();
			return resolution;
		}

		std::vector<const EncoderDef *> videoDefs;
		std::vector<const EncoderDef *> audioDefs;
		std::string error;
		if (!EncoderPool::resolve(pool, refs, &videoDefs, &audioDefs, &error)) {
			resolution.ok = false;
			resolution.refusal = std::move(error);
			return resolution;
		}

		/* One def, one resolution - the plugin-availability check (E4), the settings object, the bitrate,
		 * and the rate-control warning (E4's second half). Every video slot of the destination runs
		 * through it, so a def that names a codec no plugin provides refuses the connection naming that
		 * def, and a non-bitrate rate control says so per slot. */
		/* The session's answer for this destination, read once: the controls wrote a choice into the
		 * runtime, and a destination that is not (yet) represented by one has made none - which leaves
		 * the definitions' own authorship in force. */
		const std::optional<bool> liveShapeChoice =
			main->RuntimeForId(id) ? main->RuntimeForId(id)->liveShapeArmed : std::nullopt;

		auto resolve_def = [&](const EncoderDef &def, DestinationEncoderResolution &res, int slot) {
			const std::string what = slot == 0 ? "its encoder"
							   : "its encoder in video slot " + std::to_string(slot + 1);
			res.encoderId = def.type;
			res.defId = def.id;
			/* B1: the def's rendition shape rides to the creation half, which is where an
			 * encoder object exists to apply it to. The resolver read the def; it does not own
			 * the encoder, and the shape must not be re-derived from the file later.
			 *
			 * The live picture override is read here, not in the creation half: this is the one
			 * place that answers "which encoder carries this destination", so the choice a person
			 * made at the controls (runtime->liveShapeArmed) and, when nobody made one, the card's
			 * own authorship (EncoderDef::liveShapeOverride) decide which of the definition's two
			 * picture halves the connection is built with - and a destination restarted inside a
			 * live session keeps the picture the user picked (AGENTS 9.14: the number the user
			 * edits is the number that runs, whichever path produces the encoder). */
			const bool liveShape = LiveShapeArmedForDef(liveShapeChoice, def);
			res.shape = liveShape ? EncoderShapeRequest::fromLiveDef(def)
					      : EncoderShapeRequest::fromDef(def);
			res.shapeFromLiveOverride = liveShape;

			/* E4: the encoder plugin must be registered on this machine - a def that names a codec no
			 * plugin provides is impossible, and starting would fail with an obscure create error.
			 * Refuse here, naming the codec, so the user knows what to fix. */
			if (!EncoderAvailable(def.type.c_str())) {
				res.ok = false;
				res.refusal = "encoder def '" + def.id + "' names encoder type '" + def.type +
					      "' which is not available on this system";
				return;
			}

			res.settings = EncoderPool::settingsData(def);
			if (!res.settings) {
				res.ok = false;
				res.refusal = "encoder def '" + def.id + "' carries no settings object";
				return;
			}

			/* The live pair can move this encoder between the definition's two pictures, and an NVENC
			 * session reserves its buffers when it is initialised: created without headroom it cannot
			 * grow, and the bigger half then dies in the driver rather than switching. Asked for here,
			 * before the object exists, because the create settings are the one place the plugin reads
			 * the two keys from (EncoderShapeWriteResizeHeadroom). */
			EncoderShapeWriteResizeHeadroom(res.settings, def, liveShape);

			const long long bitrate = obs_data_get_int(res.settings, "bitrate");
			res.requestedKbps = bitrate > 0 ? bitrate : 0;

			/* E4: a bitrate says nothing to a rate control that is not bitrate-driven (CQP, IQ, CRF...);
			 * the number is still written and the card still shows it, so the log has to explain. */
			const char *rate_control = obs_data_get_string(res.settings, "rate_control");
			if (rate_control && *rate_control && astrcmpi(rate_control, "CBR") != 0 &&
			    astrcmpi(rate_control, "VBR") != 0 && astrcmpi(rate_control, "ABR") != 0) {
				std::string warning = "streaming destination '" + display_name + "': " + what +
						      " uses rate control '" + std::string(rate_control) +
						      "', so its " + std::to_string(res.requestedKbps) +
						      " kb/s does not mean what a CBR/VBR/ABR encoder's does";
				blog(LOG_WARNING, "%s", warning.c_str());
				res.warnings.push_back(std::move(warning));
			}

			/* R3's promise, kept on the path that carries a definition: which ceiling THIS
			 * destination's service states, printed whether or not it states one. The sentence used
			 * to exist only for a card that named no definition, so three cases that name a def were
			 * matching the profile's shared encoder's line (UpdateStreamSettings) and calling it the
			 * destination's - the consumer of the value was never the one printing it (AGENTS 9.14,
			 * 9.20). */
			if (service) {
				int maxVideoBitrate = 0;
				int maxAudioBitrate = 0;
				obs_service_get_max_bitrate(service, &maxVideoBitrate, &maxAudioBitrate);
				const std::string limit = maxVideoBitrate > 0 ? std::to_string(maxVideoBitrate)
									      : "none";
				std::string warning = "streaming destination '" + display_name +
						      "': its service advises <= " + limit +
						      " kb/s (configured: " + std::to_string(res.requestedKbps) +
						      " kb/s; encoded as-is)";
				blog(LOG_INFO, "%s", warning.c_str());
				res.warnings.push_back(std::move(warning));
			}

			/* E12's other half on this path: the def's own settings and THIS card's network choice,
			 * never the profile's switch (once a card can decide the group, the profile's value says
			 * nothing about this connection). */
			const StreamingDestinations::NetworkPolicy network = main->Destinations().networkPolicy(id);
			if (network.dynamic_bitrate && strstr(def.type.c_str(), "nvenc") != nullptr) {
				std::string warning =
					"streaming destination '" + display_name + "': dynamic bitrate is on (" +
					std::string(network.overridden ? "the destination card decides it"
								       : "Settings > Advanced > Network decides it") +
					") and its encoder is NVENC - dynamic bitrate works best with "
					"lookahead disabled, but the configured settings are left as-is";
				blog(LOG_WARNING, "%s", warning.c_str());
				res.warnings.push_back(std::move(warning));
			}
		};

		resolve_def(*videoDefs[0], resolution, 0);
		if (!resolution.ok)
			return resolution;

		/* B11: the slots past the first are wired, not warned about. A slot that cannot be resolved
		 * refuses the whole destination - half the video tracks the card named is not a connection the
		 * card configured, and a silent drop to slot 0 is the shape §9.11 forbids. The slot rides in the
		 * def id, which is the group key: one def on two slots is two encoder objects and two encode
		 * passes (StreamingDestinations::encoderUse says so), while two cards naming one def still share
		 * one object (E2). */
		for (size_t slot = 1; slot < videoDefs.size(); slot++) {
			DestinationEncoderResolution extra;
			resolve_def(*videoDefs[slot], extra, static_cast<int>(slot));
			if (!extra.ok) {
				resolution.ok = false;
				resolution.refusal = "video slot " + std::to_string(slot + 1) + ": " + extra.refusal;
				resolution.warnings.insert(resolution.warnings.end(), extra.warnings.begin(),
							   extra.warnings.end());
				return resolution;
			}
			resolution.warnings.insert(resolution.warnings.end(), extra.warnings.begin(),
						   extra.warnings.end());
			extra.defId = videoDefs[slot]->id + "#" + std::to_string(slot + 1);
			resolution.extraSlots.push_back(std::move(extra));
		}
		return resolution;
	}

	/* No video definition to encode on. Three states reach here and each has to say which it is:
	 * (a) a **ladder** card on the plain branch - the multitrack connection returned earlier with the
	 *     session's own encoders, so the renditions its provider sent cannot be uploaded from here. This
	 *     card owns no video track on purpose (AGENTS 9.13's floor is the wire), so the sentence names the
	 *     renditions and the two ways out, rather than telling the user to do the thing the card cannot do;
	 * (b) a reference file this OBS cannot read, which the load pass refuses to rewrite;
	 * (c) a card the load pass could not seed because [AdvOut] Encoder names no codec.
	 * None of them is a reason to fall back: the old shape ran this connection on the profile's one
	 * stream encoder, a bargain the card could neither see nor edit, which is what decision A retired
	 * (AGENTS 9.13). A connection the user configured is never silently encoded on something else
	 * (AGENTS 9.14), and the session stays readable from its log (AGENTS 9.11). */
	resolution.ok = false;
	const EncoderPool &pool = destinations.encoderPool();
	if (const size_t renditions = destinations.ladderVideoTrackCount(id, MultitrackVideoDeveloperModeEnabled());
	    renditions > 0)
		resolution.refusal = "names no video definition while its provider ladder carries " +
				     std::to_string(renditions) +
				     " video rendition(s). A multitrack connection would upload those; this is"
				     " a plain one, which cannot - give the card a video track of its own, or"
				     " start it with its Go-Live API connected";
	else if (!pool.usable())
		resolution.refusal = "names no video definition, and its encoder pool cannot be read (" +
				     pool.loadError() + "), so none could be given to it";
	else
		resolution.refusal = "names no video definition: every streaming destination encodes on a definition"
				     " of its own (the profile's stream encoder is a seed and the downgrade mirror,"
				     " not a track)";
	blog(LOG_WARNING, "streaming destination '%s': %s", display_name.c_str(), resolution.refusal.c_str());
	return resolution;
}

/* Record which encoder group feeds this destination - "adv_stream_<id>", per the runtime's contract - at the
 * moment the resolution is made, so the Q25 sharing rules and consumer counting can read it before the
 * connection is up. There is no "shared" group any more: no connection is fed by the profile's stream encoder
 * (AGENTS 9.13), so the name that used to answer that state is gone rather than left as a string nothing
 * produces. */
void AdvancedOutput::SetRuntimeEncoderGroup(const std::string &id, const DestinationEncoderResolution &resolution)
{
	if (StreamDestinationRuntime *runtime = main->RuntimeForId(id)) {
		runtime->encoderGroupId = "adv_stream_" + id;
		runtime->encoderName = resolution.encoderId;
		runtime->appliedKbps = resolution.requestedKbps;
	}
}

namespace {

/* Which half of the definition the picture a destination was BUILT with comes from. The description
 * ApplyEncoderShapeSize prints carries size, rate and filter only, so a session log that reads
 * "encoding 960x540 at 30 fps" does not say whether the card's normal rescale row or its live-override row
 * asked for those numbers - and the two are pictures a person chose on purpose, different in every byte they
 * upload. A run therefore has to be readable from its log without opening the code that made it (AGENTS 9.11:
 * the log names which source armed the behaviour). Said only where a definition really named the shape: the
 * legacy path without a def runs the profile's settings and has no half to name - and that is the only path
 * that reaches CreateDestinationVideoEncoder, which is why its own sentence carries no such clause. */
const char *shapeHalfPhrase(const std::string &defId, bool fromLiveOverride)
{
	if (defId.empty())
		return "";
	return fromLiveOverride ? "; the picture comes from the definition's override row"
				: "; the picture comes from the definition's own rescale row";
}

} // namespace

/* The creation half of the resolver: build the encoder object a DestinationOwn resolution names and
 * configure it the way the shared one is configured. The starting point is the profile's stream-encoder
 * settings - the same codec, the same defaults, the same scaling and frame-rate divisor - with the
 * destination's number already in place, and the limits applied are those of the service *this*
 * destination uploads to, which is what a per-destination endpoint makes possible: a Twitch card gets
 * Twitch's ceiling, an SRT card none at all.
 *
 * Every destination of the session comes through here, so one card's number cannot change what another
 * connection sends. That is the whole shape of the sharing rule: one encoder per distinct definition, not one
 * per connection - and no connection is ever fed by the profile's own stream encoder (AGENTS 9.13). */
OBSEncoder AdvancedOutput::CreateDestinationVideoEncoder(const DestinationEncoderResolution &resolution,
							 const std::string &id, const std::string &display_name)
{
	if (resolution.encoderId.empty()) {
		blog(LOG_WARNING, "streaming destination '%s': no encoder of its own was resolved",
		     display_name.c_str());
		return nullptr;
	}

	OBSData settings = resolution.settings;
	/* The streaming tab's central keyframe interval wins over the def's and the plugin's: the grid is what
	 * encoder sharing keys on, so one value for the whole session is what lets two destinations on the same
	 * shape share one encode (EncoderPool.hpp). */
	ApplyStreamingKeyframeInterval(settings, StreamingKeyframeIntervalSec(main->Config()));

	/* The object name is what the stats table calls the row, and the id is what survives renames - the
	 * display name is not, so the row stays comparable across sessions. */
	const std::string name = "adv_stream_" + id;

	OBSEncoder encoder = obs_video_encoder_create(resolution.encoderId.c_str(), name.c_str(), settings, nullptr);
	if (!encoder) {
		blog(LOG_WARNING, "streaming destination '%s': creating its own video encoder (%s) failed",
		     display_name.c_str(), resolution.encoderId.c_str());
		return nullptr;
	}
	obs_encoder_release(encoder); /* the create reference; the wrapper holds the assignment's own */

	/* Same order as UpdateStreamSettings(): the divisor goes in before the settings update, so the encoder
	 * backends see the effective frame rate in the same pass. */
	/* No divisor from the profile: the retired [AdvOut] StreamFpsDivisor is not read here. A def that
	 * names a frame rate divides the session's, the way a ladder row does; one arithmetic for both
	 * paths (EncoderShapeFrameRateDivisor), and the divisor goes in before the settings update. */
	struct obs_video_info ovi;
	obs_get_video_info(&ovi);
	const uint32_t divisor = EncoderShapeFrameRateDivisor(ovi, resolution.shape);
	obs_encoder_update_frame_rate_divisor(encoder, divisor);
	obs_encoder_update(encoder, settings);

	/* B1: the def's shape is the whole request - the retired [AdvOut] rescale pair is not read here any
	 * more (EncoderShapeSource in EncoderPool.hpp). The applied size is what the log prints, so a run's
	 * shape stays readable from its log. */
	const EncoderShapeApplied shape = ApplyEncoderShapeSize(encoder, resolution.shape, ovi);
	obs_encoder_set_frame_rate_divisor(encoder, divisor);

	obs_encoder_set_video(encoder, obs_get_video());

	blog(LOG_INFO,
	     "streaming destination '%s' uploads %lld kb/s of video on its own encoder (%s), encoding %s "
	     "(frame-rate divisor %u)",
	     display_name.c_str(), resolution.requestedKbps, resolution.encoderId.c_str(), shape.description.c_str(),
	     divisor);

	return encoder;
}

/* E2: the creation half with sharing. A resolution that names a def joins the group of that def - one
 * encoder object serving every destination that names it, so two cards on one def pay for one encode
 * pass and the pool stays what it is: data, never an owner of live encoders beyond the session. The group
 * is created by its first consumer and named after that consumer's connection, the way a per-destination
 * encoder is named; later consumers join it and re-join it after a stop-and-restart without a second
 * object being built. A resolution without a def id keeps the legacy shape: an encoder of its own. */
OBSEncoder AdvancedOutput::AcquireSharedEncoder(const DestinationEncoderResolution &resolution, const std::string &id,
						const std::string &display_name)
{
	if (resolution.defId.empty())
		return CreateDestinationVideoEncoder(resolution, id, display_name);

	auto [it, created] = sharedGroups_.try_emplace(resolution.defId);
	SharedEncoderGroup &group = it->second;

	if (created) {
		OBSData settings = resolution.settings;
		/* The central interval applies to the shared group's encoder as well, and `group.keyintSec`
		 * below then records the value the group really encodes - the number the live-apply refusal
		 * compares a def against (OBSBasicSettings_Destinations.cpp). */
		ApplyStreamingKeyframeInterval(settings, StreamingKeyframeIntervalSec(main->Config()));
		const std::string name = "adv_stream_" + id;
		OBSEncoder encoder =
			obs_video_encoder_create(resolution.encoderId.c_str(), name.c_str(), settings, nullptr);
		if (!encoder) {
			blog(LOG_WARNING,
			     "streaming destination '%s': creating the shared encoder of def '%s' (%s) failed",
			     display_name.c_str(), resolution.defId.c_str(), resolution.encoderId.c_str());
			sharedGroups_.erase(it);
			return nullptr;
		}
		obs_encoder_release(encoder); /* the create reference; the group member holds its own */

		/* Same order as UpdateStreamSettings(): the divisor goes in before the settings update, so the
		 * encoder backends see the effective frame rate in the same pass. B1: a def that names a frame
		 * rate divides the session's, by the multitrack path's arithmetic kept in one function
		 * (EncoderShapeFrameRateDivisor), so the divisor settles before the update and the shape is
		 * applied right after it. */
		struct obs_video_info ovi;
		obs_get_video_info(&ovi);
		const uint32_t divisor = EncoderShapeFrameRateDivisor(ovi, resolution.shape);
		obs_encoder_update_frame_rate_divisor(encoder, divisor);
		obs_encoder_update(encoder, settings);

		/* B1: the group's encoder is the one every consumer of the def uploads on, so the shape is
		 * applied once, here, and the sharing rule makes it identical for every destination naming the
		 * def - including destinations that fetched the same rendition from their own provider. The
		 * def's shape is the whole request: the retired [AdvOut] rescale pair is not read. */
		const EncoderShapeApplied shape = ApplyEncoderShapeSize(encoder, resolution.shape, ovi);
		obs_encoder_set_frame_rate_divisor(encoder, divisor);
		obs_encoder_set_video(encoder, obs_get_video());

		group.encoder = encoder;
		group.groupName = name;
		group.keyintSec = (int)obs_data_get_int(settings, "keyint_sec");
		group.codecType = resolution.encoderId;
		group.scaledCx = shape.cx;
		group.scaledCy = shape.cy;

		blog(LOG_INFO,
		     "streaming destination '%s' starts the shared encoder group of def '%s' (%s), encoding %s "
		     "(frame-rate divisor %u): every destination naming that def uploads what this one encode "
		     "produces%s",
		     display_name.c_str(), resolution.defId.c_str(), resolution.encoderId.c_str(),
		     shape.description.c_str(), divisor,
		     shapeHalfPhrase(resolution.defId, resolution.shapeFromLiveOverride));
	}

	const bool joined = group.consumers.insert(id).second;
	blog(LOG_INFO, "streaming destination '%s' %s the shared encoder group of def '%s' (%zu consumer%s)",
	     display_name.c_str(), joined ? "joins" : "re-joins", resolution.defId.c_str(), group.consumers.size(),
	     group.consumers.size() == 1 ? "" : "s");

	/* The runtime's encoder group is the name of the object every consumer of the def uploads on - for a
	 * joining consumer that is the first consumer's connection, not its own id. */
	if (StreamDestinationRuntime *runtime = main->RuntimeForId(id))
		runtime->encoderGroupId = group.groupName;

	return OBSEncoder(group.encoder.Get());
}

/* The last consumer of a def's group going away destroys the group - and with it the encoder object,
 * because the group's member is the only standing reference (AGENTS §3b). Idempotent per destination: a
 * stop reported twice, or one that lands after the session already tore the groups down, changes nothing. */
/* B11: the whole video slot list of one destination, in wire order. Slot 0 is built under the plain id, so a
 * destination that names one slot is exactly what it was; each extra slot is built under "<id>#<slot>", which is
 * the group key, the object name and the consumer key at once - so one release by id covers every slot (see
 * ReleaseSharedGroupConsumer). A slot that cannot be built refuses the destination and hands back what was
 * already built: an encoder left registered past here is destroyed at obs_free_data(), after the encoder plugins
 * were unloaded, and libobs calls through its destroy pointer (AGENTS 3b). */
std::vector<OBSEncoder> AdvancedOutput::AcquireSlotEncoders(const DestinationEncoderResolution &resolution,
							    const std::string &id, const std::string &display_name)
{
	std::vector<OBSEncoder> encoders;
	OBSEncoder first = AcquireSharedEncoder(resolution, id, display_name);
	if (!first)
		return {};
	encoders.push_back(first);

	for (size_t slot = 0; slot < resolution.extraSlots.size(); slot++) {
		const size_t track = slot + 2; // extraSlots[0] is the connection's second video track
		const std::string slot_id = id + "#" + std::to_string(track);
		OBSEncoder extra = AcquireSharedEncoder(resolution.extraSlots[slot], slot_id, display_name);
		if (!extra) {
			ReleaseSharedGroupConsumer(id);
			blog(LOG_WARNING,
			     "streaming destination '%s': video track %zu could not be built - the destination is "
			     "refused, nothing half-wired is started",
			     display_name.c_str(), track);
			return {};
		}
		encoders.push_back(extra);
	}

	if (encoders.size() > 1)
		blog(LOG_INFO,
		     "streaming destination '%s': %zu video encoder objects for %zu video tracks on one connection",
		     display_name.c_str(), encoders.size(), encoders.size());

	return encoders;
}

void AdvancedOutput::ReleaseSharedGroupConsumer(std::string_view destId)
{
	/* B11: a destination joins under its id, and under "<id>#<track>" for every video slot past the first.
	 * The release covers both spellings, so each teardown path - the stop signal, the restart, the kill,
	 * the session stop - hands every slot back on the key it joined. That symmetry is what keeps an encoder
	 * from outliving the connection that built it, which is the §3b crash class, not a leak of memory. */
	const std::string prefix(destId);
	const std::string slot_prefix = prefix + "#";
	for (auto it = sharedGroups_.begin(); it != sharedGroups_.end();) {
		bool released = it->second.consumers.erase(prefix) > 0;
		for (auto cit = it->second.consumers.begin(); cit != it->second.consumers.end();) {
			if (cit->rfind(slot_prefix, 0) == 0) {
				cit = it->second.consumers.erase(cit);
				released = true;
			} else {
				++cit;
			}
		}
		if (released && it->second.consumers.empty()) {
			blog(LOG_INFO, "shared encoder group of def '%s' destroyed: its last consumer stopped",
			     it->first.c_str());
			it = sharedGroups_.erase(it);
		} else {
			++it;
		}
	}
}

/* The session going down takes every group with it, whatever the individual stop signals have reported by
 * then: this is the safety net that keeps an encoder object from outliving its session (and being destroyed
 * after obs_shutdown() unloaded the plugins). */
void AdvancedOutput::DestroyAllSharedGroups()
{
	for (const auto &group : sharedGroups_)
		blog(LOG_INFO, "shared encoder group of def '%s' (%s) torn down with the session", group.first.c_str(),
		     group.second.codecType.c_str());
	sharedGroups_.clear();
}

/* What the settings page compares a staged def edit against while a group is running (the E2 hard tier):
 * the values as the group's encoder was started, and the names of every destination fed by it. */
std::vector<BasicOutputHandler::SharedEncoderGroupInfo> AdvancedOutput::SharedEncoderGroups() const
{
	std::vector<BasicOutputHandler::SharedEncoderGroupInfo> out;
	for (const auto &entry : sharedGroups_) {
		BasicOutputHandler::SharedEncoderGroupInfo info;
		info.defId = entry.first;
		for (const std::string &consumerId : entry.second.consumers) {
			const StreamingDestination *dest = main->Destinations().find(consumerId);
			info.destinationNames.push_back(dest ? dest->name : consumerId);
		}
		info.keyintSec = entry.second.keyintSec;
		info.codecType = entry.second.codecType;
		info.scaledCx = entry.second.scaledCx;
		info.scaledCy = entry.second.scaledCy;
		out.push_back(std::move(info));
	}
	return out;
}

/* Attach the streaming encoders to one connection's output: the same audio mix for every connection of the
 * session, a multitrack service getting its per-mix tracks, and the video encoder this connection was given -
 * the profile's shared one when the caller has nothing of its own. Both the handler's own output and the
 * destination outputs are wired through here, so a connection can only differ where the model says it does. */
/* The audio encoder one destination owns (see the declaration): created on first need with the mixer the
 * card named, kept by that destination's runtime, and attached by AttachStreamEncoders. `vod` picks the
 * runtime member, so a destination's single-mix encoder and its VOD copy stay separate objects.
 *
 * Created into an auto-release wrapper and handed over, never assigned from the create call (AGENTS 3b): the
 * wrapper addrefs on assignment, so a create result assigned straight into the member leaks the create
 * reference - and a leaked encoder stays registered into obs_free_data(), which runs after the encoder
 * plugins were unloaded. That is the OBS-quit crash, not a style preference.
 *
 * The encoder takes the profile's own bitrate for THAT mix: the shared streamTrack[i]/streamAudioEnc carry
 * the profile's numbers, so an encoder of one destination's own starts from the number the same profile
 * states for the mix it uploads, not from the plugin's default. There is no per-destination number to
 * override it with any more - E5 was retired with the card's audio tick (2026-12-15). */
obs_encoder_t *AdvancedOutput::EnsureDestinationAudioEncoder(const std::string &destId, int mixer_idx, bool vod)
{
	StreamDestinationRuntime *runtime = main->RuntimeForId(destId);
	if (!runtime)
		return nullptr;

	OBSEncoder &slot = vod ? runtime->ownVodEnc : runtime->ownAudioEnc;
	if (slot)
		return slot;

	const char *audioEncoderId = config_get_string(main->Config(), "AdvOut", "AudioEncoder");
	if (!audioEncoderId || !*audioEncoderId)
		return nullptr;

	char name[96];
	snprintf(name, sizeof(name), vod ? "adv_stream_vod_%s" : "adv_stream_audio_%s", destId.c_str());

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_int(settings, "bitrate", GetAudioBitrate(static_cast<size_t>(mixer_idx - 1), audioEncoderId));

	OBSEncoderAutoRelease created =
		obs_audio_encoder_create(audioEncoderId, name, settings, mixer_idx - 1, nullptr);
	if (!created) {
		blog(LOG_WARNING,
		     "streaming destination '%s': no audio encoder of its own on mix %d - the connection "
		     "uploads the profile's shared audio",
		     destId.c_str(), mixer_idx);
		return nullptr;
	}

	obs_encoder_set_audio(created, obs_get_audio());
	slot = created;
	blog(LOG_INFO, "streaming destination '%s': owns %s audio encoder '%s' on mix %d", destId.c_str(),
	     vod ? "its VOD-copy" : "its", name, mixer_idx);
	return slot.Get();
}

void AdvancedOutput::AttachStreamEncoders(obs_output_t *output, obs_encoder_t *videoEncoder, const std::string &destId,
					  const std::vector<OBSEncoder> &extraVideoEncoders)
{
	obs_encoder_t *video = videoEncoder ? videoEncoder : videoStreaming.Get();
	obs_output_set_video_encoder(output, video);
	/* B11: the destination's further video slots ride the same connection at their own indices - the wire
	 * takes them (the fork's rtmp output keeps video_header[]/video_codec[] per index, and a multitrack
	 * ladder's several renditions are published that way today); what was missing was the plain fan-out
	 * handing it more than index 0. */
	for (size_t slot = 0; slot < extraVideoEncoders.size(); slot++) {
		if (extraVideoEncoders[slot])
			obs_output_set_video_encoder2(output, extraVideoEncoders[slot].Get(), slot + 1);
	}

	/* Whose audio this connection carries: the card's answer, with the profile's [AdvOut] values behind
	 * it (StreamingDestinations::audioTrackSelection). The primary connection arrives with no destId -
	 * its card is the one the runtime names - so the same question is asked of that id, and a session
	 * whose first card chose mixes is wired from its own card, not from a page the user is not looking
	 * at (AGENTS 9.1: the value lives at the scope the UI exposes it, and the engine reads that scope).
	 * The profile's own numbers stay the answer for a destination that wrote none, which is every
	 * profile that never saw this row. */
	StreamingDestinations &dests = main->Destinations();
	std::string audio_owner = destId;
	if (audio_owner.empty()) {
		if (const StreamDestinationRuntime *primary = main->PrimaryRuntime())
			audio_owner = primary->id;
	}

	const int profile_mixer = (int)config_get_int(main->Config(), "AdvOut", "TrackIndex");
	const int profile_vod = (int)config_get_int(main->Config(), "AdvOut", "VodTrackIndex");
	unsigned mixes = (unsigned)config_get_int(main->Config(), "AdvOut", "StreamMultiTrackAudioMixes");
	int mixer = profile_mixer;
	int vod = 0;
	if (!audio_owner.empty()) {
		mixer = dests.audioTrackMixerIdx(audio_owner);
		mixes = dests.audioTrackMask(audio_owner);
		/* The copy the card asks for: 0 for "no copy" - the service takes none, the box is off, the
		 * copy is of a mix that is already going up, the index is out of range. */
		vod = dests.vodTrackMixerIdx(audio_owner);
	}
	if (mixer < 1 || mixer > MAX_AUDIO_MIXES)
		mixer = 1;

	/* E5: per-destination audio - when the card's audio bitrate override is set, this destination gets an
	 * audio encoder of its own with the overridden bitrate, so it never changes what another destination
	 * uploads. The same "of its own" answer is what a card needs when it names a MIXER the profile's
	 * shared encoder is not fed from - streamAudioEnc and streamTrack[i] are one mixer each, created at
	 * handler setup, and cannot be re-pointed per connection.
	 *
	 * The encoder is created where a single track is actually attached (below), not here: a card that
	 * carries a mix list of several tracks uploads the shared per-mix encoders of those mixes, and
	 * creating an encoder this connection never attaches costs an encoder object, a name in the stats
	 * table and a `were remaining` risk at teardown for nothing.
	 *
	 * The mixer the card named is what an encoder of its own is fed: streamAudioEnc and streamTrack[i]
	 * are created on one mixer each at handler setup and cannot be re-pointed per connection, so a card
	 * that names a mixer the profile's shared encoders do not carry needs an object of its own - and
	 * that is now the only reason one exists. The per-destination audio bitrate override that used to
	 * force it is retired (2026-12-15, the user's call): every connection uploads the profile's number
	 * for the mix it carries. */

	/* The tracks go up per connection, so the rule is read per connection: the endpoint this output
	 * publishes to decides how many audio mixes it can carry, and the profile's service decides nothing
	 * for a card that owns an endpoint of its own. A WHIP destination is the case the rule answers for -
	 * one audio section - while an RTMP destination of the same session gets its selected mixes. */
	std::string protocol_owner;
	const char *protocol = nullptr;
	/* Borrowed, not wrapped. obs_output_get_service() hands out the output's service **without addrefing**
	 * (libobs/obs-output.c: `output->service = service` in obs_output_set_service, and the getter returns
	 * that pointer), so an auto-release wrapper on it drops a reference nobody took - the rule the profile
	 * service below obeys, applied here. Measured: every connection start released one reference of the
	 * primary connection's service, and a rapid start/stop cycle freed it while the handler's member still
	 * pointed at it, so the next start died in that member's assignment - obs_service_release on freed memory
	 * (t13 and t16, Crash 2026-11-23 16-28-35, reproduced on the tree before the encoder-sharing work). */
	obs_service_t *output_service = obs_output_get_service(output);
	if (output_service)
		protocol = obs_service_get_protocol(output_service);
	if (!protocol && !destId.empty()) {
		/* Owned here, not inside the branch: a pointer into a string that leaves the scope is the
		 * kind of bug the compiler does not see. */
		protocol_owner = main->Destinations().serviceProtocol(destId);
		if (!protocol_owner.empty())
			protocol = protocol_owner.c_str();
	}
	/* The primary connection is wired before its service reaches the output, so the profile's service
	 * answers for it - and a card that owns an endpoint of its own was answered above, from its own.
	 * Borrowed, not wrapped: OBSBasic::GetService() hands out the service it owns without addrefing
	 * (see allowsMultiTrack()), and an auto-release wrapper on that pointer drops a reference nobody
	 * took (AGENTS 3b). */
	obs_service_t *profile_service = main->GetService();
	if (!protocol && profile_service)
		protocol = obs_service_get_protocol(profile_service);
	const bool multi_audio = StreamingDestinations::protocolAllowsMultiTrackAudio(protocol);
	int idx = 0;
	const std::string audio_source = audio_owner.empty() ? std::string("(profile, no destination id)")
							     : audio_owner;

	if (!multi_audio) {
		/* The endpoint negotiates one audio section (WHIP): exactly one track goes up, and it is the
		 * mix THIS card names. The profile's shared stream encoder serves a card that asks for the
		 * profile's own mix; any other number needs an encoder of the destination's own, because
		 * streamAudioEnc is created on one mixer and cannot be re-pointed per connection. */
		obs_encoder_t *one = nullptr;
		if (!audio_owner.empty() && mixer != profile_mixer)
			one = EnsureDestinationAudioEncoder(audio_owner, mixer, false);
		obs_output_set_audio_encoder(output, one ? one : streamAudioEnc.Get(), idx++);
		/* The video slots went up regardless: an endpoint that negotiates one audio section says
		 * nothing about its video tracks, and the card's line and this one both count them. */
		blog(LOG_INFO,
		     "streaming connection '%s': %d video encoder(s), 1 audio track attached (mix %d), endpoint "
		     "protocol '%s' (the endpoint negotiates one audio section)",
		     destId.empty() ? "(primary)" : destId.c_str(), 1 + static_cast<int>(extraVideoEncoders.size()),
		     mixer, protocol ? protocol : "(none)");
		return;
	}

	if (mixes == 0) {
		/* The one-mix state - what the radio row answers, and the state of every profile whose
		 * advanced page sat on "Track N". A bitmask of 0 used to attach NO audio encoder to a
		 * multi-track endpoint, so a connection's audio depended on which page the profile had last
		 * been edited on; one track is what the number means, and it is the mix this card names. */
		obs_encoder_t *one = nullptr;
		if (!audio_owner.empty() && mixer != profile_mixer)
			one = EnsureDestinationAudioEncoder(audio_owner, mixer, false);
		obs_output_set_audio_encoder(output, one ? one : streamTrack[mixer - 1].Get(), idx++);
	} else {
		/* One track per ticked mix, in mix order: the audio reference list is positional, so the
		 * wire slot is the order this loop walks (AGENTS 9.13). */
		for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
			if ((mixes & (1u << i)) != 0)
				obs_output_set_audio_encoder(output, streamTrack[i], idx++);
		}
	}

	/* The VOD copy: one mix duplicated onto the NEXT free wire slot, after the mixes this connection
	 * carries. The profile's shared archive encoder serves a card naming the profile's own index; any
	 * other index needs a copy of its own. Attaching it at a fixed index 1 - the way the primary's path
	 * did - landed it on the slot of the second mix the moment a card carried two, and that mix was
	 * never uploaded. */
	if (vod > 0) {
		obs_encoder_t *archive = nullptr;
		if (vod == profile_vod && streamArchiveEnc)
			archive = streamArchiveEnc;
		else if (!audio_owner.empty())
			archive = EnsureDestinationAudioEncoder(audio_owner, vod, true);
		if (archive)
			obs_output_set_audio_encoder(output, archive, idx++);
	}

	/* Say what went on the wire, per connection: the count, the numbers that produced it, whose they
	 * are, and the endpoint that decided the shape. A session with several destinations on different
	 * endpoints has to be readable from its log (AGENTS 9.11), and a number the card edited is a promise
	 * this line is the witness of (AGENTS 9.14). */
	const std::string vod_text = vod > 0 ? std::to_string(vod) : std::string("none");
	/* The words of a refusal, appended after the numbers: a card that named a VOD copy and got none has
	 * to be readable from the log, because the five states that answer "no copy" look the same on the
	 * card (AGENTS 9.14, 9.11). A card that never touched the row asked for nothing, and its line says
	 * nothing extra. */
	std::string vod_note;
	if (vod == 0 && !audio_owner.empty()) {
		const std::string why = dests.vodTrackRefusal(audio_owner);
		if (!why.empty())
			vod_note = ", the card asked for a VOD copy and got none: " + why;
	}
	blog(LOG_INFO,
	     "streaming connection '%s': %d video encoder(s), %d audio track(s) attached (mix %d, mask 0x%x, "
	     "vod track %s), endpoint protocol '%s', audio answered by '%s'%s",
	     destId.empty() ? "(primary)" : destId.c_str(), 1 + static_cast<int>(extraVideoEncoders.size()), idx, mixer,
	     mixes, vod_text.c_str(), protocol ? protocol : "(none)", audio_source.c_str(), vod_note.c_str());
}

/* The five RTMP socket options of one connection, resolved through the card that owns it and written to the
 * output. See the declaration for the rules; the two worth repeating at the body:
 *
 *  - one read of StreamingDestinations::networkPolicy() feeds the update, the log line and (through the same
 *    function) the card's own display, so the three cannot disagree about which surface decided;
 *  - an RTMP output is the only endpoint that reads any of these. SRT, RIST and WHIP open their own sockets, and
 *    the plugin's branches are the authority (rtmp-stream.c's init_connect, which is also where the encoder
 *    capability and the output delay veto dynamic bitrate). Handing the keys to a non-RTMP output stays harmless
 *    exactly as it was before the cards existed - what is new is that a card can *ask* for them on such an
 *    endpoint, and a request that cannot be honoured has to be spoken rather than stored quietly (AGENTS 9.14).
 *
 * Called on a created-but-not-yet-started output: init_connect() reads these once, when the connection opens. */
void AdvancedOutput::ApplyNetworkSettings(obs_output_t *output, const std::string &destId, const std::string &destName,
					  std::optional<bool> dynBitrateOverride)
{
	if (!output)
		return;

	const StreamingDestinations::NetworkPolicy policy = main->Destinations().networkPolicy(destId);
	const bool dynBitrate = dynBitrateOverride.value_or(policy.dynamic_bitrate);

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "bind_ip", policy.bind_ip.c_str());
	obs_data_set_string(settings, "ip_family", policy.ip_family.c_str());
#ifdef _WIN32
	obs_data_set_bool(settings, "new_socket_loop_enabled", policy.network_optimizations);
	obs_data_set_bool(settings, "low_latency_mode_enabled", policy.tcp_pacing);
#endif
	obs_data_set_bool(settings, "dyn_bitrate", dynBitrate);
	obs_output_update(output, settings);

#ifdef _WIN32
	const char *optimizations = policy.network_optimizations ? "on" : "off";
	const char *pacing = policy.tcp_pacing ? "on" : "off";
#else
	/* Not a switch that is off: the plugin does not build the two loops outside Windows and forces both false,
	 * so the line says the platform has no such option rather than claiming a decision it never made. */
	const char *optimizations = "not built here";
	const char *pacing = "not built here";
#endif

	/* The connection's socket options, once per connection, naming the surface each came from. The plugin
	 * prints its own reads ("Binding to IPv4", "Dynamic bitrate enabled", "Disabling network optimizations,
	 * not compatible with RTMPS") with no destination in them, so in a fan-out they cannot be attributed - this
	 * line is what makes a session readable from its log (AGENTS 9.11). One line per connection, not one per
	 * value: the encoder-pool work already taught that a per-item line drowns the answer. */
	const char *output_id = obs_output_get_id(output);
	const bool rtmp_output = output_id && strcmp(output_id, "rtmp_output") == 0;
	/* The delay is the plugin's own silent veto (init_connect turns dbr_enabled off when the output carries
	 * one, without printing a word), so this is the only place it is said. Read from the output, not the
	 * profile: this is the number the plugin will read. */
	const bool delayed = obs_output_get_delay(output) != 0;

	std::string note;
	if (!rtmp_output)
		note = " - and no output behind this connection reads them: only an RTMP output does";
	else if (dynBitrate && delayed)
		note = " - and this output carries a streaming delay, so the RTMP plugin will run the connection "
		       "without dynamic bitrate";

	blog(LOG_INFO,
	     "streaming connection '%s': socket options from %s - bind_ip='%s' ip_family='%s' dynamic bitrate %s, "
	     "network optimizations %s, TCP pacing %s%s",
	     destName.empty() ? "(primary)" : destName.c_str(),
	     policy.overridden ? "the destination card" : "Settings > Advanced > Network", policy.bind_ip.c_str(),
	     policy.ip_family.c_str(), dynBitrate ? "on" : "off", optimizations, pacing, note.c_str());

	/* A card that asked for something this connection cannot do is a refusal, and a refusal is spoken: the card
	 * says it in its own note line, and the log has to carry the same sentence for a session being read
	 * afterwards. */
	if (policy.overridden && (!rtmp_output || (dynBitrate && delayed)))
		blog(LOG_WARNING, "streaming destination '%s': its card decides the socket options, %s",
		     destName.empty() ? "(primary)" : destName.c_str(),
		     !rtmp_output ? "but its endpoint opens its own socket and reads none of them"
				  : "but dynamic bitrate cannot run on a delayed output");
}

/* What a plain connection of the session gets: the socket options, and the delay state. Q12/Q15: libobs keeps
 * delay_active and delay_restart_refs per output, so each connection counts down on its own and one destination
 * counting down never drags the others; the delay *values* are still the profile's for all of them until
 * per-connection values exist. Reconnect values are deliberately left to the callers: the primary resolves them
 * through the profile plus the destination override (ApplyDestinationReconnect), a destination through
 * StreamingDestinations::reconnectPolicy() - folding those together belongs to the step that makes the primary
 * destination id authoritative. */
void AdvancedOutput::ApplyConnectionSettings(obs_output_t *output, const std::string &destId,
					     const std::string &destName, std::optional<bool> dynBitrateOverride)
{
	if (!output)
		return;

	const bool useDelay = config_get_bool(main->Config(), "Output", "DelayEnable");
	const int delaySec = static_cast<int>(config_get_int(main->Config(), "Output", "DelaySec"));
	const bool preserveDelay = config_get_bool(main->Config(), "Output", "DelayPreserve");
	/* The delay goes on the output first: the plugin decides dynamic bitrate from obs_output_get_delay(), and
	 * so does the line ApplyNetworkSettings prints - after the update, either would be reading a state the
	 * connection has not been given yet. */
	obs_output_set_delay(output, useDelay ? delaySec : 0, preserveDelay ? OBS_OUTPUT_DELAY_PRESERVE : 0);

	ApplyNetworkSettings(output, destId, destName, dynBitrateOverride);
}

bool AdvancedOutput::StartStreaming(obs_service_t *service)
{
	/* The first connection of a session is a destination like the ones after it, so its service is resolved the
	 * same way the fan-out resolves them - through StreamingDestinations::createService(). For a destination
	 * that still inherits the pre-multi-destination layout that reads the very service.json the Stream settings
	 * page writes, so existing profiles keep streaming to the same place; the difference is that the destination
	 * engine is now the one answering, which is what per-destination control (restart one connection, change one
	 * destination's settings while the others run) needs.
	 * The wrapper lives in the handler for the duration of the session because the runtime entry keeps a
	 * borrowed pointer to it. A destination without a readable service file falls back to the profile service,
	 * which is what this function used before. */
	const StreamDestinationRuntime *primary = main->PrimaryRuntime();
	const bool havePrimaryDestination = primary && !primary->id.empty();
	primaryConnectionService = havePrimaryDestination ? main->Destinations().createService(primary->id)
							  : OBSService();

	obs_service_t *connectionService = service;
	if (havePrimaryDestination && !primaryConnectionService)
		blog(LOG_WARNING,
		     "streaming destination '%s': no readable service file, streaming with the profile service",
		     primary->name.c_str());
	else if (havePrimaryDestination)
		connectionService = primaryConnectionService.Get();

	obs_output_set_service(streamOutput, connectionService);

	/* R1: the profile-service dependents (the shared stream encoder's settings, the audio track bitrates)
	 * resolve to the first enabled destination's service. Say so at start, naming the destination, so a
	 * harness can verify which service the session is using and the user can see why a number moved. */
	if (havePrimaryDestination && primaryConnectionService) {
		const char *serviceName = obs_service_get_name(connectionService);
		blog(LOG_INFO,
		     "streaming session: profile-service dependents resolve to destination '%s' (service '%s')",
		     primary->name.c_str(), serviceName ? serviceName : "(unnamed)");
	}

	/* Record the connection on its destination's runtime entry, the way the extras do it in
	 * StartDestinationOutput(), so the per-destination widgets, the stop/restart/kill actions and the stats
	 * rows all look at the same pair of objects for every connection of the session. */
	if (havePrimaryDestination) {
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(primary->id)) {
			runtime->service = connectionService;
			runtime->output = streamOutput;
		}
	}

	bool reconnect = config_get_bool(main->Config(), "Output", "Reconnect");
	int retryDelay = config_get_int(main->Config(), "Output", "RetryDelay");
	int maxRetries = config_get_int(main->Config(), "Output", "MaxRetries");
	/* Q14: the destination being streamed may carry its own reconnect values; a no-op when it does not. */
	main->ApplyDestinationReconnect(reconnect, retryDelay, maxRetries);
	/* Not const: MultitrackVideoOutput::HandleIncompatibleSettings() takes it by reference and may turn
	 * dynamic bitrate off for a service that cannot have it. */
	bool enableDynBitrate = config_get_bool(main->Config(), "Output", "DynamicBitrate");

	if (StreamDestinationRuntime *primary = main->PrimaryRuntime();
	    primary && primary->multitrackActive && primary->multitrackSession &&
	    !primary->multitrackSession->HandleIncompatibleSettings(main, main->Config(), connectionService,
								    enableDynBitrate)) {
		primary->multitrackActive = false;
		return false;
	}

	/* The protocol of this connection is asked where the connection's encoders are chosen -
	 * AttachStreamEncoders reads it from the output's service, then the destination's, then the
	 * profile's, in that order. It used to be answered here for one purpose only: deciding whether the
	 * profile's VOD-track encoder goes on. That decision is the card's now, and the attach is there. */

	/* The object the primary connection runs on is whatever StreamingOutput() answers with just below: for
	 * a destination whose connection is a multitrack-video session that is the session's own output, and
	 * the handler's adv_stream object takes no part in that session at all. Keep the handler's own pointer
	 * to tell the two shapes apart. */
	obs_output_t *const handlerOutput = streamOutput.Get();
	auto streamOutput = StreamingOutput(); // shadowing is sort of bad, but also convenient

	/* E6 made a destination's connection able to be a multitrack-video session, and StartDestinationOutput()
	 * wires such an extra destination's signals to the session's output and records that output in the
	 * runtime entry. The primary connection never got that treatment: its four signals were homed in
	 * SetupStreaming() on the handler's adv_stream output, which a multitrack primary never starts, so the
	 * frontend never learned the stream had begun. Measured 2026-11-23 on a real Twitch Go-Live start with a
	 * single destination: the platform showed the channel live and 'rtmp multitrack video' logged 141061
	 * frames over twenty minutes, while OBS sat at "Connecting" with a dead Stop control, no elapsed-time
	 * title, no status-bar row and no stats page - the session came down only because the app was closed.
	 * The offline twin is test/pre-gate/cases/t57-multitrack-primary-live.ps1.
	 *
	 * So home the signals on the object this start runs, on every start - a plain primary re-homes on the
	 * same output and nothing changes - and record that object as the destination's connection, which is
	 * what the status bar, the stats rows, the skull button and the restart path read. */
	RetargetPrimaryConnectionSignals(streamOutput.Get());
	primaryConnectionIsSession = (streamOutput.Get() != handlerOutput);
	if (havePrimaryDestination) {
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(primary->id))
			runtime->output = streamOutput.Get();
		blog(LOG_INFO, "streaming destination '%s': its connection is %s, and its controls follow that object",
		     primary->name.c_str(),
		     primaryConnectionIsSession ? "a multitrack-video session's output"
						: "the handler's stream output");
	}

	/* The first connection is a destination like the ones after it, so its socket options resolve through its
	 * card as well - the same read the fan-out makes in StartDestinationOutput(), which is what keeps the two
	 * halves of one session able to describe their connections differently. Dynamic bitrate is the one value
	 * the caller forces: the session's service veto above has already had its say on it, and turning it off
	 * there must not be undone by the profile read inside the policy. */
	ApplyConnectionSettings(streamOutput, havePrimaryDestination ? primary->id : std::string(),
				havePrimaryDestination ? primary->name : std::string(), enableDynBitrate);

	if (!reconnect)
		maxRetries = 0;

	obs_output_set_reconnect_settings(streamOutput, maxRetries, retryDelay);
	/* The VOD copy of one mix rides with the connection: AttachStreamEncoders attached it (and the
	 * mixes below it) at the wire slot after the tracks this connection carries, read from this
	 * destination's card. SetupVodTrack used to attach the profile's archive encoder at index 1 here -
	 * the profile's answer for a card that states its own, and a slot already held by the second mix
	 * whenever a card carries two. */

	/* When the first destination was refused its connection does not exist: the handler's output is
	 * never started and the session lives on the extra destinations that come up. A session with
	 * neither a handler connection nor any extra one fails, because there is nothing to upload. */
	bool handlerUp = false;
	if (primaryRefused) {
		blog(LOG_INFO, "streaming session starts without its first destination's connection");
	} else if (obs_output_start(streamOutput)) {
		for (auto &runtime : main->Runtimes()) {
			if (runtime.multitrackActive && runtime.multitrackSession)
				runtime.multitrackSession->StartedStreaming();
		}
		handlerUp = true;
	} else {
		for (auto &runtime : main->Runtimes())
			runtime.multitrackActive = false;

		const char *error = obs_output_get_last_error(streamOutput);
		bool hasLastError = error && *error;
		if (hasLastError)
			lastError = error;
		else
			lastError = string();

		const char *type = obs_output_get_id(streamOutput);
		blog(LOG_WARNING, "Stream output type '%s' failed to start!%s%s", type,
		     hasLastError ? "  Last Error: " : "", hasLastError ? error : "");
		return false;
	}

	const size_t extrasUp = StartExtraDestinations();
	if (!handlerUp && extrasUp == 0) {
		blog(LOG_WARNING, "streaming session not started: no destination connection came up");
		return false;
	}
	return true;
}

/* Signal handlers of the extra destination outputs. They run on the thread of the output that emitted them,
 * while everything they lead into - the runtime entries, the status bar, the tray, dialogs - belongs to the
 * GUI thread, so the report is marshalled exactly like the primary output's handlers do in
 * BasicOutputHandler.cpp. Only values are captured: an entry can be gone before the queued call runs. */
extern volatile bool streaming_active;

static void ExtraStreamStarted(void *data, calldata_t *)
{
	auto *stream = static_cast<AdvancedOutput::ExtraDestinationStream *>(data);
	OBSBasic *owner = stream->owner;
	std::string id = stream->id;

	/* The session is up as soon as any of its connections is, even when the first destination never got
	 * through: the frontend API and the status bar ask for this flag. */
	os_atomic_set_bool(&streaming_active, true);

	QMetaObject::invokeMethod(owner, [owner, id] { owner->NoteDestinationStarted(id); }, Qt::QueuedConnection);
}

static void ExtraStreamStopped(void *data, calldata_t *params)
{
	auto *stream = static_cast<AdvancedOutput::ExtraDestinationStream *>(data);
	long long code = 0;
	calldata_get_int(params, "code", &code);
	stream->stopPending = false;

	/* The reason the ingest or the socket gave, read while the output object still carries it: a destination
	 * whose failure leaves the session running is reported with it, so the user sees what dropped without a
	 * dialog in the middle of the session. */
	const char *last = stream->output ? obs_output_get_last_error(stream->output) : nullptr;
	std::string error = (last && *last) ? last : "";

	OBSBasic *owner = stream->owner;
	std::string id = stream->id;
	QMetaObject::invokeMethod(
		owner,
		[owner, id, code, error] {
			owner->NoteDestinationStopped(id, code, QT_UTF8(error.c_str()));
			/* This connection's share of its encoder group goes with it: a group whose last consumer was
			 * this destination is destroyed now, so a restart re-joins without a second object. */
			owner->ReleaseSharedGroupConsumer(id);
			/* ... and that is the point where a restart asked for while this connection was up gets its
			 * start: the group is free, the connection is down, and the settings are re-read by the start. */
			owner->ServePendingDestinationRestart(id);
		},
		Qt::QueuedConnection);
}

/* The reconnect signals of an extra destination's output: same arrangement - the handler runs on the output's
 * thread and only copies what the GUI thread needs, and the connection lives as long as the entry does. */
static void ExtraStreamReconnect(void *data, calldata_t *params)
{
	auto *stream = static_cast<AdvancedOutput::ExtraDestinationStream *>(data);
	long long seconds = 0;
	calldata_get_int(params, "timeout_sec", &seconds);

	OBSBasic *owner = stream->owner;
	std::string id = stream->id;
	QMetaObject::invokeMethod(
		owner, [owner, id, seconds] { owner->NoteDestinationReconnect(id, seconds); }, Qt::QueuedConnection);
}

static void ExtraStreamReconnected(void *data, calldata_t *)
{
	auto *stream = static_cast<AdvancedOutput::ExtraDestinationStream *>(data);

	OBSBasic *owner = stream->owner;
	std::string id = stream->id;
	QMetaObject::invokeMethod(owner, [owner, id] { owner->NoteDestinationReconnected(id); }, Qt::QueuedConnection);
}

/* Slice 2b, the fan-out: start the destinations after the first one.
 *
 * The first enabled destination is served by the existing streamOutput path (Q42), so it is skipped here.
 * Every remaining one gets its own output object on top of the same encoders: the media is encoded once and
 * uploaded once per connection, which is what the feature is for.
 *
 * A destination that cannot be started is logged and left out; it never undoes the session. The session's UI
 * state follows the whole set of connections since Q13 was flipped: OBSBasic asks the output handler and the
 * runtime entries what is still attempting or uploading, so a destination that failed here has to be marked
 * stopped rather than left in "connecting" - otherwise it would keep a session alive that has nothing in it. */
size_t AdvancedOutput::StartExtraDestinations()
{
	/* Nothing of the previous session may linger: stop and disconnect before the entries are dropped,
	 * because their signal handlers point at the entries themselves.
	 *
	 * Only an entry whose connection is **up** has an output to stop, and for that shape "up" is the flag
	 * the connection's stop signal clears - not the pointer. A multitrack-video entry names the
	 * session's own output, which the session destroys when it stops, and the entry carries a raw
	 * `OBSOutput` (AdvancedOutput.hpp: "released when the entry goes away" is not what the type does), so
	 * a connection that came down leaves a pointer to freed memory in its entry. Asking
	 * obs_output_active() of that pointer - which this loop did for every destination that had been
	 * stopped, or restarted, inside the session - reads that memory. The flag says which entries are
	 * live, and it is the same test every other reader of this list uses. */
	for (auto &previous : extraStreams) {
		if (previous->stopPending && previous->output && obs_output_active(previous->output))
			obs_output_force_stop(previous->output);
		previous->startSignal.Disconnect();
		previous->stopSignal.Disconnect();
		previous->reconnectSignal.Disconnect();
		previous->reconnectSuccessSignal.Disconnect();
		previous->output = nullptr;
	}
	extraStreams.clear();

	const StreamingDestinations &destinations = main->Destinations();
	size_t started = 0;

	/* The connection this handler serves with its own output is skipped by **id**, not by position: the
	 * runtime model already knows which destination that is (PrimaryRuntime() is the same rule that picked it),
	 * and a position rule goes wrong as soon as the first entry of the list is disabled or the user reorders
	 * the destinations - it then skips a connection that was never started by the handler and leaves the real
	 * primary one started twice. The position rule is only kept as the fallback for a profile with no
	 * destination list at all, where the handler's output is by definition the one and only connection. */
	const StreamDestinationRuntime *primary = main->PrimaryRuntime();
	const bool skipById = primary && !primary->id.empty();
	size_t enabledIndex = 0;

	for (const auto &dest : destinations.destinations()) {
		if (!dest.enabled)
			continue;
		const bool served_by_handler = skipById ? (dest.id == primary->id) : (enabledIndex == 0);
		enabledIndex++;
		if (served_by_handler)
			continue;

		if (StartDestinationOutput(dest))
			started++;
	}

	if (started)
		blog(LOG_INFO, "streaming session: %zu additional destination output(s) started", started);
	return started;
}

/* Everything one destination needs to become a connection of this session: its service object, an output on
 * the shared encoders, the profile's socket settings, its own reconnect values and its signal handlers. Used
 * by the fan-out and by restarting a single destination (the restart action of Q13), because both need the
 * same thing - one connection for one destination. */
bool AdvancedOutput::StartDestinationOutput(const StreamingDestination &dest)
{
	const StreamingDestinations &destinations = main->Destinations();

	/* A destination that never gets an output running must not stay counted as one of the session's
	 * connections: OBSBasic asks how many runtime entries are still running to decide whether the
	 * session goes on, so a failed one has to be put back to "stopped" here. */
	auto markNotStarted = [&dest, this](const char *why) {
		blog(LOG_WARNING, "streaming destination '%s' not started: %s", dest.name.c_str(), why);
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(dest.id)) {
			runtime->state = StreamDestinationRuntime::State::Stopped;
			runtime->output = nullptr;
			runtime->service = nullptr;
			runtime->encoderGroupId.clear();
			/* S0: the sentence the card shows beside "down" - this is the point where a connection
			 * that never came up is named, and until now the words lived only in the log. */
			runtime->failureReason = why;
		}
	};

	/* One destination has one live connection, so the entries of its connections that already came down
	 * leave the list here.
	 *
	 * Nothing else removes them before the whole session is rebuilt, and each one holds the connection's
	 * service and encoder references, a raw pointer to an output that may already be destroyed, and -
	 * the reason this is not tidiness - a place at the **front** of the list that the destination's stop
	 * action walks. That action stopped at the first entry naming the destination, so from the first
	 * restart onward every Stop click of a restarted destination found the dead entry, printed its
	 * intent, and returned: the connection stayed live and no later click could reach it (measured
	 * 2026-11-29 on a live three-destination session - Stop honoured at 07:44:38, the restart came up
	 * live at 07:44:49, and the clicks at 07:46:08 and 07:46:17 stopped nothing at all).
	 *
	 * The retirement runs here, on the GUI thread at the start of a connection, and never from the stop
	 * signal of the connection that died: that callback's whole body runs *through* the entry its `data`
	 * points at (ExtraStreamStopped), so it is the one place that must not free it. */
	size_t retired = 0;
	for (auto it = extraStreams.begin(); it != extraStreams.end();) {
		if ((*it)->id != dest.id || (*it)->stopPending) {
			++it;
			continue;
		}
		(*it)->startSignal.Disconnect();
		(*it)->stopSignal.Disconnect();
		(*it)->reconnectSignal.Disconnect();
		(*it)->reconnectSuccessSignal.Disconnect();
		(*it)->output = nullptr;
		it = extraStreams.erase(it);
		++retired;
	}
	if (retired)
		blog(LOG_INFO,
		     "streaming destination '%s': %zu entry(s) of its connection(s) that came down "
		     "retired before this one starts",
		     dest.name.c_str(), retired);

	OBSService service = destinations.createService(dest.id);
	if (!service) {
		markNotStarted("its service could not be created");
		return false;
	}

	const char *type = GetStreamOutputType(service);
	if (!type) {
		markNotStarted("no streaming output supports this service");
		return false;
	}

	/* A destination with a prepared multitrack-video session is its own connection: the output, the
	 * encoders and the ingest are what that session negotiated, so none of the plain-connection path -
	 * shared encoders, output creation, service attachment - applies to it. */
	if (StreamDestinationRuntime *runtime = main->RuntimeForId(dest.id)) {
		if (runtime->multitrackActive && runtime->multitrackSession) {
			OBSOutputAutoRelease sessionOutput = runtime->multitrackSession->StreamingOutput();
			if (!sessionOutput) {
				markNotStarted("its multitrack-video session has no output");
				return false;
			}

			auto stream = std::make_unique<ExtraDestinationStream>();
			stream->id = dest.id;
			stream->name = dest.name;
			stream->owner = main;
			stream->service = service;
			stream->output = sessionOutput;

			stream->startSignal.Connect(obs_output_get_signal_handler(stream->output), "start",
						    ExtraStreamStarted, stream.get());
			stream->stopSignal.Connect(obs_output_get_signal_handler(stream->output), "stop",
						   ExtraStreamStopped, stream.get());
			stream->reconnectSignal.Connect(obs_output_get_signal_handler(stream->output), "reconnect",
							ExtraStreamReconnect, stream.get());
			stream->reconnectSuccessSignal.Connect(obs_output_get_signal_handler(stream->output),
							       "reconnect_success", ExtraStreamReconnected,
							       stream.get());

			/* The socket options of the session's connection. This branch used to skip them entirely:
			 * the plain path below applied them, the session path returned early before it, so a
			 * destination whose card (or the Advanced page) asked to bind an adapter, prefer a family,
			 * or run dynamic bitrate streamed with whatever the output was created with - and with no
			 * line in the log saying so. The output here is the session's own rtmp_output, and the
			 * plugin reads these inside init_connect(), so the update has to land before the start.
			 *
			 * The delay is deliberately not applied here (ApplyNetworkSettings, not
			 * ApplyConnectionSettings): the session owns the timing of its connection, and folding the
			 * profile's streaming delay into it is a separate decision from the socket options. */
			ApplyNetworkSettings(stream->output, dest.id, dest.name);

			if (!obs_output_start(stream->output)) {
				const char *error = obs_output_get_last_error(stream->output);
				const string reason = string("the output refused to start") +
						      ((error && *error) ? (": " + string(error)) : string());
				stream->startSignal.Disconnect();
				stream->stopSignal.Disconnect();
				stream->reconnectSignal.Disconnect();
				stream->reconnectSuccessSignal.Disconnect();
				markNotStarted(reason.c_str());
				return false;
			}

			stream->stopPending = true;

			runtime->output = stream->output;
			runtime->service = stream->service;
			runtime->state = StreamDestinationRuntime::State::Connecting;

			extraStreams.push_back(std::move(stream));
			return true;
		}
	}

	/* The user's call of 2026-12-17: a destination whose card arms the provider's ladder is never
	 * published on the plain settings. The ladder request has been retried three times behind
	 * PrepareMultitrackSession (MultitrackVideoOutput.cpp); a destination that reaches the plain branch
	 * with a ladder armed did not get its answer, and what it must NOT get now is the profile's encoder
	 * and the profile's key - the state AGENTS 9.11 names (a session that reads as a plain RTMP stream
	 * while its card carries a provider, "some random encoder was used and also the wrong stream key").
	 * The refusal is spoken three ways: this line, the card's reason (markNotStarted), and the footer
	 * sentence the prepare raised (BasicOutputHandler.cpp).
	 *
	 * A destination whose tick is switched off never enters: hasMultitrackLadder is false for it, and
	 * the arming loop above already named that as the card's own decision. The second `why` below is the
	 * 2026-11-23 shape - a ladder-armed destination this session's prepare never answered for - which is
	 * a bug in the caller, and refusing it is what keeps that bug from shipping as a silent plain stream. */
	if (destinations.hasMultitrackLadder(dest.id, MultitrackVideoDeveloperModeEnabled())) {
		const StreamDestinationRuntime *plain = main->RuntimeForId(dest.id);
		const char *why = (plain && plain->multitrackPrepared)
					  ? "its ladder was asked (and retried) and did not arrive"
					  : "this session's prepare phase never asked its ladder";
		/* markNotStarted is the whole refusal: its line names the destination and the reason
		 * ("streaming destination 'x' not started: ..."), and the same sentence becomes the card's
		 * reason beside "down". No second blog - the pattern is the resolver's refusal above. */
		markNotStarted((std::string(why) +
				" - a ladder card is not published as a plain connection (the connection is refused, "
				"not streamed on the profile's settings)")
				       .c_str());
		return false;
	}

	/* Q25's other half: a destination may upload a different picture rate than the rest of the session, and
	 * then it cannot be fed by the shared encoder - it pays for one of its own, while the destinations
	 * without an override keep using the profile's. Building it before the output exists keeps the failure
	 * cheap: nothing has to be undone, and a connection is never left running on media the card did not ask
	 * for. A broken reference refuses the same way - there is no shared-encoder fallback that would
	 * silently encode something the card did not configure. */
	DestinationEncoderResolution resolution = ResolveDestinationEncoder(dest.id, dest.name, service);
	if (!resolution.ok) {
		markNotStarted(resolution.refusal.c_str());
		return false;
	}
	auto stream = std::make_unique<ExtraDestinationStream>();
	stream->id = dest.id;
	stream->name = dest.name;
	stream->owner = main;
	stream->service = service;

	SetRuntimeEncoderGroup(dest.id, resolution);
	/* The same rule as the primary connection: a resolution that reached this point names an encoder,
	 * because a card without a definition is refused by the resolver (AGENTS 9.13). */
	if (resolution.ok) {
		/* B11: every video slot of the reference file becomes an encoder object of its own, attached to
		 * this entry's output at its own index; the entry owns them, so they go away with the entry and
		 * each is released on the key it joined ("<id>" and "<id>#<track>"). */
		auto encoders = AcquireSlotEncoders(resolution, dest.id, dest.name);
		if (encoders.empty()) {
			markNotStarted("its own video encoder could not be created");
			return false;
		}
		stream->videoEncoder = encoders[0];
		stream->extraVideoEncoders.assign(encoders.begin() + 1, encoders.end());
		stream->sharedDefId = resolution.defId;
	}

	/* The create reference belongs to this entry, and OBSSafeRef's assignment takes a reference of its own:
	 * assigning the create result straight into the wrapper leaves the object with one owner more than
	 * anybody holds. That extra reference is what kept a destination output alive after its session ended,
	 * until obs_free_data() destroyed it - after obs_shutdown() had already unloaded the encoder plugins, so
	 * the destroy pointer of the audio encoder it still carried read back as zero and libobs called it.
	 * Handing the create reference back through the auto-release wrapper makes the entry the only owner, so
	 * the output goes away with the entry. */
	OBSOutputAutoRelease created = obs_output_create(type, dest.id.c_str(), nullptr, nullptr);
	if (!created) {
		markNotStarted("no output object could be created");
		return false;
	}
	stream->output = created;

	/* Same attachment rules as the primary output - the same audio mix, and the video encoder this
	 * destination was configured with: the encoder of the definition its card names (AGENTS 9.13). */
	AttachStreamEncoders(stream->output, stream->videoEncoder, dest.id, stream->extraVideoEncoders);

	obs_output_set_service(stream->output, stream->service);

	/* The socket options of this connection, resolved through its card: the profile's [Output] values while
	 * the card follows them, the card's own while its override is on. */
	ApplyConnectionSettings(stream->output, dest.id, dest.name);

	/* Q14: its own reconnect values. The attempt counter, the backoff and the retry thread are per
		 * output inside libobs already, so one destination can never spend another's attempts. */
	const auto policy = destinations.reconnectPolicy(dest.id);
	obs_output_set_reconnect_settings(stream->output, policy.enabled ? static_cast<int>(policy.maxRetries) : 0,
					  static_cast<int>(policy.retryDelaySec));

	stream->startSignal.Connect(obs_output_get_signal_handler(stream->output), "start", ExtraStreamStarted,
				    stream.get());
	stream->stopSignal.Connect(obs_output_get_signal_handler(stream->output), "stop", ExtraStreamStopped,
				   stream.get());
	stream->reconnectSignal.Connect(obs_output_get_signal_handler(stream->output), "reconnect",
					ExtraStreamReconnect, stream.get());
	stream->reconnectSuccessSignal.Connect(obs_output_get_signal_handler(stream->output), "reconnect_success",
					       ExtraStreamReconnected, stream.get());

	if (!obs_output_start(stream->output)) {
		const char *error = obs_output_get_last_error(stream->output);
		const string reason =
			string("the output refused to start") + ((error && *error) ? (": " + string(error)) : string());
		stream->startSignal.Disconnect();
		stream->stopSignal.Disconnect();
		stream->reconnectSignal.Disconnect();
		stream->reconnectSuccessSignal.Disconnect();
		markNotStarted(reason.c_str());
		return false;
	}

	stream->stopPending = true;

	if (StreamDestinationRuntime *runtime = main->RuntimeForId(dest.id)) {
		runtime->output = stream->output;
		runtime->service = stream->service;
		/* The output starts asynchronously, like the primary one: the connection attempt is what
		 * decides between "live" and another "stopped". */
		runtime->state = StreamDestinationRuntime::State::Connecting;
	}

	extraStreams.push_back(std::move(stream));
	return true;
}

/* Restart one destination of a session that is still running (the restart action of Q13). */
bool AdvancedOutput::StartDestination(std::string_view id)
{
	/* The first enabled destination is served by this handler's own output (Q42), so restarting it means
	 * starting that output again: its service, encoders and settings are still what the session was built
	 * with, and the output object survives because the session did not end (ResetStreaming() only runs
	 * when it does). */
	const StreamDestinationRuntime *primary = main->PrimaryRuntime();
	if (primary && primary->id == id) {
		OBSOutputAutoRelease output = StreamingOutput();
		if (!output) {
			blog(LOG_WARNING,
			     "streaming destination '%s' cannot be restarted: its output went away "
			     "with the session",
			     primary->name.c_str());
			return false;
		}
		if (obs_output_active(output)) {
			blog(LOG_INFO, "streaming destination '%s' is already connecting or uploading",
			     primary->name.c_str());
			return true;
		}
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(id))
			runtime->state = StreamDestinationRuntime::State::Connecting;
		return obs_output_start(output);
	}

	for (const auto &stream : extraStreams) {
		if (stream->id == id && stream->stopPending) {
			blog(LOG_INFO, "streaming destination '%s' is already connecting or uploading",
			     stream->name.c_str());
			return true;
		}
	}

	const StreamingDestination *dest = main->Destinations().find(id);
	if (!dest) {
		blog(LOG_WARNING, "cannot restart streaming destination: this profile does not list '%.*s'",
		     (int)id.size(), id.data());
		return false;
	}
	if (!dest->enabled) {
		blog(LOG_INFO, "streaming destination '%s' is not enabled, so it does not get a connection back",
		     dest->name.c_str());
		return false;
	}

	blog(LOG_INFO, "restarting the connection of streaming destination '%s'", dest->name.c_str());

	/* The prepare phase that turns a destination's ladder into a session runs once, at the session's
	 * start. A destination the user adds to a session that is already up never went through it, so
	 * restarting its connection published it plainly: the provider was never asked, the encoders its
	 * ladder names were never created, and no line in the log said so - measured 2026-11-23 on a second
	 * Twitch card whose restart logged "1 video encoder(s), 1 audio mix(es) attached, endpoint protocol
	 * 'RTMP'" while its probe line answered that its service ships a ladder address. Ask for this
	 * destination's session now: the same per-destination call the session start makes, on a worker thread
	 * with the answer on the GUI thread, and build the connection from that answer.
	 *
	 * Two shapes, and the second is J1 (plan LATE-DESTINATION-JOIN, measured 2026-11-24): a destination
	 * whose prepare **was** answered in this session and whose connection the user then **stopped** has
	 * `multitrackPrepared` set and `multitrackActive` clear - asking its provider a second time is what
	 * the flag keeps out, so the restart used to fall through to the plain branch and publish 2 tracks on
	 * the wire with the ladder sitting on the card. It is answered from the document this session already
	 * fetched instead: the provider is asked once per session, the restart keeps the ladder that session
	 * negotiated, and the connection uploads on the renditions the other destinations encode and joins their
	 * keyframe grid. A card the user edited drops the cached document (the destinations page's Apply), so
	 * "restart applies" keeps its meaning: an edited claim re-asks.
	 *
	 * Once per session, and only where a ladder exists to ask for: a destination with no ladder takes the
	 * plain path below. A destination whose prepare was **refused** and has no kept document to rebuild
	 * from asks its provider again here - the retries live in the fetch (MultitrackVideoOutput.cpp) - and
	 * a second silence refuses this restart the same way, because a plain publish of a ladder card is
	 * removed (the user's call of 2026-12-17). What the flag still keeps out is a provider request in
	 * front of every libobs retry: only a connection the user restarts re-asks. */
	if (main->Destinations().hasMultitrackLadder(dest->id, MultitrackVideoDeveloperModeEnabled())) {
		StreamDestinationRuntime *runtime = main->RuntimeForId(dest->id);
		if (runtime && (!runtime->multitrackPrepared || !runtime->multitrackActive)) {
			const std::optional<std::string> document =
				(runtime->multitrackPrepared && !runtime->multitrackDocumentJson.empty())
					? std::optional<std::string>(runtime->multitrackDocumentJson)
					: std::nullopt;
			runtime->multitrackPrepared = true;
			runtime->state = StreamDestinationRuntime::State::Preparing;
			if (document)
				blog(LOG_INFO,
				     "streaming destination '%s': its connection is restarted inside the session, "
				     "so it is rebuilt from the ladder document this session already has (no "
				     "second provider request)",
				     dest->name.c_str());
			else
				blog(LOG_INFO,
				     "streaming destination '%s': its connection is asked for after the session was "
				     "already up, so its ladder is fetched now",
				     dest->name.c_str());
			const std::string destId = dest->id;
			PrepareMultitrackSession(
				destId,
				[this, alive = alive, destId](bool prepared) {
					/* The answer lands on the GUI thread, seconds after the request. Stopping the
				 * session in that gap destroys this handler with it, so the token is what says whether
				 * `this` is still the live one; the state is what says whether the restart is still
				 * wanted, because the user's own stop of that connection moved it off Preparing. */
					if (!alive->load())
						return;
					StreamDestinationRuntime *entry = main->RuntimeForId(destId);
					if (!entry || entry->state != StreamDestinationRuntime::State::Preparing)
						return;
					if (!prepared) {
						/* No plain publish (the user's call of 2026-12-17): the
						 * request has already been retried behind the prepare, and
						 * StartDestinationOutput below refuses this connection and
						 * retires its entry (its own line names the reason). */
						blog(LOG_WARNING,
						     "streaming destination '%s': its restarted connection did not "
						     "get its ladder and is not published",
						     destId.c_str());
					}
					const StreamingDestination *entry_dest = main->Destinations().find(destId);
					if (!entry_dest)
						return;
					StartDestinationOutput(*entry_dest);
				},
				document);
			return true;
		}
	}

	return StartDestinationOutput(*dest);
}

void AdvancedOutput::StopDestination(std::string_view id, bool force)
{
	/* One connection of the session, leaving the others uploading (Q13).
	 *
	 * The entry to act on is the destination's **live** one, and the walk steps over the entries of the
	 * connections of that destination that already came down. Stopping at the first match - what this
	 * did - is the bug: a destination stopped and restarted inside the session kept its old entry in
	 * front of the new one, its stop signal had long cleared the flag that says "this connection is up",
	 * and the guard below answered for *that* entry, so every Stop click after a restart printed its own
	 * intent in OBSBasic_Streaming.cpp and stopped nothing (measured 2026-11-29 on a live three-card
	 * session: the clicks at 07:46:08 and 07:46:17 left the connection uploading, and the destination
	 * sat in "stopping" with no way down). `StartDestinationOutput` retires those entries as it starts a
	 * connection; stepping over them is the same rule the rest of this file reads the list with
	 * (StopExtraDestinations, ActiveExtraDestinations), and it keeps the guard honest while a start is
	 * in flight. A destination with no live entry reaches the warning at the end, which says so. */
	for (auto &stream : extraStreams) {
		if (stream->id != id)
			continue;
		if (!stream->output || !stream->stopPending)
			continue;
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(id)) {
			if (runtime->multitrackActive && runtime->multitrackSession) {
				/* The connection is the session's own output: stop the session, which takes its
				 * recording copy down with it and clears the flag. Said out loud, because this
				 * connection is stopped through an object the log has not named so far. */
				blog(LOG_INFO,
				     "stopping streaming destination '%s' through its multitrack-video "
				     "session connection",
				     stream->name.c_str());
				runtime->multitrackSession->StopStreaming();
				runtime->multitrackActive = false;
				return;
			}
		}
		if (force)
			obs_output_force_stop(stream->output);
		else
			obs_output_stop(stream->output);
		return;
	}

	const StreamDestinationRuntime *primary = main->PrimaryRuntime();
	if (primary && primary->id == id) {
		if (StreamDestinationRuntime *runtime = main->RuntimeForId(id)) {
			if (runtime->multitrackActive && runtime->multitrackSession) {
				runtime->multitrackSession->StopStreaming();
				runtime->multitrackActive = false;
				return;
			}
		}
		OBSOutputAutoRelease output = StreamingOutput();
		if (!output)
			return;
		if (force)
			obs_output_force_stop(output);
		else
			obs_output_stop(output);
		return;
	}

	blog(LOG_WARNING, "streaming destination '%.*s' has no connection of this session to stop", (int)id.size(),
	     id.data());
}

size_t AdvancedOutput::ActiveExtraDestinations() const
{
	size_t count = 0;
	for (const auto &stream : extraStreams) {
		if (stream->stopPending)
			count++;
	}
	return count;
}

void AdvancedOutput::StopExtraDestinations(bool force)
{
	for (auto &stream : extraStreams) {
		if (!stream->output || !stream->stopPending)
			continue;
		if (force)
			obs_output_force_stop(stream->output);
		else
			obs_output_stop(stream->output);
	}
}

RecordingRefusal AdvancedOutput::RecordingRefusalInfo() const
{
	return recordingRefusal;
}

bool AdvancedOutput::StartRecording()
{
	/* The reference this profile could not honour (the constructor's refuseRecording): no recording encoder
	 * exists, so starting would hand the muxer an output with no video track in it. The reason is spoken on
	 * the Record button's surface (OBSBasic::StartRecording) and named here, because a session is read
	 * afterwards from its log (AGENTS 9.11). */
	if (recordingRefusal) {
		/* The guard's own words: the constructor already said which track and which encoder, so this
		 * names the recording and points there instead of repeating the id a second time. */
		const std::string refusedCard = recordingRefusal.cardName.empty()
							? ("Recording " + recordingRefusal.cardId)
							: recordingRefusal.cardName;
		blog(LOG_WARNING,
		     "recording not started: recording '%s' has no encoder to record with - the 'recording refused' "
		     "line names the track and the encoder",
		     refusedCard.c_str());
		return false;
	}

	const char *path;
	const char *recFormat;
	const char *filenameFormat;
	bool noSpace = false;
	bool overwriteIfExists = false;
	bool splitFile;
	const char *splitFileType;
	int splitFileTime;
	int splitFileSize;

	if (!useStreamEncoder) {
		if (!ffmpegOutput) {
			UpdateRecordingSettings();
		}
	} else if (!obs_output_active(StreamingOutput())) {
		UpdateStreamSettings();
	}

	UpdateAudioSettings();

	if (!Active())
		SetupOutputs();

	if (!ffmpegOutput || ffmpegRecording) {
		path = config_get_string(main->Config(), "AdvOut", ffmpegRecording ? "FFFilePath" : "RecFilePath");
		recFormat = config_get_string(main->Config(), "AdvOut", ffmpegRecording ? "FFExtension" : "RecFormat2");
		filenameFormat = config_get_string(main->Config(), "Output", "FilenameFormatting");
		/* The profile's recorder is a card now (B25), and a card's file-name field is
		 * [Recording-1] FileName: it wins over the profile-wide [Output] FilenameFormatting exactly
		 * the way an extra's ExtraRecording::FileName wins over it in StartExtraRecordings
		 * (:3160). Empty is "the card never set one", and then the profile's string answers as it
		 * always did - including for the ffmpeg recorder, whose file name the card cannot edit. */
		if (!ffmpegRecording) {
			const char *cardFileName = config_get_string(main->Config(), "Recording-1", "FileName");
			if (cardFileName && *cardFileName)
				filenameFormat = cardFileName;
		}
		overwriteIfExists = config_get_bool(main->Config(), "Output", "OverwriteIfExists");
		noSpace = config_get_bool(main->Config(), "AdvOut",
					  ffmpegRecording ? "FFFileNameWithoutSpace" : "RecFileNameWithoutSpace");
		splitFile = config_get_bool(main->Config(), "AdvOut", "RecSplitFile");

		string strPath = GetRecordingFilename(path, recFormat, noSpace, overwriteIfExists, filenameFormat,
						      ffmpegRecording);

		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, ffmpegRecording ? "url" : "path", strPath.c_str());

		if (splitFile) {
			splitFileType = config_get_string(main->Config(), "AdvOut", "RecSplitFileType");
			splitFileTime = (astrcmpi(splitFileType, "Time") == 0)
						? config_get_int(main->Config(), "AdvOut", "RecSplitFileTime")
						: 0;
			splitFileSize = (astrcmpi(splitFileType, "Size") == 0)
						? config_get_int(main->Config(), "AdvOut", "RecSplitFileSize")
						: 0;
			string ext = GetFormatExt(recFormat);
			obs_data_set_string(settings, "directory", path);
			obs_data_set_string(settings, "format", filenameFormat);
			obs_data_set_string(settings, "extension", ext.c_str());
			obs_data_set_bool(settings, "allow_spaces", !noSpace);
			obs_data_set_bool(settings, "allow_overwrite", overwriteIfExists);
			obs_data_set_bool(settings, "split_file", true);
			obs_data_set_int(settings, "max_time_sec", splitFileTime * 60);
			obs_data_set_int(settings, "max_size_mb", splitFileSize);
		}

		obs_output_update(fileOutput, settings);
	}

	if (!obs_output_start(fileOutput)) {
		QString error_reason;
		const char *error = obs_output_get_last_error(fileOutput);
		if (error)
			error_reason = QT_UTF8(error);
		else
			error_reason = QTStr("Output.StartFailedGeneric");
		QMessageBox::critical(main, QTStr("Output.StartRecordingFailed"), error_reason);
		return false;
	}

	/* B25: the profile's recorder is recording 1 - everything above is exactly the path it always
	 * took. A `[Recording-<id>]` section adds a file of its own beside it. The answer of this
	 * function stays the primary's: a session the user asked for is running if the recorder the
	 * status bar shows is running, and every recording that was refused is named in the log. */
	StartExtraRecordings();

	return true;
}

/* ---- B25: recordings beyond the profile's own ---------------------------------------- */

/* The output object a container name means. One mapping, so "mkv" cannot be the ffmpeg muxer on the
 * profile's recorder and something else on a second file's. */
static const char *RecordingMuxForFormat(const char *format)
{
	if (strcmp(format, "hybrid_mp4") == 0)
		return "mp4_output";
	if (strcmp(format, "hybrid_mov") == 0)
		return "mov_output";
	return "ffmpeg_muxer";
}

/* Every one of these runs on the output's own thread, and every one of them addresses the recording
 * that reported it: `data` is the entry, whose address is stable because the vector holds unique_ptrs
 * (the ExtraDestinationStream arrangement, and the reason a stop report cannot land on the wrong
 * file). The liveness answer is re-derived from the whole set in every one of them - not written from
 * the one that happened to report (AGENTS 9.15). */
void AdvancedOutput::ExtraRecordingStarted(void *data, calldata_t * /* params */)
{
	ExtraRecording *rec = static_cast<ExtraRecording *>(data);

	rec->stopPending = false;
	blog(LOG_INFO, "recording '%s': file is open", rec->name.c_str());
	rec->owner->RefreshRecordingLiveness();
}

void AdvancedOutput::ExtraRecordingStopping(void *data, calldata_t * /* params */)
{
	ExtraRecording *rec = static_cast<ExtraRecording *>(data);

	rec->stopPending = true;
	blog(LOG_INFO, "recording '%s': closing the file", rec->name.c_str());
}

/* The trailer is what makes the file playable, so a stop that reports an error is the user losing a
 * recording and not an internal detail: the code and the muxer's own reason belong in the log. */
void AdvancedOutput::ExtraRecordingStopped(void *data, calldata_t *params)
{
	ExtraRecording *rec = static_cast<ExtraRecording *>(data);

	const int code = (int)calldata_int(params, "code");
	const char *last_error = calldata_string(params, "last_error");

	if (last_error && *last_error)
		blog(LOG_WARNING, "recording '%s': stopped with code %d: %s", rec->name.c_str(), code, last_error);
	else
		blog(LOG_INFO, "recording '%s': file closed", rec->name.c_str());

	rec->stopPending = false;
	rec->owner->RefreshRecordingLiveness();
}

void AdvancedOutput::ExtraRecordingFileChanged(void *data, calldata_t *params)
{
	ExtraRecording *rec = static_cast<ExtraRecording *>(data);
	const char *next_file = calldata_string(params, "next_file");

	blog(LOG_INFO, "recording '%s': split to '%s'", rec->name.c_str(), next_file ? next_file : "(unknown)");
}

/* Read one recording's profile section and build the objects it names. Returns false with a line the
 * user can act on - every refusal here is a recording that will not be what the section says, so
 * nothing is started in its place (AGENTS 9.14). */
bool AdvancedOutput::PrepareExtraRecording(ExtraRecording &rec)
{
	config_t *config = main->Config();
	const std::string section = "Recording-" + rec.id;

	const auto readString = [config, &section](const char *key) -> std::string {
		const char *value = config_get_string(config, section.c_str(), key);
		return value ? value : "";
	};
	const auto hasKey = [config, &section](const char *key) {
		return config_has_user_value(config, section.c_str(), key);
	};

	rec.name = readString("Name");
	if (rec.name.empty())
		rec.name = "Recording " + rec.id;
	rec.format = readString("Format");
	if (rec.format.empty()) {
		const char *primary = config_get_string(config, "AdvOut", "RecFormat2");
		rec.format = primary ? primary : "mkv";
	}
	rec.filePath = readString("FilePath");
	rec.fileName = readString("FileName");
	rec.noSpace = hasKey("FileNameWithoutSpace") ? config_get_bool(config, section.c_str(), "FileNameWithoutSpace")
						     : false;
	rec.splitFile = hasKey("SplitFile") ? config_get_bool(config, section.c_str(), "SplitFile") : false;
	rec.splitFileType = readString("SplitFileType");
	rec.splitFileTime = config_get_int(config, section.c_str(), "SplitFileTime");
	rec.splitFileSize = config_get_int(config, section.c_str(), "SplitFileSize");
	/* The audio of a recording is the set of mixers it taps, in the same bitmask the profile's own
	 * recorder uses (AdvOut/RecTracks), so two recordings differing in their ticked tracks differ in
	 * one number and not in the mechanism. A reference file that names audio defs outranks the
	 * bitmask: that recording then carries codecs of its own. */
	rec.mixers = hasKey("Tracks") ? (uint32_t)config_get_int(config, section.c_str(), "Tracks")
				      : (uint32_t)config_get_int(config, "AdvOut", "RecTracks");

	/* The FFmpeg-output recording type writes one encoder pair to one URL and has no track slots at
	 * all, so a second file under it is a request this build cannot honour - said, not guessed at. */
	if (ffmpegOutput) {
		blog(LOG_WARNING,
		     "recording '%s': this profile records through the FFmpeg-output type, which has no "
		     "track slots for a second file - the recording is not started",
		     rec.name.c_str());
		return false;
	}

	const std::filesystem::path profileDir = main->GetCurrentProfile().path;
	const std::string refsFile = "recording_" + rec.id + "_encoder.json";

	EncoderPool pool;
	pool.load(profileDir);
	const EncoderRefs refs = EncoderPool::loadRefs(profileDir, refsFile);
	if (!refs.error.empty()) {
		blog(LOG_WARNING,
		     "recording '%s': its encoder reference (%s) cannot be used (%s) - the recording is not "
		     "started",
		     rec.name.c_str(), refsFile.c_str(), refs.error.c_str());
		return false;
	}

	std::vector<const EncoderDef *> videoDefs;
	std::vector<const EncoderDef *> audioDefs;
	if (refs.present && (!refs.video.empty() || !refs.audio.empty())) {
		std::string err;
		if (!pool.usable() || !EncoderPool::resolve(pool, refs, &videoDefs, &audioDefs, &err)) {
			blog(LOG_WARNING,
			     "recording '%s': its encoder reference (%s) cannot be resolved (%s) - the "
			     "recording is not started; encoding something else in its place would be the lie",
			     rec.name.c_str(), refsFile.c_str(),
			     pool.usable() ? err.c_str() : pool.loadError().c_str());
			return false;
		}
	}

	OBSOutputAutoRelease created = obs_output_create(RecordingMuxForFormat(rec.format.c_str()),
							 ("recording_" + rec.id).c_str(), nullptr, nullptr);
	if (!created) {
		blog(LOG_WARNING, "recording '%s': the '%s' output could not be created - the recording is not started",
		     rec.name.c_str(), rec.format.c_str());
		return false;
	}
	/* Created into an auto-release wrapper and handed over (AGENTS 3b): the entry owns exactly one
	 * reference, and nobody releases it by hand. */
	rec.output = created.Get();

	/* The picture. A recording that names no definition records the same encode as the profile's
	 * recorder - one encode, two files, which is the bargain an extra destination already makes with
	 * the profile's stream encoder. A recording that names definitions encodes its own, and the
	 * array position is the wire slot (AGENTS 9.13): the muxer's track order follows it, and a hole
	 * in the list is a refused track, never a renumbered one. */
	struct obs_video_info ovi = {0};
	obs_get_video_info(&ovi);

	/* No [AdvOut] shape for an extra recording either: each track takes its definition's shape, or the
	 * session's. The retired family and why nothing reads it: EncoderShapeSource in EncoderPool.hpp. */

	const bool carriesVideoTracks = FormatCarriesVideoTracks(rec.format.c_str());
	if (videoDefs.size() > 1 && !carriesVideoTracks) {
		blog(LOG_WARNING,
		     "recording '%s': %zu video tracks, and '%s' is not a container this build records more "
		     "than one video stream into - the first track is written. Choose MKV, hybrid MP4 or "
		     "hybrid MOV to record all %zu.",
		     rec.name.c_str(), videoDefs.size(), rec.format.c_str(), videoDefs.size());
	}

	const size_t wantedVideo = carriesVideoTracks ? videoDefs.size() : (videoDefs.empty() ? (size_t)0 : (size_t)1);
	for (size_t i = 0; i < wantedVideo; i++) {
		const EncoderDef &def = *videoDefs[i];
		OBSDataAutoRelease settings = EncoderPool::settingsData(def);
		if (!settings)
			settings = obs_data_create();

		char objectName[64];
		snprintf(objectName, sizeof(objectName), "recording_%s_video_%zu", rec.id.c_str(), i + 1);

		const EncoderShapeRequest shape = EncoderShapeRequest::fromDef(def);
		const uint32_t divisor = EncoderShapeFrameRateDivisor(ovi, shape);

		OBSEncoderAutoRelease encoder =
			obs_video_encoder_create(def.type.c_str(), objectName, settings, nullptr);
		if (!encoder) {
			blog(LOG_WARNING,
			     "recording '%s': video track %zu could not be created from def '%s' (%s) - the "
			     "recording is not started",
			     rec.name.c_str(), i + 1, def.label.c_str(), def.type.c_str());
			return false;
		}
		/* The divisor before the settings update and the size after it: the order
		 * CreateDestinationVideoEncoder gives, because the backends read the effective frame rate
		 * while the settings land. */
		obs_encoder_update_frame_rate_divisor(encoder, divisor);
		obs_encoder_update(encoder, settings);
		ApplyEncoderShapeSize(encoder, shape, ovi);
		obs_encoder_set_frame_rate_divisor(encoder, divisor);
		/* The media first: an encoder an output is fed by does not inherit a video source from it
		 * (measured on the first run of gate t80 - every log line of the track present, no file). */
		obs_encoder_set_video(encoder, obs_get_video());

		rec.video.push_back(encoder.Get());
	}

	if (rec.video.empty()) {
		obs_encoder_t *shared = useStreamEncoder ? videoStreaming : videoRecording;
		if (!shared) {
			blog(LOG_WARNING,
			     "recording '%s': there is no encoder of the profile's to record from - "
			     "the recording is not started",
			     rec.name.c_str());
			return false;
		}
		obs_output_set_video_encoder(rec.output, shared);
		blog(LOG_INFO,
		     "recording '%s': no encoder reference of its own - recording the profile's "
		     "encoder (%s), one encode shared by several files",
		     rec.name.c_str(), obs_encoder_get_codec(shared));
	} else {
		obs_output_set_video_encoder(rec.output, rec.video[0]);
		if (rec.video.size() > 1) {
			rec.group = std::shared_ptr<obs_encoder_group_t>(obs_encoder_group_create(),
									 obs_encoder_group_destroy);
			bool grouped = false;
			if (rec.group) {
				grouped = obs_encoder_set_group(rec.video[0], rec.group.get());
				for (size_t i = 1; grouped && i < rec.video.size(); i++)
					grouped = obs_encoder_set_group(rec.video[i], rec.group.get());
				if (grouped)
					grouped = obs_output_set_encoder_group(rec.output, rec.group.get());
			}
			if (!grouped) {
				/* The view releases the members it took, so dropping it before the entry's
				 * own wrappers is what leaves nothing naming a freed object (AGENTS 3b). */
				rec.group.reset();
				rec.video.resize(1);
				blog(LOG_WARNING,
				     "recording '%s': the frame-sync view of its video tracks could "
				     "not be set up - the first track is written",
				     rec.name.c_str());
			} else {
				for (size_t i = 1; i < rec.video.size(); i++)
					obs_output_set_video_encoder2(rec.output, rec.video[i], i);
			}
		}
	}

	/* The sound, and the two ways to ask for it. A recording that names audio defs taps the mixes those
	 * defs name (EncoderDef::trackId, 1-based) with codecs of its own, so two recordings can carry
	 * different bitrates or different families; one that names none taps the profile's per-mix encoders
	 * at the bitmask above - the same objects, because an audio encoder feeding a second output costs
	 * mixing, not encoding. */
	if (!audioDefs.empty()) {
		for (size_t i = 0; i < audioDefs.size(); i++) {
			const EncoderDef &def = *audioDefs[i];
			const int mixer = (def.trackId >= 1) ? def.trackId - 1 : (int)i;
			OBSDataAutoRelease trackSettings = EncoderPool::settingsData(def);
			if (!trackSettings)
				trackSettings = obs_data_create();

			char objectName[64];
			snprintf(objectName, sizeof(objectName), "recording_%s_audio_%zu", rec.id.c_str(), i + 1);

			OBSEncoderAutoRelease encoder =
				obs_audio_encoder_create(def.type.c_str(), objectName, trackSettings, mixer, nullptr);
			if (!encoder) {
				blog(LOG_WARNING,
				     "recording '%s': audio track %zu could not be created from def '%s' (%s) "
				     "- the recording is not started",
				     rec.name.c_str(), i + 1, def.label.c_str(), def.type.c_str());
				return false;
			}
			rec.audio.push_back(encoder.Get());
			/* The media, the way the video loop above and CreateDestinationAudioEncoder give it:
			 * an audio encoder takes its samples from the source named here, and an output merely
			 * fed by it hands none over (the 5th argument of obs_audio_encoder_create is
			 * hotkey_data, not a source). Measured 2026-12-05: a recording whose card named audio
			 * definitions of its own died at the start with
			 * "obs_encoder_initialize_internal: encoder 'recording_2_audio_1' has no media set",
			 * and because the mp4 output refused without an error of its own the recording was
			 * left described by its name alone. The mix-fed branch below never saw this - those
			 * encoders were given their source in SetupRecording - which is why only a card with
			 * its own audio defs reaches it, and it is the same lesson gate t80 taught the video
			 * side of this function. */
			obs_encoder_set_audio(encoder, obs_get_audio());
			/* The slot is the track's position in the file and the mixer is the position on the
			 * wire the encoder taps - two different numbers, and the definition has to name the
			 * one it means (AGENTS 9.13). */
			obs_output_set_audio_encoder(rec.output, rec.audio.back(), i);
		}
	} else {
		size_t slot = 0;
		for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
			if ((rec.mixers & (1u << i)) == 0)
				continue;
			obs_output_set_audio_encoder(rec.output, recordTrack[i], slot++);
		}
	}

	/* The muxer's own settings and the directory, as SetupRecording gives them to the primary. The file
	 * name is not among them: that is the one value which has to be resolved against what is already on
	 * disk, so it goes in at the start. */
	std::string muxCustom = readString("MuxerCustom");
	if (muxCustom.empty()) {
		const char *primary = config_get_string(config, "AdvOut", "RecMuxerCustom");
		if (primary)
			muxCustom = primary;
	}
	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "muxer_settings", muxCustom.c_str());
	obs_data_set_string(settings, "path", rec.filePath.c_str());
	/* No obs_output_set_media here, and that is deliberate: the profile's mkv/MP4 recorder never sets
	 * it either (only the FFmpeg-output type does), because a file output takes its media from the
	 * encoders attached to it. A second recording must be built the same way or it tests a shape the
	 * first one never has. */
	obs_output_update(rec.output, settings);

	return true;
}

/* Start every recording the profile asks for beyond the profile's own. The caller judges the primary: a
 * session is running if the recorder the status bar shows is running. Each of these is either named as
 * started - with the file it writes and what it carries - or named in the log as refused. Never silently
 * absent: that is the failure mode this file's rules were written from. */
bool AdvancedOutput::StartExtraRecordings()
{
	config_t *config = main->Config();

	/* Retire the entries a previous cycle finished with here, not in a stop handler: the report arrives
	 * on the output's own thread, and an entry is what holds its encoders, its view and its signals -
	 * destroying that from underneath the signal that is running is not a race worth having. An entry
	 * that is neither live nor winding down still holds objects nobody is feeding (the leak AGENTS 3b
	 * prices in encoder objects, and 9.15's dead entry answering in front of the live one). */
	for (auto it = extraRecordings.begin(); it != extraRecordings.end();) {
		if (!(*it)->stopPending && !obs_output_active((*it)->output))
			it = extraRecordings.erase(it);
		else
			++it;
	}

	size_t started = 0;
	for (int id = 2; id <= MAX_EXTRA_RECORDINGS; id++) {
		const std::string section = "Recording-" + std::to_string(id);
		/* A section IS a recording; either key proves someone added one. config_has_user_value
		 * means "the item is in the profile", which is the question being asked (AGENTS 9.5). */
		if (!config_has_user_value(config, section.c_str(), "Format") &&
		    !config_has_user_value(config, section.c_str(), "Name"))
			continue;
		/* Absent = on: a section someone added is a recording they want, and a switch no widget can
		 * reach is the feature that stops working the moment it is cleared (AGENTS 9.11). */
		if (config_has_user_value(config, section.c_str(), "Enabled") &&
		    !config_get_bool(config, section.c_str(), "Enabled")) {
			blog(LOG_INFO, "recording %d is switched off in the profile - not started", id);
			continue;
		}

		std::unique_ptr<ExtraRecording> entry = std::make_unique<ExtraRecording>();
		entry->id = std::to_string(id);
		entry->owner = this;
		if (!PrepareExtraRecording(*entry))
			continue;

		const char *directory = entry->filePath.empty() ? config_get_string(config, "AdvOut", "RecFilePath")
								: entry->filePath.c_str();
		if (!directory || !*directory) {
			blog(LOG_WARNING,
			     "recording '%s': nowhere to write - it names no FilePath and the profile's "
			     "Recording Path is empty, so the recording is not started",
			     entry->name.c_str());
			continue;
		}
		/* The file name - and why a second recording cannot simply take the profile's.
		 * GetRecordingFilename resolves a collision by looking at what is already ON DISK, and the
		 * primary's file is opened by its muxer on the start thread: in the second the user pressed
		 * Record both recordings resolve the SAME name, and the second open truncates the file the
		 * first is about to write (measured on the first run of gate t81: one file, and the second
		 * recording's own log line naming it). A recording that names no FileName of its own
		 * therefore carries its id in the name: two files, and the folder says which recording made
		 * which - the string the card will own when it exists. */
		std::string formatString;
		if (!entry->fileName.empty()) {
			formatString = entry->fileName;
		} else {
			const char *profileFormat = config_get_string(config, "Output", "FilenameFormatting");
			formatString = (profileFormat && *profileFormat) ? profileFormat : "%CCYY-%MM-%DD %hh-%mm-%ss";
			formatString += " (recording " + entry->id + ")";
		}
		const bool overwrite = config_get_bool(config, "Output", "OverwriteIfExists");

		std::string strPath = GetRecordingFilename(directory, entry->format.c_str(), entry->noSpace, overwrite,
							   formatString.c_str(), false);

		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, "path", strPath.c_str());
		if (entry->splitFile) {
			const std::string ext = GetFormatExt(entry->format.c_str());
			obs_data_set_string(settings, "directory", directory);
			obs_data_set_string(settings, "format", formatString.c_str());
			obs_data_set_string(settings, "extension", ext.c_str());
			obs_data_set_bool(settings, "allow_spaces", !entry->noSpace);
			obs_data_set_bool(settings, "allow_overwrite", overwrite);
			obs_data_set_bool(settings, "split_file", true);
			obs_data_set_int(settings, "max_time_sec", entry->splitFileTime * 60);
			obs_data_set_int(settings, "max_size_mb", entry->splitFileSize);
		}
		obs_output_update(entry->output, settings);

		/* The homes of this one recording, on this one output (AGENTS 9.15): a stop report that
		 * arrived on another output would keep the wrong file's bookkeeping. */
		signal_handler_t *signal = obs_output_get_signal_handler(entry->output);
		entry->startSignal.Connect(signal, "start", ExtraRecordingStarted, entry.get());
		entry->stopSignal.Connect(signal, "stop", ExtraRecordingStopped, entry.get());
		entry->stoppingSignal.Connect(signal, "stopping", ExtraRecordingStopping, entry.get());
		entry->fileChangedSignal.Connect(signal, "file_changed", ExtraRecordingFileChanged, entry.get());

		/* What is about to be asked of the machine, printed before the attempt. An output that
		 * refuses without naming a cause used to leave this recording described by nothing but its
		 * name - "recording 'Second MKV (2 video + 2 audio)': failed to start (no reason given)",
		 * measured 2026-12-05: the type it was created as, the file it reached for and the
		 * encoders it carried were every one of them known at this line and printed nowhere, so
		 * the session could not be read afterwards and "the muxer refused" could not be told
		 * apart from "the encoder never fed it" (AGENTS 9.14: a refusal is spoken, from the
		 * values that decide it; AGENTS 9.11: a session is read from its log). */
		size_t audioTracks = entry->audio.size();
		if (audioTracks == 0) {
			for (int bit = 0; bit < MAX_AUDIO_MIXES; bit++)
				if ((entry->mixers & (1u << bit)) != 0)
					audioTracks++;
		}
		const auto encoderNames = [](const std::vector<OBSEncoder> &list) {
			std::string out;
			for (const OBSEncoder &enc : list) {
				obs_encoder_t *e = enc.Get();
				if (!e)
					continue;
				if (!out.empty())
					out += ", ";
				out += obs_encoder_get_name(e);
			}
			return out;
		};
		const char *muxType = RecordingMuxForFormat(entry->format.c_str());
		const std::string videoNames = encoderNames(entry->video);
		const std::string audioNames = encoderNames(entry->audio);
		std::error_code ec;
		const bool fileThere = std::filesystem::exists(std::filesystem::path(strPath), ec);
		blog(LOG_INFO,
		     "recording '%s' [%s]: starting - output type '%s', file '%s', %zu video track(s) (%s), "
		     "%zu audio track(s) (%s)",
		     entry->name.c_str(), entry->id.c_str(), muxType, strPath.c_str(),
		     entry->video.empty() ? (size_t)1 : entry->video.size(),
		     videoNames.empty() ? "the profile's own encoder" : videoNames.c_str(), audioTracks,
		     audioNames.empty() ? "the profile's mix" : audioNames.c_str());

		if (!obs_output_start(entry->output)) {
			const char *error = obs_output_get_last_error(entry->output);
			blog(LOG_ERROR,
			     "recording '%s' [%s]: failed to start - the '%s' output reported %s for the file "
			     "'%s'%s - the other recordings are unaffected",
			     entry->name.c_str(), entry->id.c_str(), muxType,
			     error ? error : "no error at all (it refused before naming a cause)", strPath.c_str(),
			     fileThere ? ", which already exists on disk" : "");
			continue;
		}
		blog(LOG_INFO, "recording '%s': writing '%s' (%s) with %zu video track(s) and %zu audio track(s)",
		     entry->name.c_str(), strPath.c_str(), entry->format.c_str(),
		     entry->video.empty() ? (size_t)1 : entry->video.size(), audioTracks);
		extraRecordings.push_back(std::move(entry));
		started++;
	}

	if (!extraRecordings.empty()) {
		/* The session-level sentence, so a run is readable from its log: how many files one press of
		 * Record brought up, beside the per-recording line that names each file (AGENTS 9.15's live
		 * count, and 9.14's "a refusal is spoken" for the ones that are not in it). */
		blog(LOG_INFO, "recordings: %zu additional file(s) started, %zu recording(s) in all", started,
		     extraRecordings.size() + 1);
		RefreshRecordingLiveness();
	}
	return started > 0;
}

/* Stop every recording beyond the primary. This call does not decide the liveness flag: each file
 * answers for itself when its stop report arrives, because the primary's stop is not the end of a
 * recording while another file is still being written (AGENTS 9.15). */
void AdvancedOutput::StopExtraRecordings(bool force)
{
	for (auto &entry : extraRecordings) {
		if (!entry->output)
			continue;
		if (!entry->stopPending && !obs_output_active(entry->output))
			continue;
		blog(LOG_INFO, "recording '%s': closing", entry->name.c_str());
		if (force)
			obs_output_force_stop(entry->output);
		else
			obs_output_stop(entry->output);
	}
}

size_t AdvancedOutput::LiveRecordingCount() const
{
	size_t live = 0;
	for (const auto &entry : extraRecordings) {
		if (entry->stopPending || obs_output_active(entry->output))
			live++;
	}
	return live;
}

bool AdvancedOutput::AnyExtraRecordingLive() const
{
	return LiveRecordingCount() > 0;
}

void AdvancedOutput::RefreshRecordingLiveness()
{
	SetRecordingLiveness(obs_output_active(fileOutput));
}

/* The one place `recordingActive` is decided for a handler that runs more than one file. Written from
 * one caller's view it goes stale the other way round too: a flag left true keeps OBSBasic::ResetVideo(),
 * the close and profile-switch guards and the websocket believing a recording is up - which is why this
 * overrides the base rather than adding a second answer beside it. */
void AdvancedOutput::SetRecordingLiveness(bool primaryActive)
{
	const size_t liveExtras = LiveRecordingCount();
	const bool wasActive = recordingActive;

	/* The ANSWER is derived over the whole set here; the flag itself is written by the base, the only
	 * translation unit that sees the global - so a derived class cannot let the member and the global
	 * part company. */
	UpdateRecordingFlag(primaryActive || liveExtras > 0);

	if (extraRecordings.empty())
		return;

	const size_t live = liveExtras + (primaryActive ? 1 : 0);
	if (wasActive != recordingActive)
		blog(LOG_INFO, "recordings: %zu of %zu recording(s) up%s", live, extraRecordings.size() + 1,
		     recordingActive ? "" : " - nothing is recording");
}

/* The pause button reaches the profile's recorder, because that is the file whose VU meter, elapsed
 * timer and chapter marks exist. A second recording keeps writing through it, and the user finds that
 * out from the log rather than from a file they believed had stopped (AGENTS 9.14). */
void AdvancedOutput::NoteRecordingPauseToggled(bool paused)
{
	const size_t liveExtras = LiveRecordingCount();
	if (liveExtras == 0)
		return;

	blog(LOG_WARNING,
	     "recordings: %s applies to the profile's recorder only - %zu other recording(s) keep writing. "
	     "A pause belongs to one file, and this build has no per-recording pause yet.",
	     paused ? "the pause" : "the un-pause", liveExtras);
}

bool AdvancedOutput::StartReplayBuffer()
{
	const char *path;
	const char *recFormat;
	const char *filenameFormat;
	bool noSpace = false;
	bool overwriteIfExists = false;
	const char *rbPrefix;
	const char *rbSuffix;
	int rbTime;
	int rbSize;

	if (!useStreamEncoder) {
		if (!ffmpegOutput)
			UpdateRecordingSettings();
	} else if (!obs_output_active(StreamingOutput())) {
		UpdateStreamSettings();
	}

	UpdateAudioSettings();

	if (!Active())
		SetupOutputs();

	if (!ffmpegOutput || ffmpegRecording) {
		path = config_get_string(main->Config(), "AdvOut", ffmpegRecording ? "FFFilePath" : "RecFilePath");
		recFormat = config_get_string(main->Config(), "AdvOut", ffmpegRecording ? "FFExtension" : "RecFormat2");
		filenameFormat = config_get_string(main->Config(), "Output", "FilenameFormatting");
		overwriteIfExists = config_get_bool(main->Config(), "Output", "OverwriteIfExists");
		noSpace = config_get_bool(main->Config(), "AdvOut",
					  ffmpegRecording ? "FFFileNameWithoutSpace" : "RecFileNameWithoutSpace");
		rbPrefix = config_get_string(main->Config(), "AdvOut", "RecRBPrefix");
		rbSuffix = config_get_string(main->Config(), "AdvOut", "RecRBSuffix");
		rbTime = config_get_int(main->Config(), "AdvOut", "RecRBTime");
		rbSize = config_get_int(main->Config(), "AdvOut", "RecRBSize");

		string f = GetFormatString(filenameFormat, rbPrefix, rbSuffix);
		string ext = GetFormatExt(recFormat);

		OBSDataAutoRelease settings = obs_data_create();

		obs_data_set_string(settings, "directory", path);
		obs_data_set_string(settings, "format", f.c_str());
		obs_data_set_string(settings, "extension", ext.c_str());
		obs_data_set_bool(settings, "allow_spaces", !noSpace);
		obs_data_set_int(settings, "max_time_sec", rbTime);
		obs_data_set_int(settings, "max_size_mb", usesBitrate ? 0 : rbSize);

		obs_output_update(replayBuffer, settings);
	}

	if (!obs_output_start(replayBuffer)) {
		QString error_reason;
		const char *error = obs_output_get_last_error(replayBuffer);
		if (error)
			error_reason = QT_UTF8(error);
		else
			error_reason = QTStr("Output.StartFailedGeneric");
		QMessageBox::critical(main, QTStr("Output.StartReplayFailed"), error_reason);
		return false;
	}

	return true;
}

void AdvancedOutput::StopStreaming(bool force)
{
	/* The extras go down with the session: while the session state is still the primary destination's,
	 * a session stop means every connection stops (Q42). */
	StopExtraDestinations(force);

	/* Their encoder groups go with them now, not when the last asynchronous stop signal lands: an encoder
	 * object that outlived its session would be destroyed after obs_shutdown() unloaded the plugins. */
	DestroyAllSharedGroups();

	/* Every destination's multitrack-video session goes down with the session, and its flag is cleared
	 * before StreamingOutput() is asked so that returns the handler's own output. */
	for (auto &runtime : main->Runtimes()) {
		if (runtime.multitrackActive && runtime.multitrackSession) {
			runtime.multitrackSession->StopStreaming();
			runtime.multitrackActive = false;
		}
		/* The session is over, so its answers are: the next start asks every ladder again - and the
		 * ladder document this session fetched goes with it (J1: the cache exists so that a restart
		 * inside *this* session keeps the ladder the session negotiated, and nothing else). */
		runtime.multitrackPrepared = false;
		runtime.multitrackDocumentJson.clear();
	}

	if (primaryRefused)
		return; /* its output was never started, so there is nothing of it to stop */

	auto output = StreamingOutput();
	if (force && output)
		obs_output_force_stop(output);
	else if (output)
		obs_output_stop(output);
}

void AdvancedOutput::StopRecording(bool force)
{
	/* The profile's recorder and every recording beside it: one Stop click means "no more recording", and
	 * a file left open behind it is the §9.15 shape - a control that looks dead while the bytes flow. */
	StopExtraRecordings(force);

	if (force)
		obs_output_force_stop(fileOutput);
	else
		obs_output_stop(fileOutput);
}

void AdvancedOutput::StopReplayBuffer(bool force)
{
	if (force)
		obs_output_force_stop(replayBuffer);
	else
		obs_output_stop(replayBuffer);
}

bool AdvancedOutput::PrimaryRefused() const
{
	return primaryRefused;
}

bool AdvancedOutput::AnyMultitrackSessionActive() const
{
	for (const auto &runtime : main->Runtimes()) {
		if (runtime.multitrackActive)
			return true;
	}
	return false;
}

bool AdvancedOutput::StreamingActive() const
{
	if (obs_output_active(StreamingOutput()))
		return true;

	/* Q13: the session is every connection it owns, not only the first one. stopPending covers the extra
	 * outputs from the moment they are started until their stop signal arrives, which includes the
	 * handshake - an output that is still connecting is not "active" for libobs but is very much part of
	 * the session. */
	for (const auto &stream : extraStreams) {
		if (stream->stopPending)
			return true;
	}
	return false;
}

bool AdvancedOutput::RecordingActive() const
{
	/* A recording is the set of files being written, not the first one (AGENTS 9.15): the close and
	 * profile-switch guards, the menu state and the websocket all ask this question, and answering it
	 * from the primary alone would let them walk away from a file that is still open. */
	return obs_output_active(fileOutput) || AnyExtraRecordingLive();
}

bool AdvancedOutput::ReplayBufferActive() const
{
	return obs_output_active(replayBuffer);
}

std::vector<std::string> AdvancedOutput::ApplyEncoderDefChange(obs_encoder_t *encoder, obs_data_t *newSettings) const
{
	std::vector<std::string> results;
	if (!encoder || !newSettings)
		return results;

	OBSDataAutoRelease oldData = obs_encoder_get_settings(encoder);
	if (!oldData)
		return results;

	const char *id = obs_encoder_get_id(encoder);
	const std::string encoderType = id ? id : "";

	auto supportsLiveResize = [&]() {
		return encoderType.find("nvenc") != std::string::npos || encoderType.find("qsv") != std::string::npos ||
		       encoderType.find("x264") != std::string::npos || encoderType.find("x265") != std::string::npos;
	};

	auto usesBoundaryDivisor = [&]() {
		return encoderType.find("x264") != std::string::npos || encoderType.find("x265") != std::string::npos ||
		       encoderType.find("qsv11") != std::string::npos || encoderType.find("nvenc") != std::string::npos;
	};

	const char *oldScale = obs_data_get_string(oldData, "gpu_scale_type");
	const char *newScale = obs_data_get_string(newSettings, "gpu_scale_type");
	if (oldScale && newScale && strcmp(oldScale, newScale) != 0) {
		if (supportsLiveResize()) {
			enum obs_scale_type st = OBS_SCALE_BICUBIC;
			if (strcmp(newScale, "bilinear") == 0)
				st = OBS_SCALE_BILINEAR;
			else if (strcmp(newScale, "area") == 0)
				st = OBS_SCALE_AREA;
			obs_encoder_set_gpu_scale_type(encoder, st);
			char line[128];
			snprintf(line, sizeof(line), "gpu_scale_type -> %s", newScale);
			results.push_back(std::string("applied live: ") + line);
			blog(LOG_INFO, "AdvancedOutput: applied live: video encoder '%s' %s",
			     obs_encoder_get_name(encoder), line);
		} else {
			char line[128];
			snprintf(line, sizeof(line), "gpu_scale_type (%s -> %s)", oldScale, newScale);
			results.push_back(std::string("deferred: ") + line);
			blog(LOG_WARNING, "AdvancedOutput: deferred change (%s) - applies when streaming restarts",
			     line);
		}
	}

	const char *oldCS = obs_data_get_string(oldData, "colorspace");
	const char *newCS = obs_data_get_string(newSettings, "colorspace");
	if (oldCS && newCS && strcmp(oldCS, newCS) != 0) {
		char line[128];
		snprintf(line, sizeof(line), "colorspace (%s -> %s)", oldCS, newCS);
		results.push_back(std::string("deferred: ") + line);
		blog(LOG_WARNING, "AdvancedOutput: deferred change (%s) - applies when streaming restarts", line);
	}

	const char *oldRange = obs_data_get_string(oldData, "range");
	const char *newRange = obs_data_get_string(newSettings, "range");
	if (oldRange && newRange && strcmp(oldRange, newRange) != 0) {
		char line[128];
		snprintf(line, sizeof(line), "range (%s -> %s)", oldRange, newRange);
		results.push_back(std::string("deferred: ") + line);
		blog(LOG_WARNING, "AdvancedOutput: deferred change (%s) - applies when streaming restarts", line);
	}

	const char *oldFmt = obs_data_get_string(oldData, "format");
	const char *newFmt = obs_data_get_string(newSettings, "format");
	if (oldFmt && newFmt && strcmp(oldFmt, newFmt) != 0) {
		char line[128];
		snprintf(line, sizeof(line), "format (%s -> %s)", oldFmt, newFmt);
		results.push_back(std::string("deferred: ") + line);
		blog(LOG_WARNING, "AdvancedOutput: deferred change (%s) - applies when streaming restarts", line);
	}

	uint32_t oldW = (uint32_t)obs_data_get_int(oldData, "width");
	uint32_t newW = (uint32_t)obs_data_get_int(newSettings, "width");
	uint32_t oldH = (uint32_t)obs_data_get_int(oldData, "height");
	uint32_t newH = (uint32_t)obs_data_get_int(newSettings, "height");
	if ((oldW != newW || oldH != newH) && newW > 0 && newH > 0) {
		if (supportsLiveResize()) {
			char line[160];
			snprintf(line, sizeof(line), "resolution %ux%u -> %ux%u", oldW, oldH, newW, newH);
			results.push_back(std::string("staged: ") + line);
			blog(LOG_INFO, "AdvancedOutput: staged: video encoder '%s' %s (at next keyframe)",
			     obs_encoder_get_name(encoder), line);
			obs_encoder_set_scaled_size(encoder, newW, newH);
		} else {
			char line[160];
			snprintf(line, sizeof(line), "resolution %ux%u -> %ux%u", oldW, oldH, newW, newH);
			results.push_back(std::string("deferred: ") + line);
			blog(LOG_WARNING, "AdvancedOutput: deferred change (%s) - applies when streaming restarts",
			     line);
		}
	}

	double oldFps = obs_data_get_double(oldData, "fps");
	double newFps = obs_data_get_double(newSettings, "fps");
	if (oldFps > 0.0 && newFps > 0.0 && fabs(oldFps - newFps) > 0.01) {
		struct obs_video_info ovi;
		if (obs_get_video_info(&ovi)) {
			uint32_t newDivisor = 1u;
			double baseFps = (double)ovi.fps_num / (double)ovi.fps_den;
			if (baseFps > 0.0 && newFps > 0.0) {
				newDivisor = (uint32_t)(baseFps / newFps + 0.5);
				if (newDivisor < 1u)
					newDivisor = 1u;
			}

			char line[160];
			if (usesBoundaryDivisor()) {
				obs_encoder_set_pending_frame_rate_divisor(encoder, newDivisor);
				snprintf(line, sizeof(line), "frame-rate divisor -> %u (at next keyframe)", newDivisor);
				results.push_back(std::string("staged: ") + line);
				blog(LOG_INFO, "AdvancedOutput: staged: video encoder '%s' %s",
				     obs_encoder_get_name(encoder), line);
			} else if (obs_encoder_update_frame_rate_divisor(encoder, newDivisor)) {
				snprintf(line, sizeof(line), "frame-rate divisor -> %u", newDivisor);
				results.push_back(std::string("applied live: ") + line);
				blog(LOG_INFO, "AdvancedOutput: applied live: video encoder '%s' %s",
				     obs_encoder_get_name(encoder), line);
			} else {
				snprintf(line, sizeof(line), "frame-rate divisor -> %u", newDivisor);
				results.push_back(std::string("deferred: ") + line);
				blog(LOG_WARNING,
				     "AdvancedOutput: deferred change (%s) - applies when streaming restarts", line);
			}
		}
	}

	bool anyOtherChange = false;
	{
		const char *otherFields[] = {"bitrate", "rate_control", "keyint_sec",   "keyint",
					     "preset",  "profile",      "profile_str",  "crf",
					     "cq",      "quality",      "max_bitrate",  "lookahead",
					     "bframes", "tune",         "speed_preset", "qp",
					     "min_qp",  "max_qp",       "vbv_max_rate", "vbv_buffer_size"};
		for (const char *field : otherFields) {
			const char *ov = obs_data_get_string(oldData, field);
			const char *nv = obs_data_get_string(newSettings, field);
			int64_t oi = obs_data_get_int(oldData, field);
			int64_t ni = obs_data_get_int(newSettings, field);
			bool diff = (ov && nv && strcmp(ov, nv) != 0) || (!ov && !nv && oi != ni);
			if (diff) {
				anyOtherChange = true;
				break;
			}
		}
	}

	if (anyOtherChange) {
		obs_encoder_update(encoder, newSettings);
		char line[128];
		snprintf(line, sizeof(line), "encoder settings (bitrate/rate-control/other)");
		results.push_back(std::string("applied live: ") + line);
		blog(LOG_INFO, "AdvancedOutput: applied live: video encoder '%s' %s", obs_encoder_get_name(encoder),
		     line);
	}

	return results;
}
