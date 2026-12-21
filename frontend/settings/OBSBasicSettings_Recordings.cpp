#include "OBSBasicSettings.hpp"
#include "OBSBasicSettings_Sections.hpp"

#include <utility/AdvancedOutput.hpp>
#include <utility/EncoderPool.hpp>
#include <widgets/OBSBasic.hpp>

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <vector>

/* The Recording tab's multi-recording cards (B25).
 *
 * WHAT THIS PAGE IS FOR. The engine has recorded N independent files since round 122 - `[Recording-<id>]` sections
 * of the profile, each with its own output, its own positional video track list (`recording_<id>_encoder.json`) and
 * its own audio tracks - and the user's report of 2026-12-02 was that none of it is reachable: "it is still very
 * unclear how I add multiple video or audio tracks to a recording with the OBS you have launched". They were right
 * twice over: the extras had no UI at all, and the primary recorder's section offered **one** video picker and
 * **one** audio picker whose handlers staged a single-element vector, so even recording 1 could not gain a second
 * track by clicking. This page is the widget that was missing for both, and it is why §9.2 says the widget is the
 * source of truth for what the UI offers: a value with no widget is a value the user cannot set.
 *
 * ONE HOME PER VALUE (§9.1). Recording 1 keeps every field it always had on this tab - container, path, file
 * naming, the mixer checkboxes - so its card exposes only the two things that had no surface anywhere: its video
 * and audio track lists. A field the primary already edits elsewhere appears in the card's summary line, naming the
 * control that owns it, never as a second editor: two widgets for one key is how a page ends up storing a value the
 * session does not read.
 *
 * STAGED, NOT LIVE (§9.1). Every card writes into `recordingEdits`, the dialog's own copy, and Apply is what puts it
 * into the profile (`SaveRecordingSections`, called from `SaveOutputSettings`) - the rule the destination cards
 * follow, and the reason a Cancel costs nothing. The runtime reads the profile at start, so nothing here touches a
 * recording that is already writing.
 *
 * RESTATED IN PLACE (§9.12). An edit of a field rebuilds nothing: the card's own closures (`RecordingTrackTable`)
 * re-lay its rows and restate its summary. Only the two structural actions - add a recording, remove one - go
 * through `RebuildRecordingCards()`, and both are reached from buttons inside the rebuilt region, so the rebuild is
 * deferred to keep the sender alive.
 *
 * POSITIONAL LISTS (§9.13). A slot that names nothing is **absent** from the list, never a null entry: the engine
 * refuses a hole rather than renumbering, so remove takes the entry out and the rows close up. The head entry of a
 * video picker ("the profile's shared encoder") means exactly that - drop this slot - and the count the card prints
 * is the list's length, which is the number the muxer's track order follows.
 *
 * A NUMBER THE USER EDITS IS A PROMISE (§9.14). A container that cannot carry more than one video stream is refused
 * on the card and in the log by the same words (`AdvancedOutput::FormatCarriesVideoTracks`, the engine's own
 * predicate), and a def whose shape fields are empty takes the profile's shape - which is why a row states the
 * def's fields and never only its label. */

namespace {

/* The ids a profile may carry - the engine's own number, not a copy of it: `StartExtraRecordings` is the loop that
 * starts them, and a card whose recording the loop would never reach is §9.14's decorative setting with a name tag
 * on it. One owner, so the two cannot drift. */
constexpr int MAX_EXTRA_RECORDINGS = AdvancedOutput::MAX_EXTRA_RECORDINGS;

/* The mixer count an audio row may name: the same six the profile's own track checkboxes use. */
constexpr int MAX_RECORDING_MIXES = 6;

const char *PRIMARY_ID = "1";

/* Does the profile's recorder write through the FFmpeg recorder rather than through OBS's own muxer? The
 * Recordings card asks because the answer decides whether the container, the folder and the file name are
 * the card's fields at all: a field that edits a key nobody reads is §9.14's decorative number, so the card
 * declines to show them and names who owns the file instead. The rule and its proof sit with the one place
 * that reads them, below. */
static bool PrimaryRecordsViaFFmpegMuxer(config_t *config, const QComboBox *typeCombo)
{
	/* The rule is the type, and the proof is the two conditions that read the file family:
	 * `if (!ffmpegOutput || ffmpegRecording)` at AdvancedOutput.cpp:2723 (StartRecording) and :3326
	 * (StartReplayBuffer) - the [AdvOut] RecFilePath / RecFormat2 / RecFileNameWithoutSpace family is
	 * consulted exactly when the recorder is NOT the ffmpeg one, whether that one writes a file
	 * (FFOutputToFile, and then it reads the FF* family) or a URL (and then it reads neither). Offering a
	 * field whose key no reader has is 9.14's decorative number, so the card defers on the type alone.
	 *
	 * The staged value is the truth for the card: Apply is what writes [AdvOut] RecType
	 * (OBSBasicSettings.cpp, through RecTypeFromIdx), so the file fields follow the type the user has just
	 * chosen rather than the session they left (9.1) - and the page's own FFmpeg tests read this same
	 * combo the same way (currentIndex() == 1). The config answers only for a page that has not loaded the
	 * combo yet. */
	const char *type = config_get_string(config, "AdvOut", "RecType");
	return typeCombo ? (typeCombo->currentIndex() == 1)
			 : (type && QString::fromUtf8(type).compare(QLatin1String("FFmpeg"), Qt::CaseInsensitive) == 0);
}

QString RecordingSectionName(const std::string &id)
{
	return QStringLiteral("Recording-%1").arg(QString::fromStdString(id));
}

/* The reference file of one recording, in the pool's reference shape. Recording 1 is "recording_encoder.json" and
 * the extras are named by their id, which is also the ini suffix (§9.1's per-scope storage).
 *
 * Do NOT read this as "the name the recorder has always used" - that name is recordEncoder.json, a different file
 * with a different job: the legacy single-encoder blob the recorder falls back to when a recording names no
 * references (OBSBasicSettings_EncoderPool deletes it for exactly that reason), written by the advanced recorder's
 * own settings and carrying no track list at all. The two coexist by design, and collapsing their names would erase
 * the legacy fallback rather than tidy it. */
std::string RecordingRefsFile(const std::string &id)
{
	return (id == PRIMARY_ID) ? std::string("recording_encoder.json") : ("recording_" + id + "_encoder.json");
}

/* A section IS a recording, and the engine's test is "either key proves someone added one" (`StartExtraRecordings`).
 * The page asks the same question so that a section in the profile is a card on the page and one that is not, is
 * not - no third state where the page shows a card the session will never start. */
bool RecordingSectionInProfile(config_t *config, const std::string &id)
{
	if (id == PRIMARY_ID)
		return true;
	const QByteArray section = RecordingSectionName(id).toUtf8();
	return config_has_user_value(config, section.constData(), "Format") ||
	       config_has_user_value(config, section.constData(), "Name");
}

/* The next id a new recording may take. Gaps are kept rather than compacted: `[Recording-3]` with no
 * `[Recording-2]` is a profile someone edited by hand, and renumbering it under the user's fingers would move both
 * the file-name suffix the engine appends and the reference file out from under them. */
int NextFreeRecordingId(config_t *config)
{
	for (int id = 2; id <= MAX_EXTRA_RECORDINGS; id++) {
		if (!RecordingSectionInProfile(config, std::to_string(id)))
			return id;
	}
	return 0;
}

QString ReadConfigString(config_t *config, const char *section, const char *key)
{
	const char *value = config_get_string(config, section, key);
	return value ? QString::fromUtf8(value) : QString();
}

/* How many mixes a bitmask names. `std::popcount` is C++20 and this target builds C++17, so the count is its own
 * three lines rather than a standard function the CI's compilers do not all agree on. */
int CountBits(int value)
{
	int count = 0;
	unsigned bits = unsigned(value);
	while (bits) {
		count += int(bits & 1u);
		bits >>= 1;
	}
	return count;
}

/* Which of the three things the recorder encodes with when a card names no video definition of its own, in the
 * order AdvancedOutput applies it: the profile recorder's first definition (AdvancedOutput.cpp:218), then the
 * legacy [AdvOut] RecEncoder + recordEncoder.json pair that
 * StreamingDestinations::migrateProfileRecorderToOwnDef consumes into a definition and which a hand-written
 * profile can still carry, then the streaming encoder - OBS's own "same as stream", and the profile default
 * (`useStreamEncoder`, AdvancedOutput.cpp:133). The card states which one it will run on and names the codec,
 * because an invisible fallback is exactly how this profile recorded x265 for two months with no row on any page
 * saying so (AGENTS 9.11, and 9.14: a number the user cannot see is a number nobody can trust). */
enum class RecorderSource {
	Def,
	LegacyPair,
	StreamEncoder,
};

const QString CodecWord(const std::string &type)
{
	const QString word = EncoderShapeCodecWord(type);
	return word.isEmpty() ? QString::fromStdString(type) : word;
}

std::string RecorderCodecId(const EncoderPool &pool, const RecordingCardModel *primary,
			    const StreamingDestinations &dests, RecorderSource *source)
{
	if (primary && !primary->videoDefs.empty()) {
		if (const EncoderDef *def = pool.find(primary->videoDefs.front()); def && !def->type.empty()) {
			*source = RecorderSource::Def;
			return def->type;
		}
	}
	if (const auto legacy = dests.profileRecordingEncoder(); legacy && !legacy->type.empty()) {
		*source = RecorderSource::LegacyPair;
		return legacy->type;
	}
	*source = RecorderSource::StreamEncoder;
	if (const auto stream = dests.profileStreamEncoder(); stream && !stream->type.empty())
		return stream->type;
	return std::string();
}

} // namespace

/* The staged answer to "what does the recorder the Record button starts encode with", reached through the same
 * resolver the card's sentence uses so the two cannot disagree (AGENTS 9.14): the primary card's first definition,
 * then the legacy [AdvOut] RecEncoder + recordEncoder.json pair the migration consumes, then the streaming encoder.
 * A new recording video track seeds its codec from this, because seeding it from [AdvOut] RecEncoder alone started
 * handing out the *stream's* codec the moment the sweep removed the key - a different bitstream than the one the
 * recorder runs. Empty when the profile names no codec at all. */
std::string OBSBasicSettings::primaryRecorderCodecId()
{
	RecorderSource source = RecorderSource::StreamEncoder;
	return RecorderCodecId(destinationEdits.encoderPool(), FindRecordingCard(PRIMARY_ID), destinationEdits,
			       &source);
}

/* The profile's declared state, read when the dialog opens. Each card then edits its own copy and Apply writes the
 * copies back - the dialog's model, not the profile's (§9.1). */
void OBSBasicSettings::LoadRecordingCards()
{
	recordingEdits.clear();

	config_t *config = main->Config();
	const std::filesystem::path profileDir = main->GetCurrentProfile().path;

	auto add = [this, config, &profileDir](const std::string &id) {
		RecordingCardModel card;
		card.id = id;
		card.extra = (id != PRIMARY_ID);
		card.inProfile = RecordingSectionInProfile(config, id);
		if (!card.inProfile)
			return;

		const QByteArray section = RecordingSectionName(id).toUtf8();
		const char *sec = section.constData();
		if (card.extra) {
			card.name = ReadConfigString(config, sec, "Name");
			if (card.name.isEmpty())
				card.name = QTStr("Basic.Settings.Output.Recordings.Name.Default")
						    .arg(QString::fromStdString(id));
			/* Absent = on, the EnableMultitrackVideo idiom (§9.11): a switch no widget could
			 * reach before this page existed must not become an off switch now, so the checkbox
			 * states the value that is already in force rather than defaulting the key. */
			card.enabled = !config_has_user_value(config, sec, "Enabled") ||
				       config_get_bool(config, sec, "Enabled");
			card.format = ReadConfigString(config, sec, "Format");
			card.filePath = ReadConfigString(config, sec, "FilePath");
			card.fileName = ReadConfigString(config, sec, "FileName");
			card.noSpace = config_get_bool(config, sec, "FileNameWithoutSpace");
			card.tracks = int(config_get_int(config, sec, "Tracks"));
		} else {
			/* Recording 1 - the recorder the Record button starts - is a card like any other: its
			 * name, its on/off switch and its file fields live HERE, and the tab's old rows for the
			 * container, the folder and the file spacing were retired with this change so the card
			 * is their only editor (§9.1). Its storage stays the family the engine reads for the
			 * primary connection - [AdvOut] RecFormat2 / RecFilePath / RecFileNameWithoutSpace
			 * (AdvancedOutput::SetupRecording) - because the replay buffer (AdvancedOutput.cpp:535)
			 * and the missing-files check (ScreenshotObj.cpp:161) read those same keys; inventing a
			 * second home for them would split one value across two files. The two values the
			 * primary never had - a name of its own and a switch that can take it off - live in
			 * [Recording-1], beside the reference file that already carries its track lists. */
			card.name = ReadConfigString(config, sec, "Name");
			if (card.name.isEmpty())
				card.name = QTStr("Basic.Settings.Output.Recordings.Name.Default")
						    .arg(QString::fromStdString(id));
			/* Absent = on, the same idiom as the extras above: a switch that no widget could reach
			 * before this round must not read as "off" for every existing profile. */
			card.enabled = !config_has_user_value(config, sec, "Enabled") ||
				       config_get_bool(config, sec, "Enabled");
			card.format = ReadConfigString(config, "AdvOut", "RecFormat2");
			card.filePath = ReadConfigString(config, "AdvOut", "RecFilePath");
			card.fileName = ReadConfigString(config, sec, "FileName");
			card.noSpace = config_get_bool(config, "AdvOut", "RecFileNameWithoutSpace");
			card.tracks = int(config_get_uint(config, "AdvOut", "RecTracks"));
			/* The rows the tab's "Recording Settings" box carried until round 148. The engine reads
			 * this family for the primary recorder - SetupRecording's rescale, muxer and splitting
			 * arguments, and the replay buffer behind it - so the card stages the same keys instead of
			 * inventing a second home for them (§9.1), and SaveRecordingSections is their only writer
			 * now that the box is off the page. */
			card.flvTrack = static_cast<int>(config_get_int(config, "AdvOut", "FLVTrack"));
			card.muxCustom = ReadConfigString(config, "AdvOut", "RecMuxerCustom");
			card.splitFile = config_get_bool(config, "AdvOut", "RecSplitFile");
			card.splitFileType = ReadConfigString(config, "AdvOut", "RecSplitFileType");
			card.splitFileTime = static_cast<int>(config_get_int(config, "AdvOut", "RecSplitFileTime"));
			card.splitFileSize = static_cast<int>(config_get_int(config, "AdvOut", "RecSplitFileSize"));
		}
		if (card.format.isEmpty())
			card.format = QStringLiteral("mkv");
		if (card.tracks <= 0)
			card.tracks = 1;
		/* A key nobody wrote reads as the default OBSBasic set, and a hand-edited profile can carry
		 * anything: the row cannot show a bus that does not exist. */
		if (card.flvTrack < 1 || card.flvTrack > MAX_RECORDING_MIXES)
			card.flvTrack = 1;
		if (card.splitFileType.isEmpty())
			card.splitFileType = QStringLiteral("Time");

		/* A file that exists but cannot be used refuses by name, the way the engine refuses it at
		 * start (§3b's family of silent fallbacks): the card shows the reason instead of editing a
		 * list the session will not read. */
		const EncoderRefs refs = EncoderPool::loadRefs(profileDir, RecordingRefsFile(card.id));
		card.refsError = QString::fromStdString(refs.error);
		card.videoDefs = refs.video;
		card.audioDefs = refs.audio;
		recordingEdits.push_back(std::move(card));
	};

	add(PRIMARY_ID);
	for (int id = 2; id <= MAX_EXTRA_RECORDINGS; id++)
		add(std::to_string(id));
}

/* One card's summary line - the answer a closed card still owes. It is built by a function and called on every
 * restatement, never captured at build time (§9.1), because the container and the track counts move while the page
 * is open and a stale sentence under a control is the state the card was opened in. */
/* The name of a recording container this build no longer offers, in the words the page used to write
 * it: the four locale entries stay for exactly this reader, and only the suffix is new. The card that
 * replaced the tab's format combo took this over from OBSBasicSettings.cpp, where the retired row used
 * it while loading [AdvOut] RecFormat2. */
static QString RetiredRecFormatName(const QString &format)
{
	static const struct {
		const char *id;
		const char *key;
	} retired[] = {
		{"mp4", "Basic.Settings.Output.Format.MP4"},
		{"mov", "Basic.Settings.Output.Format.MOV"},
		{"fragmented_mp4", "Basic.Settings.Output.Format.fMP4"},
		{"fragmented_mov", "Basic.Settings.Output.Format.fMOV"},
	};

	for (const auto &entry : retired) {
		if (format == QLatin1String(entry.id))
			return QTStr(entry.key);
	}

	return format;
}

/* The label for a container a profile names that this build no longer offers, and the one sentence
 * saying so. The page's retired recording row did this on its load path (it added the value to its own
 * combo, greyed it, and logged "profile format '%s' is not offered any more"); with the container now
 * edited on the card, the card is the only place that discovers the state, so it speaks it here
 * (§9.11: retiring a widget may not retire what it guarded, and §9.14: a request that cannot be
 * honoured is announced). The value itself is never rewritten - hiding a choice is not a licence to
 * change what a person records with. */
static QString RetiredFormatLabel(const QString &value)
{
	blog(LOG_INFO,
	     "recording card: profile format '%s' is not offered any more - the card shows it as it stands, "
	     "and choosing another container is the user's call",
	     value.toUtf8().constData());
	return RetiredRecFormatName(value) + QLatin1Char(' ') + QTStr("Basic.Settings.Output.Format.Retired");
}

QString OBSBasicSettings::RecordingCardSummary(const std::string &id) const
{
	const RecordingCardModel *card = FindRecordingCard(id);
	if (!card)
		return QString();

	QStringList parts;
	parts << QTStr("Basic.Settings.Output.Recordings.Summary.Format").arg(card->format);
	/* The folder, with the name of the control that owns it when the card does not (§9.1): a summary that
	 * reads "C:\ Videos" for recording 1 would claim the card edits what it does not. */
	if (!card->filePath.isEmpty())
		parts << QTStr("Basic.Settings.Output.Recordings.Summary.Folder").arg(card->filePath);
	else if (card->extra)
		parts << QTStr("Basic.Settings.Output.Recordings.Summary.Folder.Profile");
	if (!card->enabled)
		parts << QTStr("Basic.Settings.Output.Recordings.Summary.Off");

	/* The track counts, in the wire's vocabulary: the video list's length and the audio list's length (or
	 * the mix count the bitmask names while no audio defs are listed). These are the numbers the muxer's
	 * track order follows, so they are the ones worth reading without opening the card. */
	const size_t videos = card->videoDefs.size();
	/* The count the wire carries: the audio list's length when defs name the tracks, and the number of
	 * mixes the bitmask names while they do not - the two shapes the engine offers for sound. */
	const size_t audios = !card->audioDefs.empty() ? card->audioDefs.size() : size_t(CountBits(card->tracks));
	parts << QTStr("Basic.Settings.Output.Recordings.Summary.Tracks").arg(int(videos)).arg(int(audios));

	/* Refuse out loud, on the card, with the engine's own predicate (§9.14): a container that cannot carry
	 * more than one video stream is not a promise this page may make silently. */
	if (videos > 1 && !AdvancedOutput::FormatCarriesVideoTracks(card->format.toUtf8().constData()))
		parts << QTStr("Basic.Settings.Output.Recordings.Warning.OneVideoTrack");

	return parts.join(QStringLiteral("  |  "));
}

/* The page's head: a title, one line of prose, the cards, and the button that adds one. Placed at the top of the
 * Recording tab's scroll contents - where the single-pair of reference combos used to sit - with the definition
 * pane below it, because the def form stays **one copy** for the whole page (mock notes §2, AGENTS 9.18: three live
 * copies of the same plugin form is what made the Streaming card unreadable). */
void OBSBasicSettings::SetupRecordingsSection()
{
	LoadRecordingCards();

	recordingsGroup_ = new QGroupBox(QTStr("Basic.Settings.Output.Recordings.Title"), this);
	recordingsGroup_->setObjectName("recordingsGroup");
	auto *outer = new QVBoxLayout(recordingsGroup_);

	auto *desc = SecondaryLabel(QTStr("Basic.Settings.Output.Recordings.Desc"));
	desc->setObjectName("recordingsDesc");
	outer->addWidget(desc);

	recordingsListLayout_ = new QVBoxLayout;
	recordingsListLayout_->setSpacing(8);
	outer->addLayout(recordingsListLayout_);

	auto *head = new QHBoxLayout;
	addRecordingButton_ = new QPushButton(QTStr("Basic.Settings.Output.Recordings.Add"), recordingsGroup_);
	addRecordingButton_->setObjectName("recordingsAdd");
	addRecordingButton_->setToolTip(QTStr("Basic.Settings.Output.Recordings.Add.ToolTip"));
	head->addWidget(addRecordingButton_);
	head->addStretch(1);
	outer->addLayout(head);

	connect(addRecordingButton_, &QPushButton::clicked, this, [this]() { AddRecording(); });

	ui->verticalLayout_21->insertWidget(0, recordingsGroup_);
	RebuildRecordingCards();
	recordingPoolPane_ = SetupEncoderPoolPane(ui->verticalLayout_21, 1, false);

	/* The profile's "Recording Settings" and "Encoder Settings" boxes are off this page (round 148).
	 *
	 * They stood under the definitions list whatever that list held, so the encoder form of the profile's
	 * *shared* recorder - its rate control, bitrate, CRF, keyframe interval, preset, profile and tune -
	 * read as the settings of the definition a person had just clicked, while it answered to nothing on
	 * screen. The report of 2026-12-04, with the two boxes circled: "remove the dead default settings that
	 * are displayed there. If you click in the encoder definitions box on something, only then should it
	 * show those settings for the selected track". An encoder's settings have one editor now: the
	 * definition, whose own form the pane below renders for the selected row - which is what t42's
	 * `rec-picked` tag already measures.
	 *
	 * What those boxes carried that is *not* an encoder's setting - the buses this recording uploads, the
	 * single track an flv file carries, the muxer's arguments and its splitting - is the primary card's own
	 * rows now (BuildRecordingCard / BuildRecordingTrackSections), and the profile's recording rescale is
	 * read from [AdvOut] and spoken on the card, which names a definition's shape row as the way to change
	 * it (§9.14). The two encoder combos were the exception, and the claim made here when they were hidden -
	 * that the replacement, the definitions pane, was already built - held only for a card that names a
	 * definition. The card the Record button starts named none, so it recorded on [AdvOut] RecEncoder and
	 * recordEncoder.json with no row on any page showing or changing them, and this profile wrote x265 that
	 * way for two months until the user asked, on 2026-12-04, why the recording was x265 when nothing
	 * configures it (§9.11). That hole is what this round closes: the pair is no longer the recorder's home -
	 * StreamingDestinations::migrateProfileRecorderToOwnDef turns it into a definition the card names and
	 * edits, write() stopped saving the two hidden combos, and a recorder emptied back to nothing follows the
	 * stream's encoder, which its card now says out loud and names the codec.
	 *
	 * The widgets stay in the form for this round, because three of the page's features still read them,
	 * and SyncRetiredRecordingRows keeps those answers equal to the card's. Their .ui entries and those
	 * readers go in the round after this one; nothing reads the encoder keys into a widget or writes them
	 * back any more. */
	ui->advOutRecTopContainer->setVisible(false);
	ui->advOutRecEncoderProps->setVisible(false);
}

RecordingCardModel *OBSBasicSettings::FindRecordingCard(const std::string &id)
{
	for (auto &card : recordingEdits) {
		if (card.id == id)
			return &card;
	}
	return nullptr;
}

const RecordingCardModel *OBSBasicSettings::FindRecordingCard(const std::string &id) const
{
	for (const auto &card : recordingEdits) {
		if (card.id == id)
			return &card;
	}
	return nullptr;
}

const RecordingCardModel *OBSBasicSettings::PrimaryRecordingCard() const
{
	for (const auto &card : recordingEdits) {
		if (!card.extra)
			return &card;
	}
	return nullptr;
}

/* Tear the cards down and lay them out again from the model. Structural only - add, remove, and the dialog's own
 * first build. A field edit never comes here (§9.12): this destroys the widgets the user is standing in, and the
 * probe step that follows the edit. */
void OBSBasicSettings::RebuildRecordingCards()
{
	if (!recordingsListLayout_)
		return;

	while (QLayoutItem *item = recordingsListLayout_->takeAt(0)) {
		if (QWidget *w = item->widget())
			RemoveWidgetForDeletion(w);
		delete item;
	}
	recordingCardWidgets.clear();

	for (const auto &card : recordingEdits)
		recordingsListLayout_->addWidget(BuildRecordingCard(card.id));
}

/* Add a recording. The card is created from what the profile already does - the same container, the same folder,
 * the same mixes as the primary - because a new recording that starts as a surprise is worse than one that starts
 * as a copy: the first file it writes is the file the user was already getting, and every field is then edited from
 * here (§9.14's seed rule, which is how a destination's private def is seeded too). */
void OBSBasicSettings::AddRecording()
{
	config_t *config = main->Config();
	const int id = NextFreeRecordingId(config);
	if (id == 0) {
		/* Spoken, not swallowed: the page offered a button and the answer is no (§9.14). */
		QMessageBox::warning(this, QTStr("Basic.Settings.Output.Recordings.Add"),
				     QTStr("Basic.Settings.Output.Recordings.Add.Limit"));
		return;
	}

	RecordingCardModel card;
	card.id = std::to_string(id);
	card.extra = true;
	card.inProfile = false;
	card.enabled = true;
	card.name = QTStr("Basic.Settings.Output.Recordings.Name.Default").arg(id);
	card.format = ReadConfigString(config, "AdvOut", "RecFormat2");
	if (card.format.isEmpty())
		card.format = QStringLiteral("mkv");
	card.tracks = int(config_get_uint(config, "AdvOut", "RecTracks"));
	if (card.tracks <= 0)
		card.tracks = 1;
	recordingEdits.push_back(std::move(card));

	/* Deferred: this runs from a click on a button that lives inside the region the rebuild destroys - the
	 * synchronous pass would delete the sender whose clicked() is still on the stack (§9.12). */
	QTimer::singleShot(0, this, [this]() {
		RebuildRecordingCards();
		OutputsChanged();
	});
}

/* Remove a recording: the model entry, the profile section's keys, and the reference file. The file goes with it -
 * a leftover `recording_4_encoder.json` is a claim the page no longer makes, and the next `[Recording-4]` someone
 * adds by hand would read it (§9.5's sweep, in the one place this page can do it). */
void OBSBasicSettings::RemoveRecording(const std::string &id)
{
	if (id == PRIMARY_ID)
		return;

	auto *card = FindRecordingCard(id);
	const QString name = card ? card->name : QString::fromStdString(id);
	const auto answer = QMessageBox::question(this, QTStr("Basic.Settings.Output.Recordings.Remove"),
						  QTStr("Basic.Settings.Output.Recordings.Remove.Confirm").arg(name),
						  QMessageBox::Yes, QMessageBox::No);
	if (answer != QMessageBox::Yes)
		return;

	recordingEdits.erase(std::remove_if(recordingEdits.begin(), recordingEdits.end(),
					    [&id](const RecordingCardModel &c) { return c.id == id; }),
			     recordingEdits.end());
	recordingCardWidgets.erase(id);

	EncoderPool::removeRefsFile(main->GetCurrentProfile().path, RecordingRefsFile(id));
	blog(LOG_INFO, "recording %s '%s' removed - its profile keys and reference file go with it", id.c_str(),
	     name.toUtf8().constData());

	QTimer::singleShot(0, this, [this]() {
		RebuildRecordingCards();
		OutputsChanged();
	});
}

/* One card. Its header carries what a collapsed card still has to answer (name, on/off, and the summary line), and
 * its body is the sections; the card opens with File and Video tracks shown and the rest shut, which is the rule
 * locked for the Streaming tab. The sections start shut by themselves and are opened here through `setOpen`, the one
 * writer that moves the arrow and the body together (§9.19 - a default flipped to shut without that writer reads as
 * closed while its rows stay laid out). */
QWidget *OBSBasicSettings::BuildRecordingCard(const std::string &id)
{
	const QString qid = QString::fromStdString(id);
	auto *model = FindRecordingCard(id);
	if (!model)
		return new QWidget(this);

	auto *box = new QGroupBox(this);
	box->setObjectName(QStringLiteral("recordingCard_") + qid);
	auto *lay = new QVBoxLayout(box);
	lay->setContentsMargins(8, 4, 8, 8);
	lay->setSpacing(4);

	auto *head = new QHBoxLayout;
	RecordingCardWidgets &widgets = recordingCardWidgets[id];

	/* Every card carries its own name and its own on/off switch - recording 1 included. The primary
	 * used to be a bold label with no controls at all, which left the one recorder the Record button
	 * starts as the single thing on this page a person could neither rename nor take off (§9.2: a
	 * value with no widget is a value the user cannot set). It is named like its siblings now, from
	 * the same string the extras get, because "the profile's recorder" was the name of a thing this
	 * round retires. The remove button stays with the extras: deleting what the Record button drives
	 * is not a choice this page can offer and then refuse, so it offers none. */
	auto *name = new QLineEdit(model->name, box);
	name->setObjectName(QStringLiteral("recName_") + qid);
	name->setPlaceholderText(QTStr("Basic.Settings.Output.Recordings.Name.Placeholder"));
	connect(name, &QLineEdit::editingFinished, this, [this, id, name]() {
		if (auto *c = FindRecordingCard(id)) {
			c->name = name->text();
			RestateRecordingCard(id);
			OutputsChanged();
		}
	});
	head->addWidget(name, 2);

	auto *enabled = new QCheckBox(QTStr("Basic.Settings.Output.Recordings.Enabled"), box);
	enabled->setObjectName(QStringLiteral("recEnabled_") + qid);
	enabled->setChecked(model->enabled);
	if (!model->extra)
		enabled->setToolTip(QTStr("Basic.Settings.Output.Recordings.Enabled.Primary.ToolTip"));
	connect(enabled, &QCheckBox::toggled, this, [this, id](bool on) {
		if (auto *c = FindRecordingCard(id)) {
			c->enabled = on;
			RestateRecordingCard(id);
			OutputsChanged();
		}
	});
	head->addWidget(enabled);

	if (model->extra) {
		auto *remove = new QToolButton(box);
		remove->setObjectName(QStringLiteral("recRemove_") + qid);
		remove->setText(QStringLiteral("\u2715"));
		remove->setAutoRaise(true);
		remove->setToolTip(QTStr("Basic.Settings.Output.Recordings.Remove.ToolTip"));
		connect(remove, &QToolButton::clicked, this, [this, id]() { RemoveRecording(id); });
		head->addWidget(remove);
	}

	auto *summary = new ElidedLabel(QString(), box);
	summary->setObjectName(QStringLiteral("recSummary_") + qid);
	summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	widgets.summary = summary;
	lay->addLayout(head);
	lay->addWidget(summary);

	/* --- File ---------------------------------------------------------------------------
	 * Every card owns its file now: the container, the folder, the file name and the spacing are this
	 * section's values for recording 1 exactly as they are for an extra. The tab's old rows for those
	 * keys retired with this round, which is what keeps one value to one editor (§9.1) - the primary's
	 * card used to point at widgets elsewhere on the page, so the recorder the Record button starts had
	 * its file decided somewhere the person configuring it was not looking. The one state that is not
	 * the card's to edit is the FFmpeg muxer's, named below. */
	/* The section is built for every card, whatever the recorder type says: the rule that decides
	 * whether these fields are the card's to edit is read by the restatement, not by a branch here
	 * (§9.2 - a control built behind a rule can only ever describe the moment the dialog was opened). */
	{
		auto *file = new CardSection(QTStr("Basic.Settings.Output.Recordings.File.Title"),
					     QStringLiteral("recFileToggle_") + qid, box);
		file->setObjectName(QStringLiteral("recFile_") + qid);
		lay->addWidget(file);
		widgets.fileSection = file;

		auto *form = new QFormLayout;
		form->setContentsMargins(0, 0, 0, 0);
		file->bodyLayout()->addLayout(form);

		auto *format = new QComboBox(box);
		format->setObjectName(QStringLiteral("recFormat_") + qid);
		/* Written out here, not copied from the tab's combo: `SetupRecordingsSection()` runs some six
		 * hundred lines before that combo's `addItem` block executes, so a copy taken here produced an
		 * empty picker and reported the card's own MKV as "no longer offered" (measured 2026-12-02, the
		 * first review of this page). These are the strings the recorder itself switches on
		 * (`FormatCarriesVideoTracks`, `PrepareExtraRecording`), so a card cannot offer a container the
		 * session would not write; the labels are the keys the Output page already uses. */
		/* The containers this build offers, in the page's own words - deliberately the legacy
		 * recording combo's list and not a fresh one. MP4, MOV and the two fragmented names are NOT
		 * here: they are the same two containers the hybrid entries already are, written by the
		 * ffmpeg muxer instead of OBS's own mp4-mux, and the page retired them on the grounds that
		 * an unfinished ffmpeg MP4 is unrecoverable (OutputWarnings.MP4Recording) - "one recorder,
		 * one MP4" (OBSBasicSettings.cpp:955). A card that re-listed them would undo that decision
		 * the moment it became the only editor of [AdvOut] RecFormat2. "rtmp_tmp" is likewise not a
		 * choice: it names a file the recorder writes behind the user's back, not a container to
		 * record into. */
		static const QList<QPair<QString, QString>> formats = {
			{QStringLiteral("flv"), QTStr("Basic.Settings.Output.Format.FLV")},
			{QStringLiteral("mkv"), QTStr("Basic.Settings.Output.Format.MKV")},
			{QStringLiteral("hybrid_mp4"), QTStr("Basic.Settings.Output.Format.hMP4")},
			{QStringLiteral("hybrid_mov"), QTStr("Basic.Settings.Output.Format.hMOV")},
			{QStringLiteral("mpegts"), QTStr("Basic.Settings.Output.Format.TS")},
			{QStringLiteral("hls"), QTStr("Basic.Settings.Output.Format.HLS")},
		};
		for (const auto &entry : formats) {
			const QString label = entry.second.isEmpty() || (!entry.second.contains(QLatin1Char(' ')) &&
									 entry.second.contains(QLatin1Char('.')))
						      ? entry.first
						      : entry.second;
			format->addItem(label, entry.first);
		}
		const qsizetype at = format->findData(model->format);
		if (at >= 0) {
			format->setCurrentIndex(at);
		} else if (!model->format.isEmpty()) {
			/* A container a hand-edited profile named that the page no longer offers - mp4 and
			 * mov among them: keep it visible in the words the page used to write it, grey it so it
			 * cannot be re-picked as a choice this build makes, and say so in the log. Emptying the
			 * combo would make the card read a container the profile does not carry while the session
			 * went on writing the old one, and the tab's retired row protected exactly this before
			 * the field moved onto the card (§9.11: retiring a widget may not retire what it
			 * guarded). */
			format->addItem(RetiredFormatLabel(model->format), model->format);
		}
		connect(format, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, id, format](int) {
			if (auto *c = FindRecordingCard(id)) {
				c->format = format->currentData().toString();
				/* The container decides whether a second video track is a promise or a
				 * refusal, so the rows and their note restate with it (§9.14). */
				RestateRecordingCard(id);
				RestateRecordingTracks(id);
				OutputsChanged();
				/* The container is also what decides which recording encoders are
				 * compatible, and that check used to hang off the tab's now-retired format
				 * combo - so the card that replaced it drives it (§9.11: retiring a widget
				 * may not retire the warning it produced). Only the primary's container is
				 * the profile's recording container. */
				if (id == PRIMARY_ID)
					AdvOutRecCheckCodecs();
			}
		});
		form->addRow(QTStr("Basic.Settings.Output.Recordings.File.Format"), format);
		widgets.formatCombo = format;

		auto *folderRow = new QHBoxLayout;
		auto *folder = new QLineEdit(model->filePath, box);
		folder->setObjectName(QStringLiteral("recFolderPath_") + qid);
		folder->setPlaceholderText(QTStr("Basic.Settings.Output.Recordings.File.Folder.Placeholder"));
		folderRow->addWidget(folder, 1);
		auto *browse = new QPushButton(QTStr("Basic.Settings.Output.Recordings.File.Folder.Browse"), box);
		browse->setObjectName(QStringLiteral("recFolderBrowse_") + qid);
		folderRow->addWidget(browse);
		form->addRow(QTStr("Basic.Settings.Output.Recordings.File.Folder"), folderRow);
		widgets.folderEdit = folder;

		connect(browse, &QPushButton::clicked, this, [this, id, folder]() {
			const QString dir = QFileDialog::getExistingDirectory(
				this, QTStr("Basic.Settings.Output.Recordings.File.Folder.Browse"), folder->text());
			if (dir.isEmpty())
				return;
			folder->setText(dir);
			if (auto *c = FindRecordingCard(id)) {
				c->filePath = dir;
				RestateRecordingCard(id);
				OutputsChanged();
			}
		});
		connect(folder, &QLineEdit::editingFinished, this, [this, id, folder]() {
			if (auto *c = FindRecordingCard(id)) {
				c->filePath = folder->text();
				RestateRecordingCard(id);
				OutputsChanged();
			}
		});

		auto *fileName = new QLineEdit(model->fileName, box);
		fileName->setObjectName(QStringLiteral("recFileName_") + qid);
		fileName->setPlaceholderText(QTStr("Basic.Settings.Output.Recordings.File.Name.Placeholder"));
		form->addRow(QTStr("Basic.Settings.Output.Recordings.File.Name"), fileName);
		widgets.fileNameEdit = fileName;
		connect(fileName, &QLineEdit::editingFinished, this, [this, id, fileName]() {
			if (auto *c = FindRecordingCard(id)) {
				c->fileName = fileName->text();
				OutputsChanged();
			}
		});

		auto *noSpace = new QCheckBox(QTStr("Basic.Settings.Output.Recordings.File.NoSpaces"), box);
		noSpace->setObjectName(QStringLiteral("recNoSpace_") + qid);
		noSpace->setChecked(model->noSpace);
		connect(noSpace, &QCheckBox::toggled, this, [this, id](bool on) {
			if (auto *c = FindRecordingCard(id)) {
				c->noSpace = on;
				OutputsChanged();
			}
		});
		form->addRow(QString(), noSpace);

		/* The empty-file-name promise is worth a sentence, because it is the fix the gate found: a
		 * recording that names no file of its own appends " (recording <id>)", which is what stops two
		 * recordings resolving one name and the second truncating the first. It belongs under the file
		 * name, not under the splitting rows - so it is added here, before the block below. */
		file->bodyLayout()->addWidget(SecondaryLabel(QTStr("Basic.Settings.Output.Recordings.File.Name.Note")));

		/* The muxer's own arguments and its splitting - two of the rows the tab's "Recording Settings" box
		 * carried until this round. Neither is an encoder's setting (a definition's form is that) nor a
		 * default the page should keep standing on screen: both describe the file this card names, so both
		 * live here. Built for every card and shown by the restatement (§9.2) - an extra's file is written
		 * from its own [Recording-N] keys, and a primary whose file the FFmpeg muxer owns reads neither of
		 * these two families, which is why they hide with the section above them. */
		auto *fileExtra = new QWidget(box);
		auto *extraForm = new QFormLayout(fileExtra);
		extraForm->setContentsMargins(0, 0, 0, 0);
		file->bodyLayout()->addWidget(fileExtra);
		widgets.fileExtrasRow = fileExtra;

		auto *muxCustom = new QLineEdit(model->muxCustom, fileExtra);
		muxCustom->setObjectName(QStringLiteral("recMuxCustom_") + qid);
		extraForm->addRow(QTStr("Basic.Settings.Output.CustomMuxerSettings"), muxCustom);
		widgets.muxCustomEdit = muxCustom;
		connect(muxCustom, &QLineEdit::editingFinished, this, [this, id, muxCustom]() {
			if (auto *c = FindRecordingCard(id)) {
				c->muxCustom = muxCustom->text();
				OutputsChanged();
			}
		});

		auto *splitRow = new QHBoxLayout;
		splitRow->setContentsMargins(0, 0, 0, 0);
		splitRow->setSpacing(6);
		auto *splitFile = new QCheckBox(QTStr("Basic.Settings.Output.EnableSplitFile"), fileExtra);
		splitFile->setObjectName(QStringLiteral("recSplitFile_") + qid);
		splitFile->setChecked(model->splitFile);
		splitRow->addWidget(splitFile);
		auto *splitType = new QComboBox(fileExtra);
		splitType->setObjectName(QStringLiteral("recSplitType_") + qid);
		splitType->addItem(QTStr("Basic.Settings.Output.SplitFile.TypeTime"), QStringLiteral("Time"));
		splitType->addItem(QTStr("Basic.Settings.Output.SplitFile.TypeSize"), QStringLiteral("Size"));
		splitType->addItem(QTStr("Basic.Settings.Output.SplitFile.TypeManual"), QStringLiteral("Manual"));
		if (const qsizetype at = splitType->findData(model->splitFileType); at >= 0)
			splitType->setCurrentIndex(static_cast<int>(at));
		splitRow->addWidget(splitType, 1);
		extraForm->addRow(QString(), splitRow);
		widgets.splitFileCheck = splitFile;
		widgets.splitTypeCombo = splitType;

		auto *splitTimeLabel = new QLabel(QTStr("Basic.Settings.Output.SplitFile.Time"), fileExtra);
		splitTimeLabel->setObjectName(QStringLiteral("recSplitTimeLabel_") + qid);
		auto *splitTime = new QSpinBox(fileExtra);
		splitTime->setObjectName(QStringLiteral("recSplitTime_") + qid);
		splitTime->setRange(1, 525600);
		splitTime->setSuffix(QStringLiteral(" min"));
		splitTime->setValue(model->splitFileTime > 0 ? model->splitFileTime : 15);
		extraForm->addRow(splitTimeLabel, splitTime);
		widgets.splitTimeSpin = splitTime;
		widgets.splitTimeLabel = splitTimeLabel;

		auto *splitSizeLabel = new QLabel(QTStr("Basic.Settings.Output.SplitFile.Size"), fileExtra);
		splitSizeLabel->setObjectName(QStringLiteral("recSplitSizeLabel_") + qid);
		auto *splitSize = new QSpinBox(fileExtra);
		splitSize->setObjectName(QStringLiteral("recSplitSize_") + qid);
		splitSize->setRange(20, 1073741824);
		splitSize->setSuffix(QStringLiteral(" MB"));
		splitSize->setValue(model->splitFileSize > 0 ? model->splitFileSize : 2048);
		extraForm->addRow(splitSizeLabel, splitSize);
		widgets.splitSizeSpin = splitSize;
		widgets.splitSizeLabel = splitSizeLabel;

		connect(splitFile, &QCheckBox::toggled, this, [this, id](bool on) {
			if (auto *c = FindRecordingCard(id)) {
				c->splitFile = on;
				/* The fields the tick arms, and the one of time/size the chosen mode reads, are the
				 * restatement's answer - not a branch here (§9.2). */
				RestateRecordingCard(id);
				OutputsChanged();
			}
		});
		connect(splitType, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[this, id, splitType](int) {
				if (auto *c = FindRecordingCard(id)) {
					c->splitFileType = splitType->currentData().toString();
					RestateRecordingCard(id);
					OutputsChanged();
				}
			});
		connect(splitTime, &QSpinBox::valueChanged, this, [this, id](int value) {
			if (auto *c = FindRecordingCard(id)) {
				c->splitFileTime = value;
				OutputsChanged();
			}
		});
		connect(splitSize, &QSpinBox::valueChanged, this, [this, id](int value) {
			if (auto *c = FindRecordingCard(id)) {
				c->splitFileSize = value;
				OutputsChanged();
			}
		});

		file->setOpen(true);
	}

	/* Spoken, not quietly hidden (§9.14): when the FFmpeg muxer writes this recording's file, the card
	 * says who owns it and where rather than offering four fields that edit keys the session never
	 * reads. Created always and shown by the restatement, which is the only place the rule is read -
	 * a control whose visibility is a rule is built unconditionally (§9.2), or it describes the moment
	 * the dialog was opened instead of the dialog. */
	auto *ffmpegNote = SecondaryLabel(QTStr("Basic.Settings.Output.Recordings.File.FFmpegOwned"));
	ffmpegNote->setObjectName(QStringLiteral("recFileFFmpegNote_") + qid);
	ffmpegNote->setWordWrap(true);
	lay->addWidget(ffmpegNote);
	widgets.fileFFmpegNote = ffmpegNote;

	RestateRecordingCard(id);
	BuildRecordingTrackSections(id, box, lay, widgets);
	return box;
}

/* What one video row says about the definition it names - the def's **fields**, never only its label. This line
 * exists because of a measurement, not a style preference: on the review profile a def labelled "480p30" produced an
 * 852x480 **60 fps** track, because the label is the provider's row name while `framerateNum` was 0, which means
 * "not set", and an unset shape field takes the profile's. A picker that reads "480p30" and encodes 60 is §9.14's
 * decorative number wearing the provider's vocabulary, so the row shows the size and rate that will actually be
 * encoded.
 *
 * And it shows them as NUMBERS. A definition that names no shape used to read "profile size  profile fps" here,
 * which asked the user to trust a phrase the session resolves (the report of 2026-12-04, the round that made the
 * recorder a definition of its own: "can you please stop displaying profile size and profile fps, please display
 * real values"). resolveEncoderShape is the arithmetic the encoder itself is shaped with - the same one
 * ApplyEncoderShapeSize runs on the encoder the recorder gets - so the row cannot
 * state a picture the file will not carry, nor a source the session does not honour. Whose number it is still
 * decides where to change it, so that half moved to the tooltip instead of growing the row back into a sentence. */
struct RecordingShapeDisplay {
	QString text;
	QString tooltip;
};

static RecordingShapeDisplay recordingShapeDisplay(const EncoderPool &pool, const std::string &defId)
{
	RecordingShapeDisplay out;
	const EncoderDef *def = pool.find(defId);
	if (!def)
		return out;

	struct obs_video_info ovi = {0};
	obs_get_video_info(&ovi); /* false with no mix at all: every field stays 0 and the row says so */

	const EncoderShapeResolved shape = resolveEncoderShape(EncoderShapeRequest::fromDef(*def), ovi);

	const bool hasSize = shape.cx && shape.cy;
	const bool hasFps = shape.fpsNum && shape.fpsDen;
	const QString sizeText =
		hasSize ? SizeEntryText(static_cast<long long>(shape.cx), static_cast<long long>(shape.cy))
			: QTStr("Basic.Settings.Output.Recordings.Shape.NoSize");
	const QString fpsText =
		hasFps ? QTStr("Basic.Settings.Output.Recordings.Shape.Fps")
				 .arg(FpsEntryText(static_cast<int>(shape.fpsNum), static_cast<int>(shape.fpsDen)))
		       : QTStr("Basic.Settings.Output.Recordings.Shape.NoRate");
	const QString joined = QStringList{sizeText, fpsText}.join(QStringLiteral("  "));

	out.text = joined;

	/* A 1920x1080 the definition names and a 1920x1080 the session decided are the same picture and two
	 * different places to edit it, so the row cannot carry that difference without becoming a sentence -
	 * the tooltip can, and the row stays two numbers. */
	QString sizeSource;
	switch (shape.sizeSource) {
	case EncoderShapeSource::Def:
		sizeSource = QTStr("Basic.Settings.Output.Recordings.Shape.Source.Def");
		break;
	default:
		sizeSource = QTStr("Basic.Settings.Output.Recordings.Shape.Source.Canvas");
		break;
	}
	QString rateSource;
	switch (shape.rateSource) {
	case EncoderShapeSource::Def:
		rateSource = QTStr("Basic.Settings.Output.Recordings.Shape.Source.Def");
		break;
	default:
		rateSource = QTStr("Basic.Settings.Output.Recordings.Shape.Source.Session");
		break;
	}
	out.tooltip =
		QTStr("Basic.Settings.Output.Recordings.Shape.ToolTip").arg(sizeText, sizeSource, fpsText, rateSource);
	return out;
}

/* The two track sections of one card. Both are positional lists (§9.13): the entry is the slot, "remove" takes the
 * entry out, and there is no state in which a slot names nothing - the engine refuses a hole rather than
 * renumbering, so the widget must not be able to make one. */
void OBSBasicSettings::BuildRecordingTrackSections(const std::string &id, QWidget *box, QVBoxLayout *lay,
						   RecordingCardWidgets &widgets)
{
	const QString qid = QString::fromStdString(id);

	/* --- Video tracks: one encoder object per entry, in file order ---------------------- */
	auto *video = new CardSection(QTStr("Basic.Settings.Output.Recordings.Video.Title"),
				      QStringLiteral("recVideoToggle_") + qid, box);
	video->setObjectName(QStringLiteral("recVideo_") + qid);
	lay->addWidget(video);
	widgets.videoSection = video;

	auto *videoRows = new QWidget(box);
	auto *videoRowsLayout = new QVBoxLayout(videoRows);
	videoRowsLayout->setContentsMargins(0, 0, 0, 0);
	videoRowsLayout->setSpacing(3);
	video->bodyLayout()->addWidget(videoRows);
	widgets.videoRows = videoRowsLayout;

	auto *videoAdd = new QPushButton(QTStr("Basic.Settings.Output.Recordings.Video.Add"), box);
	videoAdd->setObjectName(QStringLiteral("recVideoAdd_") + qid);
	videoAdd->setToolTip(QTStr("Basic.Settings.Output.Recordings.Video.Add.ToolTip"));
	video->bodyLayout()->addWidget(videoAdd);

	auto *videoNote = SecondaryLabel(QString());
	videoNote->setObjectName(QStringLiteral("recVideoNote_") + qid);
	video->bodyLayout()->addWidget(videoNote);
	widgets.videoNote = videoNote;

	connect(videoAdd, &QPushButton::clicked, this, [this, id]() { AddRecordingVideoTrack(id); });
	widgets.rebuildVideo = [this, id]() {
		RebuildRecordingVideoRows(id);
	};
	video->setOpen(true);

	/* --- Audio tracks: the profile's mixes, or definitions of the recording's own -------- */
	auto *audio = new CardSection(QTStr("Basic.Settings.Output.Recordings.Audio.Title"),
				      QStringLiteral("recAudioToggle_") + qid, box);
	audio->setObjectName(QStringLiteral("recAudio_") + qid);
	lay->addWidget(audio);
	widgets.audioSection = audio;

	/* The buses this recording uploads - the row the tab's "Recording Settings" box carried until this round,
	 * built for both kinds of card. An EXTRA stages its own [Recording-N] Tracks bitmask; the PRIMARY stages
	 * the profile's [AdvOut] RecTracks, the key AdvancedOutput::SetupRecording hands to the recorder and the
	 * replay buffer's memory estimate counts, and SaveRecordingSections is what lands it (§9.1: the card
	 * stages, Apply writes). The set of boxes the primary's card used to carry was a lie and was removed for
	 * it: it ticked, restated itself, and its value never reached the profile, because the tab owned the key.
	 * The tab's row is gone now, so this is that value's one editor.
	 *
	 * An flv container carries one audio track, not six: the muxer writes a single mix, chosen from the same
	 * six buses ([AdvOut] FLVTrack). Which of the two controls the card shows is the container's decision, and
	 * the decision is read by RestateRecordingCard - both are built here whatever the card was opened with
	 * (§9.2), because a control built behind a rule describes the moment the dialog was built. */
	{
		auto *mixBuses = new QWidget(audio);
		auto *mixRow = new QHBoxLayout(mixBuses);
		mixRow->setContentsMargins(0, 0, 0, 0);
		mixRow->setSpacing(6);
		mixRow->addWidget(new QLabel(QTStr("Basic.Settings.Output.Adv.AudioTrack"), mixBuses));
		widgets.mixBusesRow = mixBuses;
		for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++) {
			auto *box2 = new QCheckBox(QString::number(mix), audio);
			box2->setObjectName(QStringLiteral("recMix_") + qid + QStringLiteral("_") +
					    QString::number(mix));
			const int bit = 1 << (mix - 1);
			connect(box2, &QCheckBox::toggled, this, [this, id, bit](bool on) {
				if (auto *c = FindRecordingCard(id)) {
					c->tracks = on ? (c->tracks | bit) : (c->tracks & ~bit);
					if (c->tracks == 0)
						c->tracks = bit; /* a recording with no sound at all is not a choice */
					RestateRecordingCard(id);
					RestateRecordingTracks(id);
					/* The tab's own readers of this value - the "select at least one track"
					 * warning and the replay buffer's memory estimate - used to hang off the
					 * legacy checkboxes' clicked signal, which a mirror cannot fire. */
					AdvOutRecCheckWarnings();
					AdvReplayBufferChanged();
					OutputsChanged();
				}
			});
			mixRow->addWidget(box2);
			widgets.mixes.push_back(box2);
		}
		mixRow->addStretch(1);
		audio->bodyLayout()->addWidget(mixBuses);
	}

	auto *flvTrack = new QComboBox(audio);
	flvTrack->setObjectName(QStringLiteral("recFlvTrack_") + qid);
	for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++)
		flvTrack->addItem(QTStr("Basic.Settings.Output.Recordings.Track.Number").arg(mix), mix);
	flvTrack->setToolTip(QTStr("Basic.Settings.Output.Recordings.Audio.FlvTrack"));
	audio->bodyLayout()->addWidget(flvTrack);
	widgets.flvTrackCombo = flvTrack;
	connect(flvTrack, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, id, flvTrack](int) {
		if (auto *c = FindRecordingCard(id)) {
			c->flvTrack = flvTrack->currentData().toInt();
			RestateRecordingCard(id);
			OutputsChanged();
		}
	});

	auto *audioRows = new QWidget(box);
	auto *audioRowsLayout = new QVBoxLayout(audioRows);
	audioRowsLayout->setContentsMargins(0, 0, 0, 0);
	audioRowsLayout->setSpacing(3);
	audio->bodyLayout()->addWidget(audioRows);
	widgets.audioRows = audioRowsLayout;

	auto *audioAdd = new QPushButton(QTStr("Basic.Settings.Output.Recordings.Audio.Add"), box);
	audioAdd->setObjectName(QStringLiteral("recAudioAdd_") + qid);
	audio->bodyLayout()->addWidget(audioAdd);

	auto *audioNote = SecondaryLabel(QString());
	audioNote->setObjectName(QStringLiteral("recAudioNote_") + qid);
	audio->bodyLayout()->addWidget(audioNote);
	widgets.audioNote = audioNote;

	connect(audioAdd, &QPushButton::clicked, this, [this, id]() { AddRecordingAudioTrack(id); });
	widgets.rebuildAudio = [this, id]() {
		RebuildRecordingAudioRows(id);
	};

	/* Construction is not a transition (§9.19): the two track lists, the ticked buses, which of the audio
	 * controls the container shows, the rescale sentence and the tab's mirrored rows are all states, and
	 * nothing above applies them - they would describe the moment the widgets were created. One call runs
	 * the card's own writers, which is also what lays the track rows out from the model. */
	RestateRecordingTracks(id);
}

/* Lay the video rows out from the model. Called from the card's own closure, never from a page rebuild (§9.12):
 * a row edit re-lays the rows and restates the card, so the widgets the user is standing in survive the edit - and
 * so does the probe step that addresses the next one. */
void OBSBasicSettings::RebuildRecordingVideoRows(const std::string &id)
{
	auto wit = recordingCardWidgets.find(id);
	if (wit == recordingCardWidgets.end() || !wit->second.videoRows)
		return;
	const QString qid = QString::fromStdString(id);
	QVBoxLayout *rows = wit->second.videoRows.data();

	while (QLayoutItem *item = rows->takeAt(0)) {
		if (QWidget *w = item->widget())
			RemoveWidgetForDeletion(w);
		delete item;
	}

	auto *card = FindRecordingCard(id);
	if (!card)
		return;
	const EncoderPool &pool = destinationEdits.encoderPool();
	for (size_t i = 0; i < card->videoDefs.size(); i++) {
		const size_t slot = i;
		const std::string current = card->videoDefs[i];

		auto *rowW = new QWidget;
		auto *row = new QHBoxLayout(rowW);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);

		auto *num = new QLabel(QTStr("Basic.Settings.Output.Recordings.Track.Number").arg(int(slot) + 1), rowW);
		num->setObjectName(QStringLiteral("recVideoNum_") + qid + QStringLiteral("_") + QString::number(slot));
		row->addWidget(num);

		/* The picker names encoders and nothing else. It used to open with an item whose text read
		 * "(the profile recording encoder - remove this track)" - one label carrying a state and an action
		 * at once, on a row that vanished the moment it was chosen (the user's read of 2026-12-04: "what
		 * does that entry mean?"). The removal has one home now, the Remove button at the row's
		 * end. §9.13 still holds - a slot that names nothing is absent from the list, never a null entry
		 * in it - so what
		 * the recording becomes when the list is empty is said by the note under the section, not by a
		 * combo item. Each definition is named by what it will really encode, not by its label alone. */
		auto *pick = new QComboBox(rowW);
		pick->setObjectName(QStringLiteral("recVideoPick_") + qid + QStringLiteral("_") +
				    QString::number(slot));
		/* No head entry: this picker chooses encoders, and the row's Remove button takes the slot out. */
		for (const auto &def : pool.defs()) {
			if (def.kind != "video")
				continue;
			const RecordingShapeDisplay disp = recordingShapeDisplay(pool, def.id);
			const int at = pick->count();
			pick->addItem(disp.text.isEmpty()
					      ? defDisplayName(def)
					      : QStringLiteral("%1  (%2)").arg(defDisplayName(def, false), disp.text),
				      QString::fromStdString(def.id));
			if (!disp.tooltip.isEmpty())
				pick->setItemData(at, disp.tooltip, Qt::ToolTipRole);
		}
		if (pick->findData(QString::fromStdString(current)) < 0 && !current.empty()) {
			/* The slot names something the list does not carry - a def deleted from the pool, or one
			 * this page stopped offering. Show it, marked: with no head entry to fall back on, an
			 * unmatched value would land the row on the pool's first definition, and a widget naming an
			 * encoder the model does not hold is the state Apply would then write (§9.2). */
			pick->addItem(
				QTStr("Basic.Settings.Output.Recordings.Def.Gone").arg(QString::fromStdString(current)),
				QString::fromStdString(current));
		}
		pick->setCurrentIndex(pick->findData(QString::fromStdString(current)));
		connect(pick, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, id, slot, pick](int) {
			if (auto *c = FindRecordingCard(id)) {
				const QString data = pick->currentData().toString();
				if (data.isEmpty() || slot >= c->videoDefs.size())
					return; /* a combo with nothing to choose is not a request to delete the row */
				c->videoDefs[slot] = data.toStdString();
				RestateRecordingTracks(id);
				OutputsChanged();
				/* The pane below edits what this row names, so it follows the row. */
				SelectEncoderDefInPane(recordingPoolPane_, data.toStdString());
			}
		});
		row->addWidget(pick, 3);

		const RecordingShapeDisplay disp = recordingShapeDisplay(pool, current);
		auto *info = SecondaryLabel(disp.text, rowW);
		info->setToolTip(disp.tooltip);
		info->setObjectName(QStringLiteral("recVideoInfo_") + qid + QStringLiteral("_") +
				    QString::number(slot));
		row->addWidget(info, 2);

		auto *del = new QToolButton(rowW);
		del->setObjectName(QStringLiteral("recVideoDel_") + qid + QStringLiteral("_") + QString::number(slot));
		del->setText(QStringLiteral("\u2715"));
		del->setAutoRaise(true);
		del->setToolTip(QTStr("Basic.Settings.Output.Recordings.Track.Remove.ToolTip"));
		connect(del, &QToolButton::clicked, this, [this, id, slot]() {
			if (auto *c = FindRecordingCard(id)) {
				if (slot < c->videoDefs.size())
					c->videoDefs.erase(c->videoDefs.begin() + slot);
				RestateRecordingTracks(id);
				OutputsChanged();
			}
		});
		row->addWidget(del);

		rows->addWidget(rowW);
	}

	if (wit->second.videoNote) {
		if (card->videoDefs.empty()) {
			/* Name the encoder instead of pointing at a phrase. "This recording writes the profile's
			 * recording encoder" was the sentence that hid an ini key nobody could reach, and the
			 * profile recorded x265 behind it for two months (§9.11); the three states the engine
			 * distinguishes now get three sentences, and each carries the codec it will run on. An
			 * extra shares the profile recorder's encoder - the bargain AdvancedOutput.cpp:3007 logs
			 * as "one encode shared by several files" - and only the legacy pair is a value with no
			 * definition to edit, because the migration moves it into one. */
			RecorderSource source = RecorderSource::StreamEncoder;
			const std::string codecId =
				RecorderCodecId(pool, FindRecordingCard(PRIMARY_ID), destinationEdits, &source);
			const QString codec = codecId.empty() ? QString() : CodecWord(codecId);
			const QString word =
				codec.isEmpty() ? QTStr("Basic.Settings.Output.Recordings.Video.None.NoCodec") : codec;
			const char *key;
			if (!card->extra)
				key = (source == RecorderSource::LegacyPair)
					      ? "Basic.Settings.Output.Recordings.Video.None.Legacy"
					      : "Basic.Settings.Output.Recordings.Video.None.Stream";
			else
				key = "Basic.Settings.Output.Recordings.Video.None.Shared";
			wit->second.videoNote->setText(QTStr(key).arg(word));
			wit->second.videoNote->setVisible(true);
		} else if (card->videoDefs.size() > 1 &&
			   !AdvancedOutput::FormatCarriesVideoTracks(card->format.toUtf8().constData())) {
			/* Refuse out loud, in the same words the session logs (§9.14): the container is the
			 * thing that will drop the second track, and the user must learn it here rather than
			 * diffing two files afterwards. */
			wit->second.videoNote->setText(QTStr("Basic.Settings.Output.Recordings.Warning.OneVideoTrack"));
			wit->second.videoNote->setVisible(true);
		} else {
			wit->second.videoNote->setText(QString());
			wit->second.videoNote->setVisible(false);
		}
	}
}

/* Add a video track - and, on the user's request of 2026-12-04, ASK which of the two things the button is for
 * before doing it. It used to decide silently: the first def the card did not already name, else a repeat of one
 * it did. Neither answer is wrong, but they are different objects with different costs - a row that shares a
 * definition with another row or another card encodes the same bitstream and joins that lease (§9.16) - and the
 * person clicking was never told which one they had got.
 *
 * Both branches keep §9.13's rule that a new slot always names a real def, so a hole never reaches the list;
 * and both refuse out loud when they cannot be honoured (§9.14): the picker says the profile has nothing to
 * offer, the creator says this build installs no video encoder, and in neither case does a row appear. */
void OBSBasicSettings::AddRecordingVideoTrack(const std::string &id)
{
	auto *card = FindRecordingCard(id);
	if (!card)
		return;
	const EncoderPool &pool = destinationEdits.encoderPool();

	/* The house surface for a three-way choice is a QMessageBox with the answers written ON the buttons.
	 * OBSMessageBox::question offers only the standard buttons, and Yes/No under a sentence that has to
	 * explain them is the same mistake this page made at 12:04 today, when one combo item labelled itself
	 * "(the profile recording encoder - remove this track)" and nobody could tell what choosing it did.
	 * The parent is the dialog, never null (§3g), and the click that opens this is a person's, not a
	 * driver's - no case or probe step addresses recVideoAdd_, so no harness chain waits on this box. */
	QMessageBox ask(QMessageBox::Question, QTStr("Basic.Settings.Output.Recordings.Video.Add.Ask.Title"),
			QTStr("Basic.Settings.Output.Recordings.Video.Add.Ask.Text"), QMessageBox::NoButton, this);
	QAbstractButton *existing = ask.addButton(QTStr("Basic.Settings.Output.Recordings.Video.Add.Ask.Existing"),
						  QMessageBox::AcceptRole);
	QAbstractButton *create =
		ask.addButton(QTStr("Basic.Settings.Output.Recordings.Video.Add.Ask.Create"), QMessageBox::ActionRole);
	QAbstractButton *cancel = ask.addButton(QMessageBox::Cancel);
	ask.exec();

	/* Branch on the button that was clicked, not on exec()'s result: a button added with ActionRole leaves
	 * the result at Rejected, so judging the return value would read "Create a new track" as a Cancel.
	 * A box closed by the window manager clicked nothing at all. */
	QAbstractButton *chosen = ask.clickedButton();
	if (!chosen || chosen == cancel)
		return;

	const QString pick_title = QTStr("Basic.Settings.Output.Recordings.Video.Pick.Title");

	if (chosen == existing) {
		/* The same parallel-list shape the destination card's "copy from" picker uses
		 * (OBSBasicSettings_Destinations.cpp): the strings the person reads, the ids the model takes.
		 * Each entry carries what the row will show - the def's name plus the shape it will really
		 * encode - and a def this card already names is marked, because choosing it means two rows
		 * reading one object (§9.16), which is a thing to say before the click, not after. */
		QStringList choices;
		std::vector<std::string> choiceIds;
		for (const auto &def : pool.defs()) {
			if (def.kind != "video")
				continue;
			const RecordingShapeDisplay disp = recordingShapeDisplay(pool, def.id);
			QString text = disp.text.isEmpty()
					       ? defDisplayName(def)
					       : QStringLiteral("%1  (%2)").arg(defDisplayName(def, false), disp.text);
			if (std::find(card->videoDefs.begin(), card->videoDefs.end(), def.id) != card->videoDefs.end())
				text += QTStr("Basic.Settings.Output.Recordings.Video.UsedOnCard");
			choices << text;
			choiceIds.push_back(def.id);
		}

		if (choices.isEmpty()) {
			blog(LOG_WARNING,
			     "recording %s: no video definition to add - the profile's pool holds none, so this card "
			     "cannot gain a track of its own",
			     id.c_str());
			QMessageBox::information(this, pick_title,
						 QTStr("Basic.Settings.Output.Recordings.Video.Pick.Empty"));
			return;
		}

		bool ok = false;
		const QString picked = QInputDialog::getItem(this, pick_title,
							     QTStr("Basic.Settings.Output.Recordings.Video.Pick.Text"),
							     choices, 0, false, &ok);
		if (!ok)
			return;
		const qsizetype index = choices.indexOf(picked);
		if (index < 0)
			return;
		card->videoDefs.push_back(choiceIds[static_cast<size_t>(index)]);
	} else if (chosen == create) {
		/* Made, not borrowed: the counterpart of what "Add audio track" does, and named for this card
		 * so the pool's list says which recording a track belongs to. Empty means this build registers
		 * no video encoder (or the pool is unusable) - said in the same channel the click came from. */
		const std::string created = CreateTrackRecordingVideoDef(card->name);
		if (created.empty()) {
			QMessageBox::information(this, QTStr("Basic.Settings.Output.Recordings.Video.Add.Ask.Title"),
						 QTStr("Basic.Settings.Output.Recordings.Video.Create.Failed"));
			return;
		}
		card->videoDefs.push_back(created);
	} else {
		return;
	}

	RestateRecordingTracks(id);
	OutputsChanged();
	/* Whether borrowed or made, the row just gained a definition the person chose - the pane opens its
	 * editor on it (the made case is why the helper can fall back to the rebuild: the list has not seen
	 * this def yet). */
	SelectEncoderDefInPane(recordingPoolPane_, card->videoDefs.back());
}

/* What one audio row says about the definition it names: the mix it taps and how many channels it carries. The
 * engine reads `trackId` as the mixer (1-based) and the array position as the file's track order - two different
 * numbers, and the row has to show the one the def means (§9.13). */
static QString RecordingDefAudioText(const EncoderPool &pool, const std::string &defId)
{
	const EncoderDef *def = pool.find(defId);
	if (!def)
		return QStringLiteral("");

	QStringList parts;
	parts << (def->trackId >= 1 ? QTStr("Basic.Settings.Output.Recordings.Audio.Mix").arg(def->trackId)
				    : QTStr("Basic.Settings.Output.Recordings.Audio.MixByPosition"));
	if (def->channels > 0)
		parts << QTStr("Basic.Settings.Output.Recordings.Audio.Channels").arg(int(def->channels));
	return parts.join(QStringLiteral("  "));
}

void OBSBasicSettings::RebuildRecordingAudioRows(const std::string &id)
{
	auto wit = recordingCardWidgets.find(id);
	if (wit == recordingCardWidgets.end() || !wit->second.audioRows)
		return;
	const QString qid = QString::fromStdString(id);
	QVBoxLayout *rows = wit->second.audioRows.data();

	while (QLayoutItem *item = rows->takeAt(0)) {
		if (QWidget *w = item->widget())
			RemoveWidgetForDeletion(w);
		delete item;
	}

	auto *card = FindRecordingCard(id);
	if (!card)
		return;
	const EncoderPool &pool = destinationEdits.encoderPool();

	for (size_t i = 0; i < card->audioDefs.size(); i++) {
		const size_t slot = i;
		const std::string current = card->audioDefs[i];

		auto *rowW = new QWidget;
		auto *row = new QHBoxLayout(rowW);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);

		auto *num = new QLabel(QTStr("Basic.Settings.Output.Recordings.Track.Number").arg(int(slot) + 1), rowW);
		num->setObjectName(QStringLiteral("recAudioNum_") + qid + QStringLiteral("_") + QString::number(slot));
		row->addWidget(num);

		auto *pick = new QComboBox(rowW);
		pick->setObjectName(QStringLiteral("recAudioPick_") + qid + QStringLiteral("_") +
				    QString::number(slot));
		/* The same shape as the video row: this picker chooses encoders, and the row's Remove button takes
		   the slot out. What the card records with no audio rows of its own is the note under the
		   section (Audio.FromMixesNote), not an item in this list (§9.13). */
		for (const auto &def : pool.defs()) {
			if (def.kind != "audio")
				continue;
			const QString what = RecordingDefAudioText(pool, def.id);
			pick->addItem(what.isEmpty() ? defDisplayName(def)
						     : QStringLiteral("%1  (%2)").arg(defDisplayName(def), what),
				      QString::fromStdString(def.id));
		}
		if (pick->findData(QString::fromStdString(current)) < 0 && !current.empty()) {
			/* The same rule as the video row: a current value the list does not carry is shown and
			 * marked, never left to fall back on the pool's first definition - the row would then name
			 * an encoder the model does not hold, and Apply would write it (§9.2). */
			pick->addItem(
				QTStr("Basic.Settings.Output.Recordings.Def.Gone").arg(QString::fromStdString(current)),
				QString::fromStdString(current));
		}
		pick->setCurrentIndex(pick->findData(QString::fromStdString(current)));
		connect(pick, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, id, slot, pick](int) {
			if (auto *c = FindRecordingCard(id)) {
				const QString data = pick->currentData().toString();
				if (data.isEmpty() || slot >= c->audioDefs.size())
					return; /* a combo with nothing to choose is not a request to delete the row */
				c->audioDefs[slot] = data.toStdString();
				RestateRecordingTracks(id);
				OutputsChanged();
				SelectEncoderDefInPane(recordingPoolPane_, data.toStdString());
			}
		});
		row->addWidget(pick, 3);

		/* Which of the profile's mixes this track taps. The recorder reads EncoderDef::trackId as the
		 * mixer and the array position only as the file's track order (AdvancedOutput.cpp:3047), so the
		 * row has to write the field the engine reads. Until now the mix was printed by the label below
		 * and produced by nothing, and the card's own recMix_ checkboxes - the page's only mix controls -
		 * go dead the moment a definition names the tracks (§9.14: a number the user cannot set is a
		 * number the engine invents). The value belongs to the definition, which is what the tooltip
		 * says: an edit here is visible on every row that names the same definition, and the mix is part
		 * of what makes two audio tracks the same encode or two (§9.16). EncoderDef::trackId is an int whose
		 * "not set" is -1 (EncoderPool.hpp), so the head entry carries -1 and every comparison here stays
		 * signed: comparing that field against an unsigned bound is the -Wsign-compare only the gcc and
		 * clang legs report (AGENTS 3a). */
		auto *mixPick = new QComboBox(rowW);
		mixPick->setObjectName(QStringLiteral("recAudioMix_") + qid + QStringLiteral("_") +
				       QString::number(slot));
		mixPick->addItem(QTStr("Basic.Settings.Output.Recordings.Audio.MixByPosition"), -1);
		for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++)
			mixPick->addItem(QTStr("Basic.Settings.Output.Recordings.Audio.MixChoice").arg(mix), mix);

		const EncoderDef *rowDef = pool.find(current);
		int currentMix = -1;
		if (rowDef && rowDef->trackId >= 1 && rowDef->trackId <= MAX_RECORDING_MIXES)
			currentMix = rowDef->trackId;
		mixPick->setCurrentIndex(mixPick->findData(currentMix));
		/* A row can name a definition the pool has lost - the picker above shows it marked, and there is
		 * no object here to write a mix into. A live-looking combo that edits nothing is the decorative
		 * control this page exists to remove, so it declines and says so. */
		mixPick->setEnabled(rowDef != nullptr);
		mixPick->setToolTip(QTStr("Basic.Settings.Output.Recordings.Audio.Mix.ToolTip"));
		connect(mixPick, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, id, slot, mixPick]() {
			std::string defId;
			if (const auto *c = FindRecordingCard(id); c && slot < c->audioDefs.size())
				defId = c->audioDefs[slot];

			EncoderPool &defs = destinationEdits.encoderPool();
			const EncoderDef *existing = defId.empty() ? nullptr : defs.find(defId);
			if (!existing) {
				blog(LOG_WARNING,
				     "recording '%s': audio track %zu names no definition in the pool, so its mix was not changed",
				     id.c_str(), slot + 1);
				return;
			}

			const int wanted = qBound(-1, mixPick->currentData().toInt(), MAX_RECORDING_MIXES);
			if (existing->trackId == wanted)
				return;

			EncoderDef edit = *existing;
			edit.trackId = wanted;
			/* The label is taken before the write: `existing` points into the pool's own
				 * vector, and reading through it after updateDef has assigned over that element
				 * is a lifetime question nobody should have to answer while editing this
				 * function (AGENTS 3b's habit - read the owner, not the borrow). */
			const std::string label = existing->label;
			defs.updateDef(edit);

			/* updateDef rebuilds the stored raw from the def (EncoderPool.cpp:356), so the
				 * number that reaches encoders.json is the one the row shows. */
			const QByteArray what = wanted >= 1 ? QStringLiteral("mix %1").arg(wanted).toUtf8()
							    : QByteArray("the next mix, by position");
			blog(LOG_INFO, "recording '%s': audio track %zu of def '%s' now taps %s", id.c_str(), slot + 1,
			     label.c_str(), what.constData());

			RestateRecordingTracks(id);
			OutputsChanged();
		});
		row->addWidget(mixPick, 0);

		auto *info = SecondaryLabel(RecordingDefAudioText(pool, current), rowW);
		info->setObjectName(QStringLiteral("recAudioInfo_") + qid + QStringLiteral("_") +
				    QString::number(slot));
		row->addWidget(info, 2);

		auto *del = new QToolButton(rowW);
		del->setObjectName(QStringLiteral("recAudioDel_") + qid + QStringLiteral("_") + QString::number(slot));
		del->setText(QStringLiteral("\u2715"));
		del->setAutoRaise(true);
		del->setToolTip(QTStr("Basic.Settings.Output.Recordings.Track.Remove.ToolTip"));
		connect(del, &QToolButton::clicked, this, [this, id, slot]() {
			if (auto *c = FindRecordingCard(id)) {
				if (slot < c->audioDefs.size())
					c->audioDefs.erase(c->audioDefs.begin() + slot);
				RestateRecordingTracks(id);
				OutputsChanged();
			}
		});
		row->addWidget(del);

		rows->addWidget(rowW);
	}

	/* The two shapes are the engine's, and which one is in force is a fact the card states rather than a
	 * thing the user discovers from a file: defs listed - one encoder of the recording's own per track, on
	 * the mix each names; nothing listed - the profile's per-mix encoders at the checked mixes, which is the
	 * same objects the primary recorder uses, so it costs mixing rather than encoding. */
	if (wit->second.audioNote) {
		wit->second.audioNote->setText(card->audioDefs.empty()
						       ? QTStr("Basic.Settings.Output.Recordings.Audio.FromMixesNote")
						       : QTStr("Basic.Settings.Output.Recordings.Audio.FromDefsNote")
								 .arg(int(card->audioDefs.size())));
		wit->second.audioNote->setVisible(true);
	}
	for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++) {
		if (mix - 1 >= int(wit->second.mixes.size()))
			break;
		QCheckBox *box2 = wit->second.mixes[size_t(mix - 1)].data();
		if (!box2)
			continue;
		const bool on = (card->tracks & (1 << (mix - 1))) != 0;
		/* The boxes answer for the file only while no defs name the tracks; greying them says so
		 * without hiding the numbers the profile still carries (§9.2: the widget is the truth). */
		const QSignalBlocker blocker(box2);
		box2->setChecked(on);
		box2->setEnabled(card->audioDefs.empty());
	}

	/* Which of the two audio controls is the truth is the container's decision: an flv file carries one
	 * track, every other container carries the checked buses. Both are built; one is shown, and the shown
	 * one answers for the file only while no definition names the tracks - the same rule the boxes obey
	 * above (§9.2: the widget is the truth, and the rule is read here and nowhere else). */
	const bool singleTrackFile = !card->extra && card->format == QLatin1String("flv");
	if (wit->second.mixBusesRow)
		wit->second.mixBusesRow->setVisible(!singleTrackFile);
	if (wit->second.flvTrackCombo) {
		const QSignalBlocker blocker(wit->second.flvTrackCombo);
		if (const qsizetype at = wit->second.flvTrackCombo->findData(card->flvTrack); at >= 0)
			wit->second.flvTrackCombo->setCurrentIndex(static_cast<int>(at));
		wit->second.flvTrackCombo->setEnabled(card->audioDefs.empty());
		wit->second.flvTrackCombo->setVisible(singleTrackFile);
	}
}

void OBSBasicSettings::AddRecordingAudioTrack(const std::string &id)
{
	auto *card = FindRecordingCard(id);
	if (!card)
		return;
	const EncoderPool &pool = destinationEdits.encoderPool();

	/* The mix the new row takes: the first of the six this card does not already tap. A row whose
	 * definition names no mix taps its own position (AdvancedOutput.cpp:3047), so the taken set has to be
	 * read that way - counting only the explicit ones would put two tracks on one mix and write two
	 * tracks of the same sound (§9.13's two different numbers). */
	std::array<bool, MAX_RECORDING_MIXES> taken{};
	for (size_t i = 0; i < card->audioDefs.size(); i++) {
		const EncoderDef *def = pool.find(card->audioDefs[i]);
		const int mixer = (def && def->trackId >= 1) ? def->trackId - 1 : static_cast<int>(i);
		if (mixer >= 0 && mixer < MAX_RECORDING_MIXES)
			taken[mixer] = true;
	}

	int free_mix = 0;
	while (free_mix < MAX_RECORDING_MIXES && taken[free_mix])
		free_mix++;
	if (free_mix == MAX_RECORDING_MIXES) {
		blog(LOG_WARNING,
		     "recording %s: all %d mixes are already recorded by this card - the track was not added",
		     id.c_str(), MAX_RECORDING_MIXES);
		RestateRecordingTracks(id);
		return;
	}

	/* Make the definition; do not borrow one. This button used to pick the first audio def the card did not
	 * already name, and when every def was taken - or the pool held none, which is the usual state of a
	 * profile - it logged a warning and added nothing: the report of 2026-12-03, "in recording under audio
	 * tracks the add audio track button doesn't do anything". Video never had that problem, because its
	 * button calls CreateTrackEncoderDef; the asymmetry is what this closes. The mix computed above is what
	 * makes the new definition *this* track's - a borrowed def of another mix would have recorded the wrong
	 * sound, and a card cannot be asked to notice that two of its rows read one object (§9.16). */
	const std::string created = CreateTrackAudioDef(free_mix + 1, 0, card->name);
	if (created.empty()) {
		blog(LOG_WARNING,
		     "recording %s: no audio encoder is installed to make track %d from - the track was not added",
		     id.c_str(), free_mix + 1);
		RestateRecordingTracks(id);
		return;
	}

	card->audioDefs.push_back(created);
	RestateRecordingTracks(id);
	OutputsChanged();
	SelectEncoderDefInPane(recordingPoolPane_, created);
}

/* The card's own restatement: the summary line, in the model's words. Called after every value edit, never
 * preceded by a page rebuild (§9.12) - and the summary is built by a function each time, so the sentence moves with
 * the fields it describes instead of describing the card as it was opened (§9.1). */
void OBSBasicSettings::RestateRecordingCard(const std::string &id)
{
	const auto wit = recordingCardWidgets.find(id);
	if (wit == recordingCardWidgets.end())
		return;
	const RecordingCardModel *card = FindRecordingCard(id);
	if (!card)
		return;

	/* Whether this card's file fields are the card's to edit at all (§9.14): with the FFmpeg recorder
	 * and FFOutputToFile, SetupRecording writes the file from [AdvOut] FFFilePath / FFExtension and reads
	 * nothing this section stages, so the four fields would edit keys the session never looks at. The
	 * rule lives here and nowhere else - both halves are applied on every restatement, including the
	 * first one at the end of the build (§9.19: construction is not a transition), and the Standard /
	 * FFmpeg combo on this tab calls this function when it moves. */
	const bool ffmpeg_owns_file = !card->extra && PrimaryRecordsViaFFmpegMuxer(main->Config(), ui->advOutRecType);
	if (wit->second.fileSection)
		wit->second.fileSection->setVisible(!ffmpeg_owns_file);
	if (wit->second.fileFFmpegNote)
		wit->second.fileFFmpegNote->setVisible(ffmpeg_owns_file);

	/* The muxer's arguments and the splitting belong to the recorder that reads [AdvOut] RecMuxerCustom and
	 * the RecSplitFile family - the primary's, written by the muxer in SetupRecording. An extra's file comes
	 * from its own section, and an FFmpeg-owned file from FFmpegExtension, so in both cases the block is not
	 * this card's to edit and it goes rather than sitting there editable (§9.14). */
	const bool muxerRows = !card->extra && !ffmpeg_owns_file;
	if (wit->second.fileExtrasRow)
		wit->second.fileExtrasRow->setVisible(muxerRows);
	const bool splitter = muxerRows && card->splitFile;
	if (wit->second.splitTypeCombo)
		wit->second.splitTypeCombo->setEnabled(splitter);
	/* Which of the two numbers the chosen mode reads is the mode's own answer, and the retired box hid the
	 * row that did not apply - the label with the field, or the word stands there alone (§9.19). */
	const bool byTime = splitter && card->splitFileType == QLatin1String("Time");
	const bool bySize = splitter && card->splitFileType == QLatin1String("Size");
	if (wit->second.splitTimeSpin) {
		wit->second.splitTimeSpin->setEnabled(byTime);
		wit->second.splitTimeSpin->setVisible(byTime);
	}
	if (wit->second.splitTimeLabel)
		wit->second.splitTimeLabel->setVisible(byTime);
	if (wit->second.splitSizeSpin) {
		wit->second.splitSizeSpin->setEnabled(bySize);
		wit->second.splitSizeSpin->setVisible(bySize);
	}
	if (wit->second.splitSizeLabel)
		wit->second.splitSizeLabel->setVisible(bySize);

	/* The tab's retired boxes mirror this card now, and their readers (the codec-compatibility check, the
	 * replay buffer's estimate, the audio-track warnings) run off them - restatement is where the mirror is
	 * filled, so no reader can answer from the profile as it was when the dialog opened. */
	SyncRetiredRecordingRows(id);

	QString text = RecordingCardSummary(id);
	/* A reference file that exists but cannot be used refuses by name, exactly as the session refuses it at
	 * start (§3b's family): the card must not go on editing a list the recorder will not read. */
	if (!card->refsError.isEmpty())
		text = QTStr("Basic.Settings.Output.Recordings.Refs.Refused").arg(card->refsError);

	if (wit->second.summary)
		wit->second.summary->setFullText(text);
}

/* The one write path for a track-list edit: re-lay the rows, restate the card, mark the page dirty. Apply is what
 * writes the file; nothing here touches a running recording. */
void OBSBasicSettings::RestateRecordingTracks(const std::string &id)
{
	const auto wit = recordingCardWidgets.find(id);
	if (wit != recordingCardWidgets.end()) {
		if (wit->second.rebuildVideo)
			wit->second.rebuildVideo();
		if (wit->second.rebuildAudio)
			wit->second.rebuildAudio();
	}
	RestateRecordingCard(id);
}

/* The tab's two retired boxes are hidden (SetupRecordingsSection) and nothing can reach them, yet three of the
 * page's features still ask them questions: the codec-compatibility check, the replay buffer's memory estimate
 * (AdvReplayBufferChanged counts the buses that are ticked) and the audio-track warning block. Boxes that answer
 * with the profile as it was when the dialog opened, while the card says something else, is §9.1's two editors of
 * one key - so the card pushes its staged value into them. The signals are blocked on purpose: these are mirrors,
 * and a mirror that fires OUTPUTS_CHANGED would mark the page dirty from a restatement the user never asked for.
 * Deleting the widgets with their .ui entries - and these three readers with them, re-anchored to the model - is
 * the round after this one. */
void OBSBasicSettings::SyncRetiredRecordingRows(const std::string &id)
{
	if (id != PRIMARY_ID)
		return;
	const RecordingCardModel *card = FindRecordingCard(id);
	if (!card)
		return;

	QCheckBox *trackBoxes[] = {ui->advOutRecTrack1, ui->advOutRecTrack2, ui->advOutRecTrack3,
				   ui->advOutRecTrack4, ui->advOutRecTrack5, ui->advOutRecTrack6};
	QRadioButton *flvButtons[] = {ui->flvTrack1, ui->flvTrack2, ui->flvTrack3,
				      ui->flvTrack4, ui->flvTrack5, ui->flvTrack6};
	for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++) {
		const QSignalBlocker blocker(trackBoxes[mix - 1]);
		trackBoxes[mix - 1]->setChecked((card->tracks & (1 << (mix - 1))) != 0);
	}
	const bool singleTrackFile = card->format == QLatin1String("flv");
	for (int mix = 1; mix <= MAX_RECORDING_MIXES; mix++) {
		const QSignalBlocker blocker(flvButtons[mix - 1]);
		flvButtons[mix - 1]->setChecked(singleTrackFile && card->flvTrack == mix);
	}

	{
		const QSignalBlocker blocker(ui->advOutMuxCustom);
		ui->advOutMuxCustom->setText(card->muxCustom);
	}
	{
		const QSignalBlocker blocker(ui->advOutSplitFile);
		ui->advOutSplitFile->setChecked(card->splitFile);
	}
	int splitIdx = 0;
	if (card->splitFileType == QLatin1String("Size"))
		splitIdx = 1;
	else if (card->splitFileType == QLatin1String("Manual"))
		splitIdx = 2;
	{
		const QSignalBlocker blocker(ui->advOutSplitFileType);
		ui->advOutSplitFileType->setCurrentIndex(splitIdx);
	}
	{
		const QSignalBlocker blocker(ui->advOutSplitFileTime);
		ui->advOutSplitFileTime->setValue(card->splitFileTime);
	}
	{
		const QSignalBlocker blocker(ui->advOutSplitFileSize);
		ui->advOutSplitFileSize->setValue(card->splitFileSize);
	}
}

/* Apply. Called from SaveOutputSettings, which SaveSettings runs only when the page reports a change, and the
 * profile is saved by SaveSettings right after (§9.1: the card stages, Apply writes, the runtime reads at start). */
void OBSBasicSettings::SaveRecordingSections()
{
	config_t *config = main->Config();
	const std::filesystem::path profileDir = main->GetCurrentProfile().path;

	for (const auto &card : recordingEdits) {
		EncoderRefs refs;
		refs.video = card.videoDefs;
		refs.audio = card.audioDefs;

		/* No lists at all means no file: a leftover empty reference is a claim the page does not make,
		 * and for recording 1 it would outrank the profile's own encoder settings. */
		if (refs.video.empty() && refs.audio.empty())
			EncoderPool::removeRefsFile(profileDir, RecordingRefsFile(card.id));
		else if (!EncoderPool::saveRefs(profileDir, RecordingRefsFile(card.id), refs))
			blog(LOG_WARNING, "Failed to write the recording reference file for %s", card.id.c_str());

		const QByteArray section = RecordingSectionName(card.id).toUtf8();
		const char *sec = section.constData();

		if (!card.extra) {
			/* The primary's file keeps its historic name and its one writer; the card is now the
			 * only thing that fills it, and it fills it with a list instead of a single. */
			recordingEncoderRefs = refs;

			/* The card is the only editor of the primary's file fields now (§9.1), so Apply is what
			 * writes them: the three values the engine reads for the primary connection stay in
			 * [AdvOut] (SetupRecording, the replay buffer and the missing-files check all read that
			 * family), while the name, the on/off switch and a file name of its own - values the
			 * primary never had - are [Recording-1] keys. An empty FilePath writes an empty string,
			 * which OBSBasic::StartRecording already refuses through OutputPathValid(). */
			config_set_string(config, sec, "Name", card.name.toUtf8().constData());
			config_set_bool(config, sec, "Enabled", card.enabled);
			if (card.fileName.isEmpty())
				config_remove_value(config, sec, "FileName");
			else
				config_set_string(config, sec, "FileName", card.fileName.toUtf8().constData());
			config_set_string(config, "AdvOut", "RecFormat2", card.format.toUtf8().constData());
			config_set_string(config, "AdvOut", "RecFilePath", card.filePath.toUtf8().constData());
			config_set_bool(config, "AdvOut", "RecFileNameWithoutSpace", card.noSpace);
			continue;
		}

		config_set_string(config, sec, "Name", card.name.toUtf8().constData());
		config_set_bool(config, sec, "Enabled", card.enabled);
		config_set_string(config, sec, "Format", card.format.toUtf8().constData());
		/* Empty means "the profile's own", and the way to say that to the loader is to leave the key
		 * absent - an empty string is a path, and an empty path is a file in the working directory. */
		if (card.filePath.isEmpty())
			config_remove_value(config, sec, "FilePath");
		else
			config_set_string(config, sec, "FilePath", card.filePath.toUtf8().constData());
		if (card.fileName.isEmpty())
			config_remove_value(config, sec, "FileName");
		else
			config_set_string(config, sec, "FileName", card.fileName.toUtf8().constData());
		config_set_bool(config, sec, "FileNameWithoutSpace", card.noSpace);
		config_set_int(config, sec, "Tracks", card.tracks);
	}

	/* A recording that is not on the page has no keys and no reference file (§9.5: a stale key reads as a
	 * live setting, and the loader's test for "this is a recording" is the presence of one of them). */
	for (int id = 2; id <= MAX_EXTRA_RECORDINGS; id++) {
		const std::string sid = std::to_string(id);
		if (FindRecordingCard(sid))
			continue;

		static const char *keys[] = {"Name",          "Enabled",      "Format",
					     "FilePath",      "FileName",     "FileNameWithoutSpace",
					     "Tracks",        "SplitFile",    "SplitFileType",
					     "SplitFileTime", "SplitFileSize"};
		const QByteArray section = RecordingSectionName(sid).toUtf8();
		const char *sec = section.constData();

		bool any = false;
		for (const char *key : keys) {
			if (config_has_user_value(config, sec, key)) {
				any = true;
				break;
			}
		}
		if (!any)
			continue;

		for (const char *key : keys)
			config_remove_value(config, sec, key);
		EncoderPool::removeRefsFile(profileDir, RecordingRefsFile(sid));
		blog(LOG_INFO,
		     "recording %s is not on the Recordings page: its profile keys and reference file were removed",
		     sid.c_str());
	}
}
