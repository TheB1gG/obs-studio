/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>
                          Philippe Groarke <philippe.groarke@gmail.com>

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#pragma once

#include "ui_OBSBasicSettings.h"

#include <utility/FFmpegShared.hpp>
#include <utility/StreamingDestinations.hpp>

#include "OBSBasicSettings_Sections.hpp"

#include <QElapsedTimer>
#include <QLayout>
#include <QPointer>
#include <QSize>
#include <QStringList>

#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#define VOLUME_METER_DECAY_FAST 23.53
#define VOLUME_METER_DECAY_MEDIUM 11.76
#define VOLUME_METER_DECAY_SLOW 8.57

class OBSBasic;
class OBSHotkeyWidget;
class OBSPropertiesView;
class QLabel;
class QCheckBox;
class QLayout;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTimer;
struct FFmpegFormat;
struct OBSTheme;

/* The restatement handle of one resize-headroom row (OBSBasicSettings::InstallEncoderHeadroomRow).
 *
 * The digits the row's head entry carries are not a value a person typed - they are OBS's own answer to "what is
 * the biggest picture this encode can be asked to run", read from the definition behind the row
 * (EncoderPool::EncoderShapeResizeHeadroomFloor: the larger of the track's configured resolution and the size its
 * resolution override names). A row that computed them once therefore keeps naming a picture that no longer
 * exists the moment one of the fields it derives from moves: measured 2026-12-19 on a Twitch card whose Rescale
 * row is 2560x1440 and whose resolution override is armed to 3840x2160 - the sentence above the row had already
 * moved ("The encoder is made at 3840x2160, 60 fps", written by the shape row's own restatement) and the picker
 * line beside it read `1440p60 (2160p60)`, while **Maximum encode buffers** went on printing `2560x1440`, because
 * nothing calls the headroom row again after the build.
 *
 * AGENTS 9.1 is the rule this serves: a state derived from an editable value is restated on every change of the
 * fields it derives from, never where the widget is created - one read, one owner, all the widgets that answer
 * that one question. So the surface that owns those fields takes a handle, calls RestateFromModel() right after it
 * has **staged** the edit (the row re-reads the staged definition from the pool, so a call taken before the write
 * would describe the size the field has just left), and the card's in-place restatement walk
 * (RestateDestinationTracks) does the same for a definition edited on another surface.
 *
 * The row pointer is a QPointer, and the handle is rewritten on every rebuild of the row by the form
 * (OBSPropertiesView::SetConsumerRowAbove) and cleared when a codec offers no such row: an owner must not call
 * into a widget that is gone (AGENTS 8 rule 3 - a restated widget is hidden, not gone, and a hidden ghost of an
 * older form must never be the thing that answers). */
struct EncoderHeadroomRowHandle {
	QPointer<QWidget> row;
	std::function<void()> restate;

	/* Do nothing when no row answers: a codec that reserves no buffers, a panel rebuilt since the closure was
	 * taken, a def that vanished under an open form - all three leave the row absent, and an absent row owes
	 * no sentence. */
	void RestateFromModel()
	{
		if (row && restate)
			restate();
	}

	/* Forget the row (the installer's path for a codec that gets no row at all). */
	void Clear()
	{
		restate = nullptr;
		row = nullptr;
	}
};

/* The entry text of a size and of a frame rate, shared by the destination card's shape fields and the encoder
 * definition pane's shape row: one vocabulary ("1920x1080", "59.94"), so a number the user reads in one of the
 * two surfaces is the string the other one writes. A def's shape, a track row's shape and a provider's ladder
 * row are the same three numbers, and the arithmetic that applies them is one function
 * (EncoderShapeFrameRateDivisor, ApplyEncoderShapeSize) - the UI says them in one vocabulary too (AGENTS 9.14).
 * Defined in OBSBasicSettings_Destinations.cpp. */
/* B25: one recording of the Recordings page, in the shape the page stages it in (§9.1: the dialog holds its own
 * copy, and Apply writes the profile - `SaveRecordingSections` is the only thing that puts these values into the
 * ini and the reference files).
 *
 * `id` is the lookup key and the ini suffix; `name` is display only, so a rename touches nothing (§9.1). `tracks`
 * is the audio mixer bitmask - the same vocabulary as AdvOut/RecTracks - and it is what the file carries while
 * `audioDefs` is empty; once `audioDefs` names tracks, the mixes those definitions carry decide instead. That is
 * not a UI invention: it is the two shapes `PrepareExtraRecording` offers for sound, and the card states which one
 * is in force rather than leaving the user to read the file afterwards. */
struct RecordingCardModel {
	std::string id;
	bool extra = false; /* false only for recording 1, the profile's own recorder */
	bool inProfile = false;
	QString name;
	bool enabled = true;
	QString format;
	QString filePath; /* empty = the profile's AdvOut/RecFilePath */
	QString fileName; /* empty = the profile's naming, plus the engine's " (recording <id>)" suffix */
	bool noSpace = false;
	int tracks = 1;
	/* Round 148: the recording-level values the primary's recorder reads straight out of [AdvOut], and whose
	 * only editor was the tab's "Recording Settings" box. That box stood on the page whether or not a
	 * definition was picked, so it read as the settings of the selected track while it was the profile's
	 * defaults - the §9.14 shape a definition's own form (below it in the same column) is the answer to. The
	 * card owns them now, the same way B25 moved the folder, the container and the file spacing: the fields
	 * below stage them and `SaveRecordingSections` is their only writer. The rescale trio that used to sit here is
	 * gone: the profile's [AdvOut] rescale family is read by nothing any more (EncoderShapeSource in
	 * EncoderPool.hpp), and a definition's shape row is the only way to name a smaller picture. An extra
	 * does not carry them - its own `[Recording-N]` keys answer for it, and the rows are hidden on its
	 * card. */
	int flvTrack = 1;                   /* [AdvOut] FLVTrack - the one track an flv file carries */
	QString muxCustom;                  /* [AdvOut] RecMuxerCustom */
	bool splitFile = false;             /* [AdvOut] RecSplitFile */
	QString splitFileType;              /* [AdvOut] RecSplitFileType: "Time" | "Size" | "Manual" */
	int splitFileTime = 0;              /* [AdvOut] RecSplitFileTime, minutes */
	int splitFileSize = 0;              /* [AdvOut] RecSplitFileSize, megabytes */
	std::vector<std::string> videoDefs; /* positional: the array index is the wire slot (§9.13) */
	std::vector<std::string> audioDefs; /* positional, same rule; empty = the profile's per-mix encoders */
	QString refsError;                  /* the reference file exists and refuses: said on the card (§9.14) */
};

/* The widgets of one card that a restatement has to reach. QPointer because a structural rebuild deletes them and a
 * signal that arrives afterwards must drop rather than touch freed memory (AGENTS 8 rule 3). The two closures are
 * the card's own re-layers: a track edit runs them and restates the card, and never rebuilds the page (§9.12). */
struct RecordingCardWidgets {
	QPointer<ElidedLabel> summary;
	QPointer<CardSection> fileSection;
	/* The sentence that stands in for the file section while the FFmpeg muxer owns the file; the pair
	 * is shown by the restatement, never by a build-time branch (AGENTS 9.2). */
	QPointer<QLabel> fileFFmpegNote;
	QPointer<QComboBox> formatCombo;
	QPointer<QLineEdit> folderEdit;
	QPointer<QLineEdit> fileNameEdit;
	QPointer<CardSection> videoSection;
	QPointer<QVBoxLayout> videoRows;
	QPointer<QLabel> videoNote;
	QPointer<CardSection> audioSection;
	QPointer<QVBoxLayout> audioRows;
	QPointer<QLabel> audioNote;
	std::vector<QPointer<QCheckBox>> mixes;
	/* The rows the tab's retired "Recording Settings" box used to own (round 148). Built with the card and
	 * shown by the restatement, never by a branch at build time (§9.2): the six buses - or, for an flv
	 * container, the single track that file carries - and the muxer's own arguments and splitting. The
	 * rescale trio is deliberately absent, and now absent from the model too: a rendition's picture has one
	 * vocabulary, the definition's shape row (OBSBasicSettings_EncoderPool.cpp), and the profile's
	 * [AdvOut] rescale family that used to be reported here is read by nothing at all
	 * (EncoderShapeSource in EncoderPool.hpp). */
	QPointer<QWidget> mixBusesRow;
	QPointer<QComboBox> flvTrackCombo;
	/* The muxer's arguments and the splitting rows, held together so the primary-only and the
	 * FFmpeg-owns-the-file rules flip the whole block in one line (their QFormLayout labels are created
	 * by addRow, so hiding fields one by one would leave their labels standing). */
	QPointer<QWidget> fileExtrasRow;
	QPointer<QLineEdit> muxCustomEdit;
	/* The tab's retired "Recording Settings" rows, mirrored from the model by
	 * SyncRetiredRecordingRows so the page's remaining readers - the codec-compatibility check, the
	 * replay-buffer estimate, the audio-track warnings - answer with what the card says. */
	QPointer<QCheckBox> splitFileCheck;
	QPointer<QComboBox> splitTypeCombo;
	QPointer<QSpinBox> splitTimeSpin;
	QPointer<QSpinBox> splitSizeSpin;
	/* The two mode-dependent rows' labels: a QFormLayout makes its own label widget for addRow(text,...),
	 * and hiding the field alone would leave the word standing (§9.19 - the writer applies the state's
	 * whole visible half, and the old box hid both). */
	QPointer<QLabel> splitTimeLabel;
	QPointer<QLabel> splitSizeLabel;
	std::function<void()> rebuildVideo;
	std::function<void()> rebuildAudio;
};

QString SizeEntryText(long long width, long long height);
QString FpsEntryText(int num, int den);

/* Fill the place markers a locale string **still carries**, and say nothing about the values it dropped.
 *
 * QString::arg() writes "QString::arg: Argument missing: <text>, <value>" into the log once per call that finds
 * no place marker - and three sentences on these pages pass a value English removed on purpose: the size and the
 * rate entry of a shape row name the **state** ("Same as the session") because the number belongs to the sentence
 * under the row, the only place long enough to carry 59.94 honestly, and a card's ladder header states the
 * rendition count without the cost (the user's call of 2026-12-01, because the card's own line already carries
 * its number).
 *
 * The arguments stay so a translation that still places them renders - which is what the comments at those call
 * sites asked for - and this is what makes that insurance cost nothing: one Settings session of 2026-12-06
 * carried 67 of those warning lines, one per widget built. Write the fill through here rather than deleting an
 * .arg() to silence the console: the deletion is what puts a literal "%1" in front of the user later. */
template<typename... Values> inline QString fillPlaceMarkers(QString text, Values &&...values)
{
	const auto fill = [&text](const QString &value) {
		for (qsizetype i = 0; i + 1 < text.size(); ++i) {
			if (text.at(i) == QLatin1Char('%') && text.at(i + 1) >= QLatin1Char('1') &&
			    text.at(i + 1) <= QLatin1Char('9')) {
				text = text.arg(value);
				return;
			}
		}
	};
	(fill(std::forward<Values>(values)), ...);
	return text;
}

/* The two dropdown **lists** a rendition's shape is chosen from, both computed from the video mode OBS is
 * running, so the encoder-definition pane's shape row offers exactly what the advanced output offers:
 *   the resolution list is the canvas divided by the same factors `ResetDownscales` uses for the Rescale
 *   Output combo (the same even/4 masks, so an entry is a size libobs accepts);
 *   the frame-rate list is the session's rate divided by an integer - the only way a rate is delivered
 *   (`obs_encoder_set_frame_rate_divisor`, the loop `PopulateOutputFpsDropdowns` runs).
 * Both append to a combo the caller has cleared, and each entry carries the model's own value as its data:
 * the text "WxH" for a size, the divisor for a rate. A consumer that stores a numerator/denominator pair
 * turns the divisor into `(session_num / d, session_den)` - one arithmetic, one list, two surfaces
 * (AGENTS 9.14: one mechanism per computation). Defined in OBSBasicSettings.cpp, next to the two functions
 * whose lists they are. */
void AppendShapeResolutionEntries(QComboBox *combo, uint32_t cx, uint32_t cy);
void AppendShapeFrameRateEntries(QComboBox *combo, double base_fps);

/* The two lists a connection's socket options are chosen from - the address family to prefer and the adapter to
 * bind to - taken from the RTMP plugin's own property definition (rtmp_stream_properties), which is what the
 * Advanced page has always filled its two combos from. The destination cards offer the same five values, so the
 * lists move here out of the Advanced page's constructor: the adapter list is the host's interfaces at the
 * moment the dialog builds, and two surfaces that each ask the plugin separately can show a person two different
 * sets of adapters and one answer (AGENTS 9.14: one mechanism per computation). Either combo may be null; both
 * are appended to, and the caller clears first, as the Advanced page does. Nothing is added when the RTMP plugin
 * is not loaded - the caller then offers an empty list rather than a guessed one. */
void FillRtmpNetworkChoiceLists(QComboBox *ipFamily, QComboBox *bindToIP);

/* The caps that take an encoder out of a list a person chooses from: deprecated and internal - the filter
 * `ResetEncoderCombos` applies to the streaming tab's encoder combos, and the filter the shape block's codec
 * list applies to a definition's. It sits at namespace scope because the tab, the definitions pane and a
 * destination card's track row are all its consumers: as a class member it was visible to only one of them,
 * and the shared codec builder is a free function. */
constexpr uint32_t ENCODER_HIDE_FLAGS = (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL);

/* A rendition's picture, decided by four controls: **which encoder**, at **what size**, at **what rate**,
 * scaled with **which filter**. Two surfaces ask a definition exactly these questions -
 *
 *   the encoder-definitions pane (OBSBasicSettings_EncoderPool.cpp, RebuildEncoderDefDetail), and
 *   one track row of a destination card (OBSBasicSettings_Destinations.cpp, BuildDestinationTrackSettings) -
 *
 * and both edit the same object: the def in encoders.json. So the block below is their one home: the four
 * lists, the labels, the tooltips, the sentence under the row, the over-session limits, the name a derived
 * label carries and the keys written to the file are built **here**, once. A change to the options the pane
 * offers is therefore a change to the options the card offers, and a new shape field reaches both surfaces
 * with it - the report of 2026-11-25 was
 * a card that spelled the size and the rate as spin boxes while the pane spelled them as the advanced
 * output's Rescale Output dropdowns: *"Having a complete different formatting for the exact same options is
 * confusing."*
 *
 * What stays at each call site, on purpose, is what genuinely differs: *when* an edit lands (the pane stages
 * on "Apply to definition", AGENTS 9.12; a card's inline row stages on the field's own signal), the column
 * widths (AGENTS 9.18: a pane is the width of the pane, a card column is narrower), and the sentences a
 * surface owns (the pane's "N cards name this definition" and the recorder's line; the card's offer line).
 *
 * Defined in OBSBasicSettings_EncoderPool.cpp, next to the pane. A third surface that wants these fields
 * calls these functions - it does not write its own row.
 */
/* The codec word the page puts in a **name** it derives from the codec: the display name with the vendor's
 * prefix and the "(new)" marker off. In a list the full name is the answer ("NVIDIA NVENC H.264 (new)" tells a
 * person which of the NVENC encoders this is); in a definition's name the same words cost the row its width and
 * repeat what the surface already says, so the page writes "NVENC H.264 (youtube)" (the request of 2026-11-25).
 * The codec id stays one tooltip away, and the lists keep the full name. */
QString EncoderShapeCodecWord(const std::string &type);

/* The codec list: every encoder of the kind installed in this build, shown by its display name with the codec
 * id as the entry's data. `serviceCodecs` is the endpoint's own supported-codec list (empty = no list, so no
 * mark): a definition in the pool has no endpoint, a track row does. */
void EncoderShapeCodecEntries(QComboBox *combo, bool video, const QString &stored, const QStringList &serviceCodecs);
/* The downscale filter: the Video tab's seven, with the head entry that leaves the choice to the profile. */
void EncoderShapeScaleEntries(QComboBox *combo, const QString &stored);

/* The single answer to "does this request scale anything?", shared by the surfaces that offer a downscale
 * filter: the Video page's box, an encoder definition's shape row, and a card's live override row. A request
 * that names no size keeps the canvas, and the canvas filtered to the canvas filters no pixel - so it is the
 * same answer as an equal pair, and a box still offering seven filters for it promises a step the encoder will
 * never run (AGENTS 9.14: a field the user edits is a promise the engine keeps). */
bool EncoderShapeNeedsNoDownscale(int canvasW, int canvasH, const EncoderShapeRequest &shape);

/* The same rule read off two combo texts, for the surfaces that hold a size as text ("1920x1080") rather than
 * as a request: the Video page's base/output pair and the file output's Rescale Output row. Text that parses
 * as no size proves nothing, and answers "no" - a sentence shown on a bad parse is worse than none. */
bool ShapeSizeTextsMatchNoDownscale(const QString &baseText, const QString &outText);

/* One writer for one filter box, so no surface grows its own notion of the state (AGENTS 9.19): the unavailable
 * item carries the box's own answer as its hidden data, which is what keeps a display state from writing a
 * gpu_scale_type the definition never named (AGENTS 9.16 - a scaler that appears out of nowhere moves a
 * rendition's identity and spends a second encoder session), and the writer is idempotent because the build
 * pass and every later restatement call it. */
void EncoderShapeApplyScaleAvailability(QComboBox *scale, int canvasW, int canvasH, const EncoderShapeRequest &shape,
					const QString &stored);
/* The size: the session's canvas, the canvas divided by the advanced output's factors, and the definition's
 * own size when that is not on the list. The box is editable with the same validator. */
void EncoderShapeResolutionEntries(QComboBox *combo, int canvasW, int canvasH, const EncoderShapeRequest &stored);
/* The rate: the session's rate, and the session's rate divided by an integer - the only way a slower rate is
 * delivered. The box is not editable; a pair no divisor produces arrives as a marked entry. */
void EncoderShapeFrameRateEntries(QComboBox *combo, int sessionFpsNum, int sessionFpsDen,
				  const EncoderShapeRequest &stored);
/* The three boxes' widths, which are the consumer's column budget (AGENTS 9.18) - the lists above are not. */
void EncoderShapeBoxWidths(QComboBox *scale, QComboBox *res, QComboBox *fps, int scaleWidth, int resWidth,
			   int fpsWidth);
/* The row as it stands, as the request the encoder will be handed: the size in the box (typed text counts),
 * the rate the selected divisor of the session's rate produces, the filter the entry names. The colour fields
 * ride along from `stored` - they are edited in the plugin's form, not here. */
EncoderShapeRequest EncoderShapeRead(const QComboBox *scale, const QComboBox *res, const QComboBox *fps,
				     int sessionFpsNum, int sessionFpsDen, const EncoderShapeRequest &stored);
/* The sentence under the row, in the words the log uses for the same facts: what the encoder will be made at,
 * a request above the canvas, a filter that scales nothing, a codec change, and the consumer's own lines
 * (cardCount/recorderUsed are the definitions pane's; a track row passes 0/false).
 *
 * `consumerShape` is that consumer's resolved picture - what resolveEncoderShape() answers with the fallbacks
 * of `family` folded in - and it is what the "the definition names none" sentence prints. It is a required
 * argument on purpose: a caller that leaves it out is a caller about to print the canvas for an encode the
 * profile resized, which is the report of 2026-12-05 ("in recording it says for recording 1 same as canvas for
 * the resolution. The canvas is at 3840x2160 yet we record at 1920x1080"). */
QStringList EncoderShapeNoteLines(const EncoderShapeRequest &shape, const QString &storedCodec,
				  const QString &wantedCodec, bool videoDef, bool settingsPresent, int canvasW,
				  int canvasH, int sessionFpsNum, int sessionFpsDen, int cardCount, bool recorderUsed,
				  const EncoderShapeResolved &consumerShape, EncoderShapeFamily family);
/* Each box states its own limit in its tooltip: a size above the canvas, a rate above the session's. */
void EncoderShapeLimitTooltips(QComboBox *res, QComboBox *fps, const EncoderShapeRequest &shape, int canvasW,
			       int canvasH, int sessionFpsNum, int sessionFpsDen);
/* The def's keys for the row - type, width, height, framerate{numerator,denominator}, gpu_scale_type - written
 * the one way, so the file shape one surface produces is the shape the other reads. A field that names nothing
 * writes no key, which is what keeps "the session's" meaning. Returns true when the codec changed, which is
 * the caller's signal that the stored "settings" belong to the previous codec. */
bool EncoderShapeWriteKeys(nlohmann::ordered_json &raw, const EncoderShapeRequest &shape, const QString &wantedCodec,
			   const std::string &storedType);
/* The same four keys under the **override** names (live_shape_width, live_shape_height,
 * live_shape_framerate{...}, live_shape_gpu_scale_type), which the card track row's second rescale row writes and
 * nothing else does. The normal keys are never touched here - those are the ladder row's match guard, and a def whose
 * size moved out from under the row it was staged from matches nothing and silently stops overriding
 * (EncoderDef::liveShapeOverride). `armed` is the row's tick, and an un-armed row erases the whole family, so "off" is
 * stored as its absence: the ladder_override rule, and what keeps a hand-written file and a written one reading alike.
 * A field that names nothing writes no key, which is what keeps "the row's own value stays" a meaning the loader sees. */
void EncoderShapeWriteLiveKeys(nlohmann::ordered_json &raw, const EncoderShapeRequest &shape, bool armed);

/* The four widgets of the live picture override row, as the shared builder below returns them. The caller
 * places them in its own layout; the object names are the addressing scheme (AGENTS 8 rule 4), so the probe
 * reaches a card's row as `<prefix>LiveTick` and the definitions pane as `encoderDefLiveTick`. */
class QCheckBox;
struct EncoderShapeLiveRow {
	QCheckBox *tick = nullptr;
	QWidget *box = nullptr; /* the three boxes below the tick, hidden while it is off */
	QComboBox *scale = nullptr;
	QComboBox *res = nullptr;
	QComboBox *fps = nullptr;
};

/* The live override row - the plain rescale row a second time, behind a tick, editing the live_shape_* family
 * instead of the ladder match guard. Built by the shared shape block (the same list builders, the same marked
 * entries, the same widths helper, the same limit tooltips) because it IS that row duplicated, and a duplicate
 * that drifts is two rules pretending to be one (AGENTS 9.14). Two surfaces call it: a Go-Live card's track row
 * and the encoder-definitions pane.
 *
 * `parent` owns the widgets and is the context of every connection. `stageLive` is what an edit means on the
 * surface that asked for the row: the builder reads its own boxes, applies the tick's visible halves (the build
 * is not a transition - AGENTS 9.19), and hands the caller the value to stage and restate with. */
EncoderShapeLiveRow EncoderShapeBuildLiveRow(const QString &prefix, const EncoderShapeRequest &storedLive,
					     bool storedArmed, int canvasW, int canvasH, int sessionFpsNum,
					     int sessionFpsDen, QWidget *parent, int scaleWidth, int resWidth,
					     int fpsWidth,
					     const std::function<void(const EncoderShapeRequest &, bool)> &stageLive);

/* The plain request with each claimed field of an armed override replaced, under the per-field rules of
 * EncoderDef::liveShapeClaim: a size only as a pair, a rate only as a pair, a filter only riding along. The
 * note under a shape row states the encode through here, so both surfaces state the picture the encoder is
 * really made at rather than the one the three boxes above happen to name (AGENTS 9.14). */
EncoderShapeRequest EncoderShapeEffectiveRequest(const EncoderShapeRequest &plain, const QComboBox *scale,
						 const QComboBox *res, const QComboBox *fps, int sessionFpsNum,
						 int sessionFpsDen, const EncoderShapeRequest &storedLive, bool tickOn);

/* The definition's name follows the codec, when the page derived that name from the codec: a card names the
 * def it creates "<codec> (<destination>)", so a codec pick that wrote only "type" left the track row reading
 * "x264 (youtube)" over an encoder that is NVENC. A name a person typed does not start with the old codec's
 * word and is left alone. Writes raw["label"]; the caller has the raw of the def being staged. */
void EncoderShapeSyncCodecLabel(nlohmann::ordered_json &raw, const std::string &old_type, const std::string &new_type,
				const EncoderPool &pool);

/* Color Format, Color Space and Color Range in one row of the plugin's form, hoisted to its top with the short
 * words beside the boxes, named by the consumer so the probe can measure it. */
void GroupEncoderColorProperties(OBSPropertiesView *view, const QString &objectName);

std::string DeserializeConfigText(const char *value);

/* Takes a widget out of a layout of this dialog and makes it go away.
 *
 * deleteLater() alone is not enough here: Qt delivers DeferredDelete only to the outermost event loop, and
 * the settings dialog runs its own exec() loop - so every rebuild site (the destination blocks, a card's
 * property views, the tracks section, the encoder def's detail, the audio sources, the hotkey rows) left
 * the widgets of the previous run on screen, at the geometry the last layout pass gave them, overlapping
 * the fresh ones until the dialog closed. hide() is immediate, so the space is free at once; the deletion
 * stays deferred, which is what keeps a widget the sender is still inside out of the destructor. */
inline void RemoveWidgetForDeletion(QWidget *widget)
{
	if (!widget)
		return;
	widget->hide();
	widget->deleteLater();
}

/* The loop form every rebuild site in this dialog uses - takeAt() in a while, hand the widget to
 * RemoveWidgetForDeletion, delete the item - misses one shape: a row built with addLayout() is a
 * QLayoutItem that owns a **layout**, its widget() is null, and Qt deletes no widgets when a layout dies.
 * Those widgets stay alive, parented to the container, at the geometry the last pass gave them, and the
 * next run draws its own row over them. The encoder def's detail column showed "Apply to definition",
 * "Make a copy" and "Delete" twice over for exactly that reason (measured 2026-11-24 on the running page:
 * the older set was owned by no layout at all, so nothing hid it). Walk into nested layouts and hand every
 * widget to RemoveWidgetForDeletion, which is the shape AGENTS 8 rule 3 wants: hidden now, freed by the loop.
 */
inline void RemoveLayoutItemsForDeletion(QLayoutItem *item)
{
	if (!item)
		return;
	if (QWidget *widget = item->widget()) {
		RemoveWidgetForDeletion(widget);
		return;
	}
	if (QLayout *nested = item->layout()) {
		/* Take each child out before recursing, and delete the wrapper that comes out: while the
		 * nested layout owns an item, its own destructor deletes it, and the caller owns only the
		 * top item - so this is the one place that can release them. The first version recursed on
		 * taken-out children and never deleted them, which leaked a QLayoutItem per row of the row
		 * this function exists for. A QLayoutItem never owns its widget (the widget's parent does),
		 * so deleting the wrapper leaves the hidden widget to deleteLater, which is the shape AGENTS
		 * 8 rule 3 wants. */
		while (QLayoutItem *child = nested->takeAt(0)) {
			RemoveLayoutItemsForDeletion(child);
			delete child;
		}
	}
}

class OBSBasicSettings : public QDialog {
	Q_OBJECT
	Q_PROPERTY(QIcon generalIcon READ GetGeneralIcon WRITE SetGeneralIcon DESIGNABLE true)
	Q_PROPERTY(QIcon appearanceIcon READ GetAppearanceIcon WRITE SetAppearanceIcon DESIGNABLE true)
	Q_PROPERTY(QIcon outputIcon READ GetOutputIcon WRITE SetOutputIcon DESIGNABLE true)
	Q_PROPERTY(QIcon audioIcon READ GetAudioIcon WRITE SetAudioIcon DESIGNABLE true)
	Q_PROPERTY(QIcon videoIcon READ GetVideoIcon WRITE SetVideoIcon DESIGNABLE true)
	Q_PROPERTY(QIcon hotkeysIcon READ GetHotkeysIcon WRITE SetHotkeysIcon DESIGNABLE true)
	Q_PROPERTY(QIcon accessibilityIcon READ GetAccessibilityIcon WRITE SetAccessibilityIcon DESIGNABLE true)
	Q_PROPERTY(QIcon advancedIcon READ GetAdvancedIcon WRITE SetAdvancedIcon DESIGNABLE true)

	/* One row of the settings list and one page of the stack, in the order they appear in the form -
	 * the list's currentRowChanged(int) is wired straight to the stack's setCurrentIndex(int) in the
	 * .ui, so a row and a page may only be removed together. The streaming destinations have no page
	 * of their own since the Output tab took them over, and the Stream page is gone: the endpoint lives
	 * on the destination cards, and the encoder lists that read the service live on the Output page. */
	enum Pages { GENERAL, APPEARANCE, OUTPUT, AUDIO, VIDEO, HOTKEYS, ACCESSIBILITY, ADVANCED, NUM_PAGES };

private:
	OBSBasic *main;

	std::unique_ptr<Ui::OBSBasicSettings> ui;

	bool generalChanged = false;
	bool outputsChanged = false;
	bool audioChanged = false;
	bool videoChanged = false;
	bool hotkeysChanged = false;
	bool a11yChanged = false;
	bool appearanceChanged = false;
	bool advancedChanged = false;
	bool destinationsChanged = false;
	/* The Apply button's own history, written by EnableApplyButton and read by the probe's `changed:`
	 * verb. The button has exactly two writers (here and the constructor), so a page that reports work
	 * pending with a grey button is decided by these two: how many toggles ran and which way the last
	 * one went. Kept as ordinary members rather than a debug hook because the answer is program state
	 * the gate measures, not a log line (AGENTS 9.14). */
	int applyToggles = 0;
	bool lastApplyEnabled = false;
	/* The two functions that raise this page's dirty flag, counted. A card edit that changes the model
	 * without this counter moving went around them - and because both of them pair the flag with
	 * EnableApplyButton, the pair (touches=0, applyToggles=2) separates "another dialog instance owns
	 * the edit" from "this page was never told". Printed by the probe's `changed:` verb. */
	int destinationsTouchCalls = 0;
	int pageIndex = 0;
	bool loading = true;
	bool forceUpdateCheck = false;
	int sampleRateIndex = 0;
	int channelIndex = 0;
	bool llBufferingEnabled = false;
	bool hotkeysLoaded = false;

	int lastChannelSetupIdx = 0;

	OBSTheme *savedTheme = nullptr;

	std::vector<FFmpegFormat> formats;

	OBSPropertiesView *streamEncoderProps = nullptr;
	OBSPropertiesView *recordEncoderProps = nullptr;

	/* Streaming destinations, shown as collapsible blocks in the Output tab's streaming page. The surface is
	 * always populated now that destinations are the default output surface; it lives in the .ui
	 * unconditionally so that page indices and the themed list icons stay consistent for every profile. */
	QPointer<QVBoxLayout> destinationsPageLayout;
	/* The blocks, one per destination, inside a container of their own: a rebuild drops the container's children
	 * and never touches the bar or the empty label that sit above them. They are not in a QListWidget - the
	 * nested scroll area it brings fights the tab's own one and leaves a slab of dead space below the blocks. */
	QPointer<QWidget> destinationsBlocks;
	QPointer<QVBoxLayout> destinationsBlocksLayout;
	QPointer<QLabel> destinationsEmptyLabel;
	QPointer<QLabel> destinationsTotalBitrateLabel;
	QPointer<QPushButton> addDestinationButton;
	/* The streaming tab's one keyframe interval (EncoderPool.hpp): every video encoder a streaming session
	 * creates keys on it, and the encoder-sharing identity reads the same number. */
	QPointer<QSpinBox> streamKeyframeInterval;
	/* The live state of every destination while a session is running. The blocks are only rebuilt when the
	 * list changes, so their state labels are remembered here and refreshed on a timer; the state itself stays
	 * in OBSBasic's runtime entries, this page only reads it. */
	std::map<std::string, QPointer<QLabel>> destinationStateLabels;
	/* Which blocks the user left open, by destination id: a structural change rebuilds the blocks, and the
	 * rebuild has to respect what was open rather than open everything again. */
	std::map<std::string, bool> destinationBlockOpen;
	QPointer<QTimer> destinationsStateTimer;
	/* The dialog edits a copy: Apply/OK commits it into OBSBasic and to disk, Cancel drops it. */
	StreamingDestinations destinationEdits;
	/* The endpoint editor of each card, by destination id. Apply/OK runs these before saving: an endpoint
	 * that is only half-typed, or that repeats another destination's stream key, stops the save with a
	 * message instead of being quietly dropped. They live exactly as long as the blocks do - every rebuild
	 * fills the map again. */
	std::map<std::string, std::function<bool(QString *)>> destinationServiceChecks;

	/* U11: one pane of the encoder definition pool per tab that shows it (Streaming and Recording, D18).
	 * Every pane has its own list and detail view, but all of them read and stage the same pool in
	 * destinationEdits, so a change made in one pane is visible in the other before Apply writes anything. */
	struct EncoderPoolPane {
		QPointer<QGroupBox> group;
		/* The two kinds of track, in two lists. `EncoderDef::kind` is exclusive - the pool's own comment
		 * says "a def is never both" - and the wire carries two positional slot lists (AGENTS 9.13), so
		 * "which video tracks" and "which audio tracks" are two questions. Until now they were asked of
		 * one list whose rows carried the difference inside a compact line, which made the audio half of
		 * the pool invisible next to a five-rendition ladder. One detail column below serves whichever
		 * row is selected in either list. */
		QPointer<QListWidget> list;      /* kind "video" */
		QPointer<QListWidget> audioList; /* kind "audio" */
		QPointer<QLabel> videoHeader;
		QPointer<QLabel> audioHeader;
		QPointer<QLabel> summary;
		/* The form of THIS pane holds values the profile file does not. Set by the field's own signal
		 * (`StageEncoderDefForm`), cleared by a detail rebuild - whose widgets then read the definition -
		 * and by a successful write of the profile (`ClearEncoderDefFormEdits`).
		 *
		 * Per pane, never shared, and that is the fix: the Streaming tab's pane and the Recording tab's
		 * pane used to light one flag for both, so an edit on one tab claimed "not staged yet" on the
		 * other, and the dialog's Apply then staged the pane nobody had touched - which wrote a
		 * "settings" object onto a definition that had none, freezing values that belong to the plugin
		 * (measured 2026-12-09; `CreateNewEncoderDef`'s own comment forbids exactly that). */
		bool formEdited = false;
		/* The pane's own in-place restatement - the sentence under the shape row and the tooltips on it -
		 * run by the staging after it has written the pool. Replaced by every detail rebuild and cleared
		 * when the column holds no definition; guarded by a widget of the column, because the closure
		 * outlives the widgets between two rebuilds. */
		std::function<void()> restateForm;
		/* The ladder-override row of the selected definition: the mode (none / dedicated / shared) and
		 * the cards the override applies to. Built unconditionally and shown by the rule (AGENTS 9.2),
		 * staged by the pane's own `stageEdits` closure like the form above it, and restated in place -
		 * a change here writes the staged model (`StageEncoderDefForm`), it never rebuilds the column
		 * that holds the widgets being changed (AGENTS 9.12). */
		QPointer<QWidget> overrideBox;
		QPointer<QComboBox> overrideMode;
		QPointer<QListWidget> overrideCards;
		/* The staging of the selected definition's form into the pool: the closure a **field's own signal**
		 * runs (`StageEncoderDefForm`), and the dialog's Apply runs it again for every pane whose
		 * `formEdited` is set, so values typed into the form cannot be dropped by Apply in silence
		 * (AGENTS 9.14). Cleared when the column has no definition to edit, and replaced by every detail
		 * rebuild with a closure that reads the form it just built. The bool names the surface that asked -
		 * **true** from the dialog's Apply, **false** from a field edit - because the two differ in the one
		 * thing that must not happen twice: **neither may rebuild the column** (that recreates the form
		 * from the stored definition and erases what was typed), and only the field edit marks the pane as
		 * holding work the profile does not have. */
		std::function<bool(bool)> stageEdits;
		QPointer<QVBoxLayout> detailLayout;
		/* The pane's two states: a header row that prints summary, and the editor below it
		 * (body) that the header's toggle button shows in place. Collapsed is the default, so
		 * the page a definition is named on pays 294 px only while it is being edited. */
		QPointer<QWidget> body;
		QPointer<QWidget> toggle;
		/* Only the destinations page folds this pane: it is a scroll page with a measured viewport. The
		 * Recording tab's pane is always open, and this is what keeps its toggle from being created. */
		bool collapsible = true;
	};
	std::vector<EncoderPoolPane> encoderPoolPanes_;
	/* The pane SetupEncoderPoolPane built on the Recording tab. Its track pickers follow their choice
	 * into that pane (SelectEncoderDefInPane), and the index is the build order of the tabs, so it is
	 * recorded, never guessed. -1 = the tab has not been set up. */
	int recordingPoolPane_ = -1;
	/* One rebuild pass at a time (see RebuildEncoderPoolPanes): the panes' own list signals are the
	 * re-entry path. */
	bool encoderPoolRebuildActive_ = false;
	/* The definition a structural edit just created: the next pane rebuild selects **its** row instead of
	 * the row that was selected before, which is what opens the editor below the list on the definition the
	 * user asked for (CreateNewEncoderDef). Consumed - cleared - by that rebuild. */
	std::string encoderDefSelectAfterRebuild_;
	/* A codec pick stages the change and rebuilds the detail column, and the rebuilt pane describes the
	 * definition truthfully - its codec IS the new one - so the sentence that announces what the pick threw
	 * away (Shape.CodecChange: both ids, and the previous codec's stored settings going with them) would
	 * never be read on the pass the user is looking at. Carry the codec that was left, keyed by def id, and
	 * consume it once in the rebuild. AGENTS 9.14: a request the page took is spoken by the page; t69 pins
	 * the two sentences. A reload of the profile describes the state without it, which is correct - the
	 * drop already happened. */
	std::map<std::string, std::string> encoderDefCodecDropped_;
	/* B12: the recorder's reference file (recording_encoder.json), staged in memory between load and save
	 * the way every other edit of this dialog is. Empty while the recorder follows the legacy shape. */
	EncoderRefs recordingEncoderRefs;
	/* B12's two slot pickers (a video combo and an audio combo, each staging a single-element vector) are
	 * gone: the Recordings page's cards are their replacement, and they produce the same file with a list
	 * in it - which is the point (§9.11: a retired widget may not retire a value its replacement does not
	 * produce, and the value here is now richer, not poorer). `recordingEncoderRefs` above stays the one
	 * staged state of recording 1's reference, and SaveRecordingEncoderRefs its one writer. */

	QPointer<QLabel> advOutRecWarning;

	QString curPreset;
	QString curQSVPreset;
	QString curNVENCPreset;
	QString curAMDPreset;
	QString curAMDAV1Preset;

	QString curAdvStreamEncoder;
	QString curAdvRecordEncoder;

	using AudioSource_t = std::tuple<OBSWeakSource, QPointer<QCheckBox>, QPointer<QSpinBox>, QPointer<QCheckBox>,
					 QPointer<QSpinBox>>;
	std::vector<AudioSource_t> audioSources;
	std::vector<OBSSignal> audioSourceSignals;
	OBSSignal sourceCreated;
	OBSSignal channelChanged;

	std::vector<std::pair<bool, QPointer<OBSHotkeyWidget>>> hotkeys;
	OBSSignal hotkeyRegistered;
	OBSSignal hotkeyUnregistered;

	uint32_t outputCX = 0;
	uint32_t outputCY = 0;

	QPointer<QCheckBox> vodTrackCheckbox;
	QPointer<QWidget> vodTrackContainer;
	QPointer<QRadioButton> vodTrack[MAX_AUDIO_MIXES];

	QIcon hotkeyConflictIcon;

	void SaveCombo(QComboBox *widget, const char *section, const char *value);
	void SaveComboData(QComboBox *widget, const char *section, const char *value);
	void SaveCheckBox(QAbstractButton *widget, const char *section, const char *value, bool invert = false);
	void SaveGroupBox(QGroupBox *widget, const char *section, const char *value);
	void SaveEdit(QLineEdit *widget, const char *section, const char *value);
	void SaveSpinBox(QSpinBox *widget, const char *section, const char *value);
	void SaveFormat(QComboBox *combo);
	void SaveEncoder(QComboBox *combo, const char *section, const char *value);

	inline bool Changed() const
	{
		return generalChanged || appearanceChanged || outputsChanged || audioChanged || videoChanged ||
		       advancedChanged || hotkeysChanged || a11yChanged || destinationsChanged;
	}

	inline void EnableApplyButton(bool en)
	{
		ui->buttonBox->button(QDialogButtonBox::Apply)->setEnabled(en);
		/* The audit trail the probe's `changed:` verb prints: this is the only writer of the button's
		 * enabled state besides the constructor, so "the page says it has work and the button is grey"
		 * is answerable - how many times it was toggled and which way last, rather than a guess about
		 * which of the two paths ran (AGENTS 9.14: a refusal the user cannot see is a bug report the
		 * developer cannot reproduce). */
		++applyToggles;
		lastApplyEnabled = en;
	}

	inline void ClearChanged()
	{
		generalChanged = false;
		outputsChanged = false;
		audioChanged = false;
		videoChanged = false;
		hotkeysChanged = false;
		a11yChanged = false;
		advancedChanged = false;
		appearanceChanged = false;
		destinationsChanged = false;
		EnableApplyButton(false);
	}

	template<typename Widget, typename WidgetParent, typename... SignalArgs, typename... SlotArgs>
	void HookWidget(Widget *widget, void (WidgetParent::*signal)(SignalArgs...),
			void (OBSBasicSettings::*slot)(SlotArgs...))
	{
		QObject::connect(widget, signal, this, slot);
		widget->setProperty("changed", QVariant(false));
	}

	bool QueryChanges();
	bool QueryAllowedToClose();

	void ResetEncoders(bool streamOnly = false);
	void LoadFormats();
	void ReloadCodecs(const FFmpegFormat &format);

	void LoadGeneralSettings();
	void LoadOutputSettings();
	void LoadAudioSettings();
	void LoadVideoSettings();
	void LoadHotkeySettings(obs_hotkey_id ignoreKey = OBS_INVALID_HOTKEY_ID);
	void LoadA11ySettings(bool presetChange = false);
	void LoadAppearanceSettings(bool reload = false);
	void LoadAdvancedSettings();
	void LoadSettings(bool changedOnly);

	/* streaming destinations page */
	void SetupDestinationsPage();
	void LoadDestinationsSettings();
	void SaveDestinationsSettings();
	void RebuildDestinationBlocks();
	void RefreshDestinationStates();
	void MarkDestinationsChanged();
	void MoveDestination(const std::string &id, int delta);
	bool AskDestinationNameAndId(QString &name, QString &id, bool idEditable, const QString &title);
	void AddDestination();
	void RenameDestination(const std::string &id);
	void RemoveDestination(const std::string &id);
	/* The "where does this stream go" part of a card: the endpoint editor, with its own summary line.
	 * restate_header is the card's restatement closure - it re-writes the block's header line and the cost
	 * line from the model - because that line has to follow the fields as they are typed. */
	QWidget *BuildDestinationServiceSection(const std::string &id, const std::function<void()> &restate_header);
	/* One line naming where a destination uploads: the server, the provider name, or the endpoint type
	 * the model resolves to, with the key-set mark, or nothing at all. Built from the model, which is
	 * what the connection will really use; the line says the address and not which file the values came
	 * from, and it says it bare - the card's header line carries this as its first segment, where the
	 * destination's name is already the title at the head of the row (2026-12-01). */
	QString DestinationEndpointSummary(const std::string &id) const;
	/* What the provider's ladder says this destination uploads, in the four forms the card needs: the
	 * compact line for the collapsed header, the full line for the upload section, the per-rendition
	 * detail the row's tooltip carries (the provider's own encoder settings, verbatim), and the two
	 * sums - the video renditions and the audio tracks, each counted at the rate it can peak at. The
	 * document comes from the same two places the prepare reads one: the fetched answer a live session
	 * carries, else the destination's developer-mode ladder file. An empty header means there is
	 * nothing to state, and the section row says so out loud rather than showing a blank. */
	void DestinationLadderState(const std::string &id, QString &header, QString &row, QString &details,
				    long long &uploadVideoKbps, long long &uploadAudioKbps);

	/* Fold the ladder's sums over a card's plain cost: where a ladder owns the connection, its renditions
	 * are what the card uploads, and the profile's shared-encoder number below them describes a
	 * connection this card is not running. One rule, called by the card's restatement and by the page's
	 * combined total, so no surface can print a number the others do not (AGENTS 9.14). */
	static void ApplyLadderCost(StreamingDestinations::BitrateBreakdown &cost, long long ladderVideoKbps,
				    long long ladderAudioKbps);

	/* The ladder a destination's card fetched from its provider, kept for the life of the dialog: the
	 * provider's own document, not a summary rebuilt from the parsed struct, because the extras the encoder
	 * receives live inside each entry's settings (AGENTS 9.4) and the struct drops what it does not model.
	 *
	 * A preview is offered and never applied: nothing here creates an encoder definition, and the stream
	 * start asks the provider its own question with the same claim (constructMultitrackClaim), so the card
	 * and the session answer the same request. In memory only, with the dialog as its life - a preview that
	 * outlived the page that showed it would read as a setting. */
	std::map<std::string, std::string> destinationLadderPreviews;
	/* B2: what a fetch's ladder resolved to, per destination, while its card is on the page - the row,
	 * the def that carries it, and how it got there. The durable thing is the **def** (staged in the pool,
	 * written by Apply); this is the answer of the last fetch, which is what the card's track rows (B3)
	 * and the probe read: a rendition that named a def another destination already had is the reuse the
	 * card has to state with its counts, and a near match has to name the settings that differ.
	 *
	 * In memory with the dialog as its life, like the preview above - a staged state that outlived the
	 * page that showed it would read as a setting. */
	struct LadderRendition {
		std::string row;      /* the provider's row, e.g. "1080p60" */
		std::string defId;    /* the def that carries the rendition (staged) */
		bool created = false; /* this fetch added that def */
		bool shared = false;  /* the def was already in the pool, from this card or another */
		bool updated = false; /* a re-fetch refreshed a def nothing references */
		std::string diff;     /* a near match, or the provider's drift: the keys and both values */
		/* The provider's new answer contradicts something the person put on this definition - a picture
		 * override, a ladder-override mode, another encoder, their own settings. Staging keeps THEIRS in
		 * every one of those cases (AGENTS 9.11: a fetch must not clobber an override), so the row is
		 * where the two answers part company - and on a press the card asks which one to run, per
		 * rendition, instead of deciding it silently (`AskLadderRenditionConflicts`). The automatic
		 * page-open ask never sets this in motion: a dialog nobody asked for is not a question. */
		bool conflicts = false;
	};
	std::map<std::string, std::vector<LadderRendition>> destinationLadderRenditions;
	/* Turn one fetched document's video rows into defs: an exact signature match reuses the def, a near
	 * match (same codec, size and rate, settings differing) records the difference, and a row that matches
	 * nothing creates a def in the provider's shape (origin "provider:<id>", provider_row the row, the
	 * settings and any unknown key verbatim). A def a reference names is never rewritten - a user's edit
	 * outranks a provider's new answer, and the drift is recorded instead. Staged, as everything here is:
	 * Apply is what writes encoders.json.
	 *
	 * markChanged=false is the automatic ask's form: the pool gains the provider's defs and its pane
	 * restates them, and the page is **not** marked - opening the page is not an edit the user made, and
	 * a page that turns Apply on by itself asks the person at the window to confirm a change they never
	 * made. The defs stay staged, so the next real edit's Apply writes them with the rest. */
	std::vector<LadderRendition> StageLadderRenditions(const std::string &id, const std::string &document,
							   bool markChanged = true);

	/* Rewrite one definition from the provider's own row of this card's stored answer: the codec, the shape
	 * and the settings the document carries, with the label the person gave the definition kept. This is the
	 * way an override is taken BACK, and staging never does it on its own (AGENTS 9.11: the fetch must not
	 * clobber an override) - it runs only from the card's own dialog, on the rows the person handed back.
	 * False when the card holds no stored answer or no row of that name any more. */
	bool AdoptProviderRendition(const std::string &id, const std::string &defId, const std::string &rowName);

	/* The press's question, one line for each rendition whose definition carries work the provider's new
	 * answer contradicts: keep mine, or take what the provider answered. Keep-mine is the default on every
	 * row and on the dialog itself (closing it changes nothing), because the safe answer to "did you mean to
	 * lose your settings?" is no. Never called for the automatic page-open ask. */
	void AskLadderRenditionConflicts(const std::string &id, const std::vector<LadderRendition> &rows);

	/* The endpoint moved, so the answer this card holds is the one a connection it no longer dials gave:
	 * drop THIS destination's renditions with the fetched document that already goes with it. A rendition
	 * that is the provider's answer taken in without any change goes without being asked about; one
	 * carrying settings of the person's own is asked for first, keep being the default and the escape.
	 * One card only - another card's ladder is another card's answer - and the definitions the old ladder
	 * made stay in the pool: this removes the card's claim on them, never the defs themselves (AGENTS
	 * 9.16: one definition can be what two cards upload). */
	void ClearLadderRenditionsForEndpointChange(const std::string &id);

	/* Its question, as a modal parented to this dialog (AGENTS 3g: a helper whose path needs a widget is
	 * handed one by every caller - a null parent here is a null dereference on the calling thread, not a
	 * skip). True clears, false keeps. */
	bool AskKeepOrClearRenditions(const QString &name, int count);

	/* The card's ladder line, by destination id, while its card is on the page: the completion of a fetch
	 * restates that label (RefreshDestinationLadderNote) rather than rebuilding the page under the user.
	 * QPointer, because a rebuild deletes the label and an answer that lands afterwards has to drop. */
	std::map<std::string, QPointer<QLabel>> destinationLadderNotes;

	/* The widgets of a card whose state is a function of the ladder address, by destination id: the fetch
	 * button, the address field, the overlay row and the box that carries the session's parameters.
	 *
	 * The address resolves under the user's fingers - the endpoint choice, the provider picked out of it,
	 * the server line, the address line - and a state computed once at card build is the state of the
	 * endpoint that was there when the page opened. That is what a first draft shipped: switching a
	 * destination to "a provider OBS knows" left its Fetch greyed out, saying "This destination carries no
	 * provider address to ask." about a provider that ships exactly that address, and the ladder's rows
	 * stayed hidden. One read, restated on every change (RefreshDestinationLadderState).
	 *
	 * QPointer, because a page rebuild takes the widgets away and a signal that arrives afterwards has to
	 * drop them, not touch freed memory (AGENTS 8 rule 3). */
	struct DestinationLadderWidgets {
		QPointer<QPushButton> fetch;
		QPointer<QLineEdit> address;
		/* The "Override GoLive API URL" box, the field it gates and that field's label.
		 * The box rides on the fetch row (the switch and the action that dials the address it
		 * selects), and it is the gate of the address row beneath: unticked, the field and its label
		 * hide and the box stays, so the card never loses the control that puts them back. Its
		 * tooltip is read from the model, because the address it falls back to moves with the
		 * endpoint the fields describe. */
		QPointer<QCheckBox> override;
		QPointer<QLabel> address_label;
		QPointer<QWidget> overlay_row;
		QPointer<QWidget> box;
		/* The ladder-import row of the Tracks section: the provider-shaped JSON a person hands a card
		 * that has no provider to ask. The path field (typed, pasted, or filled by the picker - the
		 * field is editable on purpose, so a keyboard-only person and the probe both reach it without
		 * an OS dialog), the button that opens the picker, the button that takes the ladder away, and
		 * the line that states the outcome: the file with its byte and rendition counts, or the reason
		 * a file was refused (AGENTS 9.14: a request that cannot be honoured is spoken).
		 *
		 * Built for EVERY card and shown by StreamingDestinations::isCustomEndpoint in
		 * RefreshDestinationLadderState - never by a build-time test of the endpoint (AGENTS 9.2: a card
		 * that is being edited acquires its endpoint later, and a row built only for the endpoint that
		 * was there when the page opened cannot be shown to the one the user just typed). Where a
		 * provider ships the ladder the provider is its author, so the row stays hidden there: a
		 * stored document beside a live GetClientConfiguration request is exactly the state that
		 * outranked the provider in the 2026-11-22 session. */
		QPointer<QWidget> import_row;
		QPointer<QLineEdit> import_path;
		QPointer<QPushButton> import_button;
		QPointer<QPushButton> import_clear;
		QPointer<QLabel> import_state;
		/* The "Enable GoLive API" tick, on the stream-key row (the key is what the request this switch
		 * makes carries, so the secret and the decision to send it travel together). It is the widget of
		 * [Stream-<id>] EnableMultitrackVideo - the destination's own GoLive switch, default on, read
		 * by the rule that arms a session (StreamingDestinations::multitrackEnabled inside
		 * hasMultitrackLadder). Off, no ladder is asked and the provider's controls hide with it: the
		 * fetch row (which carries the override box), the address row, the address field, that field's
		 * refusal line and the fetch's status line - and the ladder's note, preview and parameter rows,
		 * because a destination whose provider is off has no ladder to talk about.
		 *
		 * The state is the model's, read on every restatement; the checkbox's own handler is the only
		 * thing that writes it and marks the page dirty. QPointer throughout, because a page rebuild
		 * takes the widgets away and a signal that arrives afterwards has to drop them, not touch freed
		 * memory (AGENTS 8 rule 3). */
		QPointer<QCheckBox> enable;
		/* The provider submenu under the stream-key row: the collapsible section - the shape of the
		 * card's "Upload bandwidth" section - that carries everything the Go-Live request owns: the
		 * fetch row (button and override box), the address field, that field's refusal line, the
		 * fetch's status line, and the box of session parameters the fetched ladder feeds.
		 *
		 * It is gated by `enable` and nothing else: a card whose provider is off has nothing for
		 * these controls to do, and the section header is where the row's tick states that it handed
		 * its fields over. The section collapses on its own, so the card's height stays the user's. */
		QPointer<QWidget> provider_section;
		QPointer<QWidget> fetch_row;
		QPointer<QWidget> url_row;
		QPointer<QWidget> url_problem;
		QPointer<QWidget> fetch_status;
		/* The "Maximum Video Resolution" row of the parameter box: one checkbox for the engine's
		 * two Auto flags (MultitrackVideoRequestSizeAuto and MultitrackVideoRequestFpsAuto) and
		 * the two editable fields that are the claim.
		 *
		 * On is the state every destination was in before the row existed: the request carries the
		 * live canvas and the running rate, so the provider answers with the ladder of the picture
		 * that is really encoded (AGENTS 9.14). Off, constructMultitrackClaim (GoLiveAPI_PostData.cpp)
		 * replaces the canvas entry of THIS destination's request with the two fields, field by
		 * field - so one card can ask for 1080p30 while the rest of the session reports reality.
		 *
		 * The fields are restated, not rebuilt: the session's canvas and rate move while the dialog
		 * is open (a Video-page apply), and the line under the row states which of the two the
		 * provider is being told. */
		QPointer<QCheckBox> maxres_auto;
		QPointer<QComboBox> maxres;
		QPointer<QComboBox> maxres_fps;
		QPointer<QLabel> maxres_info;
		/* The two body inspectors, at the right end of the GoLive API section's **header line** (round 106):
		 * what this card would send its provider, and the answer it last got, each in a window of
		 * its own. The header is the half of a section that stays visible while its body is shut, so
		 * they are reachable without opening the submenu, and it is the line whose summary already
		 * names the address the two bodies describe. They sat on the provider's own row for one round
		 * and overflowed it at the dialog's minimum width (the dropdowns plus two buttons).
		 *
		 * Built for every card, like every provider control, and gated by the tick in
		 * RestateGoLiveBodyButtons: a destination whose provider is off has sent nothing and
		 * received nothing, so it shows no button and never a dead one (AGENTS 9.2). */
		QPointer<QPushButton> post_button;
		QPointer<QPushButton> response_button;
		/* The audio-track rows of the Service section (round 100): which of the six mixes this
		 * destination uploads, and the service's VOD copy of one mix. Both shapes are BUILT for every
		 * card and the restatement owns which one shows - a row built only for a card whose endpoint
		 * resolves today cannot be shown when the user picks a provider tomorrow (AGENTS 9.2), and a
		 * rebuild to build it is forbidden mid-edit (AGENTS 9.12).
		 *
		 * The vectors are the six widgets in mix order (index 0 is mix 1, the number on the wire), so
		 * the restatement reads the model and writes the boxes, and a case addresses one box by name:
		 * destAudioTrack_<id>_<1..6>, destAudioCheck_<id>_<1..6>, destAudioVod_<id>_<1..6>. The rows carry no
	 * explanatory line: the controls are the sentence (round 117). */
		QPointer<QWidget> audio_row;
		QPointer<QLabel> audio_label;
		QPointer<QWidget> audio_radio_row;
		QPointer<QWidget> audio_check_row;
		QPointer<QWidget> audio_vod_row;
		QPointer<QCheckBox> audio_vod_enable;
		std::vector<QPointer<QRadioButton>> audio_radios;
		std::vector<QPointer<QCheckBox>> audio_checks;
		std::vector<QPointer<QRadioButton>> audio_vod_radios;
	};
	std::map<std::string, DestinationLadderWidgets> destinationLadderWidgets;
	/* Restate everything about one card that is a function of its endpoint: the ladder line, the fetch
	 * button and its status, the audio rows, the Tracks counts.
	 *
	 * `fromEdit` says an edit of the user's landed (the build-time pass passes false: a card under
	 * construction has nothing to update and its widgets are still being wired).
	 *
	 * `armFetch` says the provider is worth asking now. A **pick** arms (one signal is one whole value);
	 * **typing** does not - a typed field arms at its commit, the Enter press or the moment the keyboard
	 * leaves it (QLineEdit::editingFinished), which is what the key and server lines pass false for.
	 * Measured 2026-11-30: the keystroke path plus the re-arming debounce dialed ten ladder requests for
	 * one typed stream key, and the user named the price - a provider rate limit. */
	void RefreshDestinationLadderState(const std::string &id, bool fromEdit = false, bool armFetch = true);
	/* The ladder-import row of one card - the provider-shaped JSON a person hands a destination that has no
	 * provider to ask. Visibility, the file it names and the verdict on it are all read back from the
	 * staged model (multitrackLadderDocumentState / multitrackLadderDocumentSource) and never remembered
	 * from the press that wrote them (AGENTS 9.19: an initial state is not a transition, so the card's build
	 * calls this too, and a profile that already carries a document states it on the first open).
	 *
	 * The row shows exactly where the endpoint is the person's own (StreamingDestinations::isCustomEndpoint)
	 * and hides on a provider card, where the provider is the ladder's author. */
	void RestateDestinationLadderImport(const std::string &id);
	/* Read 'path', classify it with the parser the session itself uses
	 * (StreamingDestinations::ladderDocumentStateOf - one mechanism, AGENTS 9.14), and stage the document
	 * with the tick that arms it, or refuse: nothing is written on a refusal, so a Cancel after one leaves
	 * the profile untouched, and the reason is named on the row and in the log. */
	bool ImportDestinationLadder(const std::string &id, const QString &path);
	/* Take the imported ladder away - the two keys, never the person's Go-Live tick, which is their
	 * decision to undo and not ours to retire with the file (AGENTS 9.11). */
	void ClearDestinationLadderImport(const std::string &id);
	/* After a video-mode apply: every card's "Maximum Video Resolution" row offers the sizes and rates the
	 * session can now deliver, which is a question about the canvas that just moved. Restates the cards in
	 * place - a rebuild would destroy the fields this restates (AGENTS 9.12) - and arms no provider ask
	 * (AGENTS 9.14). Called from SaveSettings(), so it follows Apply and OK and nothing else: a keystroke
	 * on the Video page is a staged edit, not a canvas. */
	void RestateDestinationCanvasCeilings();
	/* What one card's picture claim **is**, judged against the session it would have been copied from.
	 *
	 * The row stages a claim only where a person commits a value - but un-ticking Auto turns whatever the
	 * field was showing (the SESSION, while Auto was on) into exactly that stored claim at its first commit,
	 * and nothing recorded which of the two it was. The stamp of the session at the moment of the commit
	 * (`[Stream-<id>] MultitrackVideoRequestClaimedFrom`) tells them apart: a claim equal to its own stamp
	 * is a copy of a session, and a copy whose session no longer runs is not a decision anybody made.
	 *
	 *   `auto`     - the tick is on: the request reports the session, nothing here is stale.
	 *   `none`     - Auto off with no claim written yet: the row shows the session, the engine falls back.
	 *   `current`  - a claim that names exactly the running session: true whatever its origin.
	 *   `chosen`   - the claim differs from its stamp, or predates stamps entirely: it is the person's, and
	 *                the card says out loud that it no longer matches the session instead of rewriting it.
	 *   `followed` - the claim was provably a copy and the session moved under it - the .ini edited, the
	 *                profile switched, a file copied in from another machine: the claim followed the session,
	 *                once, with its reason in the log (the report of 2026-12-07: a card still claiming
	 *                3840x2160 after `[Video] BaseCX/CY` had been set to 1280x720 outside the app, so the
	 *                provider was asked for, and gave, a 4K ladder for a 720p stream). */
	enum class MaxResClaimState { Auto, None, Current, Chosen, Followed };
	/* Judge one card's claim against the RUNNING session and heal the provably-copied case. The card's own
	 * restatement calls it, because that is the pass both a Video-page Apply and a fresh dialog build
	 * reach: a change made in the file has no signal to hook, so the answer is computed where the question
	 * is asked rather than remembered from an event. Recorded for the probe (`mtv:` prints claim_state=),
	 * since the sentence under the row cannot tell a stale copy from a chosen claim (AGENTS 8 rule 2). */
	MaxResClaimState FollowStaleMaxResClaim(const std::string &id);
	/* Auto-fetch: a card asks its provider on its own when a value the answer is built from moves - the
	 * endpoint it dials, the address it overrides, the GoLive tick, the size and rate it claims. One
	 * timer per card, re-armed by every such edit, and the edits are the commits: picking a value arms
	 * now, a typed field arms when its text is committed (the Enter press, or the keyboard leaving it),
	 * so typing a stream key is one request at the end of the typing and not one per keystroke. The
	 * request is the button's own path
	 * (FetchDestinationLadder), so an automatic ask and a press differ only in who asked and in what the
	 * card says about it. Nothing is fetched while the page loads, for a destination the card switched
	 * off, for one with no address to dial, and for one whose key is empty - the request carries the key
	 * in its body, and a provider that gets none answers with a refusal the card would then show as if
	 * the user had asked for it.
	 *
	 * Switching a card's GoLive tick **on** is one of those edits, and the most important one: the tick is the
	 * decision to ask the provider at all, and the person who made it has to see what came back - the renditions,
	 * their codecs, sizes, rates and bitrates - to change anything about them (the user's word of 2026-12-19:
	 * "fetch golive api settings if you check the checkbox to enable golive api, at that point the user needs to
	 * know what they got"). It arrives through the same path a press uses, it lands in the staged model and
	 * nowhere else, and Cancel drops it: only Apply or OK writes the profile.
	 *
	 * `reason` names who armed the ask, for the log line RunAutoLadderFetch prints - the last arming edit wins,
	 * because one timer merges a burst into one request. */
	void RequestLadderFetchForDestination(const std::string &id, int delayMs = 800, const char *reason = nullptr);
	/* The request, if the card is in a state worth asking about. Returns whether one went out, which is
	 * what the page-open pump reads to know when to move to the next card. `reason` rides on the log line
	 * because a session has to be readable from its log: "the claim changed" and "the page opened" are
	 * two different asks with the same answer. */
	bool RunAutoLadderFetch(const std::string &id, const char *reason);

	/* One of the two bodies of this card's Go-Live exchange, as text a person can read - the window the
	 * two inspectors on the provider row open, and the probe's `mtvbody:` verb, both ask this one
	 * function (AGENTS 9.14: one mechanism per computation, so the window cannot describe a request
	 * other than the one a press would make, and the probe cannot censor differently from the product).
	 *
	 * `response == false` builds the request the card would send **now** with the builder the fetch
	 * itself uses (constructGoLivePostForDestination, off the staged model and the live canvas);
	 * `response == true` returns the document the last answer left on the card
	 * (destinationLadderPreviews) - which is also what an answer served from the cache staged.
	 *
	 * Masked by default through the product's own censor (censoredJson): the body carries the
	 * destination's stream key and the provider's answer carries the publish key it handed back, and a
	 * window is a thing that ends up in a screenshot, on a call and in a bug report (AGENTS 9.3).
	 * `reveal` un-masks it for the person standing at the window, who owns both keys.
	 *
	 * Returns empty with `error` naming the reason there is nothing to show: an empty window that says
	 * nothing is a silent clamp (AGENTS 9.14). `uncensored_bytes` receives the length of the text
	 * **before** masking - the one number that separates "the field is absent" from "the field is
	 * masked", which is what the probe verb reports. */
	QString GoLiveBodyText(const std::string &id, bool response, bool reveal, QString &error,
			       size_t *uncensored_bytes = nullptr);
	/* Open the inspector window for one of the two bodies. Non-modal on purpose: the card stays usable
	 * while its text is on screen (a debug view that blocks the page it describes is not a debug
	 * view), and a visible modal dialog refuses the main window's close (AGENTS 9.10). Parented to this
	 * dialog, so it is a child in the object tree - the probe reaches it by name - and it dies with the
	 * settings dialog; WA_DeleteOnClose so closing one does not leave a hidden ghost of the last
	 * answer. */
	void ShowGoLiveBodyWindow(const std::string &id, bool response);

	/* The page-open pass: every card with an address to ask dials once, **one at a time**. A ladder is not
	 * a setting the user types - it is the provider's answer to the claim the card carries - so a page of
	 * provider cards that never asks is showing the answer to a question nobody asked, and the Tracks line
	 * stays at the profile's one encode until somebody presses Fetch (the user's word of 2026-11-30:
	 * "implement the auto fetch, so it should be 5 video and one audio"). Sequentially, because the asks
	 * go to the same provider and each one occupies a pooled thread for up to five seconds; a card the
	 * guards refuse costs no request and the pump moves on. The ask is the button's own path, so the rows
	 * it stages are the rows a press stages - and it stages them without dirtying the page, because
	 * opening a page is not an edit (StageLadderRenditions' markChanged). */
	std::vector<std::string> destinationLadderAutoQueue;
	std::string destinationLadderAutoBusy;
	void QueueLadderFetchForOpenPage();
	void PumpAutoLadderFetch();
	void FinishAutoLadderFetch(const std::string &id);
	std::map<std::string, QPointer<QTimer>> destinationLadderFetchTimers;
	/* Who armed each card's pending ask, read when the timer fires. One timer merges a burst of edits into one
	 * request, and the request has to say afterwards which of those edits sent it (AGENTS 9.11); the strings are
	 * literals, so the map holds pointers, not owners. */
	std::map<std::string, const char *> destinationLadderAskReasons;
	/* A ladder request on the wire, by card. The press and the automatic ask share the one flag, so an
	 * edit that lands mid-request queues the next ask instead of sending a second: the card ends up
	 * showing the answer to the newest claim, which is the only answer that describes the stream. */
	std::set<std::string> destinationLadderFetchInFlight;
	/* The ask ledger: what this dialog sent its providers, per card. A ladder request leaves this app and
	 * lands on somebody's service, so how many of them a page produces is a fact the page manages. The
	 * user's report of 2026-11-30 measured it: "I tried to change the stream key for one destination and
	 * we fetched like 10 times a stream config while I typed. That is too much and may cause that we run
	 * in a rate limit or get temporarly banned."
	 *
	 * The ledger keys on the **hash of the question** - the address, the key, the size and rate claimed,
	 * the two ceilings, the VOD copy and the live canvas, read by constructMultitrackClaim, the read the
	 * request itself uses (AGENTS 9.14: one mechanism per computation). Not the request body: the body also
	 * carries this machine's capabilities, and free memory moves every call, so a body hash never matches
	 * twice (measured 2026-11-30, two commits of one unchanged key). The key is hashed and stored nowhere,
	 * and nothing in here is ever printed: the probe exposes the count, the age and the last held-reason
	 * only (AGENTS 9.3, AGENTS 8 rule 8).
	 *
	 * `destinationLadderAskCount` counts every request on the wire, press included - it is the number a
	 * typing-burst gate asserts on ("ten keystrokes, at most one ask"). */
	std::map<std::string, size_t> destinationLadderAskSignatures;
	std::map<std::string, qint64> destinationLadderAskAt;
	std::map<std::string, int> destinationLadderAskCount;
	std::map<std::string, QString> destinationLadderAskHeld;
	/* Why this card's provider has not answered, in the words the card shows. A ladder request that dies is
	 * not a state the card may present as "no ladder": the person who switched the provider on is standing at
	 * the card while the request is on the wire (the Tracks note reads `Asking` from
	 * destinationLadderFetchInFlight for that), and afterwards it reads this sentence (AGENTS 9.14: a request
	 * that cannot be honoured is spoken; AGENTS 9.11: the page has to be readable without a guess). Cleared
	 * when an answer lands, and when a new request goes out. */
	std::map<std::string, QString> destinationLadderFailures;
	/* The claim whose request has already been retried once, by signature: a round trip that got no answer
	 * at all is worth one more request for the same question (measured 2026-12-19 - the attempt after the
	 * dead one answered in 275 ms), a claim that moves earns its own retry, and an answer resets the pair so a
	 * later failure is retried again. The press needs none of this: a person pressing Fetch is the retry. */
	std::map<std::string, size_t> destinationLadderRetriedAsk;
	/* Why this card's automatic ask is refused by one of RunAutoLadderFetch's guards, in the words the log
	 * prints. A card that never dials its provider is a card whose reason has to be readable: every guard
	 * returned false in silence, which is what left "I enable the golive api and still see the old settings"
	 * with nothing in the log to read (AGENTS 9.14: a request that cannot be honoured is spoken). Kept per
	 * card and printed only when the reason CHANGES - the arm path runs per keystroke, and a line per arm
	 * would be the flood AGENTS 9.16 refuses. Cleared when a request goes out, so a refusal that comes back
	 * after an ask is reported again rather than being swallowed as a repeat. */
	std::map<std::string, QString> destinationLadderAskRefusals;
	/* What the process-wide answer cache did for this card's last automatic ask - `miss` (nothing stored
	 * for this claim: the first ask of it in this run), `hit` (served from cache, no request left the
	 * app), `expired` (an answer was stored and had passed the 48 h window), and `forced` (a press,
	 * which reads no cache: a person asking is allowed to ask, AGENTS 9.14). The age beside it is the
	 * answer's age in milliseconds when one was stored, so "it was cached" is a number and not a
	 * feeling. Both are dialog state like the ledger above, and the probe prints them: the cache itself
	 * outlives the dialog, which is the whole point of it (GoLiveConfigCache.hpp). */
	std::map<std::string, QString> destinationLadderCacheStates;
	std::map<std::string, qint64> destinationLadderCacheAges;
	/* The last judgement of each card's picture claim - the lowercase name of a `MaxResClaimState` above.
	 * Dialog state like the ledger beside it, and the channel the probe reads: a card whose row still names
	 * a 4K claim answers `chosen` (its own number, warn only) or `followed` (a copy of a session that is
	 * gone, which the card just repaired) - the two look identical on screen (AGENTS 8 rule 2, 9.14). */
	std::map<std::string, QString> destinationMaxResClaimStates;
	QElapsedTimer ladderAskClock;
	/* Record one request as sent: the signature of the body it carried, its time, its count. Called by
	 * the fetch itself, so a press and an automatic ask land in the same ledger and the floor sees both. */
	void NoteLadderAsk(const std::string &id, size_t signature);
	/* Record an answer that cost no request. The signature moves, so the same-question belt may hold the
	 * next identical ask; the count and the floor clock do **not**, because nothing left the app and a
	 * following real change must not wait behind a request that never happened. */
	void NoteLadderAnswered(const std::string &id, size_t signature);
	/* Name the guard that refused this card's automatic ask, once per change of the reason (see
	 * destinationLadderAskRefusals). */
	void NoteLadderAskRefusal(const std::string &id, const char *why);
	/* The signature of the question the card would ask **now**, from the staged model - the same builder
	 * the request uses, so the guard and the wire cannot disagree about what was asked. */
	size_t LadderAskSignature(const std::string &id);
	/* The audio rows of one card, restated from the model: the shape (the radio row for a provider the
	 * list names and for an endpoint that negotiates one audio section, the checklist for a hand-typed
	 * endpoint), the checked states of the boxes, and the line that says which numbers are in force and
	 * whose they are. Called from RefreshDestinationLadderState, which the endpoint editor runs on every
	 * change of the fields that decide the endpoint - the shape is derived from the provider the user
	 * picks, so it moves with it (AGENTS 9.1), and a state computed once at build time is the state of
	 * the card as it was opened. */
	void RefreshDestinationAudioState(const std::string &id);

	/* The widgets of a card whose state is a function of its endpoint and of the network override: the five
	 * RTMP socket options, the line that says which values are in force while the card follows the profile, and
	 * the line that says why an option cannot be honoured.
	 *
	 * Registered rather than captured, for the two reasons the ladder struct exists (AGENTS 9.1, 9.2): the
	 * endpoint the rows follow is a value the user edits (a card pointed at an SRT gateway has nothing to
	 * override), and the Advanced page still edits the base every unoverridden card shows - so the state has to
	 * be restated from the model on every change of either, never computed where the widget was built. QPointer
	 * because a page rebuild deletes the card and an answer that lands afterwards has to drop, not touch freed
	 * memory (AGENTS 8 rule 3: a rebuilt widget is hidden, not gone). */
	struct DestinationNetworkWidgets {
		QPointer<QCheckBox> override;
		QPointer<QComboBox> family;
		QPointer<QWidget> family_row;
		QPointer<QComboBox> bind;
		QPointer<QWidget> bind_row;
		QPointer<QCheckBox> dynamic_bitrate;
		QPointer<QWidget> dynamic_bitrate_row;
		QPointer<QCheckBox> optimizations;
		QPointer<QWidget> optimizations_row;
		QPointer<QCheckBox> pacing;
		QPointer<QWidget> pacing_row;
		QPointer<QLabel> summary;
		QPointer<QLabel> note;
	};
	std::map<std::string, DestinationNetworkWidgets> destinationNetworkWidgets;
	/* Restate the network rows of one card from the model: which of the two surfaces decides, which options
	 * this endpoint and this platform read at all, and the five values as the surface in force holds them
	 * (AGENTS 9.20: the fields are also the display of the answer). Called at the end of the card's build - a
	 * constructor is not a transition, so the tick's handler cannot describe the state it starts in (AGENTS
	 * 9.19) - and from RefreshDestinationLadderState, which the endpoint editor runs on every change of the
	 * fields that decide the endpoint. */
	void RefreshDestinationNetworkState(const std::string &id);

	/* The one writer of the two body inspectors' state (visible with the provider tick on; the request
	 * enabled once the card resolves an endpoint, the response once an answer has landed on this card;
	 * and the tooltip that says which of the two reasons a disabled button has). Called by
	 * RefreshDestinationLadderState on every endpoint change and by the fetch's completion, because the
	 * arrival of an answer is the event that turns **Show response data** from "not yet" into a working
	 * button - and a control whose state is written in two places drifts (AGENTS 9.1). */
	void RestateGoLiveBodyButtons(const std::string &id);

	/* The card's track table (B11): the section that holds its rows, plus the two closures the card built
	 * it with - one that lays the rows out from the staged references, one that restates the rest of the
	 * card (cost, counts, header line) from the model.
	 *
	 * The table restates **itself** on every edit. It deliberately does not call MarkDestinationsChanged(),
	 * whose deferred page rebuild rebuilds the card in its collapsed state - the rows the user is editing
	 * vanish mid-edit - and destroys the widgets the next probe step addresses, which is the defect
	 * recorded in scratch/plan/SLICE5-MTV-LOOK.md. RestateDestinationTracks() is the one write path:
	 * stage, rebuild the rows, restate the card, mark the page dirty; Apply is what writes the file.
	 *
	 * The closures live in the map, not in the widgets, so a row's handler reaches them through the id and
	 * never captures itself. QPointer on the section, because a page rebuild deletes it and a signal that
	 * arrives afterwards has to drop rather than touch freed memory (AGENTS 8 rule 3). */
	struct DestinationTrackTable {
		QPointer<QWidget> section;
		std::function<void()> rebuild;
		std::function<void()> restate;
		/* The resize-headroom rows this card's track panels hold, registered by
		 * BuildDestinationTrackSettings as it builds them. They belong here because the number one of them
		 * shows is a reading of a **definition**, and a definition moves on surfaces this card does not
		 * own: the encoder-definitions pane, or another card's shared form (a def two cards name is one
		 * encode, AGENTS 9.16). Those edits reach here through RestateCardsNamingDef and the in-place half
		 * of RestateDestinationTracks, which restates every widget that reads the def - the picker lines,
		 * the cost line, and these rows. Each panel build registers its row and prunes the entries whose
		 * widget is gone; an entry whose row has died restates nothing (the QPointer inside the handle
		 * answers that). */
		std::vector<std::shared_ptr<EncoderHeadroomRowHandle>> headroomRows;
		/* The rendition a video row's picker was HOLDING when that is not the definition its slot names.
		 *
		 * Moving the picker is a view, not an edit (Option B of 2026-12-18: it stages nothing, so Apply does
		 * not light for a selection), which means the model records nothing about it - so every path that
		 * re-runs the table's rebuild (the Add/Remove buttons, a route that moved, a ladder that arrived)
		 * laid the row out from EncoderRefs::video again and dropped the control onto its head entry, whose
		 * text is the card's whole rendition set: "all renditions: 1440p60 + 1080p60". The report of
		 * 2026-12-21 was that happening under a person's hands while they changed an encoder.
		 *
		 * `slot_def` is the definition the slot named when the view was taken: if the reference moved
		 * underneath it, the memory describes a row that no longer exists and the model wins - a remembered
		 * view must never outrank the reference file, which is AGENTS 9.13's wire. */
		struct ShownRendition {
			std::string slot_def;
			std::string shown;
			/* The head entry was held on purpose: "all renditions: 1440p60 + 1080p60" is the card's own
			 * answer for a slot that names nothing of its, and a rebuild must not move the person off it
			 * onto the slot's definition - the empty `shown` alone cannot tell that state from "no view
			 * taken yet" (AGENTS 9.19: a state is written by hand, not inferred from a default). */
			bool head = false;
		};
		std::map<size_t, ShownRendition> previewed;
		/* The route the rows and their authoring controls were last laid out for: -1 = never, 0 = the
		 * plain route (the card authors its own video tracks), 1 = an armed Go-Live ladder (it does not -
		 * the provider's renditions are the connection's video, so Add and Remove are not built, and the
		 * section's own line says why, AGENTS 9.2/9.14). rebuild() writes it from the same read that
		 * decides whether those buttons exist, so construction applies the state by hand rather than
		 * waiting for a signal that never fires for a state nobody changed (AGENTS 9.19);
		 * RestateDestinationTrackAuthoring() is the one caller allowed to re-run the rebuild, and only
		 * when this number moves - the endpoint fields reach a ladder restatement on every keystroke, and
		 * tearing the section down for an unchanged route is the churn AGENTS 9.12 forbids. */
		int authoring_route = -1;
	};
	std::map<std::string, DestinationTrackTable> destinationTrackTables;
	/* Forget everything this dialog keys by a destination's id: the ladder rows and preview its fetch
	 * staged, the ask ledger and its floor, the failure sentence, the cache columns, the picture-claim
	 * judgement, the timers, the widgets and the track table.
	 *
	 * WHY THIS EXISTS. The page holds nineteen containers keyed by the id STRING, and a destroyed card
	 * takes none of them with it - so the moment the model made an id reusable again (Round 11's computed
	 * retirement), a destination added back under a removed name inherited its predecessor's whole dialog
	 * state. That is what the screenshot of 2026-12-19 shows: a card reading `No endpoint yet` in its
	 * Service section and `17160 kbps • 3 tracks` in its header, its picker listing `all renditions:
	 * 1440p60 + 1080p60 + 360p30` with each rendition badged `shared by twitch | twitch 2` - the dead card's
	 * rows, read by DestinationRenditionDefs() before the durable reference file and by
	 * DestinationSharedByCards() across every staged card.
	 *
	 * Two of those maps cost more than a wrong number. The ask ledger
	 * (destinationLadderAskSignatures / AskCount / AskAt / RetriedAsk) is AGENTS 9.14's budget for a
	 * provider that is not this app's problem: a re-added card that inherits "this claim was already
	 * asked" holds back its OWN first request and prints the ghost's failure sentence beside it. And a
	 * pending destinationLadderFetchTimers entry fires an ask for a card that does not exist - or, worse,
	 * for the new one, whose claim it was not armed by.
	 *
	 * Called from RemoveDestination() after the model's destroy() has accepted the removal - never from a
	 * rename, which keeps the id and therefore keeps every one of these states legitimately. */
	void PruneDestinationDialogState(const std::string &id);
	/* markChanged=false restates the rows and the card and leaves the page clean: a ladder that arrived on
	 * its own staged the provider's defs, and no edit of the user's is behind them. The pool's pane restates
	 * either way, because the pool is the thing that changed.
	 *
	 * relayout=false restates everything that QUOTES the model and destroys nothing: the picker lines are
	 * rewritten in place and the card's cost, counts and header line are recomputed from the staged model.
	 * It is the form for a **field edit of a definition** - the same slot names the same definition, so no
	 * row's identity moved, and the only echoes a new number needs are the lines that print it. The rebuild
	 * is the wrong tool for that edit and has been the reported bug twice: its takeAt(0)+
	 * RemoveWidgetForDeletion loop destroys the widget the person is typing into, so one digit lands and the
	 * keyboard is gone (the def pane's report of 2026-11-24, fixed by RestateEncoderDefPane's set-the-text
	 * restatement, and the card's report of 2026-12-16: "typing into the bitrate field resets every
	 * keystroke the UI ... you have to click into the field again", AGENTS 9.12). Structural edits - a slot
	 * added or removed, a codec swapped, the ladder arriving - keep relayout=true: those change what the rows
	 * ARE, and rebuilding them is the point. */
	void RestateDestinationTracks(const std::string &id, bool markChanged = true, bool relayout = true);
	/* Restate, in place, every card whose rendition rows or slot list name this definition. A row's text
	 * quotes the definition (`DestinationEncodeLine`), so a def shared by two cards has to reach both:
	 * the def form restates only the card that owns the widgets under the cursor, and the other card goes
	 * on printing the picture the definition used to make (measured 2026-12-19 - the 1440p60 definition
	 * `twitch` and `twitch_2` both upload carries the live picture override to 2160p60, and only the card
	 * whose form was edited showed the "(2160p60)" half). Never a rebuild (AGENTS 9.12). */
	void RestateCardsNamingDef(const std::string &defId);
	/* The one writer of the track-authoring controls' visibility (the DestinationTrackTable::authoring
	 * members): they exist only on the route that reads EncoderRefs, so an armed Go-Live ladder takes them
	 * off the card - under it the session attaches one encoder per provider rendition and never consults the
	 * list, which makes an added or removed track a change to something no route reads (AGENTS 9.14). The
	 * ladder's own line on the card states this, so the absence is explained and not a silent disappearance
	 * (AGENTS 9.2). Called from the card's build (construction is not a transition, AGENTS 9.19) and from
	 * RefreshDestinationLadderState, which is the pass the Go-Live tick, the endpoint fields and a ladder
	 * answer all reach (AGENTS 9.1). */
	void RestateDestinationTrackAuthoring(const std::string &id);
	void StageDestinationTrackRows(const std::string &id);

	/* The renditions of one destination, as the pool knows them: the video defs whose origin is this card's
	 * fetch ("provider:<id>"). The provider's own order while this dialog holds the staged rows (B2), the
	 * pool's order after a reopen - the defs are the same objects and carry the provider's row name, so the
	 * card's list does not depend on a fetch having happened in this session. */
	std::vector<std::string> DestinationRenditionDefs(const std::string &id);
	/* Which card claims this definition as one of its renditions, or an empty string when no card does.
	 * Read from the two lists that name renditions - this dialog's staged rows and each card's durable
	 * references - and never from the definition's origin tag: a fetch that matched a rendition onto a
	 * definition another card had made keeps that definition's origin (measured 2026-12-19), and a tag
	 * cannot tell a mirror a card still uploads from one its endpoint moved away from, because the clear
	 * that follows an endpoint change removes the card's CLAIM on the defs and never the defs themselves
	 * (AGENTS 9.16). Ownership is a claim, so it is read where claims are written. */
	std::string DestinationClaimingRendition(const std::string &defId) const;
	/* The one line the Video tracks picker shows before it is opened - "all renditions: 2560x1440@60 +
	 * 1920x1080@60", built from the shapes of that list. Empty when the card has no renditions, and the
	 * picker then shows the shared-encoder entry the way it did before. */
	QString DestinationRenditionSummary(const std::string &id);
	/* A rendition's picture in the row's spelling, with the live override in parentheses where it moves the
	 * picture the encoder is made at: "1440p60 (2160p60)". The row's shape is the ladder's match guard and the
	 * override is the second claim, so the line shows both - the request and the resolution the person asked
	 * to run instead (AGENTS 9.14: a number the user edits is a promise, and one that moved is said). */
	QString RenditionShapeWithOverride(const EncoderDef &def) const;
	/* The set of destination cards the encoder pool would run on ONE object for this definition at stream
	 * start, in the profile's card order - the same dedup the fan-out applies (AGENTS 9.16). A provider
	 * rendition is grouped by its pool sharing key (`MultitrackVideoShareKeyForDef`, the exact key the session
	 * acquires encoders on, so the page cannot state a sharing the stream will not honour); a definition that
	 * is not a ladder mirror - the plain route's own track def - is grouped by its id, the way the plain path
	 * shares one definition between the cards that name it. Names only, the owning card included. */
	QStringList DestinationSharedByCards(const EncoderDef &def);
	/* The line a **video** encode is named by in the picker: "<picture> (<override>) <codec> <rate control>
	 * <bitrate> shared by <cards>" - the picture with the override folded in, the encode's own words from the
	 * one facts composer, and the sharing set beside it. Video only; an audio row keeps `defDisplayName`. */
	QString DestinationEncodeLine(const EncoderDef &def, const QStringList &sharedCards) const;
	/* The settings of the rendition one slot names, in the host below its row: the plugin's own field set
	 * (the pool pane's rule - not a second form written for it), the rendition's shape and use counts above
	 * it, and the sentence that names where an edit lands. The host is hidden when the slot names nothing:
	 * the widget is the state (AGENTS 9.2), and a restated widget is hidden, not gone (AGENTS 8 rule 3).
	 *
	 * `slot` is also how this panel learns **who** the row's subject is: pass kRenditionSlot for a row that
	 * names a provider rendition instead of a position in `EncoderRefs::video`, and the panel edits the
	 * definition the row names rather than the one a slot happens to point at. */
	void BuildDestinationTrackSettings(QWidget *host, QVBoxLayout *layout, QComboBox *pick, const QString &prefix,
					   const std::string &id, size_t slot, const std::string &def_id);
	/* The slot value of a track row whose subject is a **rendition of the provider's ladder**, not a
	 * position in `EncoderRefs::video`. A Go-Live card owns no list (§9.13): the ladder carries the tracks,
	 * their definitions live in the pool under `origin: provider:<card>`, and the wire position is the
	 * ladder's own - so a row for one has no slot to resolve, no head entry to name nothing, no reuse/copy
	 * answer to offer, and an edit that lands on the definition it names. Larger than every real slot
	 * index, which is what makes the row builders' bound checks refuse it by construction. */
	static constexpr size_t kRenditionSlot = std::numeric_limits<size_t>::max();
	/* Re-write the lines of one rendition picker from the pool, without rebuilding the row: the head is the
	 * ladder summary and every item is its def's shape, so a shape the user typed shows up in the control
	 * that names it. In place, because a rebuild takes the spin box out from under the cursor (§9.12). */
	void RestateRenditionPicker(QComboBox *pick, const std::string &id);
	/* The fan-out answer of a track row, in the def branch's vocabulary (the same Offer keys, the same two
	 * answers, the same once-per-def memory): a def that **other cards** name is asked about before an edit
	 * lands on every one of them, and "give this one its own copy" clones and re-points **this slot** - the
	 * positional list stays intact (§9.13), the card's other slots keep their defs. Returns the id the edit
	 * landed on, empty when nothing landed (Cancel, a def that vanished). */
	std::string StageDefEditForSlot(const std::string &id, size_t slot,
					const std::function<void(nlohmann::ordered_json &)> &edit);
	/* The same staging for a row that names its definition **directly** (a rendition row, kRenditionSlot):
	 * the fan-out offer cannot fire here, because such a row lists only definitions whose origin is this
	 * card (DestinationRenditionDefs), and a definition one card names has no other card to ask. Returns
	 * the id the edit landed on, empty when nothing landed. */
	std::string StageDefEditForDef(const std::string &targetId,
				       const std::function<void(nlohmann::ordered_json &)> &edit);
	/* The clone answer on its own, for the row's reuse/copy control: the same slot re-pointing, so a copy
	 * made from the control and a copy made from the offer dialog are one mechanism, not two rules. */
	std::string CloneDefForSlot(const std::string &id, size_t slot);
	/* A slot is on its own copy when the def it names carries the cloned_from key the pool's clone wrote:
	 * the state is read from the model, never stored beside it (§9.1). */
	bool SlotIsOwnCopy(const std::string &def_id);
	/* The def whose fan-out answer this dialog has already taken, so a field typed ten times asks once
	 * (the track rows' offer tier, at the scope of the row panels). */
	std::set<std::string> defOfferDecided_;

	/* The same path's question without a press: `cached_document` is an answer this process already holds
	 * for **this exact claim** (GoLiveConfigCache.hpp). When it is non-empty no request goes out, and
	 * everything else stays identical - the same pooled task, the same verdict read, the same staging,
	 * the same refusal line, the same pump completion. That is deliberate: a hit that took a second code
	 * path would be a state the card can show that no fetch ever produced, and the case that covers one
	 * would not cover the other. A press passes nothing, because a person asking is allowed to ask. */
	void FetchDestinationLadder(const std::string &id, QPushButton *button, QLabel *status, bool automatic = false,
				    std::string cached_document = {});
	void RefreshDestinationLadderNote(const std::string &id);
	/* An edit that changes no structure: the page is dirty and Apply is enabled, but the blocks keep their
	 * widgets - a rebuild while somebody is typing a stream key would eat what they typed. */
	void TouchDestinations();
	/* The pool changed and the user did not: its panes restage on the next event-loop turn and the page
	 * stays clean. This is what an automatic ladder fetch spends - the provider's rows landed in the
	 * staged pool, and no edit of the user's is behind them (StageLadderRenditions' markChanged). */
	void TouchEncoderPoolPanes();
	/* Every row of every pool pane, restated **in place** from the staged pool: the compact line and the
	 * tooltip of each row, the pane's count, and the recording cards' pickers. The detail column is left
	 * standing, because the column is the thing the person is reading and a value edit is no structure
	 * change (AGENTS 9.12). When the SET of definitions moved, that IS structure, and this upgrades to
	 * RebuildEncoderPoolPanes() itself - so a caller never has to know which of the two its edit was. */
	void RestateEncoderPoolRows();
	/* The pane's header count, spelled once for both the rebuild and the restatement above (AGENTS 9.14). */
	void SetEncoderPoolSummary(EncoderPoolPane &pane);

	/* A field of a definition's form changed: run that pane's staging closure now, into the **staged** pool,
	 * and mark the pane as holding work the profile does not. The page is dirty and Apply is enabled, and the
	 * list row plus the pane's own sentences restate **in place**. This must not rebuild the detail column:
	 * the column owns the very property form whose signal is on the stack, and a rebuild recreates it from the
	 * stored definition, which erases what the user just typed (measured 2026-11-24: every field snapped back
	 * as it was edited, and the new form's construction signal queued the rebuild again - a loop). Nothing
	 * reaches the profile here; the dialog's Apply is the one commit (AGENTS 9.12). */
	void StageEncoderDefForm(int paneIdx);
	/* The selected row's compact line and the pane's own sentences, rewritten from the staged pool without
	 * touching any widget's existence: text may move, a rebuild destroys the sender (AGENTS 9.12, 9.18). */
	void RestateEncoderDefPane(int paneIdx, const std::string &id);
	/* After the profile was written: no pane holds work the file lacks. Deliberately NOT called when
	 * SaveDestinationsSettings() refuses (the live shared-group tier) - the pane has to keep saying the edit
	 * is uncommitted, because nothing else on the page says so (AGENTS 9.14). */
	void ClearEncoderDefFormEdits();
	/* The dialog's Apply runs this before it writes the pool: every pane whose `formEdited` is set runs its
	 * own staging again, so a value that arrived between the last field's signal and the press cannot be
	 * discarded in silence (measured 2026-11-25: edit a preset, press Apply, no box, and the next rebuild
	 * showed the old value - the pane's button was then the only path that staged, and that button is gone).
	 * The pane's questions - the fan-out and the provider-owned one - answer exactly as they did under the
	 * button, so a refusal stays spoken and the form restates from the definition. */
	void StagePendingEncoderDefEdits();
	/* The page's total-upload line: the sum over the enabled cards. A card calls it whenever it restates
	 * its own cost, so the bar and the cards are always the same computation. */
	void UpdateDestinationsTotal();
	/* The first endpoint the cards leave unusable, empty when all of them are fine. Apply/OK refuses to
	 * save until that is fixed (QueryAllowedToClose). */
	QString DestinationServiceProblems();

	/* U11: the encoder definition pool pane - one per tab that shows it (Streaming and Recording, D18) -
	 * and B12: the recorder's own reference to a def. Both read and stage the same pool in destinationEdits;
	 * Apply/OK is what writes encoders.json and recording_encoder.json.
	 *
	 * The pane is inline on its tab, and collapsed to its header row until asked for (measured: 294 px
	 * expanded, in a 678 px viewport - 43 % of the page whose task is to name one of those definitions).
	 * The header row carries the summary label, so collapsed it still answers "which encoders exist and
	 * who uses them" in ~34 px; the list and the fields of a definition are one click away, on the same
	 * page, beside the cards that name them. Nothing about the pool is behind a window. */
	int SetupEncoderPoolPane(QVBoxLayout *tabLayout, int insertIndex = 0, bool collapsible = true);
	/* Open or shut one pane's editor, in place, from the pane's index; the toggle button calls it and so
	 * does anything else that needs the list on screen. Opening re-reads the pool. */
	void ToggleEncoderDefsPane(int paneIdx, bool open);
	void RebuildEncoderPoolPanes();
	/* The detail column of one pane, rebuilt from the pool for whatever its list selects. */
	void RebuildEncoderDefDetail(EncoderPoolPane &pane);
	/* The definition the pane's selection names - whichever of its two lists holds a current row, the
	 * other being cleared when one is selected. The one place that answers "which row is picked", so the
	 * header's Rename/Copy/Delete, the detail column and the rebuild cannot each read their own list and
	 * disagree about it (AGENTS 9.14: one mechanism per computation). Empty when nothing is selected. */
	std::string SelectedEncoderDefId(EncoderPoolPane &pane) const;
	/* Move one pane's selection to a named definition the way the person's own click does it: a row
	 * that exists becomes current (its currentItemChanged handler rebuilds the detail column and
	 * nothing else), a row the list has not seen goes through the rebuild's selection-restore flag,
	 * which is CreateNewEncoderDef's path for a def it just made. This is what makes the pane under the
	 * Recording tab show the encoder a track row names instead of the row the list last clicked. */
	void SelectEncoderDefInPane(int paneIdx, const std::string &defId);
	QString EncoderDefSummaryLine(const EncoderDef &def, bool includeRecorder) const;
	/* The list row: shape, codec, bitrate, use - one line, the whole sentence in the tooltip. */
	QString EncoderDefCompactLine(const EncoderDef &def) const;
	/* Every reason a definition exists, read from the model the cards write. The reasons are independent
	 * and composed - one def can be named by two slots on one card, be a provider's ladder row, and be
	 * the recorder's, at the same time - so no single badge may stand in for them, and "unused" is
	 * not one of them: a card that names no video def encodes on the profile's stream encoder (which is
	 * not a definition - it left the pool on 2026-12-04), and a provider ladder row is a live row of its
	 * card's ladder while it names no slot at all. */
	struct EncoderDefReasons {
		bool ladder_owned = false;    /* a card claims it as one of its renditions */
		bool is_video = false;        /* kind "video": the shape whose encode the pool shares by rendition */
		bool ladder_override = false; /* the def's settings outrank the provider's rendition (EncoderDef) */
		bool ladder_override_dedicated = false; /* ... and the fidelity mode asks for its own encode */
		QStringList override_cards; /* the cards it applies to, named; "(its own card)" when none are picked */
		QString ladder_owner;       /* that card's display name */
		QString ladder_row;         /* the provider's own row label, when it has one */
		long long slot_count = 0;   /* wire positions naming it (its own encoder objects) */
		long long card_count = 0;   /* the distinct destinations among them, disabled cards included */
		QStringList slot_cards;     /* "Lab names it in slots 1 and 2", "(disabled)" where it is off */
		int recorder_slots = 0;     /* the recorder's staged references naming it */
		bool profile_track = false; /* origin "profile-track": the pane's row for one [AdvOut] audio track */
		int track_mix = 0;          /* the mix it mirrors (1..6) - the identity the pool shares audio on */
		bool track_vod = false;     /* ... and whether it is that mix's VOD copy rather than its live track */
		QStringList track_cards;    /* the enabled cards that upload that mix, named; "(disabled)" where off */
		bool deletable = false;     /* nothing at all depends on it - the one cleanup predicate */
	};
	EncoderDefReasons EncoderDefReasonsFor(const EncoderDef &def) const;
	/* The sentences, in the order a reader checks them: what it is, who uses it, then "safe to delete". */
	QStringList EncoderDefAttributionLines(const EncoderDefReasons &reasons) const;
	/* Why the cleanup sheet keeps one definition, in the same words the pane prints. */
	QString EncoderDefKeepReason(const EncoderDefReasons &reasons) const;
	/* The short tail the list row and a card's def line append: who uses the def, in the fewest words the
	 * column fits. One function, because the card and the list each had their own and drifted apart. */
	QString EncoderDefUseTail(const EncoderDefReasons &reasons) const;

	/* The words that say what an encode IS: its rendition, its codec, its rate control and the number that
	 * control reads - "1440p60", "NVENC HEVC", "CBR", "9 Mb/s", in that order.
	 *
	 * Derived, never stored. The label is a name the user can type and encoders.json saves verbatim, while
	 * these facts move under it - the bitrate field, the codec combo and the resolution row all sit on the
	 * form beside it. Baking them into the stored label freezes a number the next edit changes, and AGENTS
	 * 9.14 forbids the result: a number the user edits is a promise, and the line has to carry the one that
	 * runs. So this is the single composer for every surface that names an encode - a card's track picker, a
	 * card's encoder line, the definitions pane's list, its header, its combos, its confirm boxes - and the
	 * rate control and its number come from the pool's own resolver (`EncoderRateControlPhraseFor`), which
	 * reads the key the codec's control actually uses: a CQP encode is named by its QP, not by a bitrate it
	 * ignores. */
	QStringList EncoderEncodeFactsParts(const EncoderDef &def, bool includeShape = true) const;
	/* Its name (the codec id until it has one), then the facts it does not already say: "Twitch 1440p60"
	 * plus "NVENC HEVC CBR 9 Mb/s". A fetched ladder's label is the card's name and its row, so the two
	 * halves never repeat a word, and a def the user renamed keeps its name in front. */
	/* `includeShape` is false where the calling surface resolves the picture itself with the profile's own
	 * fallbacks and prints it beside this name: the Recording tab's track picker (round 151). A def that names no
	 * shape falls back to the **canvas** inside renditionShapeText, while the recorder is shaped by
	 * [AdvOut] RecRescaleRes / RecFpsDivisor - so a picker that asked for the shape would carry two numbers for
	 * one encode, the decorative one first (AGENTS 9.14). */
	QString defDisplayName(const EncoderDef &def, bool includeShape = true) const;
	/* The one card that owns a definition, when one card owns it: the card whose fetched ladder produced the
	 * row (the def's `origin` is "provider:<id>"), else the single destination whose slot list names it.
	 * Empty for a def no card names and for a def two cards name - prefixing a shared definition with one
	 * of its users would describe the wrong connection (AGENTS 9.1). */
	QString EncoderDefOwnerCardName(const EncoderDef &def) const;

	/* "in use by N slots on M cards", with the nouns agreeing with both counts - the one home. */
	QString EncoderUsePhrase(long long slotCount, long long cardCount) const;
	void CreateNewEncoderDef(const QString &kind);
	/* The definition one destination card makes for a track of its own: the codec the page can answer for
	 * itself (x264 where it is installed), a name derived from the card, and the settings of the profile's
	 * shared encode when that alias carries the same codec - the slot this def is made for is the slot
	 * that used to share that encoder, so "an encoder of its own" starts from what the profile streams
	 * with today (StreamingDestinations::profileStreamEncoder is that rule; AGENTS 9.13, 9.14). An encoder
	 * of another codec is not copied: those keys are that codec's vocabulary, and the plugin's defaults
	 * are the honest start. Returns the id, empty when the pool is unusable or no video codec is
	 * installed (the caller then keeps the old seed, so the slot is never a hole - AGENTS 9.13). */
	std::string CreateTrackEncoderDef(const std::string &id);
	/* The definition one audio track needs, made by the card that asks for it - the counterpart of the
	 * video creator above, which audio never got (the report of 2026-12-03: "in recording under audio
	 * tracks the add audio track button doesn't do anything", because the button only borrowed an
	 * existing definition and stayed silent when none was free). `mix` is the 1-based mix the track
	 * taps, which is `EncoderDef::trackId` and therefore **identity, not display**: a definition of
	 * another mix is never the same content, whatever else agrees (§9.16), so the reuse test is codec +
	 * channel count + mix together - that is also what lets two cards wanting "AAC stereo, mix 1" share
	 * one encoder instead of paying for two. The codec is the profile's own recording audio encoder
	 * read the way the recorder reads it (AdvancedOutput.cpp:134 answers "none" with the streaming
	 * one), never a codec this page prefers; `channels` 0 means "not set", so the plugin's channel
	 * defaults apply until a field names one. Returns empty when the pool is unusable or the build
	 * registers no audio encoder - the caller refuses in the log rather than adding a row the session
	 * would fail to encode (§9.14: a request that cannot be honoured is spoken).
	 *
	 * `vod` marks the track as the VOD **copy** of the mix rather than its live track, and it is part of the
	 * reuse test: a copy and its live track are two tracks of one connection, and folding them onto one
	 * definition would put one encoder on two wire slots (§9.13).
	 *
	 * `profileTrack` makes the definition the pane's mirror of that profile track - origin
	 * "profile-track", the track's own [AdvOut] Track<N>Name as its label, and the number the profile
	 * states for the mix written into its settings (bitrate, or the VBR pair the CoreAudio codec reads), so
	 * the row carries what the encoder is fed instead of a codec default nobody chose (§9.14). `touch`
	 * leaves the page restatement to the caller, which seeds a whole list in one pass and rebuilds once
	 * (§9.12: a rebuild per row is a rebuild storm inside one click). */
	std::string CreateTrackAudioDef(int mix, uint32_t channels, const QString &nameBase, bool vod = false,
					bool profileTrack = false, bool touch = true);
	/* Auto-populate the pane's Audio tracks list from what the session actually uploads: one definition per
	 * mix every enabled destination carries, plus the VOD copies it asks for, each made by
	 * CreateTrackAudioDef - so a definition that already covers that codec, channel count and mix is
	 * reused rather than paid for twice, and two destinations that upload one mix share one row and one
	 * encode (§9.16).
	 *
	 * It runs from the settings dialog and not from the profile loader because the codec it names comes out
	 * of the encoder registry (card_audio_codec_seed), which is empty when the profile loads - the loader
	 * runs about two seconds before obs_load_all_modules2() (§9.5). It stages into destinationEdits and
	 * writes nothing: Apply is what commits encoders.json (§9.1), and a dialog opened and cancelled leaves
	 * the profile as it was.
	 *
	 * Idempotent by construction, and silent when it created nothing: the def it would make already
	 * answers to (kind, codec, channels, mix, vod). Called on the page's load, when a destination is
	 * created, and when a card's mix selection moves - which is the moment a new track gains its row without
	 * the page being reopened. `touch` leaves the pane restatement to a caller that performs its own
	 * (§9.12: one click, one rebuild). */
	void SeedAudioTrackDefs(bool touch = true);
	/* The definition one recording card's video track makes for itself - the recording counterpart of the
	 * two creators above, which the card's "Add video track" now offers as the alternative to naming a
	 * definition that already exists. The codec is the profile's own recording video encoder read the way
	 * the recorder reads it: [AdvOut]/RecEncoder, and the literal "none" means the recorder uses
	 * [AdvOut]/Encoder (AdvancedOutput.cpp:133 sets useStreamEncoder from exactly that comparison), so the
	 * track starts as what the profile already records rather than as a codec this page prefers (§9.14).
	 * When that lands on the same codec as the profile's stream encoder, that encoder's settings are the
	 * seed; an alias of another codec is not copied, and with nothing to seed from the plugin's defaults are
	 * the honest start, as they are for the audio creator. `nameBase` is the card's name, so the pool's list
	 * says which recording a track belongs to. Returns empty when the pool is unusable or this build
	 * registers no video encoder - the caller refuses in the same channel the click came from (§9.14). */
	std::string CreateTrackRecordingVideoDef(const QString &nameBase);
	void RenameSelectedEncoderDef(EncoderPoolPane &pane);
	/* The two actions the detail column's own buttons offer take `deferred`: a widget inside the column must
	 * not trigger a synchronous rebuild of that column, because the rebuild tears down the button whose
	 * clicked() signal is running. The header row's buttons (built once, outside the column) keep the
	 * immediate rebuild. */
	void DuplicateSelectedEncoderDef(EncoderPoolPane &pane, bool deferred = false);
	void DeleteSelectedEncoderDef(EncoderPoolPane &pane, bool deferred = false);
	/* The inline sheet the "Clean up unused" button opens in that pane's detail column: the candidates,
	 * every keep reason, and the staging of the deletions - nothing is removed before Apply. */
	void CleanUpUnusedEncoderDefs(EncoderPoolPane &pane);
	bool AskEncoderDefFanOut(const EncoderDef &def);

	/* SetupRecordingEncoderSection/RebuildRecordingEncoderSection retired with the two slot pickers (the
	 * Recordings page builds the recorder's track surface now); this writer stays, because recording 1's
	 * reference file has exactly one home. */
	void SaveRecordingEncoderRefs();

	/* --- B25: the Recordings page (OBSBasicSettings_Recordings.cpp) -------------------------------
	 * N recordings, each with its own positional track lists. `recordingEdits` is the page's staged model and
	 * `SaveRecordingSections` is its only writer of the profile, called from SaveOutputSettings so Apply is
	 * what commits and Cancel costs nothing (§9.1). A value edit restates the card through its own closures
	 * (`recordingCardWidgets`); only add/remove rebuild the list, and both are deferred because their buttons
	 * live inside the region the rebuild destroys (§9.12). */
	std::vector<RecordingCardModel> recordingEdits;
	std::map<std::string, RecordingCardWidgets> recordingCardWidgets;
	QPointer<QGroupBox> recordingsGroup_;
	QPointer<QVBoxLayout> recordingsListLayout_;
	QPointer<QPushButton> addRecordingButton_;

	void SetupRecordingsSection();
	void LoadRecordingCards();
	QString RecordingCardSummary(const std::string &id) const;
	RecordingCardModel *FindRecordingCard(const std::string &id);
	const RecordingCardModel *FindRecordingCard(const std::string &id) const;
	/* Recording 1 - the one card with `extra` false. It stages the profile-level recording family
	 * ([AdvOut] RecRescaleRes / RecRescaleFilter / RecFpsDivisor), and the engine hands those three
	 * values to EVERY recording encoder, this card's and each extra's (AdvancedOutput::SetupRecording
	 * and StartExtraRecordings both read the same keys). A row that has to say what a track with no
	 * shape of its own encodes at therefore asks this card, not its own (§9.14). */
	const RecordingCardModel *PrimaryRecordingCard() const;
	/* How many recording tracks name this definition, across EVERY card the dialog stages. The badge, the
	 * Delete refusal, the fan-out sheet and the shape sentence's consumer all need this number, and none of
	 * them may take it from `recordingEncoderRefs`: that member is the primary card's Apply-time mirror, so a
	 * dialog that has just opened - the state a person reads the page in - counted zero for the encoder the
	 * recording actually runs on, offered it as safe to delete, and resolved its shape as a stream encode. The
	 * staged cards are the model (§9.1), and an extra recording is a recording too (§9.15: the per-card list
	 * is walked by every per-card action). */
	int recordingTrackRefCount(const std::string &defId) const;
	/* The codec id the profile's recorder encodes with, in AdvancedOutput's own precedence: the primary card's
	 * first definition, then the legacy [AdvOut] RecEncoder + recordEncoder.json pair the migration consumes,
	 * then the streaming encoder. The Recording card's sentence and the codec a new recording video track is
	 * seeded from both take this one answer, so a track cannot start on a codec the recorder itself would not
	 * run (AGENTS 9.14). Empty when the profile names no codec at all. */
	std::string primaryRecorderCodecId();
	void RebuildRecordingCards();
	QWidget *BuildRecordingCard(const std::string &id);
	void BuildRecordingTrackSections(const std::string &id, QWidget *box, QVBoxLayout *lay,
					 RecordingCardWidgets &widgets);
	void RebuildRecordingVideoRows(const std::string &id);
	void RebuildRecordingAudioRows(const std::string &id);
	void AddRecordingVideoTrack(const std::string &id);
	void AddRecordingAudioTrack(const std::string &id);
	void AddRecording();
	void RemoveRecording(const std::string &id);
	void RestateRecordingCard(const std::string &id);
	void RestateRecordingTracks(const std::string &id);
	/* The tab's "Recording Settings" and "Encoder Settings" boxes are off the page (round 148), but the
	 * widgets are still there and three of the page's features still read them: the codec-compatibility
	 * check, the replay buffer's memory estimate and the audio-track warnings. This pushes the staged
	 * card's values into them (signals blocked, so nothing re-arms the page) which is what keeps those
	 * readers truthful instead of describing the profile as it was when the dialog opened. They have no
	 * editor anywhere else - the card is the editor (§9.1). */
	void SyncRetiredRecordingRows(const std::string &id);
	void SaveRecordingSections();

	/* The pre-gate UI probe: a permanent, env-gated test surface that drives this dialog through its real
	 * widgets and reports what Qt's own layout machinery says about them (geometry, size constraints, the
	 * widget text) together with QWidget::grab() pixels. OBS_PREGATE_UIPROBE names the output directory,
	 * OBS_PREGATE_UISTEPS the step script; with the first unset, none of it runs - no timer, no file, no
	 * log line. Verbs, recipes and what each verdict means are in test/ui-probe/README.md and AGENTS.md
	 * section 8; the geometry dumps and the grab files are asserted by
	 * test/pre-gate/cases/t42-ui-probe-layout.ps1. Implemented in OBSBasicSettings_UiProbe.cpp. */
	/* The UI probe's root override, set by the dialog: verb (OBSBasicSettings_UiProbe.cpp). A helper window
	 * this dialog owns - the encoder-definitions dialog, a destination's tuner, the encoder chooser - is what
	 * the user is looking at after it opens, so the geom/grab/names steps that follow measure it. A QPointer
	 * because a popup the probe does not own can be closed and destroyed mid-script. */
	QPointer<QWidget> probeUiRoot_;
	void StartUiProbe();
	void RunUiProbe(const QStringList &steps, int index, const QString &dir, int delayMs);
	void UiProbeNavigate(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
			     QWidget *root);
	void UiProbeControl(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
			    QWidget *root);
	void UiProbeReport(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
			   const QString &dir, QWidget *root, QWidget *page);
	void DumpUiGeometry(QWidget *root, const QString &tag);
	/* The content the user is looking at: the current page, its current tab, its outer scroll content. */
	QWidget *UiProbeRoot();

	OBSPropertiesView *CreateEncoderPropertyView(const char *encoder, const char *path, bool changed = false);
	/* The same view over the settings one encoder def carries: the plugin's defaults with the def's
	 * verbatim object applied on top, no file involved. This is what makes the card and the pool editor
	 * show the field set of the encode they reference (U1), not a second form written for it. */
	OBSPropertiesView *CreateEncoderPropertyView(const char *encoder, obs_data_t *settings, bool changed = false);

	/* NVENC's resize headroom as ONE closed resolution list, set into the form whose two typed number boxes
	 * it retires (`max_encode_width` / `max_encode_height`, still written to the same settings object the codec
	 * reads, and erased when nothing is picked).
	 *
	 * The row is placed **inside** that form, directly above its `rate_control` row - where the retired pair
	 * used to be read as belonging - by OBSPropertiesView::SetConsumerRowAbove, which re-places it on every
	 * layout pass because the view rebuilds the container its rows live in. A view that carries no such
	 * property gets the row at the end of the form instead of losing it.
	 *
	 * The boxes themselves are gone from every encoder form this dialog builds - the removal hangs on
	 * EncoderFormProperties, the one fetch all the surfaces share - so this is called once per form and
	 * cannot leave a page showing the pair beside the list that owns it (AGENTS 9.11). Answers nothing and
	 * installs nothing for a codec that does not offer the pair.
	 *
	 * The row writes into `view`'s own settings object and fires the view's own Changed, which is the
	 * path every surface already stages and persists on: one mechanism, so the row cannot be the one
	 * control on the page whose edit is remembered differently (AGENTS 9.14). `objectName` names the
	 * combo; the label, the note and the box derive from it, and the probe addresses them by that name
	 * (AGENTS 8 rule 4).
	 *
	 * `trackFloor` answers the largest picture the encode behind this row can be asked to run: the resolution
	 * OBS reserves buffers for while the box sits on its head entry, and the size a smaller buffer is measured
	 * against, so the number the row shows is the number the create path reserves rather than a second opinion
	 * about the canvas (AGENTS 9.14). A surface that edits a definition passes one that reads the **staged**
	 * pool, which is what makes the figure follow the resolution fields as the person edits them (AGENTS 9.1);
	 * the profile's own encoder passes nothing, and the answer is then the frame the pipeline produces. Both
	 * are EncoderPool::EncoderShapeResizeHeadroomFloor - one arithmetic, four surfaces.
	 *
	 * `headroomRow` is the optional handle the owner keeps to restate that derived number when the fields it
	 * derives from move - a definition's resolution or its resolution override. Passing nothing is right for a
	 * surface whose picture cannot move under the row (the profile's two encoder panes); see the struct above
	 * for who calls it and why the call belongs to the caller of the stage. */
	void InstallEncoderHeadroomRow(const char *encoder, OBSPropertiesView *view, const QString &objectName,
				       std::function<QSize()> trackFloor = {},
				       const std::shared_ptr<EncoderHeadroomRowHandle> &headroomRow = {});

	/* general */
	void LoadLanguageList();
	void LoadThemeList(bool firstLoad);
	void LoadBranchesList();

	/* The service plumbing the surviving pages need, with the Stream page gone around it: which endpoint
	 * this app connects with decides the encoder lists and the audio-track widget on the Output page
	 * (OBSBasicSettings_Service.cpp), and the VOD-track row it owns now. prevLangIndex/prevBrowserAccel
	 * are the General page's own carry-over state and were parked in this block by the old file split. */
	bool IsCustomService() const;
	int prevLangIndex;
	bool prevBrowserAccel;

	void UpdateVodTrackSetting();
	void UpdateAdvNetworkGroup();

	/* Appearance */
	void InitAppearancePage();
	void enableAppearanceFontControls(bool enable);
	void enableAppearanceDensityControls(bool enable);

private slots:
	void UpdateMultitrackVideo();
	void RecreateOutputResolutionWidget();

	void on_hotkeyFilterReset_clicked();
	void on_hotkeyFilterSearch_textChanged(const QString text);
	void on_hotkeyFilterInput_KeyChanged(obs_key_combination_t combo);

private:
	/* output */
	void LoadAdvOutputStreamingSettings();
	void LoadAdvOutputStreamingEncoderProperties();
	void LoadAdvOutputRecordingSettings();
	void LoadAdvOutputRecordingEncoderProperties();
	void LoadAdvOutputFFmpegSettings();
	void LoadAdvOutputAudioSettings();
	void SetAdvOutputFFmpegEnablement(FFmpegCodecType encoderType, bool enabled, bool enableEncode = false);
	void PopulateOutputFpsDropdowns(double base_fps);

	/* audio */
	void LoadListValues(QComboBox *widget, obs_property_t *prop, int index);
	void LoadAudioDevices();
	void LoadAudioSources();

	/* video */
	void LoadRendererList();
	void ResetDownscales(uint32_t cx, uint32_t cy, bool ignoreAllSignals = false);
	void LoadDownscaleFilters();
	void LoadResolutionLists();
	void LoadFPSData();
	double GetBaseFpsFromConfig() const;
	double GetBaseFpsFromWidgets() const;

	/* a11y */
	void UpdateA11yColors();
	void SetDefaultColors();
	void ResetDefaultColors();
	QColor GetColor(uint32_t colorVal, QString label);
	uint32_t preset = 0;
	uint32_t selectRed = 0x0000FF;
	uint32_t selectGreen = 0x00FF00;
	uint32_t selectBlue = 0xFF7F00;
	uint32_t mixerGreen = 0x267f26;
	uint32_t mixerYellow = 0x267f7f;
	uint32_t mixerRed = 0x26267f;
	uint32_t mixerGreenActive = 0x4cff4c;
	uint32_t mixerYellowActive = 0x4cffff;
	uint32_t mixerRedActive = 0x4c4cff;

	void SaveGeneralSettings();
	void SaveOutputSettings();
	void SaveAudioSettings();
	void SaveVideoSettings();
	void SaveHotkeySettings();
	void SaveA11ySettings();
	void SaveAppearanceSettings();
	void SaveAdvancedSettings();
	void SaveSettings();

	void SearchHotkeys(const QString &text, obs_key_combination_t filterCombo);

	void UpdateAdvOutStreamDelayEstimate();

	void FillAudioMonitoringDevices();

	void RecalcOutputResPixels(const char *resText);

	bool AskIfCanCloseSettings();

	void UpdateYouTubeAppDockSettings();

	QIcon generalIcon;
	QIcon appearanceIcon;
	QIcon outputIcon;
	QIcon audioIcon;
	QIcon videoIcon;
	QIcon hotkeysIcon;
	QIcon accessibilityIcon;
	QIcon advancedIcon;

	QIcon GetGeneralIcon() const;
	QIcon GetAppearanceIcon() const;
	QIcon GetOutputIcon() const;
	QIcon GetAudioIcon() const;
	QIcon GetVideoIcon() const;
	QIcon GetHotkeysIcon() const;
	QIcon GetAccessibilityIcon() const;
	QIcon GetAdvancedIcon() const;

	int CurrentFLVTrack();
	int AdvOutGetSelectedAudioTracks();
	int AdvOutGetStreamingSelectedAudioTracks();

	/* Not `inline`: the definition lives in OBSBasicSettings_Service.cpp, and a second translation
	 * unit (the Output page's loader) calls it - an inline member declared in the class must be
	 * defined where it is used, and MSVC says so at link time (LNK2001). */
	bool AllowsMultiTrack(const char *protocol);
	void SwapMultiTrack(bool multiTrackCapable);

private slots:
	void on_theme_activated(int idx);
	void on_themeVariant_activated(int idx);
	void updateAppearanceControls();

	void on_listWidget_itemSelectionChanged();
	void on_buttonBox_clicked(QAbstractButton *button);

	/* on_advOutRecPathBrowse_clicked went with the folder field: the profile recorder's card carries
	 * its own Browse button (recFolder_1) since B25. */
	void on_advOutFFPathBrowse_clicked();
	void on_advOutEncoder_currentIndexChanged();
	void on_advOutRecEncoder_currentIndexChanged(int idx);
	void on_advOutFFIgnoreCompat_stateChanged(int state);
	void on_advOutFFFormat_currentIndexChanged(int idx);
	void on_advOutFFAEncoder_currentIndexChanged(int idx);
	void on_advOutFFVEncoder_currentIndexChanged(int idx);
	void on_advOutFFType_currentIndexChanged(int idx);

	void on_filenameFormatting_textEdited(const QString &text);
	void on_outputResolution_editTextChanged(const QString &text);
	void on_baseResolution_editTextChanged(const QString &text);

	void on_disableOSXVSync_clicked();

	void on_choose1_clicked();
	void on_choose2_clicked();
	void on_choose3_clicked();
	void on_choose4_clicked();
	void on_choose5_clicked();
	void on_choose6_clicked();
	void on_choose7_clicked();
	void on_choose8_clicked();
	void on_choose9_clicked();
	void on_colorPreset_currentIndexChanged(int idx);

	void GeneralChanged();

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
	void HideOBSWindowWarning(Qt::CheckState state);
#else
	void HideOBSWindowWarning(int state);
#endif
	void AudioChanged();
	void AudioChangedRestart();
	void ReloadAudioSources();
	void SurroundWarning(int idx);
	void SpeakerLayoutChanged(int idx);
	void LowLatencyBufferingChanged(bool checked);
	void UpdateAudioWarnings();
	void OutputsChanged();
	void VideoChanged();
	void VideoChangedResolution();
	void HotkeysChanged();
	bool ScanDuplicateHotkeys(QFormLayout *layout);
	void ReloadHotkeys(obs_hotkey_id ignoreKey = OBS_INVALID_HOTKEY_ID);
	void A11yChanged();
	void AppearanceChanged();
	void AdvancedChanged();
	void AdvancedChangedRestart();

	void UpdateStreamDelayEstimate();

	void UpdateAutomaticReplayBufferCheckboxes();

	void AdvOutSplitFileChanged();
	void AdvOutRecCheckWarnings();
	void AdvOutRecCheckCodecs();

	void AdvReplayBufferChanged();

	void SetGeneralIcon(const QIcon &icon);
	void SetAppearanceIcon(const QIcon &icon);
	void SetOutputIcon(const QIcon &icon);
	void SetAudioIcon(const QIcon &icon);
	void SetVideoIcon(const QIcon &icon);
	void SetHotkeysIcon(const QIcon &icon);
	void SetAccessibilityIcon(const QIcon &icon);
	void SetAdvancedIcon(const QIcon &icon);

	void AdvAudioEncodersChanged();

	void AdvTrackBitrateModeChanged(bool vbr);
	void UpdateAdvTrackBitrateModeUI();

protected:
	virtual void closeEvent(QCloseEvent *event) override;
	virtual void showEvent(QShowEvent *event) override;
	void reject() override;

public:
	OBSBasicSettings(QWidget *parent);
	~OBSBasicSettings();

	inline const QIcon &GetHotkeyConflictIcon() const { return hotkeyConflictIcon; }

	/* The pre-gate UI probe's MAIN-WINDOW arm: the same OBS_PREGATE_UIPROBE / OBS_PREGATE_UISTEPS script the
	 * dialog's probe runs, chained on the main window instead of on this dialog - so a case that measures a
	 * dock or the scene tree opens no Settings page to do it. Static because there is no dialog to call it
	 * on. Called by OBSBasic's mainprobe@ action; the verbs it can dispatch are the family in
	 * OBSBasicSettings_UiProbe.cpp (UiProbeMainWindowVerbs), which are exactly the ones that never read this
	 * dialog, and anything else the script asks for answers MISS rather than measuring nothing. */
	static void StartMainWindowProbe();

	/* The probe's **top-level window witness** (OBSBasicSettings_UiProbe.cpp): one `pregate-ui toplevel:` log
	 * line per Show of a top-level widget, which is the only channel that can name a window that appears and
	 * vanishes inside this dialog's own construction - every verb runs after it. Static and called by OBSBasic's
	 * settings@ / mainprobe@ actions **before** the dialog is built, because arming it from StartUiProbe() is
	 * one constructor too late. It never touches an event: it logs and lets the event go. A plain Window-type
	 * top-level that carries neither an object name nor a window title is a widget that escaped into being a
	 * window of its own, and test/pre-gate/cases/t105-no-downscale-statement.ps1 fails on that line. */
	static void ArmUiProbeTopLevelWatch();
};
