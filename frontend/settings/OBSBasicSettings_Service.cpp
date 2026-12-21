/* The service half of what used to live in Settings > Stream: the encoder and codec lists the Output page
 * builds from the service this app connects with, the audio-track widget that page swaps when the protocol
 * changes, and the Twitch VOD-track row the Output page carries. The Stream page's widgets are gone, so
 * these read the *session's* service (main->GetService(), which is the endpoint the primary destination
 * uses) rather than a temporary service built from form fields: the codecs that matter are the ones the
 * connection this program will make supports, and there is no page left to ask. A destination with an
 * endpoint of its own resolves to its own service when the session is built (the engine creates one per
 * destination), and the service's codec list stays an annotation, never a filter (E12, invariant 13).
 */
#include "OBSBasicSettings.hpp"

#include <widgets/OBSBasic.hpp>

#include <qt-wrappers.hpp>

#define SRT_PROTOCOL "srt"
#define RIST_PROTOCOL "rist"

#define TEXT_USE_STREAM_ENC QTStr("Basic.Settings.Output.Adv.Recording.UseStreamEncoder")

/* The four helpers below are the twins of the file-static ones in OBSBasicSettings_Stream.cpp. They are
 * duplicated on purpose and only for the length of this one change: that file dies with the Stream page,
 * and a shared header for four ten-line helpers would be read by every settings file to serve a deletion.
 * Duplicated by the time the page is gone, they are not - they live here alone. */
static bool service_supports_codec(const char **codecs, const char *codec)
{
	if (!codecs)
		return true;

	while (*codecs) {
		if (strcmp(*codecs, codec) == 0)
			return true;
		codecs++;
	}

	return false;
}

extern bool EncoderAvailable(const char *encoder);

static bool return_first_id(void *data, const char *id)
{
	const char **output = (const char **)data;

	*output = id;
	return false;
}

static QString get_adv_fallback(const QString &enc)
{
	if (enc == "obs_nvenc_hevc_tex" || enc == "obs_nvenc_av1_tex" || enc == "jim_hevc_nvenc" ||
	    enc == "jim_av1_nvenc")
		return "obs_nvenc_h264_tex";
	if (enc == "h265_texture_amf" || enc == "av1_texture_amf")
		return "h264_texture_amf";
	if (enc == "com.apple.videotoolbox.videoencoder.ave.hevc")
		return "com.apple.videotoolbox.videoencoder.ave.avc";
	if (enc == "obs_qsv11_av1")
		return "obs_qsv11";
	return "obs_x264";
}

static QString get_adv_audio_fallback(const QString &enc)
{
	const char *codec = obs_get_encoder_codec(QT_TO_UTF8(enc));

	if (codec && strcmp(codec, "aac") == 0)
		return "ffmpeg_opus";

	QString aac_default = "ffmpeg_aac";
	if (EncoderAvailable("CoreAudio_AAC"))
		aac_default = "CoreAudio_AAC";
	else if (EncoderAvailable("libfdk_aac"))
		aac_default = "libfdk_aac";

	return aac_default;
}

/* "The session encodes to a hand-typed endpoint" - the state in which no provider names any codec, so the
 * output type's own list is the only one worth asking. Read from the service the app will connect with,
 * not from a combo box: the card is where an endpoint is chosen now, and the page that had the combo is
 * gone (AGENTS 9.1: the value lives at the scope the UI exposes it). */
bool OBSBasicSettings::IsCustomService() const
{
	obs_service_t *service = main->GetService();
	const char *id = service ? obs_service_get_id(service) : nullptr;

	return id && (strcmp(id, "rtmp_custom") == 0 || strcmp(id, "whip_custom") == 0);
}

bool OBSBasicSettings::AllowsMultiTrack(const char *protocol)
{
	/* One rule for the whole tree (StreamingDestinations::protocolAllowsMultiTrackAudio): SRT/RIST carry
	 * per-codec tracks, RTMP carries the enhanced-RTMP multitrack audio this fork's muxer writes, WHIP
	 * negotiates one audio section. The GoLive API is not part of the question (AGENTS 3e): a service
	 * with no provider ladder can still be given several tracks, and the checklist is never hidden
	 * because of what the API does or does not answer. */
	return StreamingDestinations::protocolAllowsMultiTrackAudio(protocol);
}

/* SRT, RIST and RTMP carry audio in per-codec tracks; WHIP does not, so the Output page shows the track list
 * that matches the endpoints in play. The answer is a plain bool because the checklist is profile-wide while
 * the endpoints are not: the page shows the multi-mix list when **any** endpoint in play can carry several
 * mixes, since hiding a control the user needs for one of their destinations is a setting they cannot reach
 * (AGENTS 9.2). A destination whose endpoint carries one mix says so on its card. */
void OBSBasicSettings::SwapMultiTrack(bool multiTrackCapable)
{
	ui->advStreamTrackWidget->setCurrentWidget(multiTrackCapable ? ui->streamMultiTracks : ui->streamSingleTracks);
}

/* Rebuild the Output page's four encoder lists for the endpoint this app connects with. The service is
 * asked for its codec lists and, when it names none (a hand-typed endpoint, or a provider with no list),
 * the output type for the protocol answers instead. The result is a list of everything this machine can
 * encode, with the entries the service does not name marked as such next to them - the codec list is an
 * annotation, never a filter (E12), so a user can pick an encoder a provider has not listed and the page
 * says what that means. */
void OBSBasicSettings::ResetEncoders(bool streamOnly)
{
	QString lastAdvVideoEnc = ui->advOutEncoder->currentData().toString();
	QString lastAdvAudioEnc = ui->advOutAEncoder->currentData().toString();

	obs_service_t *service = main->GetService();
	const char *protocol = service ? obs_service_get_protocol(service) : nullptr;
	const char **vcodecs = service ? obs_service_get_supported_video_codecs(service) : nullptr;
	const char **acodecs = service ? obs_service_get_supported_audio_codecs(service) : nullptr;
	const char *type;
	BPtr<char *> output_vcodecs;
	BPtr<char *> output_acodecs;
	size_t idx = 0;

	if ((!vcodecs || IsCustomService()) && protocol) {
		const char *output = nullptr;

		obs_enum_output_types_with_protocol(protocol, &output, return_first_id);
		/* No registered output speaks this protocol - the state a service description can reach, by an
		 * ingest a user typed into a built-in provider's file, by an older service.json, by a protocol
		 * whose plugin is not installed. obs_get_output_supported_video_codecs() dereferences its
		 * argument inside find_output(), so handing it the null is an access violation in the Settings
		 * dialog, before a page is built and with no log line naming the service: measured 2026-11-29 on
		 * a profile whose rtmp_common service named a server and protocol of its own (Crash
		 * 2026-11-29 17-29-19.txt, c0000005 in ucrtbase under obs.dll!find_output). The service's own
		 * codec list is what stands when the answer is no output. */
		if (output) {
			output_vcodecs = strlist_split(obs_get_output_supported_video_codecs(output), ';', false);
			vcodecs = (const char **)output_vcodecs.Get();
		}
	}

	if ((!acodecs || IsCustomService()) && protocol) {
		const char *output = nullptr;

		obs_enum_output_types_with_protocol(protocol, &output, return_first_id);
		if (output) {
			output_acodecs = strlist_split(obs_get_output_supported_audio_codecs(output), ';', false);
			acodecs = (const char **)output_acodecs.Get();
		}
	}

	QSignalBlocker s2(ui->advOutEncoder);
	QSignalBlocker s4(ui->advOutAEncoder);

	/* ------------------------------------------------- */
	/* clear encoder lists                               */

	ui->advOutEncoder->clear();
	ui->advOutAEncoder->clear();

	if (!streamOnly) {
		ui->advOutRecEncoder->clear();
		ui->advOutRecAEncoder->clear();
	}

	/* ------------------------------------------------- */
	/* load advanced stream/recording encoders           */

	while (obs_enum_encoder_types(idx++, &type)) {
		const char *name = obs_encoder_get_display_name(type);
		const char *codec = obs_get_encoder_codec(type);
		uint32_t caps = obs_get_encoder_caps(type);

		QString qName = QT_UTF8(name);
		QString qType = QT_UTF8(type);

		if (obs_get_encoder_type(type) == OBS_ENCODER_VIDEO) {
			if ((caps & ENCODER_HIDE_FLAGS) != 0)
				continue;

			QString streamName = qName;
			if (!service_supports_codec(vcodecs, codec))
				streamName += QTStr("Basic.Settings.Stream.Destinations.Encoder.Codec.NotInService");
			ui->advOutEncoder->addItem(streamName, qType);
			if (!streamOnly)
				ui->advOutRecEncoder->addItem(qName, qType);
		}

		if (obs_get_encoder_type(type) == OBS_ENCODER_AUDIO) {
			QString streamName = qName;
			if (!service_supports_codec(acodecs, codec))
				streamName += QTStr("Basic.Settings.Stream.Destinations.Encoder.Codec.NotInService");
			ui->advOutAEncoder->addItem(streamName, qType);
			if (!streamOnly)
				ui->advOutRecAEncoder->addItem(qName, qType);
		}
	}

	ui->advOutEncoder->model()->sort(0);
	ui->advOutAEncoder->model()->sort(0);

	if (!streamOnly) {
		ui->advOutRecEncoder->model()->sort(0);
		ui->advOutRecEncoder->insertItem(0, TEXT_USE_STREAM_ENC, "none");
		ui->advOutRecAEncoder->model()->sort(0);
		ui->advOutRecAEncoder->insertItem(0, TEXT_USE_STREAM_ENC, "none");
	}

	/* ------------------------------------------------- */
	/* Find fallback encoders                            */

	if (!lastAdvVideoEnc.isEmpty()) {
		int idx = ui->advOutEncoder->findData(lastAdvVideoEnc);
		if (idx == -1) {
			lastAdvVideoEnc = get_adv_fallback(lastAdvVideoEnc);
			ui->advOutEncoder->setProperty("changed", QVariant(true));
			OutputsChanged();
		}

		idx = ui->advOutEncoder->findData(lastAdvVideoEnc);
		s2.unblock();
		ui->advOutEncoder->setCurrentIndex(idx);
	}

	if (!lastAdvAudioEnc.isEmpty()) {
		int idx = ui->advOutAEncoder->findData(lastAdvAudioEnc);
		if (idx == -1) {
			lastAdvAudioEnc = get_adv_audio_fallback(lastAdvAudioEnc);
			ui->advOutAEncoder->setProperty("changed", QVariant(true));
			OutputsChanged();
		}

		idx = ui->advOutAEncoder->findData(lastAdvAudioEnc);
		s4.unblock();
		ui->advOutAEncoder->setCurrentIndex(idx);
	}
}

/* The "Twitch VOD Track" row of the Output page's streaming section.
 *
 * It lived in the Stream page's file because the state that decides it - "the endpoint this stream goes to
 * is Twitch" - was read from that page's service combo. The page is gone and the row is not: it is the only
 * surface that reaches [AdvOut] VodTrackEnabled and VodTrackIndex, and the streaming engine reads both
 * (AGENTS 9.11: a retired widget may not retire the value its replacement does not produce - the
 * per-destination track table that would replace it is not built). So the same rule is asked of the
 * session's service, and the row is created when the Output page loads (LoadOutputSettings), which is the
 * page it is inserted into.
 *
 * EnableCustomServerVodTrack (global.ini, [General]) is the escape for a hand-typed endpoint: no widget
 * writes it, and it stays for exactly the case the user with server=rtmp://live.twitch.tv is in - a typed
 * endpoint has no provider name to match, so the row would never appear.
 */
void OBSBasicSettings::UpdateVodTrackSetting()
{
	bool enableForCustomServer = StreamingDestinations::vodTrackSwitchEnabled(main->Config());
	obs_service_t *service = main->GetService();
	const char *name = service ? obs_service_get_name(service) : nullptr;
	bool enableVodTrack = name && (strcmp(name, "Twitch") == 0);
	bool wasEnabled = !!vodTrackCheckbox;

	if (enableForCustomServer && IsCustomService())
		enableVodTrack = true;

	if (enableVodTrack == wasEnabled)
		return;

	if (!enableVodTrack) {
		/* QPointer clears itself when the object dies, so the null the readers at
		 * UpdateMultitrackVideo() and SaveOutputSettings() test for arrives by itself. */
		delete vodTrackCheckbox;
		delete vodTrackContainer;
		return;
	}

	vodTrackCheckbox = new QCheckBox(this);
	vodTrackCheckbox->setText(QTStr("Basic.Settings.Output.Adv.TwitchVodTrack"));
	vodTrackCheckbox->setLayoutDirection(Qt::RightToLeft);

	vodTrackContainer = new QWidget(this);
	QHBoxLayout *vodTrackLayout = new QHBoxLayout();
	for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
		vodTrack[i] = new QRadioButton(QString::number(i + 1));
		vodTrackLayout->addWidget(vodTrack[i]);

		HookWidget(vodTrack[i].data(), &QRadioButton::clicked, &OBSBasicSettings::OutputsChanged);
	}

	HookWidget(vodTrackCheckbox.data(), &QCheckBox::clicked, &OBSBasicSettings::OutputsChanged);

	vodTrackLayout->addStretch();
	vodTrackLayout->setContentsMargins(0, 0, 0, 0);

	vodTrackContainer->setLayout(vodTrackLayout);

	ui->advOutTopLayout->insertRow(2, vodTrackCheckbox, vodTrackContainer);

	bool vodTrackEnabled = config_get_bool(main->Config(), "AdvOut", "VodTrackEnabled");
	vodTrackCheckbox->setChecked(vodTrackEnabled);
	vodTrackContainer->setEnabled(vodTrackEnabled);

	connect(vodTrackCheckbox, &QCheckBox::clicked, vodTrackContainer, &QWidget::setEnabled);

	int trackIndex = config_get_int(main->Config(), "AdvOut", "VodTrackIndex");
	for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
		vodTrack[i]->setChecked((i + 1) == trackIndex);
	}
}
