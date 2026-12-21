#include "BasicOutputHandler.hpp"
#include "AdvancedOutput.hpp"

#include <utility/EncoderPool.hpp>
#include <utility/GoLiveAPI_PostData.hpp>
#include <utility/MultitrackVideoError.hpp>
#include <utility/StartMultiTrackVideoStreamingGuard.hpp>
#include <utility/VCamConfig.hpp>
#include <widgets/OBSBasic.hpp>

#include <qt-wrappers.hpp>

#include <QFile>
#include <QThreadPool>

using namespace std;

extern bool EncoderAvailable(const char *encoder);

volatile bool streaming_active = false;
volatile bool recording_active = false;
volatile bool recording_paused = false;
volatile bool replaybuf_active = false;
volatile bool virtualcam_active = false;

void OBSStreamStarting(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	obs_output_t *obj = (obs_output_t *)calldata_ptr(params, "output");

	int sec = (int)obs_output_get_active_delay(obj);
	if (sec == 0)
		return;

	output->delayActive = true;
	QMetaObject::invokeMethod(output->main, "StreamDelayStarting", Q_ARG(int, sec));
}

void OBSStreamStopping(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	obs_output_t *obj = (obs_output_t *)calldata_ptr(params, "output");

	int sec = (int)obs_output_get_active_delay(obj);
	if (sec == 0)
		QMetaObject::invokeMethod(output->main, "StreamStopping");
	else
		QMetaObject::invokeMethod(output->main, "StreamDelayStopping", Q_ARG(int, sec));
}

void OBSStartStreaming(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	output->streamingActive = true;
	os_atomic_set_bool(&streaming_active, true);
	QMetaObject::invokeMethod(output->main, "StreamingStart");
}

void OBSStopStreaming(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	int code = (int)calldata_int(params, "code");
	const char *last_error = calldata_string(params, "last_error");

	QString arg_last_error = QString::fromUtf8(last_error);

	/* Q13: this flag is what the frontend API, the websocket and the status bar ask when they want to know
	 * whether a stream is running, and a stream is the whole session - so it goes down with the last
	 * connection of the session, not with the first one. The rule has one owner, SyncStreamFlagWithSession();
	 * this stop is one of the two moments the live set can go empty, the other being an extra destination's
	 * own stop report (OBSBasic::NoteDestinationStopped). */
	output->delayActive = false;
	output->SyncStreamFlagWithSession();
	QMetaObject::invokeMethod(output->main, "StreamingStop", Q_ARG(int, code), Q_ARG(QString, arg_last_error));

	/* The report above captured what it needs, so this is the point to let go of the connection this stop
	 * is about: when it was a multitrack-video session's output, that object goes away with its session,
	 * and a signal handler still homed on it would hold a reference past obs_free_data() - which is the
	 * quit crash AGENTS 3b names. A plain connection keeps its signals: its output is the handler's own
	 * member and outlives the session. */
	if (output->primaryConnectionIsSession)
		output->ReleasePrimaryConnectionSignals();
}

void BasicOutputHandler::SyncStreamFlagWithSession()
{
	/* The session is up while its primary connection is up, while an extra destination is still attempting
	 * or uploading (stopPending), or while a connection's own stop is in flight. Computed from that set
	 * rather than written from one caller's view: a stop that lands while another connection is still up
	 * must leave the flag up, and the stop of the last one must take it down - whichever connection that
	 * last one happens to be.
	 *
	 * Measured 2026-11-23 with four connections: the primary's stop arrived first, with three extras still
	 * stopPending, so a flag written from "any extra up?" stayed true for the rest of the app's life - no
	 * extra's report touched it. OBSBasic::ResetVideo() refuses while Active() is true and, in that shape,
	 * silently: a canvas and frame-rate change applied afterwards reached the profile (BaseCX=3840,
	 * FPSCommon=60) while the app went on rendering and streaming 1280x720@30 - and that is the picture the
	 * Go-Live request reports, because it asks the provider for the ladder of the live canvas. */
	const bool up = StreamingActive() || ActiveExtraDestinations() > 0;
	streamingActive = up;
	os_atomic_set_bool(&streaming_active, up);
}

void BasicOutputHandler::RetargetPrimaryConnectionSignals(obs_output_t *output)
{
	/* A primary the session refused has no connection to home on: let go of whatever the previous start
	 * homed, the same release the stop report performs, rather than ask libobs for the signal handler of
	 * a null output. The 2026-12-17 no-plain-fallback rule leaves the refused primary's adv_stream
	 * object uncreated, which is the state that reaches this here. */
	if (!output) {
		ReleasePrimaryConnectionSignals();
		return;
	}

	signal_handler_t *handler = obs_output_get_signal_handler(output);

	/* Connect() drops the previous home first (libobs/obs.hpp), so calling this on every start is
	 * idempotent: a plain primary re-homes on the object it already had, a session primary moves the
	 * connections off the adv_stream object that takes no part in the session. */
	streamDelayStarting.Connect(handler, "starting", OBSStreamStarting, this);
	streamStopping.Connect(handler, "stopping", OBSStreamStopping, this);
	startStreaming.Connect(handler, "start", OBSStartStreaming, this);
	stopStreaming.Connect(handler, "stop", OBSStopStreaming, this);
}

void BasicOutputHandler::ReleasePrimaryConnectionSignals()
{
	primaryConnectionIsSession = false;
	streamDelayStarting.Disconnect();
	streamStopping.Disconnect();
	startStreaming.Disconnect();
	stopStreaming.Disconnect();
}

void BasicOutputHandler::UpdateRecordingFlag(bool active)
{
	recordingActive = active;
	os_atomic_set_bool(&recording_active, active);
}

void BasicOutputHandler::SetRecordingLiveness(bool primaryActive)
{
	UpdateRecordingFlag(primaryActive);
}

void OBSStartRecording(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);

	output->SetRecordingLiveness(true);
	QMetaObject::invokeMethod(output->main, "RecordingStart");
}

void OBSStopRecording(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	int code = (int)calldata_int(params, "code");
	const char *last_error = calldata_string(params, "last_error");

	QString arg_last_error = QString::fromUtf8(last_error);

	output->SetRecordingLiveness(false);
	os_atomic_set_bool(&recording_paused, false);
	QMetaObject::invokeMethod(output->main, "RecordingStop", Q_ARG(int, code), Q_ARG(QString, arg_last_error));
}

void OBSRecordStopping(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	QMetaObject::invokeMethod(output->main, "RecordStopping");
}

void OBSRecordFileChanged(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	const char *next_file = calldata_string(params, "next_file");

	QString arg_last_file = QString::fromUtf8(output->lastRecordingPath.c_str());

	QMetaObject::invokeMethod(output->main, "RecordingFileChanged", Q_ARG(QString, arg_last_file));

	output->lastRecordingPath = next_file;
}

void OBSStartReplayBuffer(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);

	output->replayBufferActive = true;
	os_atomic_set_bool(&replaybuf_active, true);
	QMetaObject::invokeMethod(output->main, "ReplayBufferStart");
}

void OBSStopReplayBuffer(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	int code = (int)calldata_int(params, "code");

	output->replayBufferActive = false;
	os_atomic_set_bool(&replaybuf_active, false);
	QMetaObject::invokeMethod(output->main, "ReplayBufferStop", Q_ARG(int, code));
}

void OBSReplayBufferStopping(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	QMetaObject::invokeMethod(output->main, "ReplayBufferStopping");
}

void OBSReplayBufferSaved(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	QMetaObject::invokeMethod(output->main, "ReplayBufferSaved", Qt::QueuedConnection);
}

static void OBSStartVirtualCam(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);

	output->virtualCamActive = true;
	os_atomic_set_bool(&virtualcam_active, true);
	QMetaObject::invokeMethod(output->main, "OnVirtualCamStart");
}

static void OBSStopVirtualCam(void *data, calldata_t *params)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	int code = (int)calldata_int(params, "code");

	output->virtualCamActive = false;
	os_atomic_set_bool(&virtualcam_active, false);
	QMetaObject::invokeMethod(output->main, "OnVirtualCamStop", Q_ARG(int, code));
}

static void OBSDeactivateVirtualCam(void *data, calldata_t * /* params */)
{
	BasicOutputHandler *output = static_cast<BasicOutputHandler *>(data);
	output->DestroyVirtualCamView();
}

bool return_first_id(void *data, const char *id)
{
	const char **output = (const char **)data;

	*output = id;
	return false;
}

const char *GetStreamOutputType(const obs_service_t *service)
{
	const char *protocol = obs_service_get_protocol(service);
	const char *output = nullptr;

	if (!protocol) {
		blog(LOG_WARNING, "The service '%s' has no protocol set", obs_service_get_id(service));
		return nullptr;
	}

	if (!obs_is_output_protocol_registered(protocol)) {
		blog(LOG_WARNING, "The protocol '%s' is not registered", protocol);
		return nullptr;
	}

	/* Check if the service has a preferred output type */
	output = obs_service_get_preferred_output_type(service);
	if (output) {
		if ((obs_get_output_flags(output) & OBS_OUTPUT_SERVICE) != 0)
			return output;

		blog(LOG_WARNING, "The output '%s' is not registered, fallback to another one", output);
	}

	/* Otherwise, prefer first-party output types */
	if (can_use_output(protocol, "rtmp_output", "RTMP", "RTMPS")) {
		return "rtmp_output";
	} else if (can_use_output(protocol, "ffmpeg_hls_muxer", "HLS")) {
		return "ffmpeg_hls_muxer";
	} else if (can_use_output(protocol, "ffmpeg_mpegts_muxer", "SRT", "RIST")) {
		return "ffmpeg_mpegts_muxer";
	}

	/* If third-party protocol, use the first enumerated type */
	obs_enum_output_types_with_protocol(protocol, &output, return_first_id);
	if (output)
		return output;

	blog(LOG_WARNING, "No output compatible with the service '%s' is registered", obs_service_get_id(service));

	return nullptr;
}

BasicOutputHandler::BasicOutputHandler(OBSBasic *main_) : main(main_)
{
	if (main->vcamEnabled) {
		virtualCam = obs_output_create(VIRTUAL_CAM_ID, "virtualcam_output", nullptr, nullptr);

		signal_handler_t *signal = obs_output_get_signal_handler(virtualCam);
		startVirtualCam.Connect(signal, "start", OBSStartVirtualCam, this);
		stopVirtualCam.Connect(signal, "stop", OBSStopVirtualCam, this);
		deactivateVirtualCam.Connect(signal, "deactivate", OBSDeactivateVirtualCam, this);
	}

	/* E6: the multitrack-video instances are owned by the destination runtime entries, one per
	 * destination that runs a session - the handler no longer keeps a singular one. */
}

extern void log_vcam_changed(const VCamConfig &config, bool starting);

bool BasicOutputHandler::StartVirtualCam()
{
	if (!main->vcamEnabled)
		return false;

	bool typeIsProgram = main->vcamConfig.type == VCamOutputType::ProgramView;

	if (!virtualCamView && !typeIsProgram)
		virtualCamView = obs_view_create();

	UpdateVirtualCamOutputSource();

	if (!virtualCamVideo) {
		virtualCamVideo = typeIsProgram ? obs_get_video() : obs_view_add(virtualCamView);

		if (!virtualCamVideo)
			return false;
	}

	obs_output_set_media(virtualCam, virtualCamVideo, obs_get_audio());
	if (!Active())
		SetupOutputs();

	bool success = obs_output_start(virtualCam);
	if (!success) {
		QString errorReason;

		const char *error = obs_output_get_last_error(virtualCam);
		if (error) {
			errorReason = QT_UTF8(error);
		} else {
			errorReason = QTStr("Output.StartFailedGeneric");
		}

		QMessageBox::critical(main, QTStr("Output.StartVirtualCamFailed"), errorReason);

		DestroyVirtualCamView();
	}

	log_vcam_changed(main->vcamConfig, true);

	return success;
}

void BasicOutputHandler::StopVirtualCam()
{
	if (main->vcamEnabled) {
		obs_output_stop(virtualCam);
	}
}

bool BasicOutputHandler::VirtualCamActive() const
{
	if (main->vcamEnabled) {
		return obs_output_active(virtualCam);
	}
	return false;
}

void BasicOutputHandler::UpdateVirtualCamOutputSource()
{
	if (!main->vcamEnabled || !virtualCamView)
		return;

	OBSSourceAutoRelease source;

	switch (main->vcamConfig.type) {
	case VCamOutputType::Invalid:
	case VCamOutputType::ProgramView:
		DestroyVirtualCameraScene();
		return;
	case VCamOutputType::PreviewOutput: {
		DestroyVirtualCameraScene();
		OBSSource s = main->GetCurrentSceneSource();
		obs_source_get_ref(s);
		source = s.Get();
		break;
	}
	case VCamOutputType::SceneOutput:
		DestroyVirtualCameraScene();
		source = obs_get_source_by_name(main->vcamConfig.scene.c_str());
		break;
	case VCamOutputType::SourceOutput:
		OBSSourceAutoRelease s = obs_get_source_by_name(main->vcamConfig.source.c_str());

		if (!vCamSourceScene)
			vCamSourceScene = obs_scene_create_private("vcam_source");
		source = obs_source_get_ref(obs_scene_get_source(vCamSourceScene));

		if (vCamSourceSceneItem && (obs_sceneitem_get_source(vCamSourceSceneItem) != s)) {
			obs_sceneitem_remove(vCamSourceSceneItem);
			vCamSourceSceneItem = nullptr;
		}

		if (!vCamSourceSceneItem) {
			vCamSourceSceneItem = obs_scene_add(vCamSourceScene, s);

			obs_sceneitem_set_bounds_type(vCamSourceSceneItem, OBS_BOUNDS_SCALE_INNER);
			obs_sceneitem_set_bounds_alignment(vCamSourceSceneItem, OBS_ALIGN_CENTER);

			const struct vec2 size = {
				(float)obs_source_get_width(source),
				(float)obs_source_get_height(source),
			};
			obs_sceneitem_set_bounds(vCamSourceSceneItem, &size);
		}
		break;
	}

	OBSSourceAutoRelease current = obs_view_get_source(virtualCamView, 0);
	if (source != current)
		obs_view_set_source(virtualCamView, 0, source);
}

void BasicOutputHandler::DestroyVirtualCamView()
{
	if (main->vcamConfig.type == VCamOutputType::ProgramView) {
		virtualCamVideo = nullptr;
		return;
	}

	obs_view_remove(virtualCamView);
	obs_view_set_source(virtualCamView, 0, nullptr);
	virtualCamVideo = nullptr;

	obs_view_destroy(virtualCamView);
	virtualCamView = nullptr;

	DestroyVirtualCameraScene();
}

void BasicOutputHandler::DestroyVirtualCameraScene()
{
	if (!vCamSourceScene)
		return;

	obs_scene_release(vCamSourceScene);
	vCamSourceScene = nullptr;
	vCamSourceSceneItem = nullptr;
}

const char *FindAudioEncoderFromCodec(const char *type)
{
	const char *alt_enc_id = nullptr;
	size_t i = 0;

	while (obs_enum_encoder_types(i++, &alt_enc_id)) {
		const char *codec = obs_get_encoder_codec(alt_enc_id);
		if (strcmp(type, codec) == 0) {
			return alt_enc_id;
		}
	}

	return nullptr;
}

void clear_archive_encoder(obs_output_t *output, const char *expected_name)
{
	obs_encoder_t *last = obs_output_get_audio_encoder(output, 1);
	bool clear = false;

	/* ensures that we don't remove twitch's soundtrack encoder */
	if (last) {
		const char *name = obs_encoder_get_name(last);
		clear = name && strcmp(name, expected_name) == 0;
		obs_encoder_release(last);
	}

	if (clear)
		obs_output_set_audio_encoder(output, nullptr, 1);
}

void BasicOutputHandler::SetupAutoRemux(const char *&container)
{
	bool autoRemux = config_get_bool(main->Config(), "Video", "AutoRemux");
	if (autoRemux && strcmp(container, "mp4") == 0)
		container = "mkv";
}

std::string BasicOutputHandler::GetRecordingFilename(const char *path, const char *container, bool noSpace,
						     bool overwrite, const char *format, bool ffmpeg)
{
	if (!ffmpeg)
		SetupAutoRemux(container);

	string dst = GetOutputFilename(path, container, noSpace, overwrite, format);
	lastRecordingPath = dst;
	return dst;
}

OBSOutputAutoRelease BasicOutputHandler::StreamingOutput() const
{
	if (const StreamDestinationRuntime *primary = main->PrimaryRuntime()) {
		if (primary->multitrackActive && primary->multitrackSession)
			return primary->multitrackSession->StreamingOutput();
	}

	obs_output_t *output = streamOutput.Get();
	return output ? OBSOutputAutoRelease(obs_output_get_ref(output)) : nullptr;
}

/* E6: one multitrack-video session per destination. The instance lives in the destination's runtime
 * entry, and everything that feeds it comes from that destination: its service (the key exchange and the
 * ingest), its ladder request parameters ([Stream-<id>] with the [Stream1] fallback, so one card can ask
 * for a different ceiling than the rest of the session) and its ladder document - its own file in
 * developer mode first, the profile-level override the Stream tab used to own as the fallback. A failure
 * refuses this destination alone: the log names it, the rest of the session goes up, and no dialog blocks
 * the start (E6a). */
std::shared_future<void>
BasicOutputHandler::PrepareMultitrackSession(const std::string &destId, const std::function<void(bool)> &done,
					     const std::optional<std::string> &answer_from_document)
{
	auto start_streaming_guard = std::make_shared<StartMultitrackVideoStreamingGuard>();

	StreamDestinationRuntime *runtime = main->RuntimeForId(destId);
	if (!runtime) {
		done(false);
		return start_streaming_guard->GetFuture();
	}

	if (!runtime->multitrackSession)
		runtime->multitrackSession = std::make_unique<MultitrackVideoOutput>();
	MultitrackVideoOutput *session = runtime->multitrackSession.get();

	runtime->multitrackActive = false;

	const StreamingDestinations &destinations = main->Destinations();
	OBSService service = destinations.createService(destId);
	if (!service) {
		blog(LOG_WARNING,
		     "streaming destination '%s' not prepared as a multitrack-video session: its service could not be created",
		     runtime->name.c_str());
		done(false);
		return start_streaming_guard->GetFuture();
	}

	config_t *config = main->Config();
	/* What this destination asks its ladder with, read once (constructMultitrackClaim,
	 * GoLiveAPI_PostData.hpp): the two ceilings, the max-tracks request, the VOD archive track and the
	 * size/FPS/GPU claims. The card's "fetch recommended settings" builds the same claim from the same
	 * keys, so the ladder a user reads on the card is the ladder this stream plans against - a claim
	 * built twice drifts, and the two documents then describe two machines.
	 *
	 * Named into locals because the pooled task at the bottom of this function captures by value. */
	const MultitrackRequestClaim claim = constructMultitrackClaim(destinations, destId, config);
	const auto maximum_aggregate_bitrate = claim.maximum_aggregate_bitrate;
	const auto maximum_video_tracks = claim.maximum_video_tracks;
	const auto request_max_tracks = claim.request_max_tracks;

	/* S0: the tag that names this destination's encoder objects (their names carry the destination, so a
	 * log line and the stats table can say which connection an encoder belongs to). Built from the
	 * display name with the id as the fallback, by the same function the session uses, so the name a gate
	 * greps for and the name that gets written cannot drift apart. */
	const std::string encoder_tag = MultitrackEncoderTag(runtime->name, destId);

	/* The ladder document of this destination: its own file first (developer mode - the transport for
	 * hand-authored ladders and what keeps them testable without a provider), then the profile-level
	 * override the Stream tab used to own. */
	std::optional<std::string> custom_config = std::nullopt;
	{
		/* The fallback is named, not defaulted: a destination that carries no ladder file of its own -
		 * the normal state of one that asks the provider - used to get a null pointer here, and the
		 * std::string construction took the fault inside the CRT, killing OBS at stream start before
		 * any line named the destination. */
		const std::string cfg_file = destinations.configString(destId, "MultitrackVideoConfigFile", "");
		if (MultitrackVideoDeveloperModeEnabled() && !cfg_file.empty()) {
			QFile file(QString::fromStdString(cfg_file));
			if (file.open(QIODevice::ReadOnly)) {
				std::string text(file.readAll().toStdString());
				if (!text.empty())
					custom_config = std::move(text);
				else
					blog(LOG_WARNING,
					     "streaming destination '%s': its multitrack ladder file '%s' is empty",
					     runtime->name.c_str(), cfg_file.c_str());
			} else {
				blog(LOG_WARNING,
				     "streaming destination '%s': its multitrack ladder file '%s' could not be read",
				     runtime->name.c_str(), cfg_file.c_str());
			}
		}

		/* The profile's ladder document is the ladder only where there is nothing to ask. The order is
		 * the order of authority: the file the developer pointed this destination at, then the provider
		 * the destination's service names, then the document the retired Stream-tab box left in the
		 * profile.
		 *
		 * The provider goes first where it exists because its answer is what the session is built from:
		 * the encoder configurations, the ingest endpoint, and in endpoint.authentication the key the
		 * publish uses ("Using stream key supplied by autoconfig", MultitrackVideoOutput.cpp). A document
		 * that outranks it decides a live stream from text the user stopped editing years ago - and when
		 * that document is not a ladder, create_video_encoders() throws ("Missing video encoder
		 * configurations"), this destination is refused, and the session goes up as a plain RTMP stream
		 * on the profile's encoder with the profile's key: measured 2026-11-22 on the twitch_test
		 * profile, where 4953 bytes of the box's own storage shape ({"text":"…"}, unread because the
		 * reader re-added for the profile key skipped DeserializeConfigText's unwrap) beat the
		 * GetClientConfiguration request the destination was configured to send. */
		if (!custom_config && MultitrackVideoDeveloperModeEnabled()) {
			const std::string ask = destinations.multitrackLadderAddress(destId);
			const auto state = destinations.multitrackLadderDocumentState(destId);

			if (state == StreamingDestinations::LadderDocumentState::NotALadder) {
				blog(LOG_WARNING,
				     "streaming destination '%s': its profile ladder document "
				     "(MultitrackVideoConfigOverride) carries no encoder configurations, so it is not "
				     "a ladder and arms nothing",
				     runtime->name.c_str());
			}

			if (!ask.empty()) {
				/* Named on the record: a profile that carries a document and a card that carries an
				 * address is a state the user can reach by editing the card, and the session's log has
				 * to say which of the two drove the encoders (AGENTS 9.11). */
				if (state != StreamingDestinations::LadderDocumentState::None) {
					blog(LOG_INFO,
					     "streaming destination '%s': its ladder is the provider at %s, not "
					     "the profile's own document",
					     runtime->name.c_str(), ask.c_str());
				}
			} else {
				const std::string document = destinations.multitrackLadderDocument(destId);
				if (!document.empty()) {
					custom_config = document;
					blog(LOG_INFO,
					     "streaming destination '%s': the multitrack ladder is the profile's own "
					     "document (%zu bytes, no provider request)",
					     runtime->name.c_str(), document.size());
				}
			}
		}
	}

	std::optional<QString> extraCanvasUUID;
	const char *uuid = destinations.configString(destId, "MultitrackExtraCanvas",
						     config_get_string(config, "Stream1", "MultitrackExtraCanvas"));
	if (uuid && *uuid) {
		extraCanvasUUID = uuid;
	}

	OBSDataAutoRelease settings = obs_service_get_settings(service);
	QString key = obs_data_get_string(settings, "key");

	bool is_custom = strncmp("rtmp_custom", obs_service_get_type(service), 11) == 0;
	std::string service_name = "<unknown>";
	if (is_custom && obs_data_has_user_value(settings, "service_name")) {
		service_name = obs_data_get_string(settings, "service_name");
	} else if (!is_custom) {
		service_name = obs_data_get_string(settings, "service");
	}

	std::optional<std::string> custom_rtmp_url;
	std::optional<bool> use_rtmps;
	auto server = obs_data_get_string(settings, "server");
	if (strncmp(server, "auto", 4) != 0) {
		custom_rtmp_url = server;
	} else {
		QString server_ = server;
		use_rtmps = server_.contains("rtmps", Qt::CaseInsensitive);
	}

	auto service_custom_server = obs_data_get_bool(settings, "using_custom_server");
	if (custom_rtmp_url.has_value()) {
		blog(LOG_INFO, "streaming destination '%s': using %sserver '%s'", runtime->name.c_str(),
		     service_custom_server ? "custom " : "", custom_rtmp_url->c_str());
	}

	auto stream_dump_config = GenerateMultitrackVideoStreamDumpConfig(destId);
	/* config_get_string() answers nullptr for a key that was never registered and never set - a profile
	 * without an [AdvOut] section is that case - and constructing a std::string from that pointer is
	 * undefined. The access violation inside the CRT under PrepareMultitrackSession, at stream start, with
	 * no log line naming the destination (Crash 2026-11-18 23-19-20) is this line. */
	const char *audio_encoder_name = config_get_string(config, "AdvOut", "AudioEncoder");
	const std::string audio_encoder_id = audio_encoder_name ? audio_encoder_name : std::string();
	/* The mix this destination's session encodes its audio from, read from the card: [Stream-<id>]
	 * AudioTrackIndex, with the profile's [AdvOut] TrackIndex behind it (StreamingDestinations). A
	 * five-rendition ladder with three cards used to take its audio mixer from the profile for every one of
	 * them, so a card that stated a track number on its own card encoded mix 1 and said otherwise
	 * (AGENTS 9.1, 9.14). The 1-based number becomes the mixer index here, exactly as the profile's
	 * number always did. */
	const size_t main_audio_mixer = static_cast<size_t>(destId.empty()
								    ? config_get_int(config, "AdvOut", "TrackIndex")
								    : destinations.audioTrackMixerIdx(destId)) -
					1;
	const auto vod_track_mixer = claim.vod_track_mixer;

	/* The claim this destination asks its ladder with (MultitrackVideoRequestShape). A profile that never
	 * wrote these keys reports reality, field by field, exactly as before: every flag defaults to auto and
	 * every size defaults to nothing, and the builder applies a claim only where one exists.
	 *
	 * The keys are read once, in constructMultitrackClaim (GoLiveAPI_PostData.hpp), and used by both
	 * paths that ask for a ladder - the prepare below and the fetch on the card - because a claim that
	 * differs between the two describes two machines, and the plan the user read is not the plan the
	 * stream runs. */
	const MultitrackVideoRequestShape shape = claim.shape;
	const QString size_claim = shape.canvas_width ? QString("%1x%2 (%3x%4 base)")
								.arg(*shape.output_width)
								.arg(*shape.output_height)
								.arg(*shape.canvas_width)
								.arg(*shape.canvas_height)
						      : QStringLiteral("its real canvas");
	const QString rate_claim = shape.fps_numerator
					   ? QString("%1/%2").arg(*shape.fps_numerator).arg(*shape.fps_denominator)
					   : QStringLiteral("its real frame rate");
	/* Logged, because the answer means nothing without the claim that produced it: a ladder of five
	 * tracks under a 4K claim and a ladder of five tracks under a 1080p claim are different answers to
	 * different questions, and the log is what a support thread has to work from. The key never appears
	 * here, and neither does the address. */
	blog(LOG_INFO, "streaming destination '%s' asks for its ladder with picture %s, frame rate %s, encoder %s",
	     runtime->name.c_str(), size_claim.toUtf8().constData(), rate_claim.toUtf8().constData(),
	     shape.spoof_high_end_gpu ? "claimed high-end" : "as reported");

	/* Captured BY VALUE, and `done` copied: the main-thread continuation runs when the worker finishes, long
	 * after this function returns - a reference to the local `session`/`runtime` pointers or to the caller's
	 * callback object names a stack slot that is gone, and the pointer read from it is garbage. The fault of
	 * Crash 2026-11-18 23-40-34 is that: std::_Mutex_base::lock inside
	 * MultitrackVideoOutput::PrepareStreaming, on a pooled thread, through a `this` that was a dead frame.
	 * The objects pointed at (OBSBasic, its destinations, the config) outlive the task; a destination
	 * rebuild that frees a prepared session is a separate lifetime question, named here, not solved here. */
	auto continue_on_main_thread = [=, done = std::function<void(bool)>(done)](
					       std::optional<MultitrackVideoError> error) {
		if (error) {
			/* The log copy is markup-free (the dialog strings carry <br><br>); the card's
			 * reason label below keeps the rich-text form, where it renders. */
			blog(LOG_WARNING, "streaming destination '%s' not prepared as a multitrack-video session: %s",
			     runtime->name.c_str(), MultitrackVideoErrorLogText(*error).c_str());
			runtime->multitrackActive = false;
			/* The reason the card shows (S0): a connection that is down with no sentence beside it
			 * sends the user hunting through the log. */
			runtime->failureReason = QString(error->error).toUtf8().constData();
			/* The footer's end of the story: the retry banner this destination raised
			 * (MultitrackVideoOutput.cpp) is replaced by the refusal, so the bar never keeps a
			 * "retrying" line for a request that already gave up. This destination is then
			 * refused outright - the plain-settings fallback the retry replaced was removed on
			 * the user's call of 2026-12-17 (AdvancedOutput.cpp). */
			main->NoteLadderFetchRefused(QString::fromStdString(runtime->name));
			return done(false);
		}

		runtime->multitrackActive = true;
		runtime->failureReason.clear();
		main->ClearLadderFetchNote();

		/* J1 (plan LATE-DESTINATION-JOIN): keep the ladder document this prepare answered with, for the
		 * life of the session. A connection the user stops and restarts inside a live session rebuilds
		 * from it, so the restart is a multitrack connection that uploads on the renditions the session
		 * already encodes and joins their keyframe grid; a second provider answer would name a
		 * different ladder (§9.16) and reshape what the other connections are uploading. Named with its
		 * size, the way the profile's own document is - a session has to be readable from its log
		 * (§9.11). */
		runtime->multitrackDocumentJson = session->ActiveLadderDocument();
		if (!runtime->multitrackDocumentJson.empty())
			blog(LOG_INFO,
			     "streaming destination '%s': its ladder document is kept for this session "
			     "(%zu bytes) - a restart of this connection inside the session rebuilds from it",
			     runtime->name.c_str(), runtime->multitrackDocumentJson.size());

		// Apply the debug overlay setting if it was enabled in settings (per card)
		int overlay_corner =
			(int)destinations.configInt(destId, "MultitrackVideoDebugOverlay",
						    config_get_int(config, "Stream1", "MultitrackVideoDebugOverlay"));
		if (overlay_corner > 0)
			session->SetDebugOverlay(
				true, overlay_corner - 1,
				(int)destinations.configInt(destId, "MultitrackVideoOverlaySize",
							    config_get_int(config, "Stream1",
									   "MultitrackVideoOverlaySize")));

		blog(LOG_INFO, "streaming destination '%s': its multitrack-video session is prepared",
		     runtime->name.c_str());
		return done(true);
	};

	/* The streaming tab's central keyframe interval, read here on the main thread: the prepare below runs
	 * on a pooled thread, and a config read there races a profile switch. The session carries it for the
	 * life of the connection, because that is the value its rendition keys are computed with. */
	const int central_keyint = StreamingKeyframeIntervalSec(config);

	/* The card's ladder overrides, read on this (main) thread for the same reason as the interval: the prepare
	 * below runs on a pooled thread, and the pool belongs to the profile this thread stands on. A vector of
	 * plain data, copied into the task by its `[=]` capture - the session, not the pool, is what decides an
	 * encoder, and the log names every override that reached an encoder.
	 *
	 * The runtime's `liveShapeArmed` travels with them: a person who flipped the picture override while this
	 * destination was up has made the session's answer, and a ladder rebuilt for a restart inside that
	 * session must encode the picture they picked, not the one the definition was written with - the same
	 * precedence the plain path's resolver gives it (`LiveShapeArmedForDef(liveShapeChoice, def)`,
	 * AdvancedOutput.cpp), so the tick cannot mean one thing on a plain connection and another on a ladder
	 * (AGENTS 9.14). */
	const std::vector<LadderOverrideRule> ladder_overrides =
		destinations.encoderPool().ladderOverrides(destId, runtime->liveShapeArmed);

	/* `session` by value, for the same reason: this runs on a pooled thread after the frame that owns the
	 * variable has been destroyed. */
	QThreadPool::globalInstance()->start([=, service = OBSService{service},
					      stream_dump_config = OBSData{stream_dump_config},
					      start_streaming_guard = start_streaming_guard]() mutable {
		std::optional<MultitrackVideoError> error;
		try {
			session->PrepareStreaming(main, service_name.c_str(), service, custom_rtmp_url, key,
						  audio_encoder_id.c_str(), maximum_aggregate_bitrate,
						  maximum_video_tracks, request_max_tracks, custom_config,
						  stream_dump_config, main_audio_mixer, vod_track_mixer, use_rtmps,
						  extraCanvasUUID, shape,
						  MultitrackDestinationIdentity{destId, encoder_tag},
						  answer_from_document, central_keyint, ladder_overrides);
		} catch (const MultitrackVideoError &error_) {
			error.emplace(error_);
		}

		QMetaObject::invokeMethod(main, [=] { continue_on_main_thread(error); });
	});

	return start_streaming_guard->GetFuture();
}

OBSDataAutoRelease BasicOutputHandler::GenerateMultitrackVideoStreamDumpConfig(std::string_view destId)
{
	const StreamingDestinations &destinations = main->Destinations();
	config_t *config = main->Config();

	/* The dump is per destination: it is a copy of what this one uploads, so the switch and the folder
	 * belong to the card that configured the session, not to the profile. [Stream1] stays the fallback
	 * for a destination whose section carries neither, exactly like the ladder parameters above. */
	auto stream_dump_enabled =
		destinations.configBool(destId, "MultitrackVideoStreamDumpEnabled",
					config_get_bool(config, "Stream1", "MultitrackVideoStreamDumpEnabled"));

	if (!stream_dump_enabled)
		return nullptr;

	/* An empty folder means the profile's recording path, as it always did. A folder the card names is
	 * used as it stands - the card is the place that knows this session is the one worth keeping. */
	const std::string dump_dir = destinations.configString(destId, "MultitrackVideoStreamDumpPath", "");
	const char *path = dump_dir.empty() ? main->GetCurrentOutputPath() : dump_dir.c_str();
	bool noSpace = config_get_bool(config, "AdvOut", "RecFileNameWithoutSpace");
	const char *filenameFormat = config_get_string(config, "Output", "FilenameFormatting");
	bool overwriteIfExists = config_get_bool(config, "Output", "OverwriteIfExists");
	bool useMP4 = destinations.configBool(destId, "MultitrackVideoStreamDumpAsMP4",
					      config_get_bool(config, "Stream1", "MultitrackVideoStreamDumpAsMP4"));

	string f;

	const StreamingDestination *dest = destinations.find(destId);

	OBSDataAutoRelease settings = obs_data_create();
	f = GetFormatString(filenameFormat, nullptr, nullptr);
	/* Two destinations dumping into one folder would otherwise write the same file over each other, so
	 * the destination names the copy. The name is a label, not a path: every character that is not a
	 * letter, a digit, a dash or an underscore becomes an underscore, so a name like "Twitch (backup)"
	 * cannot escape the folder it was pointed at. Only the per-card folder gets the suffix; a dump that
	 * goes to the profile's recording path keeps the file name the profile format asks for. */
	if (!dump_dir.empty() && dest) {
		const auto safe = [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
			       c == '_';
		};
		for (const char c : dest->name)
			f += safe(c) ? c : '_';
	}
	string strPath = GetRecordingFilename(path, useMP4 ? "mp4" : "flv", noSpace, overwriteIfExists, f.c_str(),
					      // never remux stream dump
					      false);
	obs_data_set_string(settings, "path", strPath.c_str());

	blog(LOG_INFO, "streaming destination '%s': its multitrack stream dump goes to '%s'",
	     dest ? dest->name.c_str() : std::string(destId).c_str(), strPath.c_str());

	if (useMP4) {
		obs_data_set_bool(settings, "use_mp4", true);
		obs_data_set_string(settings, "muxer_settings", "write_encoder_info=1");
	}

	return settings;
}

BasicOutputHandler *CreateAdvancedOutputHandler(OBSBasic *main)
{
	return new AdvancedOutput(main);
}
