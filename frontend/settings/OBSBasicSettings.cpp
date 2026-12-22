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

#include "OBSBasicSettings.hpp"
#include "OBSHotkeyLabel.hpp"
#include "OBSHotkeyWidget.hpp"

#include <components/Multiview.hpp>
#include <components/OBSSourceLabel.hpp>
#include <components/SilentUpdateCheckBox.hpp>
#include <components/SilentUpdateSpinBox.hpp>
#ifdef YOUTUBE_ENABLED
#include <docks/YouTubeAppDock.hpp>
#endif
#include <utility/audio-encoders.hpp>
#include <utility/BaseLexer.hpp>
#include <utility/EncoderPool.hpp> /* pruneRetiredAudioProperties + pruneHeadroomProperties: the form's one property-fetch hook */
#include <utility/FFmpegCodec.hpp>
#include <utility/FFmpegFormat.hpp>
#include <utility/PregateNoFocus.hpp>
#include <utility/SettingsEventFilter.hpp>
#ifdef YOUTUBE_ENABLED
#include <utility/YoutubeApiWrappers.hpp>
#endif
#include <widgets/OBSBasic.hpp>
#include <widgets/OBSProjector.hpp>

#include <properties-view.hpp>
#include <qt-wrappers.hpp>

#include <QAbstractItemView> /* the combo's popup view: this Qt has no QComboBox::isPopupVisible() */
#include <QCompleter>
#include <QStandardItemModel>
/* The headroom row builds its own widgets (the row builder at CreateEncoderPropertyView's side): this
 * TU never did that before, so the headers are named rather than trusted to arrive transitively
 * (AGENTS 3a - Apple libc++ does not provide what a Qt header happens to pull in). */
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPaintEvent> /* the mark's paintEvent: HeadroomMark paints itself on and off below the layout */
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSize>
#include <QValidator>
#include <algorithm>

#include <sstream>

#include "moc_OBSBasicSettings.cpp"

using namespace std;

extern bool restart;
extern bool opt_allow_opengl;
extern bool cef_js_avail;

static inline bool ResTooHigh(uint32_t cx, uint32_t cy)
{
	return cx > 16384 || cy > 16384;
}

static inline bool ResTooLow(uint32_t cx, uint32_t cy)
{
	return cx < 32 || cy < 32;
}

/* parses "[width]x[height]", string, i.e. 1024x768 */
static bool ConvertResText(const char *res, uint32_t &cx, uint32_t &cy)
{
	BaseLexer lex;
	base_token token;

	lexer_start(lex, res);

	/* parse width */
	if (!lexer_getbasetoken(lex, &token, IGNORE_WHITESPACE))
		return false;
	if (token.type != BASETOKEN_DIGIT)
		return false;

	cx = std::stoul(token.text.array);

	/* parse 'x' */
	if (!lexer_getbasetoken(lex, &token, IGNORE_WHITESPACE))
		return false;
	if (strref_cmpi(&token.text, "x") != 0)
		return false;

	/* parse height */
	if (!lexer_getbasetoken(lex, &token, IGNORE_WHITESPACE))
		return false;
	if (token.type != BASETOKEN_DIGIT)
		return false;

	cy = std::stoul(token.text.array);

	/* shouldn't be any more tokens after this */
	if (lexer_getbasetoken(lex, &token, IGNORE_WHITESPACE))
		return false;

	if (ResTooHigh(cx, cy) || ResTooLow(cx, cy)) {
		cx = cy = 0;
		return false;
	}

	return true;
}

static inline bool WidgetChanged(QWidget *widget)
{
	return widget->property("changed").toBool();
}

static inline void SetComboByName(QComboBox *combo, const char *name)
{
	int idx = combo->findText(QT_UTF8(name));
	if (idx != -1)
		combo->setCurrentIndex(idx);
}

static inline bool SetComboByValue(QComboBox *combo, const char *name)
{
	int idx = combo->findData(QT_UTF8(name));
	if (idx != -1) {
		combo->setCurrentIndex(idx);
		return true;
	}

	return false;
}

static inline bool SetInvalidValue(QComboBox *combo, const char *name, const char *data = nullptr)
{
	combo->insertItem(0, name, data);

	QStandardItemModel *model = dynamic_cast<QStandardItemModel *>(combo->model());
	if (!model)
		return false;

	QStandardItem *item = model->item(0);
	item->setFlags(Qt::NoItemFlags);

	combo->setCurrentIndex(0);
	return true;
}

static inline QString GetComboData(QComboBox *combo)
{
	int idx = combo->currentIndex();
	if (idx == -1)
		return QString();

	return combo->itemData(idx).toString();
}

static int FindEncoder(QComboBox *combo, const char *name, int id)
{
	FFmpegCodec codec{name, id};

	for (int i = 0; i < combo->count(); i++) {
		QVariant v = combo->itemData(i);
		if (!v.isNull()) {
			if (codec == v.value<FFmpegCodec>()) {
				return i;
			}
		}
	}
	return -1;
}

#define INVALID_BITRATE 10000
static int FindClosestAvailableAudioBitrate(QComboBox *box, int bitrate)
{
	QList<int> bitrates;
	int prev = 0;
	int next = INVALID_BITRATE;

	for (int i = 0; i < box->count(); i++)
		bitrates << box->itemText(i).toInt();

	for (int val : bitrates) {
		if (next > val) {
			if (val == bitrate)
				return bitrate;

			if (val < next && val > bitrate)
				next = val;
			if (val > prev && val < bitrate)
				prev = val;
		}
	}

	if (next != INVALID_BITRATE)
		return next;
	if (prev != 0)
		return prev;
	return 192;
}
#undef INVALID_BITRATE

static void PopulateAdvancedBitrates(initializer_list<QComboBox *> boxes, const char *stream_id, const char *rec_id)
{
	auto &streamBitrates = GetAudioEncoderBitrates(stream_id);
	auto &recBitrates = GetAudioEncoderBitrates(rec_id);
	if (streamBitrates.empty() || recBitrates.empty())
		return;

	QList<int> streamBitratesList;
	for (auto &bitrate : streamBitrates)
		streamBitratesList << bitrate;

	for (auto box : boxes) {
		QString currentBitrate = box->currentText();
		box->clear();

		for (auto &bitrate : recBitrates) {
			if (streamBitratesList.indexOf(bitrate) == -1)
				continue;

			box->addItem(QString::number(bitrate));
		}

		if (box->findData(currentBitrate) == -1) {
			int bitrate = FindClosestAvailableAudioBitrate(box, currentBitrate.toInt());
			box->setCurrentText(QString::number(bitrate));
		} else
			box->setCurrentText(currentBitrate);
	}
}

static std::tuple<int, int> aspect_ratio(int cx, int cy)
{
	int common = std::gcd(cx, cy);
	int newCX = cx / common;
	int newCY = cy / common;

	if (newCX == 8 && newCY == 5) {
		newCX = 16;
		newCY = 10;
	}

	return std::make_tuple(newCX, newCY);
}

static inline void HighlightGroupBoxLabel(QGroupBox *gb, QWidget *widget, QString objectName)
{
	QFormLayout *layout = qobject_cast<QFormLayout *>(gb->layout());

	if (!layout)
		return;

	QLabel *label = qobject_cast<QLabel *>(layout->labelForField(widget));

	if (label) {
		label->setObjectName(objectName);

		label->style()->unpolish(label);
		label->style()->polish(label);
	}
}

void RestrictResetBitrates(initializer_list<QComboBox *> boxes, int maxbitrate);
bool EncoderAvailable(const char *encoder);

/* clang-format off */
#define COMBO_CHANGED   &QComboBox::currentIndexChanged
#define EDIT_CHANGED    &QLineEdit::textChanged
#define CBEDIT_CHANGED  &QComboBox::editTextChanged
#define CHECK_CHANGED   &QCheckBox::toggled
#define GROUP_CHANGED   &QGroupBox::toggled
#define TOOLBUTTON_CHANGED &QToolButton::toggled
#define SCROLL_CHANGED  &QSpinBox::valueChanged
#define DSCROLL_CHANGED &QDoubleSpinBox::valueChanged
#define SLIDER_CHANGED  &QSlider::valueChanged

#define GENERAL_CHANGED &OBSBasicSettings::GeneralChanged
#define OUTPUTS_CHANGED &OBSBasicSettings::OutputsChanged
#define AUDIO_RESTART   &OBSBasicSettings::AudioChangedRestart
#define AUDIO_CHANGED   &OBSBasicSettings::AudioChanged
#define VIDEO_RES       &OBSBasicSettings::VideoChangedResolution
#define VIDEO_CHANGED   &OBSBasicSettings::VideoChanged
#define A11Y_CHANGED    &OBSBasicSettings::A11yChanged
#define APPEAR_CHANGED  &OBSBasicSettings::AppearanceChanged
#define ADV_CHANGED     &OBSBasicSettings::AdvancedChanged
#define ADV_RESTART     &OBSBasicSettings::AdvancedChangedRestart
/* clang-format on */

OBSBasicSettings::OBSBasicSettings(QWidget *parent)
	: QDialog(parent),
	  main(qobject_cast<OBSBasic *>(parent)),
	  ui(new Ui::OBSBasicSettings)
{
	string path;

	EnableThreadedMessageBoxes(true);

	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

	/* OBS_PREGATE_NOFOCUS-START */
	/* The Settings dialog is the second window a suite run opens - and a modal dialog is the loudest focus
	 * steal there is: the probe's steps drive widgets programmatically, so the keyboard is not wanted. Same
	 * attribute as the main window (OBSBasic::OBSInit), same env gate (utility/PregateNoFocus.hpp): unset, or
	 * the hatch value, a person opening Settings gets the dialog in front as always. Measured by
	 * test/pre-gate/cases/t44-quiet-desktop.ps1. */
	if (pregateNoFocusArmed())
		setAttribute(Qt::WA_ShowWithoutActivating, true);
	/* OBS_PREGATE_NOFOCUS-END */

	ui->setupUi(this);

	main->EnableOutputs(false);

	ui->listWidget->setAttribute(Qt::WA_MacShowFocusRect, false);

	/* Streaming destinations are the default surface: the page and its list row always exist and are always
	 * populated. They used to be gated behind [General] StreamingDestinationsPage while the feature shipped
	 * dark; the flag is gone (profile loads drop it), and a profile without a destination list gets one from
	 * importLegacyLayout() on load, so this page always has something to show. */
	SetupDestinationsPage();

	/* B25: the Recordings page - N recordings, each with its own positional video/audio track lists. It
	 * replaces the single pair of reference pickers (which could stage at most one def per kind, so no
	 * recording could gain a second track by clicking); the recorder's own reference file keeps its name and
	 * its one writer, and the card for recording 1 now fills it with a list. */
	SetupRecordingsSection();

	/* OBS_PREGATE_UIPROBE-START */
	/* The UI probe (AGENTS.md section 8): a no-op unless OBS_PREGATE_UIPROBE names a directory. The
	 * dialog is opened by the OBS_PREGATE_ACTIONS verb "settings", so a probe run needs one OBS launch
	 * and one step script; see test/ui-probe/probe.ps1. */
	StartUiProbe();
	/* OBS_PREGATE_UIPROBE-END */

	/* clang-format off */
	HookWidget(ui->language,             COMBO_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->updateChannelBox,     COMBO_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->enableAutoUpdates,    CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->openStatsOnStartup,   CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->hideOBSFromCapture,   CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->warnBeforeStreamStart,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->warnBeforeStreamStop, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->warnBeforeRecordStop, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->hideProjectorCursor,  CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->projectorAlwaysOnTop, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->recordWhenStreaming,  CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->keepRecordStreamStops,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->replayWhileStreaming, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->keepReplayStreamStops,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->systemTrayEnabled,    CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->systemTrayWhenStarted,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->systemTrayAlways,     CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->saveProjectors,       CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->closeProjectors,      CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->snappingEnabled,      CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->screenSnapping,       CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->centerSnapping,       CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->sourceSnapping,       CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->snapDistance,         DSCROLL_CHANGED,GENERAL_CHANGED);
	HookWidget(ui->overflowHide,         CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->overflowAlwaysVisible,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->overflowSelectionHide,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->previewSafeAreas,     CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->automaticSearch,      CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->previewSpacingHelpers,CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->doubleClickSwitch,    CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->studioPortraitLayout, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->prevProgLabelToggle,  CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->multiviewMouseSwitch, CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->multiviewDrawNames,   CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->multiviewDrawAreas,   CHECK_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->multiviewLayout,      COMBO_CHANGED,  GENERAL_CHANGED);
	HookWidget(ui->theme, 		     COMBO_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->themeVariant,	     COMBO_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->appearanceFontScale,  SLIDER_CHANGED, APPEAR_CHANGED);
	HookWidget(ui->appearanceDensity1,   CHECK_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->appearanceDensity2,   CHECK_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->appearanceDensity3,   CHECK_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->appearanceDensity4,   CHECK_CHANGED,  APPEAR_CHANGED);
	HookWidget(ui->advOutEncoder,        COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutAEncoder,       COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack1BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack2BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack3BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack4BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack5BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack6BitrateMode, TOOLBUTTON_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack1Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack2Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack3Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack4Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack5Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack6Quality, SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack1,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack2,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack3,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack4,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack5,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack6,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack1,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack2,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack3,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack4,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack5,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMultiTrack6,    CHECK_CHANGED,  OUTPUTS_CHANGED);
	/* advOutRecPath, advOutNoSpace and advOutRecFormat left this page with the profile recorder's
	 * card (B25): the folder, the file-name spacing and the container are the card's File section now,
	 * staging [AdvOut] RecFilePath / RecFileNameWithoutSpace / RecFormat2 in
	 * OBSBasicSettings_Recordings.cpp. They are not hooked here because they are not widgets here -
	 * a second editor of a card value is the drift AGENTS 9.1 forbids. */
	HookWidget(ui->advOutRecType,        COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecEncoder,     COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecAEncoder,    COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutMuxCustom,      EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutSplitFile,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutSplitFileType,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutSplitFileTime,  SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutSplitFileSize,  SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack1,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack2,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack3,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack4,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack5,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutRecTrack6,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack1,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack2,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack3,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack4,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack5,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->flvTrack6,            CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFType,         COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFRecPath,      EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFNoSpace,      CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFURL,          EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFFormat,       COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFMCfg,         EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFVBitrate,     SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFVGOPSize,     SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFUseRescale,   CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFIgnoreCompat, CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFRescale,      CBEDIT_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFVEncoder,     COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFVCfg,         EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFABitrate,     SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack1,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack2,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack3,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack4,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack5,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFTrack6,       CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFAEncoder,     COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutFFACfg,         EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack1Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack1Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack2Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack2Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack3Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack3Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack4Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack4Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack5Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack5Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack6Bitrate,  COMBO_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advOutTrack6Name,     EDIT_CHANGED,   OUTPUTS_CHANGED);
	HookWidget(ui->advReplayBuf,         CHECK_CHANGED,  OUTPUTS_CHANGED);
	HookWidget(ui->advRBSecMax,          SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->advRBMegsMax,         SCROLL_CHANGED, OUTPUTS_CHANGED);
	HookWidget(ui->channelSetup,         COMBO_CHANGED,  AUDIO_RESTART);
	HookWidget(ui->sampleRate,           COMBO_CHANGED,  AUDIO_RESTART);
	HookWidget(ui->meterDecayRate,       COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->peakMeterType,        COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->desktopAudioDevice1,  COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->desktopAudioDevice2,  COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->auxAudioDevice1,      COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->auxAudioDevice2,      COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->auxAudioDevice3,      COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->auxAudioDevice4,      COMBO_CHANGED,  AUDIO_CHANGED);
	HookWidget(ui->baseResolution,       CBEDIT_CHANGED, VIDEO_RES);
	HookWidget(ui->outputResolution,     CBEDIT_CHANGED, VIDEO_RES);
	HookWidget(ui->downscaleFilter,      COMBO_CHANGED,  VIDEO_CHANGED);
	HookWidget(ui->fpsType,              COMBO_CHANGED,  VIDEO_CHANGED);
	HookWidget(ui->fpsCommon,            COMBO_CHANGED,  VIDEO_CHANGED);
	HookWidget(ui->fpsInteger,           SCROLL_CHANGED, VIDEO_CHANGED);
	HookWidget(ui->fpsNumerator,         SCROLL_CHANGED, VIDEO_CHANGED);
	HookWidget(ui->fpsDenominator,       SCROLL_CHANGED, VIDEO_CHANGED);
	HookWidget(ui->colorsGroupBox,       GROUP_CHANGED,  A11Y_CHANGED);
	HookWidget(ui->colorPreset,          COMBO_CHANGED,  A11Y_CHANGED);
	HookWidget(ui->renderer,             COMBO_CHANGED,  ADV_RESTART);
	HookWidget(ui->adapter,              COMBO_CHANGED,  ADV_RESTART);
	HookWidget(ui->sdrWhiteLevel,        SCROLL_CHANGED, ADV_CHANGED);
	HookWidget(ui->hdrNominalPeakLevel,  SCROLL_CHANGED, ADV_CHANGED);
	HookWidget(ui->disableOSXVSync,      CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->resetOSXVSync,        CHECK_CHANGED,  ADV_CHANGED);
	if (obs_audio_monitoring_available())
		HookWidget(ui->monitoringDevice,     COMBO_CHANGED,  ADV_CHANGED);
#ifdef _WIN32
	HookWidget(ui->disableAudioDucking,  CHECK_CHANGED,  ADV_CHANGED);
#endif
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
	HookWidget(ui->browserHWAccel,       CHECK_CHANGED,  ADV_RESTART);
#endif
	HookWidget(ui->filenameFormatting,   EDIT_CHANGED,   ADV_CHANGED);
	HookWidget(ui->overwriteIfExists,    CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->advRBPrefix,       EDIT_CHANGED,   ADV_CHANGED);
	HookWidget(ui->advRBSuffix,       EDIT_CHANGED,   ADV_CHANGED);
	HookWidget(ui->streamDelayEnable,    CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->streamDelaySec,       SCROLL_CHANGED, ADV_CHANGED);
	HookWidget(ui->streamDelayPreserve,  CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->reconnectEnable,      CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->reconnectRetryDelay,  SCROLL_CHANGED, ADV_CHANGED);
	HookWidget(ui->reconnectMaxRetries,  SCROLL_CHANGED, ADV_CHANGED);
	HookWidget(ui->processPriority,      COMBO_CHANGED,  ADV_CHANGED);
	HookWidget(ui->confirmOnExit,        CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->bindToIP,             COMBO_CHANGED,  ADV_CHANGED);
	HookWidget(ui->ipFamily,             COMBO_CHANGED,  ADV_CHANGED);
	HookWidget(ui->enableNewSocketLoop,  CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->enableLowLatencyMode, CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->hotkeyFocusType,      COMBO_CHANGED,  ADV_CHANGED);
	HookWidget(ui->autoRemux,            CHECK_CHANGED,  ADV_CHANGED);
	HookWidget(ui->dynBitrate,           CHECK_CHANGED,  ADV_CHANGED);
	/* clang-format on */

#define ADD_HOTKEY_FOCUS_TYPE(s) ui->hotkeyFocusType->addItem(QTStr("Basic.Settings.Advanced.Hotkeys." s), s)

	ADD_HOTKEY_FOCUS_TYPE("NeverDisableHotkeys");
	ADD_HOTKEY_FOCUS_TYPE("DisableHotkeysInFocus");
	ADD_HOTKEY_FOCUS_TYPE("DisableHotkeysOutOfFocus");

#undef ADD_HOTKEY_FOCUS_TYPE

	ui->advOutFFVBitrate->setSingleStep(50);
	ui->advOutFFVBitrate->setSuffix(" Kbps");
	ui->advOutFFABitrate->setSuffix(" Kbps");

#if !defined(_WIN32) && !defined(ENABLE_SPARKLE_UPDATER)
	delete ui->updateSettingsGroupBox;
	ui->updateSettingsGroupBox = nullptr;
	ui->updateChannelLabel = nullptr;
	ui->updateChannelBox = nullptr;
	ui->enableAutoUpdates = nullptr;
#else
	// Hide update section if disabled
	if (App()->IsUpdaterDisabled())
		ui->updateSettingsGroupBox->hide();
#endif

	// Remove the Advanced Audio section if monitoring is not supported, as the monitoring device selection is the only item in the group box.
	if (!obs_audio_monitoring_available()) {
		delete ui->monitoringDeviceLabel;
		ui->monitoringDeviceLabel = nullptr;
		delete ui->monitoringDevice;
		ui->monitoringDevice = nullptr;
	}

#ifdef _WIN32
	if (!SetDisplayAffinitySupported()) {
		delete ui->hideOBSFromCapture;
		ui->hideOBSFromCapture = nullptr;
	}

	static struct ProcessPriority {
		const char *name;
		const char *val;
	} processPriorities[] = {
		{"Basic.Settings.Advanced.General.ProcessPriority.High", "High"},
		{"Basic.Settings.Advanced.General.ProcessPriority.AboveNormal", "AboveNormal"},
		{"Basic.Settings.Advanced.General.ProcessPriority.Normal", "Normal"},
		{"Basic.Settings.Advanced.General.ProcessPriority.BelowNormal", "BelowNormal"},
		{"Basic.Settings.Advanced.General.ProcessPriority.Idle", "Idle"},
	};

	for (ProcessPriority pri : processPriorities)
		ui->processPriority->addItem(QTStr(pri.name), pri.val);

#else
	delete ui->rendererLabel;
	delete ui->renderer;
	delete ui->adapterLabel;
	delete ui->adapter;
	delete ui->processPriorityLabel;
	delete ui->processPriority;
	delete ui->enableNewSocketLoop;
	delete ui->enableLowLatencyMode;
	delete ui->hideOBSFromCapture;
#if !defined(__APPLE__) && !defined(__linux__)
	delete ui->browserHWAccel;
	delete ui->sourcesGroup;
#endif
	delete ui->disableAudioDucking;

	ui->rendererLabel = nullptr;
	ui->renderer = nullptr;
	ui->adapterLabel = nullptr;
	ui->adapter = nullptr;
	ui->processPriorityLabel = nullptr;
	ui->processPriority = nullptr;
	ui->enableNewSocketLoop = nullptr;
	ui->enableLowLatencyMode = nullptr;
	ui->hideOBSFromCapture = nullptr;
#if !defined(__APPLE__) && !defined(__linux__)
	ui->browserHWAccel = nullptr;
	ui->sourcesGroup = nullptr;
#endif
	ui->disableAudioDucking = nullptr;
#endif

#ifndef __APPLE__
	delete ui->disableOSXVSync;
	delete ui->resetOSXVSync;
	ui->disableOSXVSync = nullptr;
	ui->resetOSXVSync = nullptr;
#endif

	connect(ui->streamDelaySec, &QSpinBox::valueChanged, this, &OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack1Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack2Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack3Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack4Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack5Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(ui->advOutTrack6Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::UpdateStreamDelayEstimate);

	//Apply button disabled until change.
	EnableApplyButton(false);

	installEventFilter(new SettingsEventFilter());

	LoadFormats();

	auto ReloadAudioSources = [](void *data, calldata_t *param) {
		auto settings = static_cast<OBSBasicSettings *>(data);
		auto source = static_cast<obs_source_t *>(calldata_ptr(param, "source"));

		if (!source)
			return;

		if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
			return;

		QMetaObject::invokeMethod(settings, "ReloadAudioSources", Qt::QueuedConnection);
	};
	sourceCreated.Connect(obs_get_signal_handler(), "source_create", ReloadAudioSources, this);
	channelChanged.Connect(obs_get_signal_handler(), "channel_change", ReloadAudioSources, this);

	hotkeyConflictIcon = QIcon::fromTheme("obs", QIcon(":/res/images/warning.svg"));

	auto ReloadHotkeys = [](void *data, calldata_t *) {
		auto settings = static_cast<OBSBasicSettings *>(data);
		QMetaObject::invokeMethod(settings, "ReloadHotkeys");
	};
	hotkeyRegistered.Connect(obs_get_signal_handler(), "hotkey_register", ReloadHotkeys, this);

	auto ReloadHotkeysIgnore = [](void *data, calldata_t *param) {
		auto settings = static_cast<OBSBasicSettings *>(data);
		auto key = static_cast<obs_hotkey_t *>(calldata_ptr(param, "key"));
		QMetaObject::invokeMethod(settings, "ReloadHotkeys", Q_ARG(obs_hotkey_id, obs_hotkey_get_id(key)));
	};
	hotkeyUnregistered.Connect(obs_get_signal_handler(), "hotkey_unregister", ReloadHotkeysIgnore, this);

	if (obs_audio_monitoring_available())
		FillAudioMonitoringDevices();

	connect(ui->channelSetup, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::SurroundWarning);
	connect(ui->channelSetup, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::SpeakerLayoutChanged);
	connect(ui->lowLatencyBuffering, &QCheckBox::clicked, this, &OBSBasicSettings::LowLatencyBufferingChanged);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
	connect(ui->advOutSplitFile, &QCheckBox::checkStateChanged, this, &OBSBasicSettings::AdvOutSplitFileChanged);
#else
	connect(ui->advOutSplitFile, &QCheckBox::stateChanged, this, &OBSBasicSettings::AdvOutSplitFileChanged);
#endif
	connect(ui->advOutSplitFileType, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvOutSplitFileChanged);
	connect(ui->advReplayBuf, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack1, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack2, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack3, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack4, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack5, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecTrack6, &QCheckBox::toggled, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack1Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack2Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack3Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack4Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack5Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutTrack6Bitrate, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advOutRecType, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::AdvReplayBufferChanged);
	/* The recorder type also decides whether the profile recorder's card owns its container, folder and
	 * file name: with the FFmpeg muxer writing the file, those four fields edit keys the session never
	 * reads, so the card shows the sentence that names the owner instead. The rule is applied by the
	 * card's restatement - and a rule that only runs when the page is built describes the dialog as it was
	 * opened, not the dialog (AGENTS 9.2, 9.19). */
	connect(ui->advOutRecType, &QComboBox::currentIndexChanged, this, [this]() { RestateRecordingCard("1"); });
	connect(ui->advOutRecEncoder, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::AdvReplayBufferChanged);
	connect(ui->advRBSecMax, &QSpinBox::valueChanged, this, &OBSBasicSettings::AdvReplayBufferChanged);

	// GPU scaling filters
	auto addScaleFilter = [&](const char *string, int value) -> void {
		ui->advOutRescaleFilter->addItem(QTStr(string), value);
		ui->advOutRecRescaleFilter->addItem(QTStr(string), value);
	};

	addScaleFilter("Basic.Settings.Output.Adv.Rescale.Disabled", OBS_SCALE_DISABLE);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.Bilinear", OBS_SCALE_BILINEAR);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.Area", OBS_SCALE_AREA);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.Bicubic", OBS_SCALE_BICUBIC);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.Lanczos", OBS_SCALE_LANCZOS);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.Blerp", OBS_SCALE_BLERP);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.BilinearLowQuality", OBS_SCALE_BILINEAR_LOWRES);
	addScaleFilter("Basic.Settings.Video.DownscaleFilter.IntegerArea", OBS_SCALE_INTEGER_AREA);

	/* The legacy rescale combos are not wired any more. advOutRescale/advOutRescaleFilter/advOutStreamFps
	 * and the advOutRec* three stay in the .ui hidden (the probe measures all nine HIDDEN), and nothing
	 * reads or writes their [AdvOut] keys: see EncoderShapeSource in EncoderPool.hpp for how those values
	 * decided encodes nobody could see. The filter combo used to enable its rescale combo, which is a
	 * rule between two invisible widgets. */
	/* The RTMP plugin's own two lists for a connection's socket options - the family hint and the adapter to
	 * bind. Shared with every destination card that offers the same five values, so the two surfaces cannot
	 * offer a person different adapters (AGENTS 9.14). */
	FillRtmpNetworkChoiceLists(ui->ipFamily, ui->bindToIP);

	InitAppearancePage();

	LoadSettings(false);

	// Per-output FPS (streaming/recording) dropdowns must reflect the base video FPS set in the
	// Video tab, so repopulate them whenever the base FPS changes. They are initially populated
	// from the saved configuration once all pages have been loaded above.
	QObject::connect(ui->fpsType, &QComboBox::currentIndexChanged, this, [this](int) {
		if (!loading)
			PopulateOutputFpsDropdowns(GetBaseFpsFromWidgets());
	});
	QObject::connect(ui->fpsCommon, &QComboBox::currentIndexChanged, this, [this](int) {
		if (!loading)
			PopulateOutputFpsDropdowns(GetBaseFpsFromWidgets());
	});
	QObject::connect(ui->fpsInteger, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
		if (!loading)
			PopulateOutputFpsDropdowns(GetBaseFpsFromWidgets());
	});
	QObject::connect(ui->fpsNumerator, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
		if (!loading)
			PopulateOutputFpsDropdowns(GetBaseFpsFromWidgets());
	});
	QObject::connect(ui->fpsDenominator, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
		if (!loading)
			PopulateOutputFpsDropdowns(GetBaseFpsFromWidgets());
	});

	PopulateOutputFpsDropdowns(GetBaseFpsFromConfig());

	ui->advOutTrack1->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track1"));
	ui->advOutTrack2->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track2"));
	ui->advOutTrack3->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track3"));
	ui->advOutTrack4->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track4"));
	ui->advOutTrack5->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track5"));
	ui->advOutTrack6->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track6"));

	ui->advOutRecTrack1->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track1"));
	ui->advOutRecTrack2->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track2"));
	ui->advOutRecTrack3->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track3"));
	ui->advOutRecTrack4->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track4"));
	ui->advOutRecTrack5->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track5"));
	ui->advOutRecTrack6->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track6"));

	ui->advOutFFTrack1->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track1"));
	ui->advOutFFTrack2->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track2"));
	ui->advOutFFTrack3->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track3"));
	ui->advOutFFTrack4->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track4"));
	ui->advOutFFTrack5->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track5"));
	ui->advOutFFTrack6->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Audio.Track6"));

	ui->snappingEnabled->setAccessibleName(QTStr("Basic.Settings.General.Snapping"));
	ui->systemTrayEnabled->setAccessibleName(QTStr("Basic.Settings.General.SysTray"));
	ui->label_31->setAccessibleName(QTStr("Basic.Settings.Output.Adv.Recording.RecType"));
	ui->streamDelayEnable->setAccessibleName(QTStr("Basic.Settings.Advanced.StreamDelay"));
	ui->reconnectEnable->setAccessibleName(QTStr("Basic.Settings.Output.Reconnect"));

	// Add warning checks to advanced output recording section controls
	connect(ui->advOutRecTrack1, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecTrack2, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecTrack3, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecTrack4, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecTrack5, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecTrack6, &QCheckBox::clicked, this, &OBSBasicSettings::AdvOutRecCheckWarnings);
	connect(ui->advOutRecEncoder, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::AdvOutRecCheckWarnings);

	/* The container's warning and codec-compatibility checks no longer hang off a combo on this page:
	 * the profile recorder's card owns the container now and calls AdvOutRecCheckCodecs() from its own
	 * change handler (OBSBasicSettings_Recordings.cpp), which is why deleting the combo here would
	 * otherwise have quietly retired the "these two cannot record together" check with it (AGENTS 9.11). */

	// Set placeholder used when selection was reset due to incompatibilities
	ui->advOutAEncoder->setPlaceholderText(QTStr("CodecCompat.CodecPlaceholder"));
	ui->advOutRecEncoder->setPlaceholderText(QTStr("CodecCompat.CodecPlaceholder"));
	ui->advOutRecAEncoder->setPlaceholderText(QTStr("CodecCompat.CodecPlaceholder"));

	AdvOutSplitFileChanged();
	AdvOutRecCheckCodecs();
	AdvOutRecCheckWarnings();

	UpdateAutomaticReplayBufferCheckboxes();

	App()->DisableHotkeys();

	channelIndex = ui->channelSetup->currentIndex();
	sampleRateIndex = ui->sampleRate->currentIndex();
	llBufferingEnabled = ui->lowLatencyBuffering->isChecked();

	QRegularExpression rx("\\d{1,5}x\\d{1,5}");
	QValidator *validator = new QRegularExpressionValidator(rx, this);
	ui->baseResolution->lineEdit()->setValidator(validator);
	ui->outputResolution->lineEdit()->setValidator(validator);
	ui->advOutFFRescale->lineEdit()->setValidator(validator);

	connect(ui->advOutAEncoder, &QComboBox::currentIndexChanged, this, &OBSBasicSettings::AdvAudioEncodersChanged);
	connect(ui->advOutRecAEncoder, &QComboBox::currentIndexChanged, this,
		&OBSBasicSettings::AdvAudioEncodersChanged);
	{
		QToolButton *track_modes[] = {ui->advOutTrack1BitrateMode, ui->advOutTrack2BitrateMode,
					      ui->advOutTrack3BitrateMode, ui->advOutTrack4BitrateMode,
					      ui->advOutTrack5BitrateMode, ui->advOutTrack6BitrateMode};
		for (auto *mode : track_modes)
			connect(mode, &QToolButton::toggled, this, &OBSBasicSettings::AdvTrackBitrateModeChanged);
	}

	UpdateAudioWarnings();
	UpdateAdvNetworkGroup();

	ui->audioMsg->setVisible(false);
	ui->advancedMsg->setVisible(false);
	ui->advancedMsg2->setVisible(false);
}

OBSBasicSettings::~OBSBasicSettings()
{
	/* The destinations page stages its [Stream-<id>] keys in memory (StreamingDestinations::
	 * setStagingProfileKeys), so a close that never reached Apply drops them - and a drop is a thing that
	 * happened: this line beside the profile file's unchanged bytes is the witness a case asserts and the
	 * reader's proof that the card they just edited was never written (AGENTS 9.14). A successful Apply
	 * emptied the record inside Save(), so the honest close says nothing here. */
	if (const size_t dropped = destinationEdits.stagedProfileKeyCount())
		blog(LOG_INFO,
		     "streaming destinations: the page closed without Apply - %zu card key(s) the page staged are dropped",
		     dropped);

	delete ui->filenameFormatting->completer();
	main->EnableOutputs(true);

	App()->UpdateHotkeyFocusSetting();

	EnableThreadedMessageBoxes(false);
}

void OBSBasicSettings::SaveCombo(QComboBox *widget, const char *section, const char *value)
{
	if (WidgetChanged(widget))
		config_set_string(main->Config(), section, value, QT_TO_UTF8(widget->currentText()));
}

void OBSBasicSettings::SaveComboData(QComboBox *widget, const char *section, const char *value)
{
	if (WidgetChanged(widget)) {
		QString str = GetComboData(widget);
		config_set_string(main->Config(), section, value, QT_TO_UTF8(str));
	}
}

void OBSBasicSettings::SaveCheckBox(QAbstractButton *widget, const char *section, const char *value, bool invert)
{
	if (WidgetChanged(widget)) {
		bool checked = widget->isChecked();
		if (invert)
			checked = !checked;

		config_set_bool(main->Config(), section, value, checked);
	}
}

void OBSBasicSettings::SaveEdit(QLineEdit *widget, const char *section, const char *value)
{
	if (WidgetChanged(widget))
		config_set_string(main->Config(), section, value, QT_TO_UTF8(widget->text()));
}

void OBSBasicSettings::SaveSpinBox(QSpinBox *widget, const char *section, const char *value)
{
	if (WidgetChanged(widget))
		config_set_int(main->Config(), section, value, widget->value());
}

std::string DeserializeConfigText(const char *value)
{
	OBSDataAutoRelease data = obs_data_create_from_json(value);
	return obs_data_get_string(data, "text");
}

void OBSBasicSettings::SaveGroupBox(QGroupBox *widget, const char *section, const char *value)
{
	if (WidgetChanged(widget))
		config_set_bool(main->Config(), section, value, widget->isChecked());
}

#define AV_FORMAT_DEFAULT_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.FormatDefault")
#define AUDIO_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.FormatAudio")
#define VIDEO_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.FormatVideo")

void OBSBasicSettings::LoadFormats()
{
#define FORMAT_STR(str) QTStr("Basic.Settings.Output.Format." str)
	ui->advOutFFFormat->blockSignals(true);

	formats = GetSupportedFormats();

	for (auto &format : formats) {
		bool audio = format.HasAudio();
		bool video = format.HasVideo();

		if (audio || video) {
			QString itemText(format.name);
			if (audio ^ video)
				itemText += QString(" (%1)").arg(audio ? AUDIO_STR : VIDEO_STR);

			ui->advOutFFFormat->addItem(itemText, QVariant::fromValue(format));
		}
	}

	ui->advOutFFFormat->model()->sort(0);

	ui->advOutFFFormat->insertItem(0, AV_FORMAT_DEFAULT_STR);

	ui->advOutFFFormat->blockSignals(false);

	/* The recording containers this build offers moved onto the profile recorder's card together with
	 * the container field itself (B25): BuildRecordingCard() in OBSBasicSettings_Recordings.cpp builds
	 * them now, from these same locale entries, and the list stays the deliberate one - MP4, MOV and
	 * the two fragmented names are not on it (they are the hybrid entries written by the ffmpeg muxer,
	 * whose unfinished file is unrecoverable: one recorder, one MP4), and a profile that still names one
	 * shows on the card in the page's own retired words, untouched, because hiding a choice is not a
	 * licence to change what a person recorded with. */

#undef FORMAT_STR
}

static void AddCodec(QComboBox *combo, const FFmpegCodec &codec)
{
	QString itemText;
	if (codec.long_name)
		itemText = QString("%1 - %2").arg(codec.name, codec.long_name);
	else
		itemText = codec.name;

	combo->addItem(itemText, QVariant::fromValue(codec));
}

#define AV_ENCODER_DEFAULT_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.AVEncoderDefault")

static void AddDefaultCodec(QComboBox *combo, const FFmpegFormat &format, FFmpegCodecType codecType)
{
	FFmpegCodec codec = format.GetDefaultEncoder(codecType);

	int existingIdx = FindEncoder(combo, codec.name, codec.id);
	if (existingIdx >= 0)
		combo->removeItem(existingIdx);

	QString itemText;
	if (codec.long_name) {
		itemText = QString("%1 - %2 (%3)").arg(codec.name, codec.long_name, AV_ENCODER_DEFAULT_STR);
	} else {
		itemText = QString("%1 (%2)").arg(codec.name, AV_ENCODER_DEFAULT_STR);
	}

	combo->addItem(itemText, QVariant::fromValue(codec));
}

#define AV_ENCODER_DISABLE_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.AVEncoderDisable")

void OBSBasicSettings::ReloadCodecs(const FFmpegFormat &format)
{
	ui->advOutFFAEncoder->blockSignals(true);
	ui->advOutFFVEncoder->blockSignals(true);
	ui->advOutFFAEncoder->clear();
	ui->advOutFFVEncoder->clear();

	bool ignore_compatibility = ui->advOutFFIgnoreCompat->isChecked();
	vector<FFmpegCodec> supportedCodecs = GetFormatCodecs(format, ignore_compatibility);

	for (auto &codec : supportedCodecs) {
		switch (codec.type) {
		case FFmpegCodecType::AUDIO:
			AddCodec(ui->advOutFFAEncoder, codec);
			break;
		case FFmpegCodecType::VIDEO:
			AddCodec(ui->advOutFFVEncoder, codec);
			break;
		default:
			break;
		}
	}

	if (format.HasAudio())
		AddDefaultCodec(ui->advOutFFAEncoder, format, FFmpegCodecType::AUDIO);
	if (format.HasVideo())
		AddDefaultCodec(ui->advOutFFVEncoder, format, FFmpegCodecType::VIDEO);

	ui->advOutFFAEncoder->model()->sort(0);
	ui->advOutFFVEncoder->model()->sort(0);

	QVariant disable = QVariant::fromValue(FFmpegCodec());

	ui->advOutFFAEncoder->insertItem(0, AV_ENCODER_DISABLE_STR, disable);
	ui->advOutFFVEncoder->insertItem(0, AV_ENCODER_DISABLE_STR, disable);

	ui->advOutFFAEncoder->blockSignals(false);
	ui->advOutFFVEncoder->blockSignals(false);
}

void OBSBasicSettings::LoadLanguageList()
{
	const char *currentLang = App()->GetLocale();

	ui->language->clear();

	for (const auto &locale : GetLocaleNames()) {
		int idx = ui->language->count();

		ui->language->addItem(QT_UTF8(locale.second.c_str()), QT_UTF8(locale.first.c_str()));

		if (locale.first == currentLang)
			ui->language->setCurrentIndex(idx);
	}

	ui->language->model()->sort(0);
}

#if defined(_WIN32) || defined(ENABLE_SPARKLE_UPDATER)
void TranslateBranchInfo(const QString &name, QString &displayName, QString &description)
{
	QString translatedName = QTStr("Basic.Settings.General.ChannelName." + name.toUtf8());
	QString translatedDesc = QTStr("Basic.Settings.General.ChannelDescription." + name.toUtf8());

	if (!translatedName.startsWith("Basic.Settings."))
		displayName = translatedName;
	if (!translatedDesc.startsWith("Basic.Settings."))
		description = translatedDesc;
}
#endif

void OBSBasicSettings::LoadBranchesList()
{
#if defined(_WIN32) || defined(ENABLE_SPARKLE_UPDATER)
	bool configBranchRemoved = true;
	QString configBranch = config_get_string(App()->GetAppConfig(), "General", "UpdateBranch");

	for (const UpdateBranch &branch : App()->GetBranches()) {
		if (branch.name == configBranch)
			configBranchRemoved = false;
		if (!branch.is_visible && branch.name != configBranch)
			continue;

		QString displayName = branch.display_name;
		QString description = branch.description;

		TranslateBranchInfo(branch.name, displayName, description);
		QString itemDesc = displayName + " - " + description;

		if (!branch.is_enabled) {
			itemDesc.prepend(" ");
			itemDesc.prepend(QTStr("Basic.Settings.General.UpdateChannelDisabled"));
		} else if (branch.name == "stable") {
			itemDesc.append(" ");
			itemDesc.append(QTStr("Basic.Settings.General.UpdateChannelDefault"));
		}

		ui->updateChannelBox->addItem(itemDesc, branch.name);

		// Disable item if branch is disabled
		if (!branch.is_enabled) {
			QStandardItemModel *model = dynamic_cast<QStandardItemModel *>(ui->updateChannelBox->model());
			QStandardItem *item = model->item(ui->updateChannelBox->count() - 1);
			item->setFlags(Qt::NoItemFlags);
		}
	}

	// Fall back to default if not yet set or user-selected branch has been removed
	if (configBranch.isEmpty() || configBranchRemoved)
		configBranch = "stable";

	int idx = ui->updateChannelBox->findData(configBranch);
	ui->updateChannelBox->setCurrentIndex(idx);
#endif
}

void OBSBasicSettings::LoadGeneralSettings()
{
	loading = true;

	LoadLanguageList();

#if defined(_WIN32) || defined(ENABLE_SPARKLE_UPDATER)
	bool enableAutoUpdates = config_get_bool(App()->GetAppConfig(), "General", "EnableAutoUpdates");
	ui->enableAutoUpdates->setChecked(enableAutoUpdates);

	LoadBranchesList();
#endif
	bool openStatsOnStartup = config_get_bool(main->Config(), "General", "OpenStatsOnStartup");
	ui->openStatsOnStartup->setChecked(openStatsOnStartup);

#if defined(_WIN32)
	if (ui->hideOBSFromCapture) {
		bool hideWindowFromCapture =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "HideOBSWindowsFromCapture");
		ui->hideOBSFromCapture->setChecked(hideWindowFromCapture);

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
		connect(ui->hideOBSFromCapture, &QCheckBox::checkStateChanged, this,
			&OBSBasicSettings::HideOBSWindowWarning);
#else
		connect(ui->hideOBSFromCapture, &QCheckBox::stateChanged, this,
			&OBSBasicSettings::HideOBSWindowWarning);
#endif
	}
#endif

	bool recordWhenStreaming = config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
	ui->recordWhenStreaming->setChecked(recordWhenStreaming);

	bool keepRecordStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops");
	ui->keepRecordStreamStops->setChecked(keepRecordStreamStops);

	bool replayWhileStreaming =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
	ui->replayWhileStreaming->setChecked(replayWhileStreaming);

	bool keepReplayStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops");
	ui->keepReplayStreamStops->setChecked(keepReplayStreamStops);

	bool systemTrayEnabled = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayEnabled");
	ui->systemTrayEnabled->setChecked(systemTrayEnabled);

	bool systemTrayWhenStarted = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayWhenStarted");
	ui->systemTrayWhenStarted->setChecked(systemTrayWhenStarted);

	bool systemTrayAlways = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayMinimizeToTray");
	ui->systemTrayAlways->setChecked(systemTrayAlways);

	bool saveProjectors = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SaveProjectors");
	ui->saveProjectors->setChecked(saveProjectors);

	bool closeProjectors = config_get_bool(App()->GetUserConfig(), "BasicWindow", "CloseExistingProjectors");
	ui->closeProjectors->setChecked(closeProjectors);

	bool snappingEnabled = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SnappingEnabled");
	ui->snappingEnabled->setChecked(snappingEnabled);

	bool screenSnapping = config_get_bool(App()->GetUserConfig(), "BasicWindow", "ScreenSnapping");
	ui->screenSnapping->setChecked(screenSnapping);

	bool centerSnapping = config_get_bool(App()->GetUserConfig(), "BasicWindow", "CenterSnapping");
	ui->centerSnapping->setChecked(centerSnapping);

	bool sourceSnapping = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SourceSnapping");
	ui->sourceSnapping->setChecked(sourceSnapping);

	double snapDistance = config_get_double(App()->GetUserConfig(), "BasicWindow", "SnapDistance");
	ui->snapDistance->setValue(snapDistance);

	bool warnBeforeStreamStart = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStartingStream");
	ui->warnBeforeStreamStart->setChecked(warnBeforeStreamStart);

	bool spacingHelpersEnabled = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SpacingHelpersEnabled");
	ui->previewSpacingHelpers->setChecked(spacingHelpersEnabled);

	bool warnBeforeStreamStop = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingStream");
	ui->warnBeforeStreamStop->setChecked(warnBeforeStreamStop);

	bool warnBeforeRecordStop = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingRecord");
	ui->warnBeforeRecordStop->setChecked(warnBeforeRecordStop);

	bool hideProjectorCursor = config_get_bool(App()->GetUserConfig(), "BasicWindow", "HideProjectorCursor");
	ui->hideProjectorCursor->setChecked(hideProjectorCursor);

	bool projectorAlwaysOnTop = config_get_bool(App()->GetUserConfig(), "BasicWindow", "ProjectorAlwaysOnTop");
	ui->projectorAlwaysOnTop->setChecked(projectorAlwaysOnTop);

	bool overflowHide = config_get_bool(App()->GetUserConfig(), "BasicWindow", "OverflowHidden");
	ui->overflowHide->setChecked(overflowHide);

	bool overflowAlwaysVisible = config_get_bool(App()->GetUserConfig(), "BasicWindow", "OverflowAlwaysVisible");
	ui->overflowAlwaysVisible->setChecked(overflowAlwaysVisible);

	bool overflowSelectionHide = config_get_bool(App()->GetUserConfig(), "BasicWindow", "OverflowSelectionHidden");
	ui->overflowSelectionHide->setChecked(overflowSelectionHide);

	bool safeAreas = config_get_bool(App()->GetUserConfig(), "BasicWindow", "ShowSafeAreas");
	ui->previewSafeAreas->setChecked(safeAreas);

	bool automaticSearch = config_get_bool(App()->GetUserConfig(), "General", "AutomaticCollectionSearch");
	ui->automaticSearch->setChecked(automaticSearch);

	bool doubleClickSwitch = config_get_bool(App()->GetUserConfig(), "BasicWindow", "TransitionOnDoubleClick");
	ui->doubleClickSwitch->setChecked(doubleClickSwitch);

	bool studioPortraitLayout = config_get_bool(App()->GetUserConfig(), "BasicWindow", "StudioPortraitLayout");
	ui->studioPortraitLayout->setChecked(studioPortraitLayout);

	bool prevProgLabels = config_get_bool(App()->GetUserConfig(), "BasicWindow", "StudioModeLabels");
	ui->prevProgLabelToggle->setChecked(prevProgLabels);

	bool multiviewMouseSwitch = config_get_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewMouseSwitch");
	ui->multiviewMouseSwitch->setChecked(multiviewMouseSwitch);

	bool multiviewDrawNames = config_get_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewDrawNames");
	ui->multiviewDrawNames->setChecked(multiviewDrawNames);

	bool multiviewDrawAreas = config_get_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewDrawAreas");
	ui->multiviewDrawAreas->setChecked(multiviewDrawAreas);

	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Horizontal.Top"),
				     static_cast<int>(MultiviewLayout::HORIZONTAL_TOP_8_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Horizontal.Bottom"),
				     static_cast<int>(MultiviewLayout::HORIZONTAL_BOTTOM_8_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Vertical.Left"),
				     static_cast<int>(MultiviewLayout::VERTICAL_LEFT_8_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Vertical.Right"),
				     static_cast<int>(MultiviewLayout::VERTICAL_RIGHT_8_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Horizontal.18Scene.Top"),
				     static_cast<int>(MultiviewLayout::HORIZONTAL_TOP_18_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.Horizontal.Extended.Top"),
				     static_cast<int>(MultiviewLayout::HORIZONTAL_TOP_24_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.4Scene"),
				     static_cast<int>(MultiviewLayout::SCENES_ONLY_4_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.9Scene"),
				     static_cast<int>(MultiviewLayout::SCENES_ONLY_9_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.16Scene"),
				     static_cast<int>(MultiviewLayout::SCENES_ONLY_16_SCENES));
	ui->multiviewLayout->addItem(QTStr("Basic.Settings.General.MultiviewLayout.25Scene"),
				     static_cast<int>(MultiviewLayout::SCENES_ONLY_25_SCENES));

	ui->multiviewLayout->setCurrentIndex(ui->multiviewLayout->findData(
		QVariant::fromValue(config_get_int(App()->GetUserConfig(), "BasicWindow", "MultiviewLayout"))));

	prevLangIndex = ui->language->currentIndex();

	if (obs_video_active())
		ui->language->setEnabled(false);

	loading = false;
}

void OBSBasicSettings::LoadRendererList()
{
#ifdef _WIN32
	const char *renderer = config_get_string(App()->GetAppConfig(), "Video", "Renderer");

	ui->renderer->addItem(QT_UTF8("Direct3D 11"));
	if (opt_allow_opengl || strcmp(renderer, "OpenGL") == 0)
		ui->renderer->addItem(QT_UTF8("OpenGL"));

	int idx = ui->renderer->findText(QT_UTF8(renderer));
	if (idx == -1)
		idx = 0;

	// the video adapter selection is not currently implemented, hide for now
	// to avoid user confusion. was previously protected by
	// if (strcmp(renderer, "OpenGL") == 0)
	delete ui->adapter;
	delete ui->adapterLabel;
	ui->adapter = nullptr;
	ui->adapterLabel = nullptr;

	ui->renderer->setCurrentIndex(idx);
#endif
}

static string ResString(uint32_t cx, uint32_t cy)
{
	stringstream res;
	res << cx << "x" << cy;
	return res.str();
}

/* some nice default output resolution vals */
static const double vals[] = {1.0, 1.25, (1.0 / 0.75), 1.5, (1.0 / 0.6), 1.75, 2.0, 2.25, 2.5, 2.75, 3.0};

static const size_t numVals = sizeof(vals) / sizeof(double);

void OBSBasicSettings::ResetDownscales(uint32_t cx, uint32_t cy, bool ignoreAllSignals)
{
	QString advFFRescale;
	QString oldOutputRes;
	string bestScale;
	int bestPixelDiff = 0x7FFFFFFF;
	uint32_t out_cx = outputCX;
	uint32_t out_cy = outputCY;

	advFFRescale = ui->advOutFFRescale->lineEdit()->text();

	bool lockedOutputRes = !ui->outputResolution->isEditable();

	if (!lockedOutputRes) {
		ui->outputResolution->blockSignals(true);
		ui->outputResolution->clear();
	}
	if (ignoreAllSignals) {
		ui->advOutFFRescale->blockSignals(true);
	}
	ui->advOutFFRescale->clear();

	if (!out_cx || !out_cy) {
		out_cx = cx;
		out_cy = cy;
		oldOutputRes = ui->baseResolution->lineEdit()->text();
	} else {
		oldOutputRes = QString::number(out_cx) + "x" + QString::number(out_cy);
	}

	for (size_t idx = 0; idx < numVals; idx++) {
		uint32_t downscaleCX = uint32_t(double(cx) / vals[idx]);
		uint32_t downscaleCY = uint32_t(double(cy) / vals[idx]);
		uint32_t outDownscaleCX = uint32_t(double(out_cx) / vals[idx]);
		uint32_t outDownscaleCY = uint32_t(double(out_cy) / vals[idx]);

		downscaleCX &= 0xFFFFFFFC;
		downscaleCY &= 0xFFFFFFFE;
		outDownscaleCX &= 0xFFFFFFFE;
		outDownscaleCY &= 0xFFFFFFFE;

		string res = ResString(downscaleCX, downscaleCY);
		string outRes = ResString(outDownscaleCX, outDownscaleCY);
		if (!lockedOutputRes)
			ui->outputResolution->addItem(res.c_str());
		ui->advOutFFRescale->addItem(outRes.c_str());

		/* always try to find the closest output resolution to the
		 * previously set output resolution */
		int newPixelCount = int(downscaleCX * downscaleCY);
		int oldPixelCount = int(out_cx * out_cy);
		int diff = abs(newPixelCount - oldPixelCount);

		if (diff < bestPixelDiff) {
			bestScale = res;
			bestPixelDiff = diff;
		}
	}

	string res = ResString(cx, cy);

	if (!lockedOutputRes) {
		float baseAspect = float(cx) / float(cy);
		float outputAspect = float(out_cx) / float(out_cy);
		bool closeAspect = close_float(baseAspect, outputAspect, 0.01f);

		if (closeAspect) {
			ui->outputResolution->lineEdit()->setText(oldOutputRes);
			on_outputResolution_editTextChanged(oldOutputRes);
		} else {
			ui->outputResolution->lineEdit()->setText(bestScale.c_str());
			on_outputResolution_editTextChanged(bestScale.c_str());
		}

		ui->outputResolution->blockSignals(false);

		if (!closeAspect) {
			ui->outputResolution->setProperty("changed", QVariant(true));
			videoChanged = true;
		}
	}

	if (advFFRescale.isEmpty())
		advFFRescale = res.c_str();

	ui->advOutFFRescale->lineEdit()->setText(advFFRescale);

	if (ignoreAllSignals) {
		ui->advOutFFRescale->blockSignals(false);
	}
}

/* The resolution list of a rendition's shape, from the canvas: the same factors and the same masks
 * `ResetDownscales` applies to the advanced output's Rescale Output combo, deduplicated (1.25 and 1/0.8
 * land on one picture on a 4K canvas). The entry's data is its own text, which is the spelling
 * `SizeEntryText` writes, the validator accepts and the encoder definition stores.
 *
 * The list is the **canvas** divided, not the output resolution: a definition names the picture the
 * encoder is made at (ApplyEncoderShapeSize -> obs_encoder_set_scaled_size), so its base is the session's
 * canvas, which is the number the pane measures a request against. */
void AppendShapeResolutionEntries(QComboBox *combo, uint32_t cx, uint32_t cy)
{
	for (size_t idx = 0; idx < numVals; idx++) {
		const uint32_t downscaleCX = uint32_t(double(cx) / vals[idx]) & 0xFFFFFFFC;
		const uint32_t downscaleCY = uint32_t(double(cy) / vals[idx]) & 0xFFFFFFFE;
		const QString res = QString::fromStdString(ResString(downscaleCX, downscaleCY));
		if (combo->findData(res) >= 0)
			continue;
		combo->addItem(res, res);
	}
}

/* The frame-rate list of a rendition's shape: the session's rate divided by an integer, from 1 up to 128
 * while the result stays at or above 5 fps. A divisor is the **only** mechanism by which an encoder runs
 * slower than the session (`obs_encoder_set_frame_rate_divisor`, and EncoderShapeFrameRateDivisor for the
 * multitrack path), so a rate that is not the session's rate divided by an integer is not deliverable and
 * is not in the list - which is why the pane adds the definition's own pair as an extra entry when a
 * fetched ladder row names one.
 *
 * The text is the rate for the eye (an integer when it is one, two decimals when it is not: 59.94/2 is
 * "29.97"); the data is the divisor, which is what the consumer applies. The advanced output's Stream and
 * Record FPS combos and the encoder-definition pane's shape row share this one loop. */
void AppendShapeFrameRateEntries(QComboBox *combo, double base_fps)
{
	if (base_fps <= 0.0)
		base_fps = 30.0;

	constexpr double min_fps = 5.0;
	constexpr uint32_t max_divisor = 128;

	for (uint32_t d = 1; d <= max_divisor; d++) {
		const double val = base_fps / (double)d;
		if (d > 1 && val < min_fps)
			break;
		QString text;
		if (qAbs(val - (double)qRound(val)) < 0.005)
			text = QString::number(qRound(val));
		else
			text = QString::number(val, 'f', 2);
		combo->addItem(text, (int)d);
	}
}

void OBSBasicSettings::LoadDownscaleFilters()
{
	QString downscaleFilter = ui->downscaleFilter->currentData().toString();
	if (downscaleFilter.isEmpty())
		downscaleFilter = config_get_string(main->Config(), "Video", "ScaleType");

	ui->downscaleFilter->clear();
	/* One comparison for the whole dialog (AGENTS 9.14): the file output's Rescale row and the encoder
	 * definition's shape row ask this same question of their own pair of sizes, and three notions of
	 * "matches" would be three sentences that can disagree beside each other. */
	if (ShapeSizeTextsMatchNoDownscale(ui->baseResolution->currentText(), ui->outputResolution->currentText())) {
		ui->downscaleFilter->setEnabled(false);
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Unavailable"),
					     downscaleFilter);
	} else {
		ui->downscaleFilter->setEnabled(true);
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Bilinear"),
					     QT_UTF8("bilinear"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Area"), QT_UTF8("area"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Bicubic"), QT_UTF8("bicubic"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Lanczos"), QT_UTF8("lanczos"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Blerp"), QT_UTF8("blerp"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.BilinearLowQuality"),
					     QT_UTF8("bilinear_lowres"));
		ui->downscaleFilter->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.IntegerArea"),
					     QT_UTF8("integer_area"));

		if (downscaleFilter == "bilinear")
			ui->downscaleFilter->setCurrentIndex(0);
		else if (downscaleFilter == "lanczos")
			ui->downscaleFilter->setCurrentIndex(3);
		else if (downscaleFilter == "area")
			ui->downscaleFilter->setCurrentIndex(1);
		else if (downscaleFilter == "blerp")
			ui->downscaleFilter->setCurrentIndex(4);
		else if (downscaleFilter == "bilinear_lowres")
			ui->downscaleFilter->setCurrentIndex(5);
		else if (downscaleFilter == "integer_area")
			ui->downscaleFilter->setCurrentIndex(6);
		else
			ui->downscaleFilter->setCurrentIndex(2);
	}
}

void OBSBasicSettings::LoadResolutionLists()
{
	uint32_t cx = config_get_uint(main->Config(), "Video", "BaseCX");
	uint32_t cy = config_get_uint(main->Config(), "Video", "BaseCY");
	uint32_t out_cx = config_get_uint(main->Config(), "Video", "OutputCX");
	uint32_t out_cy = config_get_uint(main->Config(), "Video", "OutputCY");

	ui->baseResolution->clear();

	auto addRes = [this](int cx, int cy) {
		QString res = ResString(cx, cy).c_str();
		if (ui->baseResolution->findText(res) == -1)
			ui->baseResolution->addItem(res);
	};

	for (QScreen *screen : QGuiApplication::screens()) {
		QSize as = screen->size();
		uint32_t as_width = as.width();
		uint32_t as_height = as.height();

		// Calculate physical screen resolution based on the virtual screen resolution
		// They might differ if scaling is enabled, e.g. for HiDPI screens
		as_width = round(as_width * screen->devicePixelRatio());
		as_height = round(as_height * screen->devicePixelRatio());

		addRes(as_width, as_height);
	}

	addRes(1920, 1080);
	addRes(1280, 720);

	string outputResString = ResString(out_cx, out_cy);

	ui->baseResolution->lineEdit()->setText(ResString(cx, cy).c_str());

	RecalcOutputResPixels(outputResString.c_str());
	ResetDownscales(cx, cy);

	ui->outputResolution->lineEdit()->setText(outputResString.c_str());

	std::tuple<int, int> aspect = aspect_ratio(cx, cy);

	ui->baseAspect->setText(
		QTStr("AspectRatio").arg(QString::number(std::get<0>(aspect)), QString::number(std::get<1>(aspect))));
}

static inline void LoadFPSCommon(OBSBasic *main, Ui::OBSBasicSettings *ui)
{
	const char *val = config_get_string(main->Config(), "Video", "FPSCommon");

	int idx = ui->fpsCommon->findText(val);
	if (idx == -1)
		idx = 4;
	ui->fpsCommon->setCurrentIndex(idx);
}

static inline void LoadFPSInteger(OBSBasic *main, Ui::OBSBasicSettings *ui)
{
	uint32_t val = config_get_uint(main->Config(), "Video", "FPSInt");
	ui->fpsInteger->setValue(val);
}

static inline void LoadFPSFraction(OBSBasic *main, Ui::OBSBasicSettings *ui)
{
	uint32_t num = config_get_uint(main->Config(), "Video", "FPSNum");
	uint32_t den = config_get_uint(main->Config(), "Video", "FPSDen");

	ui->fpsNumerator->setValue(num);
	ui->fpsDenominator->setValue(den);
}

void OBSBasicSettings::LoadFPSData()
{
	LoadFPSCommon(main, ui.get());
	LoadFPSInteger(main, ui.get());
	LoadFPSFraction(main, ui.get());

	uint32_t fpsType = config_get_uint(main->Config(), "Video", "FPSType");
	if (fpsType > 2)
		fpsType = 0;

	ui->fpsType->setCurrentIndex(fpsType);
	ui->fpsTypes->setCurrentIndex(fpsType);
}

double OBSBasicSettings::GetBaseFpsFromConfig() const
{
	uint32_t fpsType = config_get_uint(main->Config(), "Video", "FPSType");
	if (fpsType == 0) {
		const char *val = config_get_string(main->Config(), "Video", "FPSCommon");
		double fps = val ? QString::fromUtf8(val).toDouble() : 0.0;
		return fps > 0.0 ? fps : 30.0;
	} else if (fpsType == 1) {
		uint32_t val = config_get_uint(main->Config(), "Video", "FPSInt");
		return val > 0 ? (double)val : 30.0;
	} else {
		uint32_t num = config_get_uint(main->Config(), "Video", "FPSNum");
		uint32_t den = config_get_uint(main->Config(), "Video", "FPSDen");
		return den > 0 ? (double)num / (double)den : 30.0;
	}
}

double OBSBasicSettings::GetBaseFpsFromWidgets() const
{
	int fpsType = ui->fpsType->currentIndex();
	if (fpsType == 0) {
		double fps = ui->fpsCommon->currentText().toDouble();
		return fps > 0.0 ? fps : 30.0;
	} else if (fpsType == 1) {
		uint32_t val = ui->fpsInteger->value();
		return val > 0 ? (double)val : 30.0;
	} else {
		uint32_t num = ui->fpsNumerator->value();
		uint32_t den = ui->fpsDenominator->value();
		return den > 0 ? (double)num / (double)den : 30.0;
	}
}

void OBSBasicSettings::PopulateOutputFpsDropdowns(double base_fps)
{
	/* Nothing to populate. advOutStreamFps and advOutRecFps are hidden legacy combos whose [AdvOut]
	 * divisors are read by nothing (EncoderShapeSource in EncoderPool.hpp), so the definition pane's
	 * shape row - EncoderShapeFrameRateEntries, which calls the same AppendShapeFrameRateEntries - is the
	 * only frame-rate list this build offers. The slot stays because the frame-rate change handlers all
	 * call it; nothing consumes the rate they pass now. */
	(void)base_fps;
}

void OBSBasicSettings::LoadVideoSettings()
{
	loading = true;

	if (obs_video_active()) {
		ui->videoMsg->setText(QTStr("Basic.Settings.Video.CurrentlyActive"));
	}

	LoadResolutionLists();
	LoadFPSData();
	LoadDownscaleFilters();

	loading = false;
}

static inline bool IsSurround(const char *speakers)
{
	static const char *surroundLayouts[] = {"2.1", "4.0", "4.1", "5.1", "7.1", nullptr};

	if (!speakers || !*speakers)
		return false;

	const char **curLayout = surroundLayouts;
	for (; *curLayout; ++curLayout) {
		if (strcmp(*curLayout, speakers) == 0) {
			return true;
		}
	}

	return false;
}

static inline QString makeFormatToolTip()
{
	static const char *format_list[][2] = {
		{"CCYY", "FilenameFormatting.TT.CCYY"}, {"YY", "FilenameFormatting.TT.YY"},
		{"MM", "FilenameFormatting.TT.MM"},     {"DD", "FilenameFormatting.TT.DD"},
		{"hh", "FilenameFormatting.TT.hh"},     {"mm", "FilenameFormatting.TT.mm"},
		{"ss", "FilenameFormatting.TT.ss"},     {"%", "FilenameFormatting.TT.Percent"},
		{"a", "FilenameFormatting.TT.a"},       {"A", "FilenameFormatting.TT.A"},
		{"b", "FilenameFormatting.TT.b"},       {"B", "FilenameFormatting.TT.B"},
		{"d", "FilenameFormatting.TT.d"},       {"H", "FilenameFormatting.TT.H"},
		{"I", "FilenameFormatting.TT.I"},       {"m", "FilenameFormatting.TT.m"},
		{"M", "FilenameFormatting.TT.M"},       {"p", "FilenameFormatting.TT.p"},
		{"s", "FilenameFormatting.TT.s"},       {"S", "FilenameFormatting.TT.S"},
		{"y", "FilenameFormatting.TT.y"},       {"Y", "FilenameFormatting.TT.Y"},
		{"z", "FilenameFormatting.TT.z"},       {"Z", "FilenameFormatting.TT.Z"},
		{"FPS", "FilenameFormatting.TT.FPS"},   {"CRES", "FilenameFormatting.TT.CRES"},
		{"ORES", "FilenameFormatting.TT.ORES"}, {"VF", "FilenameFormatting.TT.VF"},
	};

	QString html = "<table>";

	for (auto f : format_list) {
		html += "<tr><th align='left'>%";
		html += f[0];
		html += "</th><td>";
		html += QTStr(f[1]);
		html += "</td></tr>";
	}

	html += "</table>";
	return html;
}

void OBSBasicSettings::LoadAdvOutputStreamingSettings()
{
	int trackIndex = config_get_int(main->Config(), "AdvOut", "TrackIndex");
	int audioMixes = config_get_int(main->Config(), "AdvOut", "StreamMultiTrackAudioMixes");

	QStringList specList = QTStr("FilenameFormatting.completer").split(QRegularExpression("\n"));
	QCompleter *specCompleter = new QCompleter(specList);
	specCompleter->setCaseSensitivity(Qt::CaseSensitive);
	specCompleter->setFilterMode(Qt::MatchContains);
	ui->filenameFormatting->setCompleter(specCompleter);
	ui->filenameFormatting->setToolTip(makeFormatToolTip());

	switch (trackIndex) {
	case 1:
		ui->advOutTrack1->setChecked(true);
		break;
	case 2:
		ui->advOutTrack2->setChecked(true);
		break;
	case 3:
		ui->advOutTrack3->setChecked(true);
		break;
	case 4:
		ui->advOutTrack4->setChecked(true);
		break;
	case 5:
		ui->advOutTrack5->setChecked(true);
		break;
	case 6:
		ui->advOutTrack6->setChecked(true);
		break;
	}
	ui->advOutMultiTrack1->setChecked(audioMixes & (1 << 0));
	ui->advOutMultiTrack2->setChecked(audioMixes & (1 << 1));
	ui->advOutMultiTrack3->setChecked(audioMixes & (1 << 2));
	ui->advOutMultiTrack4->setChecked(audioMixes & (1 << 3));
	ui->advOutMultiTrack5->setChecked(audioMixes & (1 << 4));
	ui->advOutMultiTrack6->setChecked(audioMixes & (1 << 5));

	const char *protocol = obs_service_get_protocol(main->GetService());
	/* The checklist is profile-wide and the endpoints are not, so the rule is answered for every
	 * endpoint in play: the app's own service, plus each destination's. A page that hides the multi-mix
	 * list because the profile's endpoint is WHIP blocks the user's RTMP destination - a control they
	 * cannot reach is not a setting, and tracks are the endpoint's own support, not the GoLive API's
	 * (AGENTS 9.2, 3e). A destination whose endpoint carries one mix says so on its card. */
	bool multiTrackCapable = AllowsMultiTrack(protocol);
	if (!multiTrackCapable) {
		auto &dests = main->Destinations();
		for (const auto &dest : dests.destinations()) {
			if (dest.enabled && dests.allowsMultiTrackAudio(dest.id)) {
				multiTrackCapable = true;
				break;
			}
		}
	}
	SwapMultiTrack(multiTrackCapable);
}

/* Every encoder property form of this dialog is built through CreateEncoderPropertyView below, so the app's
 * rule about which of a codec's own controls it offers is applied in this one place rather than at each call
 * site (AGENTS 9.2: a field the card does not render is a field the user cannot set - which also means a
 * field must not be rendered when nothing consumes its value; the encoder-definition form, the destination
 * card's ladder-override forms and the advanced stream/record panes all answer through here).
 *
 * The callback has the same shape as obs_get_encoder_properties(), which is what OBSPropertiesView calls on
 * reload - taking the fetch over is therefore the whole hook, and a form cannot be built around it. */
static obs_properties_t *EncoderFormProperties(void *param)
{
	const char *encoder = static_cast<const char *>(param);
	obs_properties_t *props = obs_get_encoder_properties(encoder);

	EncoderPool::pruneRetiredAudioProperties(props, encoder);

	/* The codec's two typed headroom numbers, out of **every** encoder form this dialog builds -
	 * which is the point of doing it here rather than at one call site: the definition pane, both
	 * property views on a destination card and the advanced Streaming/Recording panes all reach the
	 * plugin through this callback, so the pair cannot survive on the one surface whose row was
	 * forgotten. What replaces them is CreateEncoderHeadroomRow, and it writes the same two keys. */
	EncoderPool::pruneHeadroomProperties(props, encoder);

	return props;
}

OBSPropertiesView *OBSBasicSettings::CreateEncoderPropertyView(const char *encoder, const char *path, bool changed)
{
	OBSDataAutoRelease settings = obs_encoder_defaults(encoder);
	OBSPropertiesView *view;

	if (path) {
		const OBSBasic *basic = OBSBasic::Get();
		const OBSProfile &currentProfile = basic->GetCurrentProfile();

		const std::filesystem::path jsonFilePath = currentProfile.path / std::filesystem::u8path(path);

		if (!jsonFilePath.empty()) {
			obs_data_t *data = obs_data_create_from_json_file_safe(jsonFilePath.u8string().c_str(), "bak");
			obs_data_apply(settings, data);
			obs_data_release(data);
		}
	}

	view = new OBSPropertiesView(settings.Get(), encoder, (PropertiesReloadCallback)EncoderFormProperties, 170);
	view->setFrameShape(QFrame::NoFrame);
	view->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
	view->setProperty("changed", QVariant(changed));
	view->setScrolling(false);
	QObject::connect(view, &OBSPropertiesView::Changed, this, &OBSBasicSettings::OutputsChanged);

	return view;
}

OBSPropertiesView *OBSBasicSettings::CreateEncoderPropertyView(const char *encoder, obs_data_t *settings, bool changed)
{
	OBSDataAutoRelease defaults = obs_encoder_defaults(encoder);
	if (settings)
		obs_data_apply(defaults, settings);

	auto view =
		new OBSPropertiesView(defaults.Get(), encoder, (PropertiesReloadCallback)EncoderFormProperties, 170);
	view->setFrameShape(QFrame::NoFrame);
	view->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
	view->setProperty("changed", QVariant(changed));
	view->setScrolling(false);
	QObject::connect(view, &OBSPropertiesView::Changed, this, &OBSBasicSettings::OutputsChanged);

	return view;
}

namespace {

/* A picture the encoder may be switched to while it runs, in the shape the headroom box offers it. */
struct HeadroomRendition {
	uint32_t width;
	uint32_t height;
};

/* The sizes the box lists, biggest first: the eight asked for on 2026-12-12 ("populate the entries below from
 * 8k downwards"), 8K down to 640x360. They are a convenience now and no longer a fence - the box is editable, so
 * a size the list does not carry is typed rather than hunted for in a hand-made file. What stays retired is the
 * codec's TWO numbers: one box cannot end up with a width and no height, which is the unusable half-reservation
 * the closed list was built to make untypeable, and it is still untypeable because there is one field to
 * mistype and a validator that will not take a size without both halves.
 *
 * The running canvas is deliberately NOT added to the list any more. The head entry now promises "the highest
 * configured resolution of this video track", which is exactly what the canvas entry said, so keeping both
 * offered one state twice - and it made the number of rows in this list a fact about the machine rather than
 * about the app (AGENTS 9.9), which is what a gate must never have to guess. */
const HeadroomRendition headroom_renditions[] = {
	{7680, 4320}, {5120, 2880}, {3840, 2160}, {2560, 1440}, {1920, 1080}, {1280, 720}, {960, 540}, {640, 360},
};

/* The codec's own ceiling: obs_properties_add_int(props, "max_encode_width", ..., 0, 16384, 2) in
 * plugins/obs-nvenc/nvenc-properties.c - the same bound EncoderShapeWriteResizeHeadroom respects, for the same
 * reason. Past it the driver has no buffers for the picture the number promises and the session dies at init, so
 * the row refuses the write and says so rather than storing a value OBS cannot keep (AGENTS 9.14). */
constexpr uint32_t headroom_ceiling = 16384;

/* The headroom box's own field, for the one behaviour it has to add: the FIRST click shows the list.
 *
 * A plain editable QComboBox does the opposite - the press lands in the field, and the list opens only from its
 * arrow - which asks a person to know the sizes before they have looked at them. The ask of 2026-12-13 was the
 * natural order instead: "with the first click the drop down list", and after a pick "you are in the field and
 * can edit it". So a press from someone who does not yet hold the keyboard opens the popup and is eaten, and the
 * next press - with the keyboard already in the field, which is what picking a row hands over - is the ordinary
 * one. Without that second half of the rule the field could never be clicked into at all, and a box that cannot
 * place a cursor cannot edit one digit.
 *
 * The combo is read from the parent rather than captured: the row is rebuilt on every layout pass, and
 * setLineEdit() reparents this widget under the combo that owns it, so the parent IS the owner here and can never
 * be a pointer to a box that was replaced underneath it. */
class HeadroomField : public QLineEdit {
public:
	using QLineEdit::QLineEdit;

protected:
	void mousePressEvent(QMouseEvent *event) override
	{
		QComboBox *box = qobject_cast<QComboBox *>(parentWidget());
		/* "Is the list already up" is asked of the popup view: this Qt's QComboBox carries no
		 * isPopupVisible() (read off the deployed header rather than trusted from memory - the first version of
		 * this line assumed the newer API and the compile is what said so). */
		QAbstractItemView *list = box ? box->view() : nullptr;
		/* And the view does not exist until the box has shown a popup once, so a null view IS "not open" -
		 * reading it as "open" is why the first click did nothing at all on a box nobody had opened yet
		 * (measured 2026-12-13: first_click_opened=no on the gate's own reading). */
		const bool popupUp = list && list->isVisible();
		/* Every press answers for itself: a visit that ends between the press and its release (the window
		 * lost activation, the pointer left the row) must not leave a list owed to nobody. */
		openOnRelease = false;
		if (box && event->button() == Qt::LeftButton && !openedOnce && !hasFocus() && !popupUp) {
			/* The decision is taken here, while the press still knows what the visit looked like; the OPENING of the
			* list belongs to the release below. A list shown while the button is still DOWN is placed with its current
			 * row under the cursor, and the release of that very click then belongs to the list - so one click both
				 * opened the list and chose the size under the pointer. The (auto) mark vanished and the keyboard went with
				 * the dismissed popup (the report of 2026-12-13: "auto vanished and the focus of the box too"): a widget may
				 * not open a popup from inside its own press handler - opening a list and picking a row are two gestures. */
			/* The base handler, at the bottom of this function, runs FIRST and ALWAYS: QLineEdit::mousePressEvent is the
			* handler that takes the keyboard (its handleMousePress calls setFocus) and places the cursor, so swallowing
			* the press to open a list left a field the person could not type into - the first click focused nothing. */
			openOnRelease = true; /* the release, below, is where the list opens - never inside a press */
			/* Armed is not the same as delivered, and the gate has to be able to tell the two apart. */
			setProperty("propHeadroomOpenArmed", property("propHeadroomOpenArmed").toInt() + 1);
		}
		QLineEdit::mousePressEvent(event);
		/* The gate's witness, and a CODE fact rather than a desktop one: whether the popup then became visible
		 * is a reading a run that never raises its window cannot make (AGENTS 9.10), so this counts the half
		 * the widget itself controls - that its own class let the line edit see the press. */
		setProperty("propHeadroomPressHandled", property("propHeadroomPressHandled").toInt() + 1);
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		/* The click, not the press, is the gesture a person perceives, so this is where the promise "with the
		 * first click the drop down list" is kept - and it is kept with NO button held. Qt then has no release
		 * of an earlier gesture left to hand to the list, the row that came up under the cursor stays
		 * unchosen, and the keyboard the base press handler already took stays with the field the list is
		 * attached to. Doing this in the press is what cost both, and the gate clicks the field to prove it. */
		const bool open = openOnRelease;
		/* The two counters that separate the halves of a click for the gate: did the release reach this widget
		 * at all (a synthetic gesture can deliver the press and lose the release), and did it reach it with a
		 * list still owed? Without them, "the field decided not to open" and "the click never happened" are
		 * the same reading - and only one of them is a bug in the field. */
		setProperty("propHeadroomReleaseSeen", property("propHeadroomReleaseSeen").toInt() + 1);
		setProperty("propHeadroomReleaseArmed", open ? 1 : 0);
		openOnRelease = false;
		QLineEdit::mouseReleaseEvent(event);
		if (!open)
			return;
		if (QComboBox *box = qobject_cast<QComboBox *>(parentWidget())) {
			openedOnce =
				true; /* of this visit: the next press places a cursor, as any ordinary press does */
			setProperty("propHeadroomOpenedOnClick", property("propHeadroomOpenedOnClick").toInt() + 1);
			box->showPopup();
		}
	}

	void focusOutEvent(QFocusEvent *event) override
	{
		/* Handing the keyboard over ends the visit: the next time the field is reached from outside, the
		 * first click is again the look-at-the-list click. */
		openedOnce = false;
		openOnRelease =
			false; /* a visit can end between the press and its release; nothing is owed to it then */
		QLineEdit::focusOutEvent(event);
	}

private:
	/* The rule is the FIRST click, not every click: a field that opened its list on each press could never be
	 * clicked into, so a person could not place a cursor to correct one digit. Once this visit has looked at
	 * the list, presses behave the ordinary Qt way. */
	bool openedOnce = false;
	/* The press decides and the release performs, because a popup opened while the button is still down takes
	 * that release as a pick on whatever row Qt aligned under the cursor. */
	bool openOnRelease = false;
};

/* The (auto) mark, and the one thing it may never do: change the row's geometry.
 *
 * The first version was a plain QLabel the row hid and showed, and that is what broke the row under the fingers.
 * A person arrowing through the list, or typing a size the list already holds, moves the row from "this number is
 * OBS's" to "this number is mine" - which hid the label, and hiding a widget invalidates its layout: the grid
 * column the mark occupied collapsed, the combo was resized, and Qt dismisses a QComboBox popup the moment its
 * combo moves or changes size, taking the keyboard with it. The report of 2026-12-13 named the symptom exactly:
 * "as soon as you type or try to use the drop down the auto disappears causing the UI to rebuild making the drop
 * down and field losing focus". A mark that moves the control it labels is not a mark - it is a defect with a
 * label on it, and it prices itself at the exact moment the person is mid-gesture.
 *
 * So this widget takes its geometry ONCE, from its own text, and keeps it for life: nothing here calls
 * setVisible() or setText() after construction, and the shown/hidden state is a flag that paintEvent honours. The
 * rect stays occupied, so the column keeps its width and the combo never moves; the pixels come and go with a
 * repaint, which is the only kind of change a widget may make under an open popup. (AGENTS 9.18 read the same
 * wall from the other side: an explicit size beats every policy - here it is an explicit fixed size, held by the
 * widget that has to survive the restatement rather than by the consumer that triggers it.)
 *
 * The state is published as a property, which is the channel the probe reads (AGENTS 8 rule 2): isVisible() is
 * now permanently true - that IS the fix - so `mark_shown=` carries the state and `mark_in_layout=` is the proof
 * that nothing hid it. Painting nothing rather than hiding keeps the vacated rect the colour of the row around it:
 * Qt still fills the background of a widget that does not claim opacity, which is what an empty label looked like
 * when it was hidden by setVisible. */
class HeadroomMark : public QLabel {
public:
	explicit HeadroomMark(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent)
	{
		const QSize footprint = sizeHint(); /* the text is set, so this hint IS the mark */
		setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
		setMinimumSize(footprint);
		setMaximumSize(footprint);
		/* It sits beside a field whose whole job is to be clicked; a press that landed on the mark would
		 * otherwise be eaten by a label that does nothing. */
		setAttribute(Qt::WA_TransparentForMouseEvents, true);
		/* Construction is not a transition (AGENTS 9.19): the row's state writer decides whether the mark
		 * is up, and it starts down because the head entry has not been read yet. */
		setProperty("propHeadroomMarkShown", false);
	}

	void setMarkShown(bool shown)
	{
		if (markShown() == shown)
			return; /* the same state is not a change: not even a repaint is owed */
		setProperty("propHeadroomMarkShown", shown);
		update();
	}

	bool markShown() const { return property("propHeadroomMarkShown").toBool(); }

protected:
	void paintEvent(QPaintEvent *event) override
	{
		if (!markShown()) {
			event->accept(); /* no pixels: the footprint stays, the text goes */
			return;
		}
		QLabel::paintEvent(event);
	}
};

/* The row itself, built fresh by the form on every layout pass (OBSPropertiesView::AddConsumerRow) - see
 * OBSBasicSettings::InstallEncoderHeadroomRow for who asks for it and where it lands. Rebuilding it is free
 * because it holds no state of its own: the pick is read from the view's settings object each time, which is
 * also the object the plugin's own widgets write and the surface above persists. */
QWidget *BuildEncoderHeadroomRow(OBSPropertiesView *view, const QString &objectName,
				 const std::function<QSize()> &trackFloor,
				 const std::shared_ptr<EncoderHeadroomRowHandle> &handle)
{
	/* The one object this surface persists: the view holds it, and every staging path already reads
	 * it - the card copies its JSON into the definition, the advanced panes save it to
	 * streamEncoder.json / recordEncoder.json, the pool pane stages it on Apply. Writing anywhere
	 * else would make this the one control on the page whose edit is remembered differently
	 * (AGENTS 9.14), and reading a second copy would let the box and the encode drift. */
	obs_data_t *settings = view->GetSettings();

	uint32_t storedW = 0;
	uint32_t storedH = 0;
	EncoderPool::readHeadroom(settings, storedW, storedH);

	/* The largest picture this encode can be asked to run: what OBS has buffers for while the box sits on its
	 * head entry, and the size a smaller buffer is measured against - so a pick under it is named instead of
	 * quietly raised (AGENTS 9.14: a request that cannot be honoured is spoken).
	 *
	 * It comes from the consumer's provider, which reads the STAGED definition (AGENTS 9.1: the value lives at
	 * the scope the UI exposes it, and a card that read the saved one would drift against the fields the
	 * person is editing). A surface with no definition - the profile's two encoder panes - leaves the provider
	 * empty and gets the frame the pipeline produces, which is the only picture that encode can run. Either
	 * way the arithmetic is EncoderShapeResizeHeadroomFloor's, the one the create path reserves with. */
	auto floorSize = [trackFloor]() {
		QSize floor = trackFloor ? trackFloor() : EncoderShapeResizeHeadroomFloor(nullptr);
		if (floor.isEmpty()) {
			/* No mix to ask (a form built while the video thread has no output yet): fall back to the
			 * canvas base, the number this row compared itself against before the pair was published. */
			struct obs_video_info ovi;
			if (obs_get_video_info(&ovi))
				floor = QSize(static_cast<int>(ovi.base_width), static_cast<int>(ovi.base_height));
		}
		return floor;
	};

	auto *box = new QWidget;
	box->setObjectName(objectName + QStringLiteral("Box"));

	auto *grid = new QGridLayout(box);
	grid->setContentsMargins(0, 0, 0, 0);
	grid->setHorizontalSpacing(10);
	grid->setVerticalSpacing(2);

	auto *label = new QLabel(QTStr("Basic.Settings.Output.Encoder.Headroom"));
	label->setObjectName(objectName + QStringLiteral("Label"));

	auto *combo = new QComboBox;
	combo->setObjectName(objectName);
	/* Typable, like the box the Rescale output resolution uses (advOutFFRescale): the list carries the sizes
	 * anyone would reach for, the keyboard carries the one picture this encode actually wants.
	 *
	 * setEditable() belongs here, at construction. RecreateOutputResolutionWidget() has to tear a combo down
	 * and build a new one to make it editable, because setEditable() on a widget OBS's stylesheet has already
	 * polished leaves an unstyled line edit; a row the form builds and only then shows is the other case - the
	 * one advOutFFRescale itself ships, whose editable=true arrives from setupUi.
	 *
	 * NoInsert, because a typed value is a commit and not an entry: a list that grew on every Enter is one
	 * control holding two lists again (AGENTS 9.11). */
	combo->setEditable(true);
	combo->setInsertPolicy(QComboBox::NoInsert);
	combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	combo->setMinimumContentsLength(9);
	combo->setMinimumWidth(0); /* the column's budget is the consumer's, not the list's (AGENTS 9.18) */
	combo->setToolTip(QTStr("Basic.Settings.Output.Encoder.Headroom.ToolTip"));

	/* The field is this row's own widget rather than the anonymous one QComboBox builds for itself, because
	 * the click behaviour the user asked for lives on the field (see HeadroomField) and setLineEdit() is the
	 * documented place to put one. The combo takes ownership, so it dies with the row it belongs to.
	 *
	 * The very pattern the two resolution boxes on the Video page give their line edits, so the half of a size
	 * that cannot be typed is the half that cannot be stored - the defect the pair of number boxes used to
	 * ship. Parented to the COMBO and not to the dialog: this row is rebuilt on every layout pass, and a
	 * validator owned by the dialog would accumulate one per rebuild - the exit counter of AGENTS 9.17 counts
	 * precisely that shape of mistake. */
	auto *field = new HeadroomField(combo);
	combo->setLineEdit(field);
	field->setValidator(
		new QRegularExpressionValidator(QRegularExpression(QStringLiteral("\\d{1,5}x\\d{1,5}")), combo));

	/* Named, so the box the fingers write into is reachable: the probe's type:/text:/focus: verbs resolve a
	 * QLineEdit by object name and a QComboBox hands out an anonymous line edit (AGENTS 8 rule 4 - a widget a
	 * case cannot name is a widget a case cannot drive, only admire). */
	field->setObjectName(objectName + QStringLiteral("Edit"));

	auto *note = new QLabel;
	note->setObjectName(objectName + QStringLiteral("Note"));
	note->setWordWrap(true);

	/* The mark that says "this number is OBS's, not yours". It sits BESIDE the field rather than inside it
	 * because this Qt's QLineEdit offers no prefix or suffix (checked against the deployed headers), and the
	 * other choice - writing the sentence into the field - is exactly what the ask of 2026-12-13 retired: the
	 * editable string holds a size and nothing else. It is a HeadroomMark rather than a QLabel because the
	 * row's restatements must not be able to move the combo: see that class for the gesture it fixes. */
	auto *mark = new HeadroomMark(QTStr("Basic.Settings.Output.Encoder.Headroom.AutoMark"));
	mark->setObjectName(objectName + QStringLiteral("Mark"));

	combo->blockSignals(true); /* populating is not an edit: it must not stage anything (AGENTS 9.19) */
	const QString autoText = QTStr("Basic.Settings.Output.Encoder.Headroom.Auto");
	combo->addItem(autoText, QSize(0, 0));

	qsizetype selectedIndex = 0; /* 0 = the head entry: OBS sizes the buffers itself */
	for (const HeadroomRendition &rendition : headroom_renditions) {
		const QSize size(static_cast<int>(rendition.width), static_cast<int>(rendition.height));
		combo->addItem(QStringLiteral("%1x%2").arg(rendition.width).arg(rendition.height), size);
		if (size.width() == static_cast<int>(storedW) && size.height() == static_cast<int>(storedH))
			selectedIndex = combo->count() - 1;
	}

	/* A stored pair the list does not hold stays reachable, and says what it is. The file is the
	 * interface between runs, sessions and hand-edits - and, now that the box takes a keyboard, between
	 * the size a person meant to type and the one they finished typing. A value that simply vanished from
	 * the box would be one the user can neither see nor clear (9.11's shape, arriving from the other side);
	 * the marker travels with it because an unmarked row would offer one number twice, once as a rendition and
	 * once as whatever the file carried. */
	if (storedW && storedH && selectedIndex == 0) {
		combo->addItem(QTStr("Basic.Settings.Output.Encoder.Headroom.Stored").arg(storedW).arg(storedH),
			       QSize(static_cast<int>(storedW), static_cast<int>(storedH)));
		selectedIndex = combo->count() - 1;
	}
	combo->setCurrentIndex(static_cast<int>(selectedIndex));
	combo->blockSignals(false);

	/* The pair this row has COMMITTED, recorded on the row itself. A reader must be able to ask what is in
	 * force rather than what the box is showing mid-keystroke: on a typed value there is no item behind the
	 * words, and the probe's channel has to be the row's own state, not a guess from its index (AGENTS 8
	 * rule 2 - a green over a channel the widget does not answer on measures nothing). */
	box->setProperty("propHeadroomW", storedW);
	box->setProperty("propHeadroomH", storedH);

	auto restateNote = [settings, note, field, box, floorSize](const QString &refusal) {
		/* The row's two sentences about the value in force, written together so they cannot disagree: the
		 * line under the box, and the tooltip on the field.
		 *
		 * Three kinds of thing get said. A refusal - a size that cannot be one at all, or one past what
		 * the codec accepts. The clamp warning: a size below what this track already runs reserves nothing
		 * (AGENTS 9.14: a request that cannot be honoured is spoken, and a silent clamp teaches the person
		 * the number is decorative). And the reservation itself, which is what the head entry promises and
		 * what the field therefore carries as a number instead of as the sentence - the ask of 2026-12-13:
		 * "display the actual resolution that gets used as maximum".
		 *
		 * It reads the pair back out of the settings instead of asking the combo, because after a typed
		 * value there is no item behind the words - the box can be showing 4096x2160 while its index
		 * still sits on some entry, and a sentence computed from currentData() would describe a
		 * picture nobody chose. */
		const QSize floor = floorSize();
		const uint32_t floorW = static_cast<uint32_t>(qMax(0, floor.width()));
		const uint32_t floorH = static_cast<uint32_t>(qMax(0, floor.height()));
		/* Recorded on the row for the probe to read: the number the row is displaying as OBS's own. A gate
		 * can then hold the digits in the field against the pair that produced them instead of believing a
		 * sentence the row prints about its own intent (AGENTS 8 rule 2, 9.14). */
		box->setProperty("propHeadroomFloorW", floorW);
		box->setProperty("propHeadroomFloorH", floorH);

		uint32_t w = 0;
		uint32_t h = 0;
		EncoderPool::readHeadroom(settings, w, h);

		if (!refusal.isEmpty()) {
			note->setText(refusal);
		} else if (w == 0 || h == 0) {
			note->setText(QString()); /* OBS decides, and the tooltip says what that is */
		} else {
			const bool under = (floorW || floorH) && (w < floorW || h < floorH);
			note->setText(under ? QTStr("Basic.Settings.Output.Encoder.Headroom.Below")
						      .arg(floorW)
						      .arg(floorH)
						      .arg(w)
						      .arg(h)
					    : QString());
		}

		/* The pair the codec will actually be created with, half by half, exactly as the create path maxes
		 * the two sources: a buffer below the track's own picture is not a smaller reservation, it is no
		 * reservation. Saying the number is the difference between a field the user trusts and one they
		 * learn to ignore (AGENTS 9.14). */
		const uint32_t effW = w > floorW ? w : floorW;
		const uint32_t effH = h > floorH ? h : floorH;
		if (w == 0 || h == 0) {
			field->setToolTip(floorW || floorH
						  ? QTStr("Basic.Settings.Output.Encoder.Headroom.AutoTip")
							    .arg(QStringLiteral("%1x%2").arg(floorW).arg(floorH))
						  : QTStr("Basic.Settings.Output.Encoder.Headroom.ToolTip"));
		} else {
			field->setToolTip(QTStr("Basic.Settings.Output.Encoder.Headroom.EffectiveTip")
						  .arg(QStringLiteral("%1x%2").arg(effW).arg(effH))
						  .arg(QStringLiteral("%1x%2").arg(w).arg(h)));
		}
	};

	/* The one write path, for every way a value arrives, and idempotent: the same pair reached by a second
	 * signal is not an edit, so it neither rewrites the settings nor claims work nobody did - the panes light
	 * their "uncommitted" flag off exactly this signal (AGENTS 9.12). */
	auto commit = [settings, view, box](uint32_t w, uint32_t h) {
		uint32_t curW = 0;
		uint32_t curH = 0;
		EncoderPool::readHeadroom(settings, curW, curH);
		if (curW == w && curH == h) {
			return;
		}
		EncoderPool::writeHeadroom(settings, w, h);
		/* The form's own changed path - the same signal the codec's widgets fire - so the staging, the
		 * "settings changed" annotation and the Apply that writes the profile treat this edit exactly like
		 * any other field of the form. In place: nothing here may rebuild the region the row lives in
		 * (AGENTS 9.12). */
		box->setProperty("propHeadroomW", w);
		box->setProperty("propHeadroomH", h);
		view->SignalChanged();
	};
	/* Text is the source, not the index: a typed size has no item behind it, and a pick writes its own words
	 * into the line edit - with ONE question asked first, and it is not "what do the digits say" but "did the
	 * fingers put them there". */
	auto commitText = [combo, box, restateNote, commit](const QString &raw, bool apply = true) {
		/* The head entry displays the number the ROW computed - the resolution OBS reserves for itself -
		 * and a number the row produced is not a claim the person made. Without this question, picking the
		 * head entry and then clicking away would parse the derived size and write it as an explicit
		 * reservation: the encode would run exactly the way it would have anyway, and the file would say a
		 * person chose the pair. Only a keystroke makes the text theirs (QLineEdit::textEdited, which Qt
		 * does not emit for a programmatic setText), and only picking a row hands it back to the list.
		 * The answer lives on the row as `propHeadroomTyped`, so the probe reads the cell this code
		 * decides on rather than a second opinion about it (AGENTS 9.1). */
		if (!box->property("propHeadroomTyped").toBool() && combo->currentIndex() == 0) {
			if (apply) {
				commit(0, 0);
			}
			restateNote(QString());
			return;
		}
		const QString text = raw.trimmed();
		if (text.isEmpty()) {
			commit(0, 0);
			restateNote(QString());
			return;
		}
		const int at = combo->findText(text, Qt::MatchFixedString);
		/* A text the list holds - the head entry, a rendition, or the marked pair the file carried in - commits
		 * the size the ITEM records rather than a parse of its words. That distinction is what makes Enter
		 * honest on "2560x1600 (the value stored here)": it keeps that reservation instead of scolding the
		 * user for a size that was never mistyped. */
		if (at >= 0) {
			const QSize pick = combo->itemData(at).toSize();
			if (!apply) {
				restateNote(QString());
				return;
			}
			commit(static_cast<uint32_t>(qMax(0, pick.width())),
			       static_cast<uint32_t>(qMax(0, pick.height())));
			restateNote(QString());
			return;
		}
		static const QRegularExpression sizeRx(
			QRegularExpression::anchoredPattern(QStringLiteral("([0-9]{1,5})x([0-9]{1,5})")));
		const QRegularExpressionMatch match = sizeRx.match(text);
		/* The box keeps what the fingers wrote - the next keystroke may finish the size - and the stored
		 * pair is untouched: a half-typed size must never become a half-set reservation, which is the one
		 * thing this row exists to make impossible. */
		if (!match.hasMatch()) {
			QString probe = text;
			int vpos = 0;
			const bool unfinished = combo->lineEdit()->validator() &&
						combo->lineEdit()->validator()->validate(probe, vpos) ==
							QValidator::Intermediate;
			if (!apply && unfinished) {
				restateNote(QString());
				return;
			}
			restateNote(QTStr("Basic.Settings.Output.Encoder.Headroom.BadSize"));
			return;
		}
		const uint32_t w = match.captured(1).toUInt();
		const uint32_t h = match.captured(2).toUInt();
		if (w > headroom_ceiling || h > headroom_ceiling) {
			restateNote(QTStr("Basic.Settings.Output.Encoder.Headroom.TooBig").arg(headroom_ceiling));
			return;
		}
		/* One half at zero reserves nothing, which IS the head entry - readHeadroom says so and the plugin
		 * treats a zero pair as "not specified" (nvenc.c) - so it is a state, not a mistake to warn about. */
		if (w == 0 || h == 0) {
			commit(0, 0);
			restateNote(QString());
			return;
		}
		if (apply) {
			commit(w, h);
		}
		restateNote(QString());
	};
	/* What the field shows, in the two states it can be in. The head entry carries the number OBS derives -
	 * with a mark beside it, because a figure the app chose has to look different from a size the person chose
	 * or the row would be a field that lies about who wrote it - and every other entry carries the size it
	 * names, in the field's own digits while the list keeps its words. That split is the ask of 2026-12-13: the
	 * sentence belongs to the list, the number belongs to the field. */
	auto showDerived = [field, mark, box, floorSize]() {
		const QSize floor = floorSize();
		if (floor.isEmpty()) {
			/* Nothing is compositing to measure: then, and only then, the entry's own words are the
			 * honest thing to show - a 0x0 would read as a size somebody typed. */
			field->setText(QTStr("Basic.Settings.Output.Encoder.Headroom.Auto"));
		} else {
			field->setText(QStringLiteral("%1x%2")
					       .arg(static_cast<int>(floor.width()))
					       .arg(static_cast<int>(floor.height())));
		}
		mark->setMarkShown(true);
		field->setCursorPosition(0); /* the size reads from its left edge, where the number begins */
		box->setProperty("propHeadroomTyped", false);
	};
	auto showChosen = [field, mark, box](const QSize &size) {
		field->setText(QStringLiteral("%1x%2").arg(size.width()).arg(size.height()));
		mark->setMarkShown(false);
		field->deselect();
		box->setProperty("propHeadroomTyped", false);
	};
	/* A pick: the list chose, so the digits are the list's again, and the keyboard moves into the field with
	 * the whole size selected - "if you click a resolution you are in the field and can edit it" (the ask of
	 * 2026-12-13). FromMouse separates the gestures: an Enter on typed text activates with NO item (-1), which
	 * is a value and not a pick, and must not be answered by overwriting what the fingers just wrote. The
	 * programmatic path (the probe, the arrow keys) restates without taking the keyboard. */
	auto restated = [combo, field, mark, box, showDerived, showChosen](int index, bool fromMouse) {
		if (index < 0)
			return;
		box->setProperty("propHeadroomTyped", false);
		if (index == 0) {
			showDerived();
		} else {
			const QSize pick = combo->itemData(index).toSize();
			if (!pick.isEmpty())
				showChosen(pick);
			else
				mark->setMarkShown(false);
		}
		if (fromMouse) {
			field->setFocus();
			field->selectAll();
		}
	};

	/* The restatement the OWNING surface calls when one of the two fields this number derives from moves - the
	 * definition's own resolution or the size its resolution override names. Nothing else re-reads the floor
	 * after the build, which is the defect of 2026-12-19: the card's shape row staged 3840x2160, its sentence
	 * and its picker line followed, and this row went on printing 2560x1440 (AGENTS 9.1 - a state derived from
	 * an editable value is restated on every change of the fields it derives from, never where the widget is
	 * created; the handle and its callers are in OBSBasicSettings.hpp).
	 *
	 * Two states, two honest answers. While the entry holds OBS's own figure, the digits are re-derived from
	 * the staged definition. When the person has picked or typed a size, their digits stay - re-writing them
	 * would turn a choice into a claim the row made - and only the two sentences re-measure: a reservation
	 * below the track's new picture is no reservation at all, and AGENTS 9.14 says that out loud rather than
	 * letting the row go on promising the size the track used to run. */
	auto restateFromModel = [combo, box, showDerived, restateNote]() {
		if (combo->currentIndex() == 0 && !box->property("propHeadroomTyped").toBool())
			showDerived();
		restateNote(QString());
	};

	/* Five signal homes, one behaviour, because the value arrives from five directions and only three of them
	 * are Qt's user gestures: activated() is the mouse on the list and the Enter key in the box (the line
	 * edit's returnPressed emits it), the field's own editingFinished() is the keyboard leaving a typed size -
	 * QComboBox has no such signal of its own, which is why the commit is homed on the widget that has it - the
	 * click-outside commit AGENTS 9.14 asks a typed field to answer to - and currentIndexChanged() is the
	 * path a programmatic pick takes, which the probe drives and the arrow keys travel. The two that come from
	 * the keyboard are told apart by textEdited() versus editTextChanged(): Qt emits the first only when a
	 * person types, which is the one fact this row's state machine runs on. Neither writes - a size typed one
	 * character at a time would otherwise land 1920x1 and 1920x10 before the fingers reached the last digit -
	 * they only mark whose digits these are and keep the row's sentence honest. commit's compare is what makes
	 * hearing one value five times cost nothing. */
	QObject::connect(field, &QLineEdit::textEdited, box, [commitText, box](const QString &text) {
		box->setProperty("propHeadroomTyped", true);
		commitText(text, false);
	});
	QObject::connect(combo, &QComboBox::editTextChanged, box, [commitText, field]() {
		if (!field->text().trimmed().isEmpty())
			commitText(field->text(), false);
	});
	QObject::connect(combo, QOverload<int>::of(&QComboBox::activated), box,
			 [restated, commitText, field](int index) {
				 restated(index, true);
				 commitText(field->text());
			 });
	QObject::connect(field, &QLineEdit::editingFinished, box, [commitText, field]() { commitText(field->text()); });
	QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), box,
			 [restated, commitText, field](int index) {
				 restated(index, false);
				 commitText(field->text());
			 });

	/* The row's own layout, inside the form's spanning row: the label and the box share one line and the
	 * sentence the row owes the reader sits under them. The form - not this code - owns the placement and the
	 * lifetime, so a refresh that rebuilds the container rebuilds the row with it (AGENTS 9.18: the box-in-a-box
	 * that has already been tried here was a scroll area bolted under the form by a consumer). */
	grid->addWidget(label, 0, 0);
	grid->addWidget(combo, 0, 1);
	grid->addWidget(mark, 0, 2); /* beside the field, never inside the string the person edits */
	grid->setColumnStretch(1, 1);
	grid->addWidget(note, 1, 0, 1, 3);

	/* Construction is not a transition (AGENTS 9.19): the index was set above with the signals blocked, so
	 * neither activated() nor currentIndexChanged() ran, and nothing has yet put a number into the field - the
	 * derived one for the head entry, the named one for a rendition, and the plain pair for a value the file carried
	 * in that no entry lists (whose marked words belong to the list, not to the field the person edits).
	 * Written by hand, from the state the stored pair puts the row in. */
	box->setProperty("propHeadroomTyped", false);
	if (selectedIndex == 0) {
		showDerived();
	} else {
		const QSize pick = combo->itemData(static_cast<int>(selectedIndex)).toSize();
		if (!pick.isEmpty())
			showChosen(pick);
	}
	restateNote(QString());

	/* Hand the row to the surface that owns the fields its number derives from - the handle's contract and the
	 * report that put it here are in OBSBasicSettings.hpp. Written on every build of the row, because the form
	 * rebuilds this widget on each layout pass: the handle must describe the row that is on screen, never the
	 * one that stood here before a refresh or a codec change (AGENTS 8 rule 3). */
	if (handle) {
		handle->row = box;
		handle->restate = restateFromModel;
	}

	return box;
}

} // namespace

void OBSBasicSettings::InstallEncoderHeadroomRow(const char *encoder, OBSPropertiesView *view,
						 const QString &objectName, std::function<QSize()> trackFloor,
						 const std::shared_ptr<EncoderHeadroomRowHandle> &headroomRow)
{
	if (!view || !EncoderPool::encoderReservesHeadroom(encoder)) {
		/* A codec that reserves no buffers gets no row, so its owner must be left with nothing to call:
		 * a handle still naming the row of the codec this form held before a codec change would restate a
		 * widget that no longer exists (AGENTS 8 rule 3). */
		if (headroomRow)
			headroomRow->Clear();
		return;
	}

	/* The row belongs to the form, not to the column under it. It retires the codec's two typed numbers, so
	 * it reads as the field it replaces only where those numbers stood - and NVENC registers `rate_control` as
	 * the first property of its form, which makes the list the first thing under the colour trio rather than a
	 * note trailing the encode settings (the report of 2026-12-12: "put Maximum encode buffers on top of rate
	 * control").
	 *
	 * The placement is asked for, not performed: OBSPropertiesView sets the row into its own QFormLayout on
	 * every layout pass, because RefreshProperties() destroys the container the rows live in - a widget this
	 * function inserted itself would be deleted by the next refresh, and a row that survives only until
	 * something else on the page changes is a row that was never there. That also retires the re-pick guard
	 * this function used to carry: the advanced panes rebuild their form when the codec changes, the row is
	 * rebuilt with it, and one encoder cannot end up with two lists editing one pair (AGENTS 9.11).
	 *
	 * Called between the view's construction and its queued first build (every consumer here does), so this
	 * costs no extra rebuild and emits no second Changed for a page nobody edited (AGENTS 9.12). */
	view->SetConsumerRowAbove("rate_control", [view, objectName, trackFloor = std::move(trackFloor), headroomRow] {
		return BuildEncoderHeadroomRow(view, objectName, trackFloor, headroomRow);
	});
}

void OBSBasicSettings::LoadAdvOutputStreamingEncoderProperties()
{
	const char *type = config_get_string(main->Config(), "AdvOut", "Encoder");

	delete streamEncoderProps;
	streamEncoderProps = CreateEncoderPropertyView(type, "streamEncoder.json");
	streamEncoderProps->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
	ui->advOutEncoderLayout->addWidget(streamEncoderProps);

	/* The profile's own encoder gets the same treatment as a definition's form: NVENC's two typed
	 * resize-headroom numbers are gone from its form (removed on the shared property fetch) and one
	 * resolution list owns the pair here, writing into this view's settings - which is the object the
	 * page saves to streamEncoder.json on Apply (AGENTS 9.11: the control changed, the value did not). */
	InstallEncoderHeadroomRow(type, streamEncoderProps, QStringLiteral("advStreamHeadroom"));

	connect(streamEncoderProps, &OBSPropertiesView::Changed, this, &OBSBasicSettings::UpdateStreamDelayEstimate);
	connect(streamEncoderProps, &OBSPropertiesView::Changed, this, &OBSBasicSettings::AdvReplayBufferChanged);

	curAdvStreamEncoder = type;

	if (!SetComboByValue(ui->advOutEncoder, type)) {
		uint32_t caps = obs_get_encoder_caps(type);
		if ((caps & ENCODER_HIDE_FLAGS) != 0) {
			QString encName = QT_UTF8(obs_encoder_get_display_name(type));
			if (caps & OBS_ENCODER_CAP_DEPRECATED)
				encName += " (" + QTStr("Deprecated") + ")";

			ui->advOutEncoder->insertItem(0, encName, QT_UTF8(type));
			SetComboByValue(ui->advOutEncoder, type);
		}
	}

	UpdateStreamDelayEstimate();
}

/* The retired container names moved to the card that now owns the container field:
 * OBSBasicSettings_Recordings.cpp:RetiredRecFormatName(), which the card's combo uses to show a profile's
 * mp4/mov/fMP4/fMOV in the words this page used to write them. */

void OBSBasicSettings::LoadAdvOutputRecordingSettings()
{
	const char *type = config_get_string(main->Config(), "AdvOut", "RecType");
	/* RecFormat2, RecFilePath and RecFileNameWithoutSpace are no longer read here. The container, the
	 * folder and the file-name spacing are fields of the profile recorder's card now (B25): they load
	 * through StreamingDestinations::loadRecordingSections into the staged RecordingCardModel and reach
	 * the profile only on Apply, from its save path. Filling a widget on this tab beside that would have
	 * made two editors of one key - and an Apply that answered whichever the user last touched
	 * (AGENTS 9.1). */
	const char *muxCustom = config_get_string(main->Config(), "AdvOut", "RecMuxerCustom");
	int tracks = config_get_int(main->Config(), "AdvOut", "RecTracks");
	int flvTrack = config_get_int(main->Config(), "AdvOut", "FLVTrack");
	bool splitFile = config_get_bool(main->Config(), "AdvOut", "RecSplitFile");
	const char *splitFileType = config_get_string(main->Config(), "AdvOut", "RecSplitFileType");
	int splitFileTime = config_get_int(main->Config(), "AdvOut", "RecSplitFileTime");
	int splitFileSize = config_get_int(main->Config(), "AdvOut", "RecSplitFileSize");

	int typeIndex = (astrcmpi(type, "FFmpeg") == 0) ? 1 : 0;
	ui->advOutRecType->setCurrentIndex(typeIndex);
	ui->advOutMuxCustom->setText(muxCustom);

	/* The container's load-and-generate-retired-entry block is gone with the combo it filled. The card
	 * carries that protection now: BuildRecordingCard() adds a profile's unoffered container to its own
	 * combo in the page's retired words and logs it, so a profile that records into mp4 still reads mp4
	 * instead of an empty field the next Apply would write back as a choice nobody made. */

	ui->advOutRecTrack1->setChecked(tracks & (1 << 0));
	ui->advOutRecTrack2->setChecked(tracks & (1 << 1));
	ui->advOutRecTrack3->setChecked(tracks & (1 << 2));
	ui->advOutRecTrack4->setChecked(tracks & (1 << 3));
	ui->advOutRecTrack5->setChecked(tracks & (1 << 4));
	ui->advOutRecTrack6->setChecked(tracks & (1 << 5));

	int idx = 0;
	if (astrcmpi(splitFileType, "Size") == 0)
		idx = 1;
	else if (astrcmpi(splitFileType, "Manual") == 0)
		idx = 2;
	else
		idx = 0;
	ui->advOutSplitFile->setChecked(splitFile);
	ui->advOutSplitFileType->setCurrentIndex(idx);
	ui->advOutSplitFileTime->setValue(splitFileTime);
	ui->advOutSplitFileSize->setValue(splitFileSize);

	switch (flvTrack) {
	case 1:
		ui->flvTrack1->setChecked(true);
		break;
	case 2:
		ui->flvTrack2->setChecked(true);
		break;
	case 3:
		ui->flvTrack3->setChecked(true);
		break;
	case 4:
		ui->flvTrack4->setChecked(true);
		break;
	case 5:
		ui->flvTrack5->setChecked(true);
		break;
	case 6:
		ui->flvTrack6->setChecked(true);
		break;
	default:
		ui->flvTrack1->setChecked(true);
		break;
	}
}

void OBSBasicSettings::LoadAdvOutputRecordingEncoderProperties()
{
	const char *type = config_get_string(main->Config(), "AdvOut", "RecEncoder");

	delete recordEncoderProps;
	recordEncoderProps = nullptr;

	if (astrcmpi(type, "none") != 0) {
		recordEncoderProps = CreateEncoderPropertyView(type, "recordEncoder.json");
		recordEncoderProps->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
		ui->advOutRecEncoderProps->layout()->addWidget(recordEncoderProps);
		/* The recorder's encoder, same rule and same row as the streamer's: one list for the pair
		 * of keys, into the settings object this page saves to recordEncoder.json. */
		InstallEncoderHeadroomRow(type, recordEncoderProps, QStringLiteral("advRecordHeadroom"));
		connect(recordEncoderProps, &OBSPropertiesView::Changed, this,
			&OBSBasicSettings::AdvReplayBufferChanged);
	}

	curAdvRecordEncoder = type;

	if (!SetComboByValue(ui->advOutRecEncoder, type)) {
		uint32_t caps = obs_get_encoder_caps(type);
		if ((caps & ENCODER_HIDE_FLAGS) != 0) {
			QString encName = QT_UTF8(obs_encoder_get_display_name(type));
			if (caps & OBS_ENCODER_CAP_DEPRECATED)
				encName += " (" + QTStr("Deprecated") + ")";

			ui->advOutRecEncoder->insertItem(1, encName, QT_UTF8(type));
			SetComboByValue(ui->advOutRecEncoder, type);
		} else {
			ui->advOutRecEncoder->setCurrentIndex(-1);
		}
	}
}

static void SelectFormat(QComboBox *combo, const char *name, const char *mimeType)
{
	FFmpegFormat format{name, mimeType};

	for (int i = 0; i < combo->count(); i++) {
		QVariant v = combo->itemData(i);
		if (!v.isNull()) {
			if (format == v.value<FFmpegFormat>()) {
				combo->setCurrentIndex(i);
				return;
			}
		}
	}

	combo->setCurrentIndex(0);
}

static void SelectEncoder(QComboBox *combo, const char *name, int id)
{
	int idx = FindEncoder(combo, name, id);
	if (idx >= 0)
		combo->setCurrentIndex(idx);
}

void OBSBasicSettings::LoadAdvOutputFFmpegSettings()
{
	bool saveFile = config_get_bool(main->Config(), "AdvOut", "FFOutputToFile");
	const char *path = config_get_string(main->Config(), "AdvOut", "FFFilePath");
	bool noSpace = config_get_bool(main->Config(), "AdvOut", "FFFileNameWithoutSpace");
	const char *url = config_get_string(main->Config(), "AdvOut", "FFURL");
	const char *format = config_get_string(main->Config(), "AdvOut", "FFFormat");
	const char *mimeType = config_get_string(main->Config(), "AdvOut", "FFFormatMimeType");
	const char *muxCustom = config_get_string(main->Config(), "AdvOut", "FFMCustom");
	int videoBitrate = config_get_int(main->Config(), "AdvOut", "FFVBitrate");
	int gopSize = config_get_int(main->Config(), "AdvOut", "FFVGOPSize");
	bool rescale = config_get_bool(main->Config(), "AdvOut", "FFRescale");
	bool codecCompat = config_get_bool(main->Config(), "AdvOut", "FFIgnoreCompat");
	const char *rescaleRes = config_get_string(main->Config(), "AdvOut", "FFRescaleRes");
	const char *vEncoder = config_get_string(main->Config(), "AdvOut", "FFVEncoder");
	int vEncoderId = config_get_int(main->Config(), "AdvOut", "FFVEncoderId");
	const char *vEncCustom = config_get_string(main->Config(), "AdvOut", "FFVCustom");
	int audioBitrate = config_get_int(main->Config(), "AdvOut", "FFABitrate");
	int audioMixes = config_get_int(main->Config(), "AdvOut", "FFAudioMixes");
	const char *aEncoder = config_get_string(main->Config(), "AdvOut", "FFAEncoder");
	int aEncoderId = config_get_int(main->Config(), "AdvOut", "FFAEncoderId");
	const char *aEncCustom = config_get_string(main->Config(), "AdvOut", "FFACustom");

	ui->advOutFFType->setCurrentIndex(saveFile ? 0 : 1);
	ui->advOutFFRecPath->setText(QT_UTF8(path));
	ui->advOutFFNoSpace->setChecked(noSpace);
	ui->advOutFFURL->setText(QT_UTF8(url));
	SelectFormat(ui->advOutFFFormat, format, mimeType);
	ui->advOutFFMCfg->setText(muxCustom);
	ui->advOutFFVBitrate->setValue(videoBitrate);
	ui->advOutFFVGOPSize->setValue(gopSize);
	ui->advOutFFUseRescale->setChecked(rescale);
	ui->advOutFFIgnoreCompat->setChecked(codecCompat);
	ui->advOutFFRescale->setEnabled(rescale);
	ui->advOutFFRescale->setCurrentText(rescaleRes);
	SelectEncoder(ui->advOutFFVEncoder, vEncoder, vEncoderId);
	ui->advOutFFVCfg->setText(vEncCustom);
	ui->advOutFFABitrate->setValue(audioBitrate);
	SelectEncoder(ui->advOutFFAEncoder, aEncoder, aEncoderId);
	ui->advOutFFACfg->setText(aEncCustom);

	ui->advOutFFTrack1->setChecked(audioMixes & (1 << 0));
	ui->advOutFFTrack2->setChecked(audioMixes & (1 << 1));
	ui->advOutFFTrack3->setChecked(audioMixes & (1 << 2));
	ui->advOutFFTrack4->setChecked(audioMixes & (1 << 3));
	ui->advOutFFTrack5->setChecked(audioMixes & (1 << 4));
	ui->advOutFFTrack6->setChecked(audioMixes & (1 << 5));
}

void OBSBasicSettings::LoadAdvOutputAudioSettings()
{
	int track1Bitrate = config_get_uint(main->Config(), "AdvOut", "Track1Bitrate");
	int track2Bitrate = config_get_uint(main->Config(), "AdvOut", "Track2Bitrate");
	int track3Bitrate = config_get_uint(main->Config(), "AdvOut", "Track3Bitrate");
	int track4Bitrate = config_get_uint(main->Config(), "AdvOut", "Track4Bitrate");
	int track5Bitrate = config_get_uint(main->Config(), "AdvOut", "Track5Bitrate");
	int track6Bitrate = config_get_uint(main->Config(), "AdvOut", "Track6Bitrate");
	const char *name1 = config_get_string(main->Config(), "AdvOut", "Track1Name");
	const char *name2 = config_get_string(main->Config(), "AdvOut", "Track2Name");
	const char *name3 = config_get_string(main->Config(), "AdvOut", "Track3Name");
	const char *name4 = config_get_string(main->Config(), "AdvOut", "Track4Name");
	const char *name5 = config_get_string(main->Config(), "AdvOut", "Track5Name");
	const char *name6 = config_get_string(main->Config(), "AdvOut", "Track6Name");

	const char *encoder_id = config_get_string(main->Config(), "AdvOut", "AudioEncoder");
	const char *rec_encoder_id = config_get_string(main->Config(), "AdvOut", "RecAudioEncoder");

	PopulateAdvancedBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
				  ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
				 encoder_id, strcmp(rec_encoder_id, "none") != 0 ? rec_encoder_id : encoder_id);

	track1Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack1Bitrate, track1Bitrate);
	track2Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack2Bitrate, track2Bitrate);
	track3Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack3Bitrate, track3Bitrate);
	track4Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack4Bitrate, track4Bitrate);
	track5Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack5Bitrate, track5Bitrate);
	track6Bitrate = FindClosestAvailableAudioBitrate(ui->advOutTrack6Bitrate, track6Bitrate);

	// restrict list of bitrates when multichannel is OFF
	const char *speakers = config_get_string(main->Config(), "Audio", "ChannelSetup");

	// restrict list of bitrates when multichannel is OFF
	if (!IsSurround(speakers)) {
		RestrictResetBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
				       ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
				      320);
	}

	SetComboByName(ui->advOutTrack1Bitrate, std::to_string(track1Bitrate).c_str());
	SetComboByName(ui->advOutTrack2Bitrate, std::to_string(track2Bitrate).c_str());
	SetComboByName(ui->advOutTrack3Bitrate, std::to_string(track3Bitrate).c_str());
	SetComboByName(ui->advOutTrack4Bitrate, std::to_string(track4Bitrate).c_str());
	SetComboByName(ui->advOutTrack5Bitrate, std::to_string(track5Bitrate).c_str());
	SetComboByName(ui->advOutTrack6Bitrate, std::to_string(track6Bitrate).c_str());

	ui->advOutTrack1Name->setText(name1);
	ui->advOutTrack2Name->setText(name2);
	ui->advOutTrack3Name->setText(name3);
	ui->advOutTrack4Name->setText(name4);
	ui->advOutTrack5Name->setText(name5);
	ui->advOutTrack6Name->setText(name6);

	{
		QToolButton *track_modes[] = {ui->advOutTrack1BitrateMode, ui->advOutTrack2BitrateMode,
					      ui->advOutTrack3BitrateMode, ui->advOutTrack4BitrateMode,
					      ui->advOutTrack5BitrateMode, ui->advOutTrack6BitrateMode};
		QSpinBox *track_qualities[] = {ui->advOutTrack1Quality, ui->advOutTrack2Quality,
					       ui->advOutTrack3Quality, ui->advOutTrack4Quality,
					       ui->advOutTrack5Quality, ui->advOutTrack6Quality};
		for (size_t i = 0; i < 6; i++) {
			std::string mode_key = "Track";
			mode_key += std::to_string(i + 1);
			mode_key += "BitrateMode";
			std::string quality_key = "Track";
			quality_key += std::to_string(i + 1);
			quality_key += "QualityTarget";

			bool vbr_mode = strcmp(config_get_string(main->Config(), "AdvOut", mode_key.c_str()), "VBR") ==
					0;
			int aquality = (int)config_get_int(main->Config(), "AdvOut", quality_key.c_str());
			if (aquality < 0)
				aquality = 0;
			if (aquality > 127)
				aquality = 127;

			track_qualities[i]->setValue(aquality);
			QSignalBlocker blocker(track_modes[i]);
			track_modes[i]->setChecked(vbr_mode);
		}
		UpdateAdvTrackBitrateModeUI();
	}
}

void OBSBasicSettings::LoadOutputSettings()
{
	loading = true;

	ResetEncoders();
	/* The "Twitch VOD Track" row belongs to this page (it is inserted into advOutTopLayout above) and
	 * follows the session's service, so it is built here: the Stream page that used to build it is
	 * gone, and the row is the only surface for [AdvOut] VodTrackEnabled/VodTrackIndex (AGENTS 9.11). */
	UpdateVodTrackSetting();

	LoadAdvOutputStreamingSettings();
	LoadAdvOutputStreamingEncoderProperties();

	// The profile's own stream encoder has no editing surface of its own any more. It is read from
	// [AdvOut] Encoder + streamEncoder.json as the encoder a connection falls back to when it names no
	// definition of its own (and as the recorder's "same as stream"), and every card that used to run on
	// it gained a definition of its own on load (StreamingDestinations::migrateSharedCardsToOwnDefs) -
	// so the definitions pane edits the encodes, and these legacy widgets stay hidden rather than being a
	// second surface for what the cards now own. The pair is still written, from the first enabled card's
	// video definition, so a downgrade to stock OBS streams what this fork streams. Audio encoder,
	// rescale, FPS, audio track and VOD track are likewise per-destination now (pool defs + U4).
	ui->advOutAEncLabel->setVisible(false);
	ui->advOutAEncoder->setVisible(false);
	ui->advOutEncLabel->setVisible(false);
	ui->advOutEncoder->setVisible(false);
	ui->advOutUseRescale->setVisible(false);
	ui->advOutRescaleFilter->setVisible(false);
	ui->advOutRescale->setVisible(false);
	ui->advOutStreamFps->setVisible(false);
	ui->advOutEncoderProps->setVisible(false);
	ui->advOutTopContainer->setVisible(false);

	/* The Output page's Audio tab is HIDDEN, not removed: its per-track bitrates belong to the encoder
	 * definitions and the destination track table now, so the tab is a second surface for what those own.
	 * Hidden through the tab bar and not by taking the page out of the form (AGENTS 9.2: a control whose
	 * visibility is a rule is built unconditionally and the rule owns the showing), so the page widget, the
	 * locale key and both LoadAdvOutputAudioSettings() and SaveOutputSettings() stay exactly as they were -
	 * the values still load and are still written, and restoring the tab is one setTabVisible(true). The
	 * index is resolved from the page widget rather than written as a number: the tab order is the form's,
	 * and a literal here would be an uncheckable claim about it that survives a reordering silently. */
	const int audioTracksTabIndex = ui->advOutTabs->indexOf(ui->advOutputAudioTracksTab);
	if (audioTracksTabIndex >= 0)
		ui->advOutTabs->setTabVisible(audioTracksTabIndex, false);

	const char *type = config_get_string(main->Config(), "AdvOut", "AudioEncoder");
	if (!SetComboByValue(ui->advOutAEncoder, type))
		ui->advOutAEncoder->setCurrentIndex(-1);

	LoadAdvOutputRecordingSettings();
	LoadAdvOutputRecordingEncoderProperties();
	type = config_get_string(main->Config(), "AdvOut", "RecAudioEncoder");
	if (!SetComboByValue(ui->advOutRecAEncoder, type))
		ui->advOutRecAEncoder->setCurrentIndex(-1);
	LoadAdvOutputFFmpegSettings();
	LoadAdvOutputAudioSettings();

	if (obs_video_active()) {
		// Disable individual streaming output widgets, but keep Rescale (resolution/filter) and FPS
		// enabled so they can be changed live while streaming (see the live-apply handlers above).
		ui->advStreamTrackWidget->setEnabled(false);
		ui->advOutAEncoder->setEnabled(false);
		ui->advOutEncoder->setEnabled(false);
		// Disable recording output widgets individually, but keep Rescale (resolution/filter) and FPS
		// enabled so they can be changed live while recording. The folder, its Browse button, the
		// file-name spacing and the container are no longer widgets on this tab: they are the profile
		// recorder's card fields (B25), and that card is not part of `ui`.
		ui->advOutRecEncoder->setEnabled(false);
		ui->advOutRecAEncoder->setEnabled(false);
		ui->advRecTrackWidget->setEnabled(false);
		ui->advOutMuxCustom->setEnabled(false);
		ui->advOutSplitFile->setEnabled(false);
		ui->advOutSplitFileType->setEnabled(false);
		ui->advOutSplitFileTime->setEnabled(false);
		ui->advOutSplitFileSize->setEnabled(false);
		ui->advOutRecTypeContainer->setEnabled(false);
		ui->advOutputAudioTracksTab->setEnabled(false);
		ui->advNetworkGroupBox->setEnabled(false);
	}

	loading = false;
}

void OBSBasicSettings::SetAdvOutputFFmpegEnablement(FFmpegCodecType encoderType, bool enabled, bool enableEncoder)
{
	bool rescale = config_get_bool(main->Config(), "AdvOut", "FFRescale");

	switch (encoderType) {
	case FFmpegCodecType::VIDEO:
		ui->advOutFFVBitrate->setEnabled(enabled);
		ui->advOutFFVGOPSize->setEnabled(enabled);
		ui->advOutFFUseRescale->setEnabled(enabled);
		ui->advOutFFRescale->setEnabled(enabled && rescale);
		ui->advOutFFVEncoder->setEnabled(enabled || enableEncoder);
		ui->advOutFFVCfg->setEnabled(enabled);
		break;
	case FFmpegCodecType::AUDIO:
		ui->advOutFFABitrate->setEnabled(enabled);
		ui->advOutFFAEncoder->setEnabled(enabled || enableEncoder);
		ui->advOutFFACfg->setEnabled(enabled);
		ui->advOutFFTrack1->setEnabled(enabled);
		ui->advOutFFTrack2->setEnabled(enabled);
		ui->advOutFFTrack3->setEnabled(enabled);
		ui->advOutFFTrack4->setEnabled(enabled);
		ui->advOutFFTrack5->setEnabled(enabled);
		ui->advOutFFTrack6->setEnabled(enabled);
	default:
		break;
	}
}

static inline void LoadListValue(QComboBox *widget, const char *text, const char *val)
{
	widget->addItem(QT_UTF8(text), QT_UTF8(val));
}

void OBSBasicSettings::LoadListValues(QComboBox *widget, obs_property_t *prop, int index)
{
	size_t count = obs_property_list_item_count(prop);

	OBSSourceAutoRelease source = obs_get_output_source(index);
	const char *deviceId = nullptr;
	OBSDataAutoRelease settings = nullptr;

	if (source) {
		settings = obs_source_get_settings(source);
		if (settings)
			deviceId = obs_data_get_string(settings, "device_id");
	}

	widget->addItem(QTStr("Basic.Settings.Audio.Disabled"), "disabled");

	for (size_t i = 0; i < count; i++) {
		const char *name = obs_property_list_item_name(prop, i);
		const char *val = obs_property_list_item_string(prop, i);
		LoadListValue(widget, name, val);
	}

	if (deviceId) {
		QVariant var(QT_UTF8(deviceId));
		int idx = widget->findData(var);
		if (idx != -1) {
			widget->setCurrentIndex(idx);
		} else {
			widget->insertItem(0,
					   QTStr("Basic.Settings.Audio."
						 "UnknownAudioDevice"),
					   var);
			widget->setCurrentIndex(0);
			HighlightGroupBoxLabel(ui->audioDevicesGroupBox, widget, "errorLabel");
		}
	}
}

void OBSBasicSettings::LoadAudioDevices()
{
	const char *input_id = App()->InputAudioSource();
	const char *output_id = App()->OutputAudioSource();

	obs_properties_t *input_props = obs_get_source_properties(input_id);
	obs_properties_t *output_props = obs_get_source_properties(output_id);

	if (input_props) {
		obs_property_t *inputs = obs_properties_get(input_props, "device_id");
		LoadListValues(ui->auxAudioDevice1, inputs, 3);
		LoadListValues(ui->auxAudioDevice2, inputs, 4);
		LoadListValues(ui->auxAudioDevice3, inputs, 5);
		LoadListValues(ui->auxAudioDevice4, inputs, 6);
		obs_properties_destroy(input_props);
	}

	if (output_props) {
		obs_property_t *outputs = obs_properties_get(output_props, "device_id");
		LoadListValues(ui->desktopAudioDevice1, outputs, 1);
		LoadListValues(ui->desktopAudioDevice2, outputs, 2);
		obs_properties_destroy(output_props);
	}

	if (obs_video_active()) {
		ui->sampleRate->setEnabled(false);
		ui->channelSetup->setEnabled(false);
	}
}

#define NBSP "\xC2\xA0"

void OBSBasicSettings::LoadAudioSources()
{
	if (ui->audioSourceLayout->rowCount() > 0) {
		QLayoutItem *forDeletion = ui->audioSourceLayout->takeAt(0);
		RemoveWidgetForDeletion(forDeletion->widget());
		delete forDeletion;
	}
	auto layout = new QFormLayout();
	layout->setVerticalSpacing(15);
	layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

	audioSourceSignals.clear();
	audioSources.clear();

	auto widget = new QWidget();
	widget->setLayout(layout);
	ui->audioSourceLayout->addRow(widget);

	const char *enablePtm = Str("Basic.Settings.Audio.EnablePushToMute");
	const char *ptmDelay = Str("Basic.Settings.Audio.PushToMuteDelay");
	const char *enablePtt = Str("Basic.Settings.Audio.EnablePushToTalk");
	const char *pttDelay = Str("Basic.Settings.Audio.PushToTalkDelay");
	auto AddSource = [&](obs_source_t *source) {
		if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
			return true;

		auto form = new QFormLayout();
		form->setVerticalSpacing(0);
		form->setHorizontalSpacing(5);
		form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

		auto ptmCB = new SilentUpdateCheckBox();
		ptmCB->setText(enablePtm);
		ptmCB->setChecked(obs_source_push_to_mute_enabled(source));
		form->addRow(ptmCB);

		auto ptmSB = new SilentUpdateSpinBox();
		ptmSB->setSuffix(NBSP "ms");
		ptmSB->setRange(0, INT_MAX);
		ptmSB->setValue(obs_source_get_push_to_mute_delay(source));
		form->addRow(ptmDelay, ptmSB);

		auto pttCB = new SilentUpdateCheckBox();
		pttCB->setText(enablePtt);
		pttCB->setChecked(obs_source_push_to_talk_enabled(source));
		form->addRow(pttCB);

		auto pttSB = new SilentUpdateSpinBox();
		pttSB->setSuffix(NBSP "ms");
		pttSB->setRange(0, INT_MAX);
		pttSB->setValue(obs_source_get_push_to_talk_delay(source));
		form->addRow(pttDelay, pttSB);

		HookWidget(ptmCB, CHECK_CHANGED, AUDIO_CHANGED);
		HookWidget(ptmSB, SCROLL_CHANGED, AUDIO_CHANGED);
		HookWidget(pttCB, CHECK_CHANGED, AUDIO_CHANGED);
		HookWidget(pttSB, SCROLL_CHANGED, AUDIO_CHANGED);

		audioSourceSignals.reserve(audioSourceSignals.size() + 4);

		auto handler = obs_source_get_signal_handler(source);
		audioSourceSignals.emplace_back(
			handler, "push_to_mute_changed",
			[](void *data, calldata_t *param) {
				QMetaObject::invokeMethod(static_cast<QObject *>(data), "setCheckedSilently",
							  Q_ARG(bool, calldata_bool(param, "enabled")));
			},
			ptmCB);
		audioSourceSignals.emplace_back(
			handler, "push_to_mute_delay",
			[](void *data, calldata_t *param) {
				QMetaObject::invokeMethod(static_cast<QObject *>(data), "setValueSilently",
							  Q_ARG(int, calldata_int(param, "delay")));
			},
			ptmSB);
		audioSourceSignals.emplace_back(
			handler, "push_to_talk_changed",
			[](void *data, calldata_t *param) {
				QMetaObject::invokeMethod(static_cast<QObject *>(data), "setCheckedSilently",
							  Q_ARG(bool, calldata_bool(param, "enabled")));
			},
			pttCB);
		audioSourceSignals.emplace_back(
			handler, "push_to_talk_delay",
			[](void *data, calldata_t *param) {
				QMetaObject::invokeMethod(static_cast<QObject *>(data), "setValueSilently",
							  Q_ARG(int, calldata_int(param, "delay")));
			},
			pttSB);

		audioSources.emplace_back(OBSGetWeakRef(source), ptmCB, ptmSB, pttCB, pttSB);

		auto label = new OBSSourceLabel(source);
		TruncateLabel(label, label->text());
		label->setMinimumSize(QSize(170, 0));
		label->setAlignment(Qt::AlignRight | Qt::AlignTrailing | Qt::AlignVCenter);
		connect(label, &OBSSourceLabel::Removed,
			[=]() { QMetaObject::invokeMethod(this, "ReloadAudioSources"); });
		connect(label, &OBSSourceLabel::Destroyed,
			[=]() { QMetaObject::invokeMethod(this, "ReloadAudioSources"); });

		layout->addRow(label, form);
		return true;
	};

	using AddSource_t = decltype(AddSource);
	obs_enum_sources(
		[](void *data, obs_source_t *source) {
			auto &AddSource = *static_cast<AddSource_t *>(data);
			if (!obs_source_removed(source))
				AddSource(source);
			return true;
		},
		static_cast<void *>(&AddSource));

	if (layout->rowCount() == 0)
		ui->audioHotkeysGroupBox->hide();
	else
		ui->audioHotkeysGroupBox->show();
}

void OBSBasicSettings::LoadAudioSettings()
{
	uint32_t sampleRate = config_get_uint(main->Config(), "Audio", "SampleRate");
	const char *speakers = config_get_string(main->Config(), "Audio", "ChannelSetup");
	double meterDecayRate = config_get_double(main->Config(), "Audio", "MeterDecayRate");
	uint32_t peakMeterTypeIdx = config_get_uint(main->Config(), "Audio", "PeakMeterType");
	bool enableLLAudioBuffering = config_get_bool(App()->GetUserConfig(), "Audio", "LowLatencyAudioBuffering");

	loading = true;

	const char *str;
	if (sampleRate == 48000)
		str = "48 kHz";
	else
		str = "44.1 kHz";

	int sampleRateIdx = ui->sampleRate->findText(str);
	if (sampleRateIdx != -1)
		ui->sampleRate->setCurrentIndex(sampleRateIdx);

	if (strcmp(speakers, "Mono") == 0)
		ui->channelSetup->setCurrentIndex(0);
	else if (strcmp(speakers, "2.1") == 0)
		ui->channelSetup->setCurrentIndex(2);
	else if (strcmp(speakers, "4.0") == 0)
		ui->channelSetup->setCurrentIndex(3);
	else if (strcmp(speakers, "4.1") == 0)
		ui->channelSetup->setCurrentIndex(4);
	else if (strcmp(speakers, "5.1") == 0)
		ui->channelSetup->setCurrentIndex(5);
	else if (strcmp(speakers, "7.1") == 0)
		ui->channelSetup->setCurrentIndex(6);
	else
		ui->channelSetup->setCurrentIndex(1);

	if (meterDecayRate == VOLUME_METER_DECAY_MEDIUM)
		ui->meterDecayRate->setCurrentIndex(1);
	else if (meterDecayRate == VOLUME_METER_DECAY_SLOW)
		ui->meterDecayRate->setCurrentIndex(2);
	else
		ui->meterDecayRate->setCurrentIndex(0);

	ui->peakMeterType->setCurrentIndex(peakMeterTypeIdx);
	ui->lowLatencyBuffering->setChecked(enableLLAudioBuffering);

	LoadAudioDevices();
	LoadAudioSources();

	loading = false;
}

void OBSBasicSettings::LoadAdvancedSettings()
{
	uint32_t sdrWhiteLevel = (uint32_t)config_get_uint(main->Config(), "Video", "SdrWhiteLevel");
	uint32_t hdrNominalPeakLevel = (uint32_t)config_get_uint(main->Config(), "Video", "HdrNominalPeakLevel");

	QString monDevName;
	QString monDevId;
	if (obs_audio_monitoring_available()) {
		monDevName = config_get_string(main->Config(), "Audio", "MonitoringDeviceName");
		monDevId = config_get_string(main->Config(), "Audio", "MonitoringDeviceId");
	}
	bool enableDelay = config_get_bool(main->Config(), "Output", "DelayEnable");
	int delaySec = config_get_int(main->Config(), "Output", "DelaySec");
	bool preserveDelay = config_get_bool(main->Config(), "Output", "DelayPreserve");
	bool reconnect = config_get_bool(main->Config(), "Output", "Reconnect");
	int retryDelay = config_get_int(main->Config(), "Output", "RetryDelay");
	int maxRetries = config_get_int(main->Config(), "Output", "MaxRetries");
	const char *filename = config_get_string(main->Config(), "Output", "FilenameFormatting");
	bool overwriteIfExists = config_get_bool(main->Config(), "Output", "OverwriteIfExists");
	const char *bindIP = config_get_string(main->Config(), "Output", "BindIP");
	const char *rbPrefix = config_get_string(main->Config(), "AdvOut", "RecRBPrefix");
	const char *rbSuffix = config_get_string(main->Config(), "AdvOut", "RecRBSuffix");
	bool replayBuf = config_get_bool(main->Config(), "AdvOut", "RecRB");
	int rbTime = config_get_int(main->Config(), "AdvOut", "RecRBTime");
	int rbSize = config_get_int(main->Config(), "AdvOut", "RecRBSize");
	bool autoRemux = config_get_bool(main->Config(), "Video", "AutoRemux");
	const char *hotkeyFocusType = config_get_string(App()->GetUserConfig(), "General", "HotkeyFocusType");
	bool dynBitrate = config_get_bool(main->Config(), "Output", "DynamicBitrate");
	const char *ipFamily = config_get_string(main->Config(), "Output", "IPFamily");
	bool confirmOnExit = config_get_bool(App()->GetUserConfig(), "General", "ConfirmOnExit");

	loading = true;

	LoadRendererList();

	if (obs_audio_monitoring_available() && !SetComboByValue(ui->monitoringDevice, monDevId.toUtf8()))
		SetInvalidValue(ui->monitoringDevice, monDevName.toUtf8(), monDevId.toUtf8());

	ui->confirmOnExit->setChecked(confirmOnExit);

	ui->filenameFormatting->setText(filename);
	ui->overwriteIfExists->setChecked(overwriteIfExists);
	ui->advRBPrefix->setText(rbPrefix);
	ui->advRBSuffix->setText(rbSuffix);

	ui->advReplayBuf->setChecked(replayBuf);
	ui->advRBSecMax->setValue(rbTime);
	ui->advRBMegsMax->setValue(rbSize);

	ui->reconnectEnable->setChecked(reconnect);
	ui->reconnectRetryDelay->setValue(retryDelay);
	ui->reconnectMaxRetries->setValue(maxRetries);

	ui->streamDelaySec->setValue(delaySec);
	ui->streamDelayPreserve->setChecked(preserveDelay);
	ui->streamDelayEnable->setChecked(enableDelay);
	ui->autoRemux->setChecked(autoRemux);
	ui->dynBitrate->setChecked(dynBitrate);

	ui->sdrWhiteLevel->setValue(sdrWhiteLevel);
	ui->hdrNominalPeakLevel->setValue(hdrNominalPeakLevel);

	SetComboByValue(ui->ipFamily, ipFamily);
	if (!SetComboByValue(ui->bindToIP, bindIP))
		SetInvalidValue(ui->bindToIP, bindIP, bindIP);

	if (obs_video_active()) {
		ui->advancedVideoContainer->setEnabled(false);
	}

#ifdef __APPLE__
	bool disableOSXVSync = config_get_bool(App()->GetAppConfig(), "Video", "DisableOSXVSync");
	bool resetOSXVSync = config_get_bool(App()->GetAppConfig(), "Video", "ResetOSXVSyncOnExit");
	ui->disableOSXVSync->setChecked(disableOSXVSync);
	ui->resetOSXVSync->setChecked(resetOSXVSync);
	ui->resetOSXVSync->setEnabled(disableOSXVSync);
#elif _WIN32
	bool disableAudioDucking = config_get_bool(App()->GetAppConfig(), "Audio", "DisableAudioDucking");
	ui->disableAudioDucking->setChecked(disableAudioDucking);

	const char *processPriority = config_get_string(App()->GetAppConfig(), "General", "ProcessPriority");
	bool enableNewSocketLoop = config_get_bool(main->Config(), "Output", "NewSocketLoopEnable");
	bool enableLowLatencyMode = config_get_bool(main->Config(), "Output", "LowLatencyEnable");

	int idx = ui->processPriority->findData(processPriority);
	if (idx == -1)
		idx = ui->processPriority->findData("Normal");
	ui->processPriority->setCurrentIndex(idx);

	ui->enableNewSocketLoop->setChecked(enableNewSocketLoop);
	ui->enableLowLatencyMode->setChecked(enableLowLatencyMode);
	ui->enableLowLatencyMode->setToolTip(QTStr("Basic.Settings.Advanced.Network.TCPPacing.Tooltip"));
#endif
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
	bool browserHWAccel = config_get_bool(App()->GetAppConfig(), "General", "BrowserHWAccel");
	ui->browserHWAccel->setChecked(browserHWAccel);
	prevBrowserAccel = ui->browserHWAccel->isChecked();
#endif

	SetComboByValue(ui->hotkeyFocusType, hotkeyFocusType);

	loading = false;
}

template<typename Func>
static inline void LayoutHotkey(OBSBasicSettings *settings, obs_hotkey_id id, obs_hotkey_t *key, Func &&fun,
				const map<obs_hotkey_id, vector<obs_key_combination_t>> &keys)
{
	auto *label = new OBSHotkeyLabel;
	QString text = QT_UTF8(obs_hotkey_get_description(key));

	label->setProperty("fullName", text);
	TruncateLabel(label, text);

	OBSHotkeyWidget *hw = nullptr;

	auto combos = keys.find(id);
	if (combos == std::end(keys))
		hw = new OBSHotkeyWidget(settings, id, obs_hotkey_get_name(key), settings);
	else
		hw = new OBSHotkeyWidget(settings, id, obs_hotkey_get_name(key), settings, combos->second);

	hw->label = label;
	hw->setAccessibleName(text);
	label->widget = hw;

	fun(key, label, hw);
}

template<typename Func, typename T> static QLabel *makeLabel(T &t, Func &&getName)
{
	QLabel *label = new QLabel(getName(t));
	label->setStyleSheet("font-weight: bold;");
	return label;
}

template<typename Func> static QLabel *makeLabel(const OBSSource &source, Func &&)
{
	OBSSourceLabel *label = new OBSSourceLabel(source);
	label->setStyleSheet("font-weight: bold;");
	QString name = QT_UTF8(obs_source_get_name(source));
	TruncateLabel(label, name);

	return label;
}

template<typename Func, typename T>
static inline void AddHotkeys(QFormLayout &layout, Func &&getName,
			      std::vector<std::tuple<T, QPointer<QLabel>, QPointer<QWidget>>> &hotkeys)
{
	if (hotkeys.empty())
		return;

	layout.setItem(layout.rowCount(), QFormLayout::SpanningRole, new QSpacerItem(0, 10));

	using tuple_type = std::tuple<T, QPointer<QLabel>, QPointer<QWidget>>;

	stable_sort(begin(hotkeys), end(hotkeys), [&](const tuple_type &a, const tuple_type &b) {
		const auto &o_a = get<0>(a);
		const auto &o_b = get<0>(b);
		return o_a != o_b && string(getName(o_a)) < getName(o_b);
	});

	string prevName;
	for (const auto &hotkey : hotkeys) {
		const auto &o = get<0>(hotkey);
		const char *name = getName(o);
		if (prevName != name) {
			prevName = name;
			layout.setItem(layout.rowCount(), QFormLayout::SpanningRole, new QSpacerItem(0, 10));
			layout.addRow(makeLabel(o, getName));
		}

		auto hlabel = get<1>(hotkey);
		auto widget = get<2>(hotkey);
		layout.addRow(hlabel, widget);
	}
}

void OBSBasicSettings::LoadHotkeySettings(obs_hotkey_id ignoreKey)
{
	hotkeys.clear();
	if (ui->hotkeyFormLayout->rowCount() > 0) {
		QLayoutItem *forDeletion = ui->hotkeyFormLayout->takeAt(0);
		RemoveWidgetForDeletion(forDeletion->widget());
		delete forDeletion;
	}
	ui->hotkeyFilterSearch->blockSignals(true);
	ui->hotkeyFilterInput->blockSignals(true);
	ui->hotkeyFilterSearch->setText("");
	ui->hotkeyFilterInput->ResetKey();
	ui->hotkeyFilterSearch->blockSignals(false);
	ui->hotkeyFilterInput->blockSignals(false);

	using keys_t = map<obs_hotkey_id, vector<obs_key_combination_t>>;
	keys_t keys;
	obs_enum_hotkey_bindings(
		[](void *data, size_t, obs_hotkey_binding_t *binding) {
			auto &keys = *static_cast<keys_t *>(data);

			keys[obs_hotkey_binding_get_hotkey_id(binding)].emplace_back(
				obs_hotkey_binding_get_key_combination(binding));

			return true;
		},
		&keys);

	QFormLayout *hotkeysLayout = new QFormLayout();
	hotkeysLayout->setVerticalSpacing(0);
	hotkeysLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	hotkeysLayout->setLabelAlignment(Qt::AlignRight | Qt::AlignTrailing | Qt::AlignVCenter);
	auto hotkeyChildWidget = new QWidget();
	hotkeyChildWidget->setLayout(hotkeysLayout);
	ui->hotkeyFormLayout->addRow(hotkeyChildWidget);

	using namespace std;
	using encoders_elem_t = tuple<OBSEncoder, QPointer<QLabel>, QPointer<QWidget>>;
	using outputs_elem_t = tuple<OBSOutput, QPointer<QLabel>, QPointer<QWidget>>;
	using services_elem_t = tuple<OBSService, QPointer<QLabel>, QPointer<QWidget>>;
	using sources_elem_t = tuple<OBSSource, QPointer<QLabel>, QPointer<QWidget>>;
	vector<encoders_elem_t> encoders;
	vector<outputs_elem_t> outputs;
	vector<services_elem_t> services;
	vector<sources_elem_t> scenes;
	vector<sources_elem_t> sources;

	vector<obs_hotkey_id> pairIds;
	map<obs_hotkey_id, pair<obs_hotkey_id, OBSHotkeyLabel *>> pairLabels;

	using std::move;

	auto HandleEncoder = [&](void *registerer, OBSHotkeyLabel *label, OBSHotkeyWidget *hw) {
		auto weak_encoder = static_cast<obs_weak_encoder_t *>(registerer);
		auto encoder = OBSGetStrongRef(weak_encoder);

		if (!encoder)
			return true;

		encoders.emplace_back(std::move(encoder), label, hw);
		return false;
	};

	auto HandleOutput = [&](void *registerer, OBSHotkeyLabel *label, OBSHotkeyWidget *hw) {
		auto weak_output = static_cast<obs_weak_output_t *>(registerer);
		auto output = OBSGetStrongRef(weak_output);

		if (!output)
			return true;

		outputs.emplace_back(std::move(output), label, hw);
		return false;
	};

	auto HandleService = [&](void *registerer, OBSHotkeyLabel *label, OBSHotkeyWidget *hw) {
		auto weak_service = static_cast<obs_weak_service_t *>(registerer);
		auto service = OBSGetStrongRef(weak_service);

		if (!service)
			return true;

		services.emplace_back(std::move(service), label, hw);
		return false;
	};

	auto HandleSource = [&](void *registerer, OBSHotkeyLabel *label, OBSHotkeyWidget *hw) {
		auto weak_source = static_cast<obs_weak_source_t *>(registerer);
		auto source = OBSGetStrongRef(weak_source);

		if (!source)
			return true;

		if (obs_scene_from_source(source))
			scenes.emplace_back(source, label, hw);
		else if (obs_source_get_name(source) != NULL)
			sources.emplace_back(source, label, hw);

		return false;
	};

	auto RegisterHotkey = [&](obs_hotkey_t *key, OBSHotkeyLabel *label, OBSHotkeyWidget *hw) {
		auto registerer_type = obs_hotkey_get_registerer_type(key);
		void *registerer = obs_hotkey_get_registerer(key);

		obs_hotkey_id partner = obs_hotkey_get_pair_partner_id(key);
		if (partner != OBS_INVALID_HOTKEY_ID) {
			pairLabels.emplace(obs_hotkey_get_id(key), make_pair(partner, label));
			pairIds.push_back(obs_hotkey_get_id(key));
		}

		using std::move;

		switch (registerer_type) {
		case OBS_HOTKEY_REGISTERER_FRONTEND:
			hotkeysLayout->addRow(label, hw);
			break;

		case OBS_HOTKEY_REGISTERER_ENCODER:
			if (HandleEncoder(registerer, label, hw))
				return;
			break;

		case OBS_HOTKEY_REGISTERER_OUTPUT:
			if (HandleOutput(registerer, label, hw))
				return;
			break;

		case OBS_HOTKEY_REGISTERER_SERVICE:
			if (HandleService(registerer, label, hw))
				return;
			break;

		case OBS_HOTKEY_REGISTERER_SOURCE:
			if (HandleSource(registerer, label, hw))
				return;
			break;
		}

		hotkeys.emplace_back(registerer_type == OBS_HOTKEY_REGISTERER_FRONTEND, hw);
		connect(hw, &OBSHotkeyWidget::KeyChanged, this, [=]() {
			HotkeysChanged();
			ScanDuplicateHotkeys(hotkeysLayout);
		});
		connect(hw, &OBSHotkeyWidget::SearchKey, [=](obs_key_combination_t combo) {
			ui->hotkeyFilterSearch->setText("");
			ui->hotkeyFilterInput->HandleNewKey(combo);
			ui->hotkeyFilterInput->KeyChanged(combo);
		});
	};

	auto data = make_tuple(RegisterHotkey, std::move(keys), ignoreKey, this);
	using data_t = decltype(data);
	obs_enum_hotkeys(
		[](void *data, obs_hotkey_id id, obs_hotkey_t *key) {
			data_t &d = *static_cast<data_t *>(data);
			if (id != get<2>(d))
				LayoutHotkey(get<3>(d), id, key, get<0>(d), get<1>(d));
			return true;
		},
		&data);

	for (auto keyId : pairIds) {
		auto data1 = pairLabels.find(keyId);
		if (data1 == end(pairLabels))
			continue;

		auto &label1 = data1->second.second;
		if (label1->pairPartner)
			continue;

		auto data2 = pairLabels.find(data1->second.first);
		if (data2 == end(pairLabels))
			continue;

		auto &label2 = data2->second.second;
		if (label2->pairPartner)
			continue;

		QString tt = QTStr("Basic.Settings.Hotkeys.Pair");
		auto name1 = label1->text();
		auto name2 = label2->text();

		auto Update = [&](OBSHotkeyLabel *label, const QString &name, OBSHotkeyLabel *other,
				  const QString &otherName) {
			QString string = other->property("fullName").value<QString>();

			if (string.isEmpty() || string.isNull())
				string = otherName;

			label->setToolTip(tt.arg(string));
			label->setText(name + " *");
			label->pairPartner = other;
		};
		Update(label1, name1, label2, name2);
		Update(label2, name2, label1, name1);
	}

	AddHotkeys(*hotkeysLayout, obs_output_get_name, outputs);
	AddHotkeys(*hotkeysLayout, obs_source_get_name, scenes);
	AddHotkeys(*hotkeysLayout, obs_source_get_name, sources);
	AddHotkeys(*hotkeysLayout, obs_encoder_get_name, encoders);
	AddHotkeys(*hotkeysLayout, obs_service_get_name, services);

	ScanDuplicateHotkeys(hotkeysLayout);

	/* After this function returns the UI can still be unresponsive for a bit.
	 * So by deferring the call to unsetCursor() to the Qt event loop it will
	 * take until it has actually finished processing the created widgets
	 * before the cursor is reset. */
	QTimer::singleShot(1, this, &OBSBasicSettings::unsetCursor);
	hotkeysLoaded = true;
}

void OBSBasicSettings::LoadSettings(bool changedOnly)
{
	if (!changedOnly || generalChanged)
		LoadGeneralSettings();
	if (!changedOnly || outputsChanged)
		LoadOutputSettings();
	if (!changedOnly || audioChanged)
		LoadAudioSettings();
	if (!changedOnly || videoChanged)
		LoadVideoSettings();
	if (!changedOnly || a11yChanged)
		LoadA11ySettings();
	if (!changedOnly || appearanceChanged)
		LoadAppearanceSettings();
	if (!changedOnly || advancedChanged)
		LoadAdvancedSettings();
}

void OBSBasicSettings::SaveGeneralSettings()
{
	int languageIndex = ui->language->currentIndex();
	QVariant langData = ui->language->itemData(languageIndex);
	string language = langData.toString().toStdString();

	if (WidgetChanged(ui->language))
		config_set_string(App()->GetUserConfig(), "General", "Language", language.c_str());

#if defined(_WIN32) || defined(ENABLE_SPARKLE_UPDATER)
	if (WidgetChanged(ui->enableAutoUpdates))
		config_set_bool(App()->GetAppConfig(), "General", "EnableAutoUpdates",
				ui->enableAutoUpdates->isChecked());
	int branchIdx = ui->updateChannelBox->currentIndex();
	QString branchName = ui->updateChannelBox->itemData(branchIdx).toString();

	if (WidgetChanged(ui->updateChannelBox)) {
		config_set_string(App()->GetAppConfig(), "General", "UpdateBranch", QT_TO_UTF8(branchName));
		forceUpdateCheck = true;
	}
#endif
#ifdef _WIN32
	if (ui->hideOBSFromCapture && WidgetChanged(ui->hideOBSFromCapture)) {
		bool hide_window = ui->hideOBSFromCapture->isChecked();
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "HideOBSWindowsFromCapture", hide_window);

		QWindowList windows = QGuiApplication::allWindows();
		for (auto window : windows) {
			if (window->isVisible()) {
				main->SetDisplayAffinity(window);
			}
		}

		blog(LOG_INFO, "Hide OBS windows from screen capture: %s", hide_window ? "true" : "false");
	}
#endif
	if (WidgetChanged(ui->openStatsOnStartup))
		config_set_bool(main->Config(), "General", "OpenStatsOnStartup", ui->openStatsOnStartup->isChecked());
	if (WidgetChanged(ui->snappingEnabled))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SnappingEnabled",
				ui->snappingEnabled->isChecked());
	if (WidgetChanged(ui->screenSnapping))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "ScreenSnapping",
				ui->screenSnapping->isChecked());
	if (WidgetChanged(ui->centerSnapping))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "CenterSnapping",
				ui->centerSnapping->isChecked());
	if (WidgetChanged(ui->sourceSnapping))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SourceSnapping",
				ui->sourceSnapping->isChecked());
	if (WidgetChanged(ui->snapDistance))
		config_set_double(App()->GetUserConfig(), "BasicWindow", "SnapDistance", ui->snapDistance->value());
	if (WidgetChanged(ui->overflowAlwaysVisible) || WidgetChanged(ui->overflowHide) ||
	    WidgetChanged(ui->overflowSelectionHide)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "OverflowAlwaysVisible",
				ui->overflowAlwaysVisible->isChecked());
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "OverflowHidden", ui->overflowHide->isChecked());
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "OverflowSelectionHidden",
				ui->overflowSelectionHide->isChecked());
		main->UpdatePreviewOverflowSettings();
	}
	if (WidgetChanged(ui->previewSafeAreas)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "ShowSafeAreas",
				ui->previewSafeAreas->isChecked());
		main->UpdatePreviewSafeAreas();
	}

	if (WidgetChanged(ui->previewSpacingHelpers)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SpacingHelpersEnabled",
				ui->previewSpacingHelpers->isChecked());
		main->UpdatePreviewSpacingHelpers();
	}

	if (WidgetChanged(ui->doubleClickSwitch))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "TransitionOnDoubleClick",
				ui->doubleClickSwitch->isChecked());
	if (WidgetChanged(ui->automaticSearch))
		config_set_bool(App()->GetUserConfig(), "General", "AutomaticCollectionSearch",
				ui->automaticSearch->isChecked());

	config_set_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStartingStream",
			ui->warnBeforeStreamStart->isChecked());
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingStream",
			ui->warnBeforeStreamStop->isChecked());
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingRecord",
			ui->warnBeforeRecordStop->isChecked());

	if (WidgetChanged(ui->hideProjectorCursor)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "HideProjectorCursor",
				ui->hideProjectorCursor->isChecked());
		main->UpdateProjectorHideCursor();
	}

	if (WidgetChanged(ui->projectorAlwaysOnTop)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "ProjectorAlwaysOnTop",
				ui->projectorAlwaysOnTop->isChecked());
#if defined(_WIN32) || defined(__APPLE__)
		main->UpdateProjectorAlwaysOnTop(ui->projectorAlwaysOnTop->isChecked());
#else
		main->ResetProjectors();
#endif
	}

	if (WidgetChanged(ui->recordWhenStreaming))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming",
				ui->recordWhenStreaming->isChecked());
	if (WidgetChanged(ui->keepRecordStreamStops))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops",
				ui->keepRecordStreamStops->isChecked());

	if (WidgetChanged(ui->replayWhileStreaming))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming",
				ui->replayWhileStreaming->isChecked());
	if (WidgetChanged(ui->keepReplayStreamStops))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops",
				ui->keepReplayStreamStops->isChecked());

	if (WidgetChanged(ui->systemTrayEnabled)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayEnabled",
				ui->systemTrayEnabled->isChecked());

		main->SystemTray(false);
	}

	if (WidgetChanged(ui->systemTrayWhenStarted))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayWhenStarted",
				ui->systemTrayWhenStarted->isChecked());

	if (WidgetChanged(ui->systemTrayAlways))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayMinimizeToTray",
				ui->systemTrayAlways->isChecked());

	if (WidgetChanged(ui->saveProjectors))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "SaveProjectors",
				ui->saveProjectors->isChecked());

	if (WidgetChanged(ui->closeProjectors))
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "CloseExistingProjectors",
				ui->closeProjectors->isChecked());

	if (WidgetChanged(ui->studioPortraitLayout)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "StudioPortraitLayout",
				ui->studioPortraitLayout->isChecked());

		main->ResetUI();
	}

	if (WidgetChanged(ui->prevProgLabelToggle)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "StudioModeLabels",
				ui->prevProgLabelToggle->isChecked());

		main->ResetUI();
	}

	bool multiviewChanged = false;
	if (WidgetChanged(ui->multiviewMouseSwitch)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewMouseSwitch",
				ui->multiviewMouseSwitch->isChecked());
		multiviewChanged = true;
	}

	if (WidgetChanged(ui->multiviewDrawNames)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewDrawNames",
				ui->multiviewDrawNames->isChecked());
		multiviewChanged = true;
	}

	if (WidgetChanged(ui->multiviewDrawAreas)) {
		config_set_bool(App()->GetUserConfig(), "BasicWindow", "MultiviewDrawAreas",
				ui->multiviewDrawAreas->isChecked());
		multiviewChanged = true;
	}

	if (WidgetChanged(ui->multiviewLayout)) {
		config_set_int(App()->GetUserConfig(), "BasicWindow", "MultiviewLayout",
			       ui->multiviewLayout->currentData().toInt());
		multiviewChanged = true;
	}

	if (multiviewChanged)
		OBSProjector::UpdateMultiviewProjectors();
}

void OBSBasicSettings::SaveVideoSettings()
{
	QString baseResolution = ui->baseResolution->currentText();
	QString outputResolution = ui->outputResolution->currentText();
	int fpsType = ui->fpsType->currentIndex();
	uint32_t cx = 0, cy = 0;

	/* ------------------- */

	if (WidgetChanged(ui->baseResolution) && ConvertResText(QT_TO_UTF8(baseResolution), cx, cy)) {
		config_set_uint(main->Config(), "Video", "BaseCX", cx);
		config_set_uint(main->Config(), "Video", "BaseCY", cy);
	}

	if (WidgetChanged(ui->outputResolution) && ConvertResText(QT_TO_UTF8(outputResolution), cx, cy)) {
		config_set_uint(main->Config(), "Video", "OutputCX", cx);
		config_set_uint(main->Config(), "Video", "OutputCY", cy);
	}

	if (WidgetChanged(ui->fpsType))
		config_set_uint(main->Config(), "Video", "FPSType", fpsType);

	SaveCombo(ui->fpsCommon, "Video", "FPSCommon");
	SaveSpinBox(ui->fpsInteger, "Video", "FPSInt");
	SaveSpinBox(ui->fpsNumerator, "Video", "FPSNum");
	SaveSpinBox(ui->fpsDenominator, "Video", "FPSDen");
	SaveComboData(ui->downscaleFilter, "Video", "ScaleType");
}

void OBSBasicSettings::SaveAdvancedSettings()
{
	QString lastMonitoringDevice = config_get_string(main->Config(), "Audio", "MonitoringDeviceId");

#ifdef _WIN32
	if (WidgetChanged(ui->renderer))
		config_set_string(App()->GetAppConfig(), "Video", "Renderer", QT_TO_UTF8(ui->renderer->currentText()));

	std::string priority = QT_TO_UTF8(ui->processPriority->currentData().toString());
	config_set_string(App()->GetAppConfig(), "General", "ProcessPriority", priority.c_str());
	if (main->Active())
		SetProcessPriority(priority.c_str());

	SaveCheckBox(ui->enableNewSocketLoop, "Output", "NewSocketLoopEnable");
	SaveCheckBox(ui->enableLowLatencyMode, "Output", "LowLatencyEnable");
#endif
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
	bool browserHWAccel = ui->browserHWAccel->isChecked();
	config_set_bool(App()->GetAppConfig(), "General", "BrowserHWAccel", browserHWAccel);
#endif

	if (WidgetChanged(ui->hotkeyFocusType)) {
		QString str = GetComboData(ui->hotkeyFocusType);
		config_set_string(App()->GetUserConfig(), "General", "HotkeyFocusType", QT_TO_UTF8(str));
	}

#ifdef __APPLE__
	if (WidgetChanged(ui->disableOSXVSync)) {
		bool disable = ui->disableOSXVSync->isChecked();
		config_set_bool(App()->GetAppConfig(), "Video", "DisableOSXVSync", disable);
		EnableOSXVSync(!disable);
	}
	if (WidgetChanged(ui->resetOSXVSync))
		config_set_bool(App()->GetAppConfig(), "Video", "ResetOSXVSyncOnExit", ui->resetOSXVSync->isChecked());
#endif

	SaveSpinBox(ui->sdrWhiteLevel, "Video", "SdrWhiteLevel");
	SaveSpinBox(ui->hdrNominalPeakLevel, "Video", "HdrNominalPeakLevel");
	if (obs_audio_monitoring_available()) {
		SaveCombo(ui->monitoringDevice, "Audio", "MonitoringDeviceName");
		SaveComboData(ui->monitoringDevice, "Audio", "MonitoringDeviceId");
	}

#ifdef _WIN32
	if (WidgetChanged(ui->disableAudioDucking)) {
		bool disable = ui->disableAudioDucking->isChecked();
		config_set_bool(App()->GetAppConfig(), "Audio", "DisableAudioDucking", disable);
		DisableAudioDucking(disable);
	}
#endif

	if (WidgetChanged(ui->confirmOnExit))
		config_set_bool(App()->GetUserConfig(), "General", "ConfirmOnExit", ui->confirmOnExit->isChecked());

	SaveEdit(ui->filenameFormatting, "Output", "FilenameFormatting");
	SaveEdit(ui->advRBPrefix, "AdvOut", "RecRBPrefix");
	SaveEdit(ui->advRBSuffix, "AdvOut", "RecRBSuffix");
	SaveCheckBox(ui->overwriteIfExists, "Output", "OverwriteIfExists");
	SaveCheckBox(ui->streamDelayEnable, "Output", "DelayEnable");
	SaveSpinBox(ui->streamDelaySec, "Output", "DelaySec");
	SaveCheckBox(ui->streamDelayPreserve, "Output", "DelayPreserve");
	SaveCheckBox(ui->reconnectEnable, "Output", "Reconnect");
	SaveSpinBox(ui->reconnectRetryDelay, "Output", "RetryDelay");
	SaveSpinBox(ui->reconnectMaxRetries, "Output", "MaxRetries");
	SaveComboData(ui->bindToIP, "Output", "BindIP");
	SaveComboData(ui->ipFamily, "Output", "IPFamily");
	SaveCheckBox(ui->autoRemux, "Video", "AutoRemux");
	SaveCheckBox(ui->dynBitrate, "Output", "DynamicBitrate");

	if (obs_audio_monitoring_available()) {
		QString newDevice = ui->monitoringDevice->currentData().toString();

		if (lastMonitoringDevice != newDevice) {
			obs_set_audio_monitoring_device(QT_TO_UTF8(ui->monitoringDevice->currentText()),
							QT_TO_UTF8(newDevice));

			blog(LOG_INFO, "Audio monitoring device:\n\tname: %s\n\tid: %s",
			     QT_TO_UTF8(ui->monitoringDevice->currentText()), QT_TO_UTF8(newDevice));
		}
	}
}

static inline const char *RecTypeFromIdx(int idx)
{
	if (idx == 1)
		return "FFmpeg";
	else
		return "Standard";
}

static inline const char *SplitFileTypeFromIdx(int idx)
{
	if (idx == 1)
		return "Size";
	else if (idx == 2)
		return "Manual";
	else
		return "Time";
}

static void WriteJsonData(OBSPropertiesView *view, const char *path)
{
	if (!view || !WidgetChanged(view))
		return;

	const OBSBasic *basic = OBSBasic::Get();
	const OBSProfile &currentProfile = basic->GetCurrentProfile();

	const std::filesystem::path jsonFilePath = currentProfile.path / std::filesystem::u8path(path);

	if (!jsonFilePath.empty()) {
		obs_data_t *settings = view->GetSettings();
		if (settings) {
			obs_data_save_json_safe(settings, jsonFilePath.u8string().c_str(), "tmp", "bak");
		}
	}
}

static void SaveTrackIndex(config_t *config, const char *section, const char *name, QAbstractButton *check1,
			   QAbstractButton *check2, QAbstractButton *check3, QAbstractButton *check4,
			   QAbstractButton *check5, QAbstractButton *check6)
{
	if (check1->isChecked())
		config_set_int(config, section, name, 1);
	else if (check2->isChecked())
		config_set_int(config, section, name, 2);
	else if (check3->isChecked())
		config_set_int(config, section, name, 3);
	else if (check4->isChecked())
		config_set_int(config, section, name, 4);
	else if (check5->isChecked())
		config_set_int(config, section, name, 5);
	else if (check6->isChecked())
		config_set_int(config, section, name, 6);
}

void OBSBasicSettings::SaveFormat(QComboBox *combo)
{
	QVariant v = combo->currentData();
	if (!v.isNull()) {
		auto format = v.value<FFmpegFormat>();
		config_set_string(main->Config(), "AdvOut", "FFFormat", format.name);
		config_set_string(main->Config(), "AdvOut", "FFFormatMimeType", format.mime_type);

		const char *ext = format.extensions;
		string extStr = ext ? ext : "";

		char *comma = strchr(&extStr[0], ',');
		if (comma)
			*comma = 0;

		config_set_string(main->Config(), "AdvOut", "FFExtension", extStr.c_str());
	} else {
		config_set_string(main->Config(), "AdvOut", "FFFormat", nullptr);
		config_set_string(main->Config(), "AdvOut", "FFFormatMimeType", nullptr);

		config_remove_value(main->Config(), "AdvOut", "FFExtension");
	}
}

void OBSBasicSettings::SaveEncoder(QComboBox *combo, const char *section, const char *value)
{
	QVariant v = combo->currentData();
	FFmpegCodec cd{};
	if (!v.isNull())
		cd = v.value<FFmpegCodec>();

	config_set_int(main->Config(), section, QT_TO_UTF8(QString("%1Id").arg(value)), cd.id);
	if (cd.id != 0)
		config_set_string(main->Config(), section, value, cd.name);
	else
		config_set_string(main->Config(), section, value, nullptr);
}

void OBSBasicSettings::SaveOutputSettings()
{
	curAdvStreamEncoder = GetComboData(ui->advOutEncoder);

	SaveComboData(ui->advOutEncoder, "AdvOut", "Encoder");
	SaveComboData(ui->advOutAEncoder, "AdvOut", "AudioEncoder");
	/* The retired rescale family is not written any more: SaveCombo(ui->advOutRescale, "RescaleRes"),
	 * SaveComboData(ui->advOutRescaleFilter, "RescaleFilter") and the StreamFpsDivisor line each wrote a
	 * [AdvOut] key from a combo the page hides (the probe measures all nine widgets HIDDEN), which is how
	 * a profile ended up carrying "1920x1080" from a Video-page value the user had long since changed -
	 * and the encoders honoured it. EncoderShapeSource in EncoderPool.hpp. */
	SaveTrackIndex(main->Config(), "AdvOut", "TrackIndex", ui->advOutTrack1, ui->advOutTrack2, ui->advOutTrack3,
		       ui->advOutTrack4, ui->advOutTrack5, ui->advOutTrack6);
	config_set_int(main->Config(), "AdvOut", "StreamMultiTrackAudioMixes", AdvOutGetStreamingSelectedAudioTracks());
	config_set_string(main->Config(), "AdvOut", "RecType", RecTypeFromIdx(ui->advOutRecType->currentIndex()));

	curAdvRecordEncoder = GetComboData(ui->advOutRecEncoder);

	/* The container, the folder and the file-name spacing are written by the profile recorder's card
	 * in OBSBasicSettings_Recordings.cpp (its save block stages the same three [AdvOut] keys from the
	 * staged model). Saving them here too would leave the tab holding a copy of a value the card owns.
	 *
	 * The two encoder combos are not saved any more, for the same reason seen from the other side: the box
	 * that held them is hidden (OBSBasicSettings_Recordings.cpp hides advOutRecTopContainer), so this was a
	 * writer nobody could see the effect of - and it wrote the one key that decides what the recorder
	 * encodes with. A profile carried obs_x265 there for two months with no row on any page naming it
	 * (AGENTS 9.11). The recorder's encoder is a pool definition now, the card owns it, and
	 * StreamingDestinations::migrateProfileRecorderToOwnDef consumes the legacy key into one; both keys stay
	 * readable for a profile that still names them by hand, and nothing in this build writes them. */
	/* RecRescaleRes / RecRescaleFilter / RecFpsDivisor are not written either - the same invisible writer
	 * over the hidden advOutRec* combos, and the same retirement (EncoderShapeSource). */
	SaveEdit(ui->advOutMuxCustom, "AdvOut", "RecMuxerCustom");
	SaveCheckBox(ui->advOutSplitFile, "AdvOut", "RecSplitFile");
	config_set_string(main->Config(), "AdvOut", "RecSplitFileType",
			  SplitFileTypeFromIdx(ui->advOutSplitFileType->currentIndex()));
	SaveSpinBox(ui->advOutSplitFileTime, "AdvOut", "RecSplitFileTime");
	SaveSpinBox(ui->advOutSplitFileSize, "AdvOut", "RecSplitFileSize");

	config_set_int(main->Config(), "AdvOut", "RecTracks", AdvOutGetSelectedAudioTracks());

	config_set_int(main->Config(), "AdvOut", "FLVTrack", CurrentFLVTrack());

	config_set_bool(main->Config(), "AdvOut", "FFOutputToFile",
			ui->advOutFFType->currentIndex() == 0 ? true : false);
	SaveEdit(ui->advOutFFRecPath, "AdvOut", "FFFilePath");
	SaveCheckBox(ui->advOutFFNoSpace, "AdvOut", "FFFileNameWithoutSpace");
	SaveEdit(ui->advOutFFURL, "AdvOut", "FFURL");
	SaveFormat(ui->advOutFFFormat);
	SaveEdit(ui->advOutFFMCfg, "AdvOut", "FFMCustom");
	SaveSpinBox(ui->advOutFFVBitrate, "AdvOut", "FFVBitrate");
	SaveSpinBox(ui->advOutFFVGOPSize, "AdvOut", "FFVGOPSize");
	SaveCheckBox(ui->advOutFFUseRescale, "AdvOut", "FFRescale");
	SaveCheckBox(ui->advOutFFIgnoreCompat, "AdvOut", "FFIgnoreCompat");
	SaveCombo(ui->advOutFFRescale, "AdvOut", "FFRescaleRes");
	SaveEncoder(ui->advOutFFVEncoder, "AdvOut", "FFVEncoder");
	SaveEdit(ui->advOutFFVCfg, "AdvOut", "FFVCustom");
	SaveSpinBox(ui->advOutFFABitrate, "AdvOut", "FFABitrate");
	SaveEncoder(ui->advOutFFAEncoder, "AdvOut", "FFAEncoder");
	SaveEdit(ui->advOutFFACfg, "AdvOut", "FFACustom");
	config_set_int(main->Config(), "AdvOut", "FFAudioMixes",
		       (ui->advOutFFTrack1->isChecked() ? (1 << 0) : 0) |
			       (ui->advOutFFTrack2->isChecked() ? (1 << 1) : 0) |
			       (ui->advOutFFTrack3->isChecked() ? (1 << 2) : 0) |
			       (ui->advOutFFTrack4->isChecked() ? (1 << 3) : 0) |
			       (ui->advOutFFTrack5->isChecked() ? (1 << 4) : 0) |
			       (ui->advOutFFTrack6->isChecked() ? (1 << 5) : 0));
	SaveCombo(ui->advOutTrack1Bitrate, "AdvOut", "Track1Bitrate");
	SaveCombo(ui->advOutTrack2Bitrate, "AdvOut", "Track2Bitrate");
	SaveCombo(ui->advOutTrack3Bitrate, "AdvOut", "Track3Bitrate");
	SaveCombo(ui->advOutTrack4Bitrate, "AdvOut", "Track4Bitrate");
	SaveCombo(ui->advOutTrack5Bitrate, "AdvOut", "Track5Bitrate");
	SaveCombo(ui->advOutTrack6Bitrate, "AdvOut", "Track6Bitrate");
	{
		bool adv_aac_available = (ui->advOutAEncoder->currentData().toString() == "CoreAudio_AAC" ||
					  ui->advOutRecAEncoder->currentData().toString() == "CoreAudio_AAC") &&
					 EncoderAvailable("CoreAudio_AAC");
		QToolButton *track_modes[] = {ui->advOutTrack1BitrateMode, ui->advOutTrack2BitrateMode,
					      ui->advOutTrack3BitrateMode, ui->advOutTrack4BitrateMode,
					      ui->advOutTrack5BitrateMode, ui->advOutTrack6BitrateMode};
		QSpinBox *track_qualities[] = {ui->advOutTrack1Quality, ui->advOutTrack2Quality,
					       ui->advOutTrack3Quality, ui->advOutTrack4Quality,
					       ui->advOutTrack5Quality, ui->advOutTrack6Quality};
		for (size_t i = 0; i < 6; i++) {
			std::string mode_key = "Track";
			mode_key += std::to_string(i + 1);
			mode_key += "BitrateMode";
			std::string quality_key = "Track";
			quality_key += std::to_string(i + 1);
			quality_key += "QualityTarget";

			bool vbr_mode = adv_aac_available && track_modes[i]->isChecked();
			config_set_string(main->Config(), "AdvOut", mode_key.c_str(), vbr_mode ? "VBR" : "CBR");
			config_set_int(main->Config(), "AdvOut", quality_key.c_str(), track_qualities[i]->value());
		}
	}
	SaveEdit(ui->advOutTrack1Name, "AdvOut", "Track1Name");
	SaveEdit(ui->advOutTrack2Name, "AdvOut", "Track2Name");
	SaveEdit(ui->advOutTrack3Name, "AdvOut", "Track3Name");
	SaveEdit(ui->advOutTrack4Name, "AdvOut", "Track4Name");
	SaveEdit(ui->advOutTrack5Name, "AdvOut", "Track5Name");
	SaveEdit(ui->advOutTrack6Name, "AdvOut", "Track6Name");

	if (vodTrackCheckbox) {
		SaveCheckBox(vodTrackCheckbox, "AdvOut", "VodTrackEnabled");
		SaveTrackIndex(main->Config(), "AdvOut", "VodTrackIndex", vodTrack[0], vodTrack[1], vodTrack[2],
			       vodTrack[3], vodTrack[4], vodTrack[5]);
	}

	SaveCheckBox(ui->advReplayBuf, "AdvOut", "RecRB");
	SaveSpinBox(ui->advRBSecMax, "AdvOut", "RecRBTime");
	SaveSpinBox(ui->advRBMegsMax, "AdvOut", "RecRBSize");

	WriteJsonData(streamEncoderProps, "streamEncoder.json");
	WriteJsonData(recordEncoderProps, "recordEncoder.json");
	/* B25: the Recordings page's writers and the handler reset are NOT here: they moved to SaveSettings(),
	 * after SaveDestinationsSettings() has written encoders.json. The reference files name definitions by id
	 * and the handler reads both files off the profile directory, so the pool has to be on disk first. */
}

void OBSBasicSettings::SaveAudioSettings()
{
	QString sampleRateStr = ui->sampleRate->currentText();
	int channelSetupIdx = ui->channelSetup->currentIndex();

	const char *channelSetup;
	switch (channelSetupIdx) {
	case 0:
		channelSetup = "Mono";
		break;
	case 1:
		channelSetup = "Stereo";
		break;
	case 2:
		channelSetup = "2.1";
		break;
	case 3:
		channelSetup = "4.0";
		break;
	case 4:
		channelSetup = "4.1";
		break;
	case 5:
		channelSetup = "5.1";
		break;
	case 6:
		channelSetup = "7.1";
		break;

	default:
		channelSetup = "Stereo";
		break;
	}

	int sampleRate = 44100;
	if (sampleRateStr == "48 kHz")
		sampleRate = 48000;

	if (WidgetChanged(ui->sampleRate))
		config_set_uint(main->Config(), "Audio", "SampleRate", sampleRate);

	if (WidgetChanged(ui->channelSetup))
		config_set_string(main->Config(), "Audio", "ChannelSetup", channelSetup);

	if (WidgetChanged(ui->meterDecayRate)) {
		double meterDecayRate;
		switch (ui->meterDecayRate->currentIndex()) {
		case 0:
			meterDecayRate = VOLUME_METER_DECAY_FAST;
			break;
		case 1:
			meterDecayRate = VOLUME_METER_DECAY_MEDIUM;
			break;
		case 2:
			meterDecayRate = VOLUME_METER_DECAY_SLOW;
			break;
		default:
			meterDecayRate = VOLUME_METER_DECAY_FAST;
			break;
		}
		config_set_double(main->Config(), "Audio", "MeterDecayRate", meterDecayRate);

		main->UpdateVolumeControlsDecayRate();
	}

	if (WidgetChanged(ui->peakMeterType)) {
		uint32_t peakMeterTypeIdx = ui->peakMeterType->currentIndex();
		config_set_uint(main->Config(), "Audio", "PeakMeterType", peakMeterTypeIdx);

		main->UpdateVolumeControlsPeakMeterType();
	}

	if (WidgetChanged(ui->lowLatencyBuffering)) {
		bool enableLLAudioBuffering = ui->lowLatencyBuffering->isChecked();
		config_set_bool(App()->GetUserConfig(), "Audio", "LowLatencyAudioBuffering", enableLLAudioBuffering);
	}

	for (auto &audioSource : audioSources) {
		auto source = OBSGetStrongRef(get<0>(audioSource));
		if (!source)
			continue;

		auto &ptmCB = get<1>(audioSource);
		auto &ptmSB = get<2>(audioSource);
		auto &pttCB = get<3>(audioSource);
		auto &pttSB = get<4>(audioSource);

		obs_source_enable_push_to_mute(source, ptmCB->isChecked());
		obs_source_set_push_to_mute_delay(source, ptmSB->value());

		obs_source_enable_push_to_talk(source, pttCB->isChecked());
		obs_source_set_push_to_talk_delay(source, pttSB->value());
	}

	auto UpdateAudioDevice = [this](bool input, QComboBox *combo, const char *name, int index) {
		main->ResetAudioDevice(input ? App()->InputAudioSource() : App()->OutputAudioSource(),
				       QT_TO_UTF8(GetComboData(combo)), Str(name), index);
	};

	UpdateAudioDevice(false, ui->desktopAudioDevice1, "Basic.DesktopDevice1", 1);
	UpdateAudioDevice(false, ui->desktopAudioDevice2, "Basic.DesktopDevice2", 2);
	UpdateAudioDevice(true, ui->auxAudioDevice1, "Basic.AuxDevice1", 3);
	UpdateAudioDevice(true, ui->auxAudioDevice2, "Basic.AuxDevice2", 4);
	UpdateAudioDevice(true, ui->auxAudioDevice3, "Basic.AuxDevice3", 5);
	UpdateAudioDevice(true, ui->auxAudioDevice4, "Basic.AuxDevice4", 6);
	main->SaveProject();
}

void OBSBasicSettings::SaveHotkeySettings()
{
	const auto &config = main->Config();

	using namespace std;

	std::vector<obs_key_combination> combinations;
	for (auto &hotkey : hotkeys) {
		auto &hw = *hotkey.second;
		if (!hw.Changed())
			continue;

		hw.Save(combinations);

		if (!hotkey.first)
			continue;

		OBSDataArrayAutoRelease array = obs_hotkey_save(hw.id);
		OBSDataAutoRelease data = obs_data_create();
		obs_data_set_array(data, "bindings", array);
		const char *json = obs_data_get_json(data);
		config_set_string(config, "Hotkeys", hw.name.c_str(), json);
	}

	if (!main->outputHandler || !main->outputHandler->replayBuffer)
		return;

	const char *id = obs_obj_get_id(main->outputHandler->replayBuffer);
	if (strcmp(id, "replay_buffer") == 0) {
		OBSDataAutoRelease hotkeys = obs_hotkeys_save_output(main->outputHandler->replayBuffer);
		config_set_string(config, "Hotkeys", "ReplayBuffer", obs_data_get_json(hotkeys));
	}
}

#define MINOR_SEPARATOR "------------------------------------------------"

static void AddChangedVal(std::string &changed, const char *str)
{
	if (changed.size())
		changed += ", ";
	changed += str;
}

void OBSBasicSettings::SaveSettings()
{
	if (generalChanged)
		SaveGeneralSettings();
	if (outputsChanged)
		SaveOutputSettings();
	if (audioChanged)
		SaveAudioSettings();
	if (videoChanged)
		SaveVideoSettings();
	if (hotkeysChanged)
		SaveHotkeySettings();
	if (a11yChanged)
		SaveA11ySettings();
	if (advancedChanged)
		SaveAdvancedSettings();
	if (appearanceChanged)
		SaveAppearanceSettings();
	if (destinationsChanged)
		SaveDestinationsSettings();
	/* The recording cards' two files and the handler that reads them, last - after the destinations page
	 * has written encoders.json. A recording reference names definitions **by id**, and AdvancedOutput's
	 * constructor loads the pool and the reference file straight off the profile directory, so the pool has
	 * to be on disk before the file that points into it. They used to sit at the tail of
	 * SaveOutputSettings(), which runs twelve lines above: a definition a recording card had just staged
	 * (CreateTrackAudioDef, into destinationEdits) was named by the reference file while encoders.json did
	 * not have it yet, and the handler refused - by exception, from a Qt slot, which is how the app died
	 * mid-Settings on 2026-12-05 with the profile left unbootable behind it. One pair, one write order. */
	if (outputsChanged) {
		SaveRecordingSections();
		SaveRecordingEncoderRefs();
		main->ResetOutputs();
	}
	if (videoChanged || advancedChanged) {
		if (main->ResetVideo() == OBS_VIDEO_CURRENTLY_ACTIVE) {
			/* The values are in the profile and the canvas is not. Say it on the page the user is
			 * standing on, with the string this tab already owns - a change that quietly did not
			 * happen is the shape that reads as "the setting is decorative" (AGENTS 9.14). */
			ui->videoMsg->setText(QTStr("Basic.Settings.Video.CurrentlyActive"));
		}
		/* The canvas the destination cards read their ceilings from has moved - or it has not, and the
		 * line above says so. Restate the cards in place, never rebuild them: a rebuild tears down the
		 * very fields this pass exists to restate and collapses the sections the user is working in
		 * (AGENTS 9.12), and it would not say anything the card's own restatement does not. */
		RestateDestinationCanvasCeilings();
	}

	config_save_safe(main->Config(), "tmp", nullptr);
	config_save_safe(App()->GetUserConfig(), "tmp", nullptr);
	main->SaveProject();

	if (Changed()) {
		std::string changed;
		if (generalChanged)
			AddChangedVal(changed, "general");
		if (outputsChanged)
			AddChangedVal(changed, "outputs");
		if (audioChanged)
			AddChangedVal(changed, "audio");
		if (videoChanged)
			AddChangedVal(changed, "video");
		if (hotkeysChanged)
			AddChangedVal(changed, "hotkeys");
		if (a11yChanged)
			AddChangedVal(changed, "a11y");
		if (appearanceChanged)
			AddChangedVal(changed, "appearance");
		if (destinationsChanged)
			AddChangedVal(changed, "destinations");
		if (advancedChanged)
			AddChangedVal(changed, "advanced");

		blog(LOG_INFO, "Settings changed (%s)", changed.c_str());
		blog(LOG_INFO, MINOR_SEPARATOR);
	}

	bool langChanged = (ui->language->currentIndex() != prevLangIndex);
	bool audioRestart =
		(ui->channelSetup->currentIndex() != channelIndex || ui->sampleRate->currentIndex() != sampleRateIndex);
	bool browserHWAccelChanged = (ui->browserHWAccel && ui->browserHWAccel->isChecked() != prevBrowserAccel);

	if (langChanged || audioRestart || browserHWAccelChanged)
		restart = true;
	else
		restart = false;
}

bool OBSBasicSettings::QueryChanges()
{
	QMessageBox::StandardButton button;

	button = OBSMessageBox::question(this, QTStr("Basic.Settings.ConfirmTitle"), QTStr("Basic.Settings.Confirm"),
					 QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);

	if (button == QMessageBox::Cancel) {
		return false;
	} else if (button == QMessageBox::Yes) {
		if (!QueryAllowedToClose())
			return false;

		SaveSettings();
	} else {
		if (savedTheme != App()->GetTheme())
			App()->SetTheme(savedTheme->id);

		LoadSettings(true);
		restart = false;
	}

	ClearChanged();
	return true;
}

bool OBSBasicSettings::QueryAllowedToClose()
{
	bool invalidEncoder = false;
	bool invalidFormat = false;
	bool invalidTracks = false;
	if (ui->advOutRecEncoder->currentIndex() == -1 || ui->advOutEncoder->currentIndex() == -1 ||
	    ui->advOutRecAEncoder->currentIndex() == -1 || ui->advOutAEncoder->currentIndex() == -1)
		invalidEncoder = true;

	/* The container is a field of the profile recorder's card now (B25), so this is where the page asks
	 * the staged model instead of a combo it no longer carries: an empty container is the state the empty
	 * combo used to report, and saving it would hand the profile a recording with no file type to write.
	 * A card the page never built is not a missing choice - the profile's own value answers then. */
	const RecordingCardModel *primaryCard = FindRecordingCard("1");
	QString format = primaryCard ? primaryCard->format
				     : QString::fromUtf8(config_get_string(main->Config(), "AdvOut", "RecFormat2"));
	if (primaryCard && primaryCard->format.isEmpty())
		invalidFormat = true;

	if (AdvOutGetSelectedAudioTracks() == 0 && format != "flv")
		invalidTracks = true;
	if (AdvOutGetStreamingSelectedAudioTracks() == 0)
		invalidTracks = true;

	if (invalidEncoder) {
		OBSMessageBox::warning(this, QTStr("CodecCompat.CodecMissingOnExit.Title"),
				       QTStr("CodecCompat.CodecMissingOnExit.Text"));
		return false;
	} else if (invalidFormat) {
		OBSMessageBox::warning(this, QTStr("CodecCompat.ContainerMissingOnExit.Title"),
				       QTStr("CodecCompat.ContainerMissingOnExit.Text"));
		return false;
	} else if (invalidTracks) {
		OBSMessageBox::warning(this, QTStr("OutputWarnings.NoTracksSelectedOnExit.Title"),
				       QTStr("OutputWarnings.NoTracksSelectedOnExit.Text"));
		return false;
	}

	/* A destination whose endpoint the Output page cannot make sense of: half-typed, or the same stream key
	 * another destination already uploads with. Saving that would lose the edit or hand the profile a
	 * connection the ingest turns down, so the save is refused with the destination named. */
	if (const QString destinationProblem = DestinationServiceProblems(); !destinationProblem.isEmpty()) {
		OBSMessageBox::warning(this, QTStr("Basic.Settings.Stream.Destinations.Service.Error.Title"),
				       destinationProblem);
		return false;
	}

	return true;
}

void OBSBasicSettings::closeEvent(QCloseEvent *event)
{
	if (!AskIfCanCloseSettings())
		event->ignore();
}

void OBSBasicSettings::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);

	/* Reduce the height of the widget area if too tall compared to the screen
	 * size (e.g., 720p) with potential window decoration (e.g., titlebar). */
	const int titleBarHeight = QApplication::style()->pixelMetric(QStyle::PM_TitleBarHeight);
	const int maxHeight = round(screen()->availableGeometry().height() - titleBarHeight);
	if (size().height() >= maxHeight)
		resize(size().width(), maxHeight);
}

void OBSBasicSettings::reject()
{
	if (AskIfCanCloseSettings())
		close();
}

void OBSBasicSettings::on_listWidget_itemSelectionChanged()
{
	int row = ui->listWidget->currentRow();

	if (loading || row == pageIndex)
		return;

	if (!hotkeysLoaded && row == Pages::HOTKEYS) {
		setCursor(Qt::BusyCursor);
		/* Look, I know this /feels/ wrong, but the specific issue we're dealing with
		 * here means that the UI locks up immediately even when using "invokeMethod".
		 * So the only way for the user to see the loading message on the page is to
		 * give the Qt event loop a tiny bit of time to switch to the hotkey page,
		 * and only then start loading. This could maybe be done by subclassing QWidget
		 * for the hotkey page and then using showEvent() but I *really* don't want
		 * to deal with that right now. I've got better things to do with my life
		 * than to work around this god damn stupid issue for something we'll remove
		 * soon enough anyway. So this solution it is. */
		QTimer::singleShot(1, this, [&]() { LoadHotkeySettings(); });
	}

	pageIndex = row;
}

void OBSBasicSettings::UpdateYouTubeAppDockSettings()
{
#if defined(BROWSER_AVAILABLE) && defined(YOUTUBE_ENABLED)
	/* The dock belongs to the main window and follows the service this app is connected with, not a
	 * settings page: OBSBasic creates it at startup and on a profile switch, and this is the pass that
	 * refreshes it when Settings is applied. The Stream page's service combo is gone, so the session's
	 * service answers "is this YouTube" now - a retired page retires no main-window feature (AGENTS
	 * 9.11). The stream1Changed flag died with that page, so the dock is asked to update fully. */
	if (cef_js_avail) {
		obs_service_t *service_obj = main->GetService();
		const char *service_name = service_obj ? obs_service_get_name(service_obj) : nullptr;
		std::string service = service_name ? service_name : "";
		if (IsYouTubeService(service)) {
			if (!main->GetYouTubeAppDock()) {
				main->NewYouTubeAppDock();
			}
			main->GetYouTubeAppDock()->SettingsUpdated(true);
		} else {
			if (main->GetYouTubeAppDock()) {
				main->GetYouTubeAppDock()->AccountDisconnected();
			}
			main->DeleteYouTubeAppDock();
		}
	}
#endif
}

void OBSBasicSettings::on_buttonBox_clicked(QAbstractButton *button)
{
	QDialogButtonBox::ButtonRole val = ui->buttonBox->buttonRole(button);

	if (val == QDialogButtonBox::ApplyRole || val == QDialogButtonBox::AcceptRole) {
		if (!QueryAllowedToClose())
			return;

		SaveSettings();

		UpdateYouTubeAppDockSettings();
		ClearChanged();
	}

	if (val == QDialogButtonBox::AcceptRole || val == QDialogButtonBox::RejectRole) {
		if (val == QDialogButtonBox::RejectRole) {
			if (savedTheme != App()->GetTheme())
				App()->SetTheme(savedTheme->id);
		}
		ClearChanged();
		close();
	}
}

/* The folder of the profile's recorder is chosen on its card (recFolder_1, with its own Browse button)
 * since B25 retired this slot; only the ffmpeg recorder's path, which still lives on this tab, has a
 * browse slot left. */
void OBSBasicSettings::on_advOutFFPathBrowse_clicked()
{
	/* Seeded from the field it writes. It used to open at ui->advOutRecPath - the standard
	 * recorder's folder, a widget this page no longer carries - so the dialog started wherever that
	 * stale value pointed and not beside the file the ffmpeg recorder is about to write. */
	QString dir =
		SelectDirectory(this, QTStr("Basic.Settings.Output.SelectDirectory"), ui->advOutFFRecPath->text());
	if (dir.isEmpty())
		return;

	ui->advOutFFRecPath->setText(dir);
}

void OBSBasicSettings::on_advOutEncoder_currentIndexChanged()
{
	QString encoder = GetComboData(ui->advOutEncoder);
	if (!loading) {
		bool loadSettings = encoder == curAdvStreamEncoder;

		delete streamEncoderProps;
		streamEncoderProps = CreateEncoderPropertyView(QT_TO_UTF8(encoder),
							       loadSettings ? "streamEncoder.json" : nullptr, true);
		streamEncoderProps->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
		ui->advOutEncoderLayout->addWidget(streamEncoderProps);
		/* Re-picking the codec replaces the form, and the row goes with it: it is a row of that form
		 * now, placed and rebuilt by the view, so one encoder cannot end up with two headroom
		 * controls editing one pair (AGENTS 9.11). */
		InstallEncoderHeadroomRow(QT_TO_UTF8(encoder), streamEncoderProps, QStringLiteral("advStreamHeadroom"));
	}

	/* The legacy rescale controls stay hidden whatever the encoder is: they were re-shown here on every
	 * encoder pick, which resurrected a pair of widgets the page retired (OBSBasicSettings_Recordings.cpp
	 * hides the block, and the probe measures all nine HIDDEN). */
}

void OBSBasicSettings::on_advOutRecEncoder_currentIndexChanged(int idx)
{
	if (!loading) {
		delete recordEncoderProps;
		recordEncoderProps = nullptr;
	}

	if (idx <= 0)
		return;

	/* The three visibility lines that used to sit on either side of this slot are gone with round 148: the
	 * "Recording Settings" and "Encoder Settings" boxes are retired from the page (see
	 * SetupRecordingsSection, which is their only visibility owner now), and a slot that re-shows a retired
	 * box is the §9.19 half of the rule - the state was written twice and the later writer won, which the
	 * probe caught as an "Encoder Settings" box still on screen. What stays is the property view itself:
	 * AdvReplayBufferChanged reads its settings for the replay buffer's memory estimate, so the box being
	 * hidden may not turn the estimate into a guess. */

	QString encoder = GetComboData(ui->advOutRecEncoder);
	bool loadSettings = encoder == curAdvRecordEncoder;

	if (!loading) {
		recordEncoderProps = CreateEncoderPropertyView(QT_TO_UTF8(encoder),
							       loadSettings ? "recordEncoder.json" : nullptr, true);
		recordEncoderProps->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
		ui->advOutRecEncoderProps->layout()->addWidget(recordEncoderProps);
		/* Same, for the recording encoder picked from the combo. */
		InstallEncoderHeadroomRow(QT_TO_UTF8(encoder), recordEncoderProps, QStringLiteral("advRecordHeadroom"));
		connect(recordEncoderProps, &OBSPropertiesView::Changed, this,
			&OBSBasicSettings::AdvReplayBufferChanged);
	}
}

void OBSBasicSettings::on_advOutFFIgnoreCompat_stateChanged(int)
{
	/* Little hack to reload codecs when checked */
	on_advOutFFFormat_currentIndexChanged(ui->advOutFFFormat->currentIndex());
}

#define DEFAULT_CONTAINER_STR QTStr("Basic.Settings.Output.Adv.FFmpeg.FormatDescDef")

void OBSBasicSettings::on_advOutFFFormat_currentIndexChanged(int idx)
{
	const QVariant itemDataVariant = ui->advOutFFFormat->itemData(idx);

	if (!itemDataVariant.isNull()) {
		auto format = itemDataVariant.value<FFmpegFormat>();
		SetAdvOutputFFmpegEnablement(FFmpegCodecType::AUDIO, format.HasAudio(), false);
		SetAdvOutputFFmpegEnablement(FFmpegCodecType::VIDEO, format.HasVideo(), false);
		ReloadCodecs(format);

		ui->advOutFFFormatDesc->setText(format.long_name);

		FFmpegCodec defaultAudioCodecDesc = format.GetDefaultEncoder(FFmpegCodecType::AUDIO);
		FFmpegCodec defaultVideoCodecDesc = format.GetDefaultEncoder(FFmpegCodecType::VIDEO);
		SelectEncoder(ui->advOutFFAEncoder, defaultAudioCodecDesc.name, defaultAudioCodecDesc.id);
		SelectEncoder(ui->advOutFFVEncoder, defaultVideoCodecDesc.name, defaultVideoCodecDesc.id);
	} else {
		ui->advOutFFAEncoder->blockSignals(true);
		ui->advOutFFVEncoder->blockSignals(true);
		ui->advOutFFAEncoder->clear();
		ui->advOutFFVEncoder->clear();

		ui->advOutFFFormatDesc->setText(DEFAULT_CONTAINER_STR);
	}
}

void OBSBasicSettings::on_advOutFFAEncoder_currentIndexChanged(int idx)
{
	const QVariant itemDataVariant = ui->advOutFFAEncoder->itemData(idx);
	if (!itemDataVariant.isNull()) {
		auto desc = itemDataVariant.value<FFmpegCodec>();
		SetAdvOutputFFmpegEnablement(FFmpegCodecType::AUDIO, desc.id != 0 || desc.name != nullptr, true);
	}
}

void OBSBasicSettings::on_advOutFFVEncoder_currentIndexChanged(int idx)
{
	const QVariant itemDataVariant = ui->advOutFFVEncoder->itemData(idx);
	if (!itemDataVariant.isNull()) {
		auto desc = itemDataVariant.value<FFmpegCodec>();
		SetAdvOutputFFmpegEnablement(FFmpegCodecType::VIDEO, desc.id != 0 || desc.name != nullptr, true);
	}
}

void OBSBasicSettings::on_advOutFFType_currentIndexChanged(int idx)
{
	ui->advOutFFNoSpace->setHidden(idx != 0);
}

#define INVALID_RES_STR "Basic.Settings.Video.InvalidResolution"

static bool ValidResolutions(Ui::OBSBasicSettings *ui)
{
	QString baseRes = ui->baseResolution->lineEdit()->text();
	uint32_t cx, cy;

	if (!ConvertResText(QT_TO_UTF8(baseRes), cx, cy)) {
		ui->videoMsg->setText(QTStr(INVALID_RES_STR));
		return false;
	}

	bool lockedOutRes = !ui->outputResolution->isEditable();
	if (!lockedOutRes) {
		QString outRes = ui->outputResolution->lineEdit()->text();
		if (!ConvertResText(QT_TO_UTF8(outRes), cx, cy)) {
			ui->videoMsg->setText(QTStr(INVALID_RES_STR));
			return false;
		}
	}

	ui->videoMsg->setText("");
	return true;
}

void OBSBasicSettings::RecalcOutputResPixels(const char *resText)
{
	uint32_t newCX;
	uint32_t newCY;

	if (ConvertResText(resText, newCX, newCY) && newCX && newCY) {
		outputCX = newCX;
		outputCY = newCY;

		std::tuple<int, int> aspect = aspect_ratio(outputCX, outputCY);

		ui->scaledAspect->setText(
			QTStr("AspectRatio")
				.arg(QString::number(std::get<0>(aspect)), QString::number(std::get<1>(aspect))));
	}
}

bool OBSBasicSettings::AskIfCanCloseSettings()
{
	bool canCloseSettings = false;

	if (!Changed() || QueryChanges())
		canCloseSettings = true;

	if (forceUpdateCheck) {
		main->CheckForUpdates(false);
		forceUpdateCheck = false;
	}

	return canCloseSettings;
}

void OBSBasicSettings::on_filenameFormatting_textEdited(const QString &text)
{
	QString safeStr = text;

#ifdef __APPLE__
	safeStr.replace(QRegularExpression("[:]"), "");
#elif defined(_WIN32)
	safeStr.replace(QRegularExpression("[<>:\"\\|\\?\\*]"), "");
#else
	// TODO: Add filtering for other platforms
#endif

	if (text != safeStr)
		ui->filenameFormatting->setText(safeStr);
}

void OBSBasicSettings::on_outputResolution_editTextChanged(const QString &text)
{
	if (!loading) {
		RecalcOutputResPixels(QT_TO_UTF8(text));
		LoadDownscaleFilters();
	}
}

void OBSBasicSettings::on_baseResolution_editTextChanged(const QString &text)
{
	if (!loading && ValidResolutions(ui.get())) {
		QString baseResolution = text;
		uint32_t cx, cy;

		ConvertResText(QT_TO_UTF8(baseResolution), cx, cy);

		std::tuple<int, int> aspect = aspect_ratio(cx, cy);

		ui->baseAspect->setText(
			QTStr("AspectRatio")
				.arg(QString::number(std::get<0>(aspect)), QString::number(std::get<1>(aspect))));

		ResetDownscales(cx, cy);
	}
}

void OBSBasicSettings::GeneralChanged()
{
	if (!loading) {
		generalChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::OutputsChanged()
{
	if (!loading) {
		outputsChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);

		UpdateMultitrackVideo();
	}
}

void OBSBasicSettings::AudioChanged()
{
	if (!loading) {
		audioChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::AudioChangedRestart()
{
	ui->audioMsg->setVisible(false);

	if (!loading) {
		int currentChannelIndex = ui->channelSetup->currentIndex();
		int currentSampleRateIndex = ui->sampleRate->currentIndex();
		bool currentLLAudioBufVal = ui->lowLatencyBuffering->isChecked();

		if (currentChannelIndex != channelIndex || currentSampleRateIndex != sampleRateIndex ||
		    currentLLAudioBufVal != llBufferingEnabled) {
			ui->audioMsg->setText(QTStr("Basic.Settings.ProgramRestart"));
			ui->audioMsg->setVisible(true);
		} else {
			ui->audioMsg->setText("");
		}

		audioChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::ReloadAudioSources()
{
	LoadAudioSources();
}

#define MULTI_CHANNEL_WARNING "Basic.Settings.Audio.MultichannelWarning"

void OBSBasicSettings::SpeakerLayoutChanged(int idx)
{
	QString speakerLayoutQstr = ui->channelSetup->itemText(idx);
	std::string speakerLayout = QT_TO_UTF8(speakerLayoutQstr);
	bool surround = IsSurround(speakerLayout.c_str());

	if (surround) {
		/*
		 * Display all bitrates
		 */
		string stream_encoder_id = ui->advOutAEncoder->currentData().toString().toStdString();
		string record_encoder_id = ui->advOutRecAEncoder->currentData().toString().toStdString();
		PopulateAdvancedBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
					  ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
					 stream_encoder_id.c_str(),
					 record_encoder_id == "none" ? stream_encoder_id.c_str()
								     : record_encoder_id.c_str());
	} else {
		/*
		 * Reset the audio bitrate, update the list of bitrates and save the setting.
		 */
		RestrictResetBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
				       ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
				      320);

		SaveCombo(ui->advOutTrack1Bitrate, "AdvOut", "Track1Bitrate");
		SaveCombo(ui->advOutTrack2Bitrate, "AdvOut", "Track2Bitrate");
		SaveCombo(ui->advOutTrack3Bitrate, "AdvOut", "Track3Bitrate");
		SaveCombo(ui->advOutTrack4Bitrate, "AdvOut", "Track4Bitrate");
		SaveCombo(ui->advOutTrack5Bitrate, "AdvOut", "Track5Bitrate");
		SaveCombo(ui->advOutTrack6Bitrate, "AdvOut", "Track6Bitrate");
	}

	UpdateAudioWarnings();
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
void OBSBasicSettings::HideOBSWindowWarning(Qt::CheckState state)
#else
void OBSBasicSettings::HideOBSWindowWarning(int state)
#endif
{
	if (loading || state == Qt::Unchecked)
		return;

	if (config_get_bool(App()->GetUserConfig(), "General", "WarnedAboutHideOBSFromCapture"))
		return;

	OBSMessageBox::information(this, QTStr("Basic.Settings.General.HideOBSWindowsFromCapture"),
				   QTStr("Basic.Settings.General.HideOBSWindowsFromCapture.Message"));

	config_set_bool(App()->GetUserConfig(), "General", "WarnedAboutHideOBSFromCapture", true);
	config_save_safe(App()->GetUserConfig(), "tmp", nullptr);
}

/*
 * resets current bitrate if too large and restricts the number of bitrates
 * displayed when multichannel OFF
 */

void RestrictResetBitrates(initializer_list<QComboBox *> boxes, int maxbitrate)
{
	for (auto box : boxes) {
		int idx = box->currentIndex();
		int max_bitrate = FindClosestAvailableAudioBitrate(box, maxbitrate);
		int count = box->count();
		int max_idx = box->findText(QT_UTF8(std::to_string(max_bitrate).c_str()));

		for (int i = (count - 1); i > max_idx; i--)
			box->removeItem(i);

		if (idx > max_idx) {
			int default_bitrate = FindClosestAvailableAudioBitrate(box, maxbitrate / 2);
			int default_idx = box->findText(QT_UTF8(std::to_string(default_bitrate).c_str()));

			box->setCurrentIndex(default_idx);
			box->setProperty("changed", QVariant(true));
		} else {
			box->setCurrentIndex(idx);
		}
	}
}

void OBSBasicSettings::AdvancedChangedRestart()
{
	ui->advancedMsg->setVisible(false);

	if (!loading) {
		advancedChanged = true;
		ui->advancedMsg->setText(QTStr("Basic.Settings.ProgramRestart"));
		ui->advancedMsg->setVisible(true);
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::VideoChangedResolution()
{
	if (!loading && ValidResolutions(ui.get())) {
		videoChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::VideoChanged()
{
	if (!loading) {
		videoChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::HotkeysChanged()
{
	using namespace std;
	if (loading)
		return;

	hotkeysChanged = any_of(begin(hotkeys), end(hotkeys), [](const pair<bool, QPointer<OBSHotkeyWidget>> &hotkey) {
		const auto &hw = *hotkey.second;
		return hw.Changed();
	});

	if (hotkeysChanged)
		EnableApplyButton(true);
}

void OBSBasicSettings::SearchHotkeys(const QString &text, obs_key_combination_t filterCombo)
{

	if (ui->hotkeyFormLayout->rowCount() == 0)
		return;

	std::vector<obs_key_combination_t> combos;
	bool showHotkey;
	ui->hotkeyScrollArea->ensureVisible(0, 0);

	QLayoutItem *hotkeysItem = ui->hotkeyFormLayout->itemAt(0);
	QWidget *hotkeys = hotkeysItem->widget();
	if (!hotkeys)
		return;

	QFormLayout *hotkeysLayout = qobject_cast<QFormLayout *>(hotkeys->layout());
	hotkeysLayout->setEnabled(false);

	QString needle = text.toLower();

	for (int i = 0; i < hotkeysLayout->rowCount(); i++) {
		auto label = hotkeysLayout->itemAt(i, QFormLayout::LabelRole);
		if (!label)
			continue;

		OBSHotkeyLabel *item = qobject_cast<OBSHotkeyLabel *>(label->widget());
		if (!item)
			continue;

		QString fullname = item->property("fullName").value<QString>();

		showHotkey = needle.isEmpty() || fullname.toLower().contains(needle);

		if (showHotkey && !obs_key_combination_is_empty(filterCombo)) {
			showHotkey = false;

			item->widget->GetCombinations(combos);
			for (auto combo : combos) {
				if (combo == filterCombo) {
					showHotkey = true;
					break;
				}
			}
		}

		label->widget()->setVisible(showHotkey);

		auto field = hotkeysLayout->itemAt(i, QFormLayout::FieldRole);
		if (field)
			field->widget()->setVisible(showHotkey);
	}
	hotkeysLayout->setEnabled(true);
}

void OBSBasicSettings::on_hotkeyFilterReset_clicked()
{
	ui->hotkeyFilterSearch->setText("");
	ui->hotkeyFilterInput->ResetKey();
}

void OBSBasicSettings::on_hotkeyFilterSearch_textChanged(const QString text)
{
	SearchHotkeys(text, ui->hotkeyFilterInput->key);
}

void OBSBasicSettings::on_hotkeyFilterInput_KeyChanged(obs_key_combination_t combo)
{
	SearchHotkeys(ui->hotkeyFilterSearch->text(), combo);
}

namespace std {
template<> struct hash<obs_key_combination_t> {
	size_t operator()(obs_key_combination_t value) const
	{
		size_t h1 = hash<uint32_t>{}(value.modifiers);
		size_t h2 = hash<int>{}(value.key);
		// Same as boost::hash_combine()
		h2 ^= h1 + 0x9e3779b9 + (h2 << 6) + (h2 >> 2);
		return h2;
	}
};
} // namespace std

bool OBSBasicSettings::ScanDuplicateHotkeys(QFormLayout *layout)
{
	typedef struct assignment {
		OBSHotkeyLabel *label;
		OBSHotkeyEdit *edit;
	} assignment;

	unordered_map<obs_key_combination_t, vector<assignment>> assignments;
	vector<OBSHotkeyLabel *> items;
	bool hasDupes = false;

	for (int i = 0; i < layout->rowCount(); i++) {
		auto label = layout->itemAt(i, QFormLayout::LabelRole);
		if (!label)
			continue;
		OBSHotkeyLabel *item = qobject_cast<OBSHotkeyLabel *>(label->widget());
		if (!item)
			continue;

		items.push_back(item);

		for (auto &edit : item->widget->edits) {
			edit->hasDuplicate = false;

			if (obs_key_combination_is_empty(edit->key))
				continue;

			for (assignment &assign : assignments[edit->key]) {
				if (item->pairPartner == assign.label)
					continue;

				assign.edit->hasDuplicate = true;
				edit->hasDuplicate = true;
				hasDupes = true;
			}

			assignments[edit->key].push_back({item, edit});
		}
	}

	for (auto *item : items)
		for (auto &edit : item->widget->edits)
			edit->UpdateDuplicationState();

	return hasDupes;
}

void OBSBasicSettings::ReloadHotkeys(obs_hotkey_id ignoreKey)
{
	if (!hotkeysLoaded)
		return;
	LoadHotkeySettings(ignoreKey);
}

void OBSBasicSettings::A11yChanged()
{
	if (!loading) {
		a11yChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::AppearanceChanged()
{
	if (!loading) {
		appearanceChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::AdvancedChanged()
{
	if (!loading) {
		advancedChanged = true;
		sender()->setProperty("changed", QVariant(true));
		EnableApplyButton(true);
	}
}

void OBSBasicSettings::AdvOutSplitFileChanged()
{
	bool splitFile = ui->advOutSplitFile->isChecked();
	int splitFileType = splitFile ? ui->advOutSplitFileType->currentIndex() : -1;

	ui->advOutSplitFileType->setEnabled(splitFile);
	ui->advOutSplitFileTimeLabel->setVisible(splitFileType == 0);
	ui->advOutSplitFileTime->setVisible(splitFileType == 0);
	ui->advOutSplitFileSizeLabel->setVisible(splitFileType == 1);
	ui->advOutSplitFileSize->setVisible(splitFileType == 1);
}

static void DisableIncompatibleCodecs(QComboBox *cbox, const QString &format, const QString &formatName,
				      const QString &streamEncoder)
{
	QString strEncLabel = QTStr("Basic.Settings.Output.Adv.Recording.UseStreamEncoder");
	QString recEncoder = cbox->currentData().toString();

	/* Check if selected encoders and output format are compatible, disable incompatible items. */
	bool currentCompatible = true;
	for (int idx = 0; idx < cbox->count(); idx++) {
		QString encName = cbox->itemData(idx).toString();
		string encoderId = (encName == "none") ? streamEncoder.toStdString() : encName.toStdString();
		QString encDisplayName = (encName == "none") ? strEncLabel
							     : obs_encoder_get_display_name(encoderId.c_str());

		/* Something has gone horribly wrong and there's no encoder */
		if (encoderId.empty())
			continue;

		if (obs_get_encoder_caps(encoderId.c_str()) & OBS_ENCODER_CAP_DEPRECATED) {
			encDisplayName += " (" + QTStr("Deprecated") + ")";
		}

		const char *codec = obs_get_encoder_codec(encoderId.c_str());

		bool is_compatible = ContainerSupportsCodec(format.toStdString(), codec);
		/* Fall back to FFmpeg check if codec not one of the built-in ones. */
		if (!is_compatible && !IsBuiltinCodec(codec)) {
			string ext = GetFormatExt(QT_TO_UTF8(format));
			is_compatible = FFCodecAndFormatCompatible(codec, ext.c_str());
		}

		QStandardItemModel *model = dynamic_cast<QStandardItemModel *>(cbox->model());
		QStandardItem *item = model->item(idx);

		if (is_compatible) {
			item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
		} else {
			if (recEncoder == encName)
				currentCompatible = false;

			item->setFlags(Qt::NoItemFlags);
			encDisplayName += " ";
			encDisplayName += QTStr("CodecCompat.Incompatible").arg(formatName);
		}

		item->setText(encDisplayName);
	}

	// Set to invalid entry if encoder was incompatible
	if (!currentCompatible)
		cbox->setCurrentIndex(-1);
}

void OBSBasicSettings::AdvOutRecCheckCodecs()
{
	/* The container lives on the profile recorder's card now (B25), so the compatibility check reads the
	 * staged value the card writes and the session will run with, rather than a widget on this tab. A
	 * card the page has not built yet is a container nobody has chosen: the empty string is what the
	 * empty combo used to answer, and the rest of this function still runs for the encoder pair. */
	const RecordingCardModel *primaryCard = FindRecordingCard("1");
	QString recFormat = primaryCard ? primaryCard->format : QString();
	QComboBox *recFormatBox = findChild<QComboBox *>(QStringLiteral("recFormat_1"));
	QString recFormatName = recFormatBox ? recFormatBox->currentText() : recFormat;

	/* Set tooltip if available - on the card's combo, which is the widget that shows the container */
	if (recFormatBox) {
		QString tooltip = QTStr("Basic.Settings.Output.Format.TT." + recFormat.toUtf8());

		if (!tooltip.startsWith("Basic.Settings.Output"))
			recFormatBox->setToolTip(tooltip);
		else
			recFormatBox->setToolTip(nullptr);
	}

	QString streamEncoder = ui->advOutEncoder->currentData().toString();
	QString streamAudioEncoder = ui->advOutAEncoder->currentData().toString();

	int oldVEncoderIdx = ui->advOutRecEncoder->currentIndex();
	int oldAEncoderIdx = ui->advOutRecAEncoder->currentIndex();
	DisableIncompatibleCodecs(ui->advOutRecEncoder, recFormat, recFormatName, streamEncoder);
	DisableIncompatibleCodecs(ui->advOutRecAEncoder, recFormat, recFormatName, streamAudioEncoder);

	/* Only invoke AdvOutRecCheckWarnings() if it wouldn't already have
	 * been triggered by one of the encoder selections being reset. */
	if (ui->advOutRecEncoder->currentIndex() == oldVEncoderIdx &&
	    ui->advOutRecAEncoder->currentIndex() == oldAEncoderIdx)
		AdvOutRecCheckWarnings();
}

#if defined(__APPLE__) && QT_VERSION < QT_VERSION_CHECK(6, 5, 1)
// Workaround for QTBUG-56064 on macOS
static void ResetInvalidSelection(QComboBox *cbox)
{
	int idx = cbox->currentIndex();
	if (idx < 0)
		return;

	QStandardItemModel *model = dynamic_cast<QStandardItemModel *>(cbox->model());
	QStandardItem *item = model->item(idx);

	if (item->isEnabled())
		return;

	// Reset to "invalid" state if item was disabled
	cbox->blockSignals(true);
	cbox->setCurrentIndex(-1);
	cbox->blockSignals(false);
}
#endif

void OBSBasicSettings::AdvOutRecCheckWarnings()
{
	auto Checked = [](QCheckBox *box) {
		return box->isChecked() ? 1 : 0;
	};

	QString errorMsg;
	QString warningMsg;
	uint32_t tracks = Checked(ui->advOutRecTrack1) + Checked(ui->advOutRecTrack2) + Checked(ui->advOutRecTrack3) +
			  Checked(ui->advOutRecTrack4) + Checked(ui->advOutRecTrack5) + Checked(ui->advOutRecTrack6);

	bool useStreamEncoder = ui->advOutRecEncoder->currentIndex() == 0;
	if (useStreamEncoder) {
		if (!warningMsg.isEmpty())
			warningMsg += "\n\n";
		warningMsg += QTStr("OutputWarnings.CannotPause");
	}

	const RecordingCardModel *primaryCard = FindRecordingCard("1");
	QString recFormat = primaryCard ? primaryCard->format : QString();
	QComboBox *recFormatBox = findChild<QComboBox *>(QStringLiteral("recFormat_1"));

	/* More than one video track is the container's decision and the replay buffer's, not the
	 * recorder's: AdvancedOutput::AttachRecordingVideoTracks writes the extra tracks only into MKV
	 * or a hybrid MP4/MOV, and only while the replay buffer is off - a buffer that shares the first
	 * track of a frame-sync view whose other members never start holds nothing, forever. Both
	 * refusals are said here, on the page the user is standing in, before Apply: a number that is
	 * silently not honoured teaches a person that the number is decorative (AGENTS 9.14). */
	const int videoTracks = static_cast<int>(recordingEncoderRefs.video.size());
	if (videoTracks > 1) {
		const bool containerCarriesIt = recFormat == "mkv" || recFormat == "hybrid_mp4" ||
						recFormat == "hybrid_mov";
		if (!containerCarriesIt) {
			if (!errorMsg.isEmpty())
				errorMsg += "\n\n";
			errorMsg += QTStr("Basic.Settings.Output.Adv.Recording.MultiVideoTracks.Container")
					    .arg(videoTracks)
					    .arg(recFormatBox ? recFormatBox->currentText() : recFormat);
		} else if (config_get_bool(main->Config(), "AdvOut", "RecRB")) {
			if (!errorMsg.isEmpty())
				errorMsg += "\n\n";
			errorMsg += QTStr("Basic.Settings.Output.Adv.Recording.MultiVideoTracks.ReplayBuffer")
					    .arg(videoTracks);
		}
	}

	/* The third way the list goes unrecorded: a recorder set to follow the streaming encoder never
	 * builds a recording encoder of its own, so it never reads its reference file - a video track the
	 * page lists and no code path reads is the shape AGENTS 9.14 forbids. Said here rather than
	 * changed in the engine, because "the same encoder as streaming" is a choice the page offers and a
	 * person is entitled to make; what it must not be is silent. */
	if (!recordingEncoderRefs.video.empty() && ui->advOutRecEncoder->currentIndex() == 0) {
		if (!errorMsg.isEmpty())
			errorMsg += "\n\n";
		errorMsg += QTStr("Basic.Settings.Output.Adv.Recording.MultiVideoTracks.StreamEncoder")
				    .arg(static_cast<int>(recordingEncoderRefs.video.size()));
	}

	if (recFormat == "flv") {
		ui->advRecTrackWidget->setCurrentWidget(ui->flvTracks);
	} else {
		ui->advRecTrackWidget->setCurrentWidget(ui->recTracks);

		if (tracks == 0)
			errorMsg = QTStr("OutputWarnings.NoTracksSelected");
	}

	if (recFormat == "mp4" || recFormat == "mov") {
		if (!warningMsg.isEmpty())
			warningMsg += "\n\n";

		warningMsg += QTStr("OutputWarnings.MP4Recording");
		ui->autoRemux->setText(QTStr("Basic.Settings.Advanced.AutoRemux").arg("mp4") + " " +
				       QTStr("Basic.Settings.Advanced.AutoRemux.MP4"));
	} else {
		ui->autoRemux->setText(QTStr("Basic.Settings.Advanced.AutoRemux").arg("mp4"));
	}

#if defined(__APPLE__) && QT_VERSION < QT_VERSION_CHECK(6, 5, 1)
	// Workaround for QTBUG-56064 on macOS
	ResetInvalidSelection(ui->advOutRecEncoder);
	ResetInvalidSelection(ui->advOutRecAEncoder);
#endif

	// Show warning if codec selection was reset to an invalid state
	if (ui->advOutRecEncoder->currentIndex() == -1 || ui->advOutRecAEncoder->currentIndex() == -1) {
		if (!warningMsg.isEmpty())
			warningMsg += "\n\n";

		warningMsg += QTStr("OutputWarnings.CodecIncompatible");
	}

	delete advOutRecWarning;

	if (!errorMsg.isEmpty() || !warningMsg.isEmpty()) {
		advOutRecWarning = new QLabel(errorMsg.isEmpty() ? warningMsg : errorMsg, this);
		advOutRecWarning->setProperty("class", errorMsg.isEmpty() ? "text-warning" : "text-danger");
		advOutRecWarning->setWordWrap(true);

		ui->advOutRecInfoLayout->addWidget(advOutRecWarning);
	}
}

static inline QString MakeMemorySizeString(int bitrate, int seconds)
{
	QString str = QTStr("Basic.Settings.Advanced.StreamDelay.MemoryUsage");
	int megabytes = bitrate * seconds / 1000 / 8;

	return str.arg(QString::number(megabytes));
}

void OBSBasicSettings::UpdateAdvOutStreamDelayEstimate()
{
	if (!streamEncoderProps)
		return;

	OBSData settings = streamEncoderProps->GetSettings();
	int trackIndex = config_get_int(main->Config(), "AdvOut", "TrackIndex");
	QString aBitrateText;

	switch (trackIndex) {
	case 1:
		aBitrateText = ui->advOutTrack1Bitrate->currentText();
		break;
	case 2:
		aBitrateText = ui->advOutTrack2Bitrate->currentText();
		break;
	case 3:
		aBitrateText = ui->advOutTrack3Bitrate->currentText();
		break;
	case 4:
		aBitrateText = ui->advOutTrack4Bitrate->currentText();
		break;
	case 5:
		aBitrateText = ui->advOutTrack5Bitrate->currentText();
		break;
	case 6:
		aBitrateText = ui->advOutTrack6Bitrate->currentText();
		break;
	}

	int seconds = ui->streamDelaySec->value();
	int vBitrate = (int)obs_data_get_int(settings, "bitrate");
	int aBitrate = aBitrateText.toInt();

	QString msg = MakeMemorySizeString(vBitrate + aBitrate, seconds);

	ui->streamDelayInfo->setText(msg);
}

void OBSBasicSettings::UpdateStreamDelayEstimate()
{
	UpdateAdvOutStreamDelayEstimate();

	UpdateAutomaticReplayBufferCheckboxes();
}

bool EncoderAvailable(const char *encoder)
{
	const char *val;
	int i = 0;

	while (obs_enum_encoder_types(i++, &val))
		if (strcmp(val, encoder) == 0)
			return true;

	return false;
}

void OBSBasicSettings::FillAudioMonitoringDevices()
{
	QComboBox *cb = ui->monitoringDevice;

	auto enum_devices = [](void *param, const char *name, const char *id) {
		QComboBox *cb = (QComboBox *)param;
		cb->addItem(name, id);
		return true;
	};

	cb->addItem(QTStr("Basic.Settings.Advanced.Audio.MonitoringDevice"
			  ".Default"),
		    "default");

	obs_enum_audio_monitoring_devices(enum_devices, cb);
}

#define ESTIMATE_STR "Basic.Settings.Output.ReplayBuffer.Estimate"
#define ESTIMATE_TOO_LARGE_STR "Basic.Settings.Output.ReplayBuffer.EstimateTooLarge"
#define ESTIMATE_UNKNOWN_STR "Basic.Settings.Output.ReplayBuffer.EstimateUnknown"

void OBSBasicSettings::UpdateAutomaticReplayBufferCheckboxes()
{
	bool state = ui->advReplayBuf->isChecked();
	bool customFFmpeg = ui->advOutRecType->currentIndex() == 1;
	ui->advReplayBuf->setEnabled(!obs_frontend_replay_buffer_active() && !customFFmpeg);
	ui->advReplayBufCustomFFmpeg->setVisible(customFFmpeg);
	ui->replayWhileStreaming->setEnabled(state);
	ui->keepReplayStreamStops->setEnabled(state && ui->replayWhileStreaming->isChecked());
}

#define TEXT_USE_STREAM_ENC QTStr("Basic.Settings.Output.Adv.Recording.UseStreamEncoder")

void OBSBasicSettings::AdvReplayBufferChanged()
{
	obs_data_t *settings;
	QString encoder = ui->advOutRecEncoder->currentText();
	bool useStream = QString::compare(encoder, TEXT_USE_STREAM_ENC) == 0;

	if (useStream && streamEncoderProps) {
		settings = streamEncoderProps->GetSettings();
	} else if (!useStream && recordEncoderProps) {
		settings = recordEncoderProps->GetSettings();
	} else {
		if (useStream)
			encoder = GetComboData(ui->advOutEncoder);
		settings = obs_encoder_defaults(encoder.toUtf8().constData());

		if (!settings)
			return;

		const OBSProfile &currentProfile = main->GetCurrentProfile();

		const std::filesystem::path jsonFilePath =
			currentProfile.path / std::filesystem::u8path("recordEncoder.json");

		if (!jsonFilePath.empty()) {
			OBSDataAutoRelease data =
				obs_data_create_from_json_file_safe(jsonFilePath.u8string().c_str(), "bak");
			obs_data_apply(settings, data);
		}
	}

	int vbitrate = (int)obs_data_get_int(settings, "bitrate");
	const char *rateControl = obs_data_get_string(settings, "rate_control");

	if (!rateControl)
		rateControl = "";

	bool lossless = strcmp(rateControl, "lossless") == 0 || ui->advOutRecType->currentIndex() == 1;
	bool replayBufferEnabled = ui->advReplayBuf->isChecked();

	int abitrate = 0;
	if (ui->advOutRecTrack1->isChecked())
		abitrate += ui->advOutTrack1Bitrate->currentText().toInt();
	if (ui->advOutRecTrack2->isChecked())
		abitrate += ui->advOutTrack2Bitrate->currentText().toInt();
	if (ui->advOutRecTrack3->isChecked())
		abitrate += ui->advOutTrack3Bitrate->currentText().toInt();
	if (ui->advOutRecTrack4->isChecked())
		abitrate += ui->advOutTrack4Bitrate->currentText().toInt();
	if (ui->advOutRecTrack5->isChecked())
		abitrate += ui->advOutTrack5Bitrate->currentText().toInt();
	if (ui->advOutRecTrack6->isChecked())
		abitrate += ui->advOutTrack6Bitrate->currentText().toInt();

	int seconds = ui->advRBSecMax->value();

	// Set maximum to 75% of installed memory
	uint64_t memTotal = os_get_sys_total_size();
	int64_t memMaxMB = memTotal ? memTotal * 3 / 4 / 1024 / 1024 : 8192;

	int64_t memMB = int64_t(seconds) * int64_t(vbitrate + abitrate) * 1000 / 8 / 1024 / 1024;
	if (memMB < 1)
		memMB = 1;

	bool varRateControl = (astrcmpi(rateControl, "CBR") == 0 || astrcmpi(rateControl, "VBR") == 0 ||
			       astrcmpi(rateControl, "ABR") == 0);
	if (vbitrate == 0)
		varRateControl = false;

	ui->advRBEstimate->setObjectName("");
	if (varRateControl) {
		ui->advRBMegsMax->setVisible(false);
		ui->advRBMegsMaxLabel->setVisible(false);

		if (memMB <= memMaxMB) {
			ui->advRBEstimate->setText(QTStr(ESTIMATE_STR).arg(QString::number(int(memMB))));
		} else {
			ui->advRBEstimate->setText(
				QTStr(ESTIMATE_TOO_LARGE_STR)
					.arg(QString::number(int(memMB)), QString::number(int(memMaxMB))));
			ui->advRBEstimate->setProperty("class", "text-warning");
		}
	} else {
		ui->advRBMegsMax->setVisible(true);
		ui->advRBMegsMaxLabel->setVisible(true);
		ui->advRBMegsMax->setMaximum(memMaxMB);
		ui->advRBEstimate->setText(QTStr(ESTIMATE_UNKNOWN_STR));
	}

	ui->advReplayBufferFrame->setEnabled(!lossless && replayBufferEnabled);
	ui->advRBEstimate->style()->polish(ui->advRBEstimate);
	ui->advReplayBuf->setEnabled(!lossless);

	UpdateAutomaticReplayBufferCheckboxes();
}

void OBSBasicSettings::SurroundWarning(int idx)
{
	if (idx == lastChannelSetupIdx || idx == -1)
		return;

	if (loading) {
		lastChannelSetupIdx = idx;
		return;
	}

	QString speakerLayoutQstr = ui->channelSetup->itemText(idx);
	bool surround = IsSurround(QT_TO_UTF8(speakerLayoutQstr));

	QString lastQstr = ui->channelSetup->itemText(lastChannelSetupIdx);
	bool wasSurround = IsSurround(QT_TO_UTF8(lastQstr));

	if (surround && !wasSurround) {
		QMessageBox::StandardButton button;

		QString warningString = QTStr("Basic.Settings.ProgramRestart") + QStringLiteral("\n\n") +
					QTStr(MULTI_CHANNEL_WARNING) + QStringLiteral("\n\n") +
					QTStr(MULTI_CHANNEL_WARNING ".Confirm");

		button = OBSMessageBox::question(this, QTStr(MULTI_CHANNEL_WARNING ".Title"), warningString);

		if (button == QMessageBox::No) {
			QMetaObject::invokeMethod(ui->channelSetup, "setCurrentIndex", Qt::QueuedConnection,
						  Q_ARG(int, lastChannelSetupIdx));
			return;
		}
	}

	lastChannelSetupIdx = idx;
}

#define LL_BUFFERING_WARNING "Basic.Settings.Audio.LowLatencyBufferingWarning"

void OBSBasicSettings::UpdateAudioWarnings()
{
	QString speakerLayoutQstr = ui->channelSetup->currentText();
	bool surround = IsSurround(QT_TO_UTF8(speakerLayoutQstr));
	bool lowBufferingActive = ui->lowLatencyBuffering->isChecked();

	QString text;

	if (surround) {
		text = QTStr(MULTI_CHANNEL_WARNING ".Enabled") + QStringLiteral("\n\n") + QTStr(MULTI_CHANNEL_WARNING);
	}

	if (lowBufferingActive) {
		if (!text.isEmpty())
			text += QStringLiteral("\n\n");

		text += QTStr(LL_BUFFERING_WARNING ".Enabled") + QStringLiteral("\n\n") + QTStr(LL_BUFFERING_WARNING);
	}

	ui->audioMsg_2->setText(text);
	ui->audioMsg_2->setVisible(!text.isEmpty());
}

void OBSBasicSettings::LowLatencyBufferingChanged(bool checked)
{
	if (checked) {
		QString warningStr =
			QTStr(LL_BUFFERING_WARNING) + QStringLiteral("\n\n") + QTStr(LL_BUFFERING_WARNING ".Confirm");

		auto button = OBSMessageBox::question(this, QTStr(LL_BUFFERING_WARNING ".Title"), warningStr);

		if (button == QMessageBox::No) {
			QMetaObject::invokeMethod(ui->lowLatencyBuffering, "setChecked", Qt::QueuedConnection,
						  Q_ARG(bool, false));
			return;
		}
	}

	QMetaObject::invokeMethod(this, "UpdateAudioWarnings", Qt::QueuedConnection);
	QMetaObject::invokeMethod(this, "AudioChangedRestart");
}

void OBSBasicSettings::on_disableOSXVSync_clicked()
{
#ifdef __APPLE__
	if (!loading) {
		bool disable = ui->disableOSXVSync->isChecked();
		ui->resetOSXVSync->setEnabled(disable);
	}
#endif
}

QIcon OBSBasicSettings::GetGeneralIcon() const
{
	return generalIcon;
}

QIcon OBSBasicSettings::GetAppearanceIcon() const
{
	return appearanceIcon;
}

QIcon OBSBasicSettings::GetOutputIcon() const
{
	return outputIcon;
}

QIcon OBSBasicSettings::GetAudioIcon() const
{
	return audioIcon;
}

QIcon OBSBasicSettings::GetVideoIcon() const
{
	return videoIcon;
}

QIcon OBSBasicSettings::GetHotkeysIcon() const
{
	return hotkeysIcon;
}

QIcon OBSBasicSettings::GetAccessibilityIcon() const
{
	return accessibilityIcon;
}

QIcon OBSBasicSettings::GetAdvancedIcon() const
{
	return advancedIcon;
}

void OBSBasicSettings::SetGeneralIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::GENERAL)->setIcon(icon);
}

void OBSBasicSettings::SetAppearanceIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::APPEARANCE)->setIcon(icon);
}

void OBSBasicSettings::SetOutputIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::OUTPUT)->setIcon(icon);
}

void OBSBasicSettings::SetAudioIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::AUDIO)->setIcon(icon);
}

void OBSBasicSettings::SetVideoIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::VIDEO)->setIcon(icon);
}

void OBSBasicSettings::SetHotkeysIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::HOTKEYS)->setIcon(icon);
}

void OBSBasicSettings::SetAccessibilityIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::ACCESSIBILITY)->setIcon(icon);
}

void OBSBasicSettings::SetAdvancedIcon(const QIcon &icon)
{
	ui->listWidget->item(Pages::ADVANCED)->setIcon(icon);
}

int OBSBasicSettings::CurrentFLVTrack()
{
	if (ui->flvTrack1->isChecked())
		return 1;
	else if (ui->flvTrack2->isChecked())
		return 2;
	else if (ui->flvTrack3->isChecked())
		return 3;
	else if (ui->flvTrack4->isChecked())
		return 4;
	else if (ui->flvTrack5->isChecked())
		return 5;
	else if (ui->flvTrack6->isChecked())
		return 6;

	return 0;
}

int OBSBasicSettings::AdvOutGetSelectedAudioTracks()
{
	int tracks =
		(ui->advOutRecTrack1->isChecked() ? (1 << 0) : 0) | (ui->advOutRecTrack2->isChecked() ? (1 << 1) : 0) |
		(ui->advOutRecTrack3->isChecked() ? (1 << 2) : 0) | (ui->advOutRecTrack4->isChecked() ? (1 << 3) : 0) |
		(ui->advOutRecTrack5->isChecked() ? (1 << 4) : 0) | (ui->advOutRecTrack6->isChecked() ? (1 << 5) : 0);
	return tracks;
}

int OBSBasicSettings::AdvOutGetStreamingSelectedAudioTracks()
{
	int tracks = (ui->advOutMultiTrack1->isChecked() ? (1 << 0) : 0) |
		     (ui->advOutMultiTrack2->isChecked() ? (1 << 1) : 0) |
		     (ui->advOutMultiTrack3->isChecked() ? (1 << 2) : 0) |
		     (ui->advOutMultiTrack4->isChecked() ? (1 << 3) : 0) |
		     (ui->advOutMultiTrack5->isChecked() ? (1 << 4) : 0) |
		     (ui->advOutMultiTrack6->isChecked() ? (1 << 5) : 0);
	return tracks;
}

/* Using setEditable(true) on a QComboBox when there's a custom style in use
 * does not work properly, so instead completely recreate the widget, which
 * seems to work fine. */
void OBSBasicSettings::RecreateOutputResolutionWidget()
{
	QSizePolicy sizePolicy = ui->outputResolution->sizePolicy();
	bool changed = WidgetChanged(ui->outputResolution);

	delete ui->outputResolution;
	ui->outputResolution = new QComboBox(ui->videoPage);
	ui->outputResolution->setObjectName(QString::fromUtf8("outputResolution"));
	ui->outputResolution->setSizePolicy(sizePolicy);
	ui->outputResolution->setEditable(true);
	ui->outputResolution->setProperty("changed", changed);
	ui->outputResLabel->setBuddy(ui->outputResolution);

	ui->outputResLayout->insertWidget(0, ui->outputResolution);

	QWidget::setTabOrder(ui->baseResolution, ui->outputResolution);
	QWidget::setTabOrder(ui->outputResolution, ui->downscaleFilter);

	HookWidget(ui->outputResolution, CBEDIT_CHANGED, VIDEO_RES);

	connect(ui->outputResolution, &QComboBox::editTextChanged, this,
		&OBSBasicSettings::on_outputResolution_editTextChanged);

	ui->outputResolution->lineEdit()->setValidator(ui->baseResolution->lineEdit()->validator());
}

/* The two lists a connection's socket options are chosen from, read from the RTMP plugin's own property
 * definition: the family hint is the plugin's three entries ("IPv4", "IPv6", "IPv4+IPv6", of which only the two
 * four-character spellings hint at anything), and the adapter list is "default" followed by whatever
 * netif_get_addrs() found in this moment. Both surfaces that edit these five values - the Advanced page and every
 * destination card - ask here, because a card that listed the host's interfaces on its own would drift from the
 * page the first time an adapter came or went (AGENTS 9.14). The plugin's names are already translated, so they
 * go in as they come. */
void FillRtmpNetworkChoiceLists(QComboBox *ipFamily, QComboBox *bindToIP)
{
	obs_properties_t *ppts = obs_get_output_properties("rtmp_output");
	if (!ppts)
		return;

	if (ipFamily) {
		if (obs_property_t *p = obs_properties_get(ppts, "ip_family")) {
			const size_t count = obs_property_list_item_count(p);
			for (size_t i = 0; i < count; i++)
				ipFamily->addItem(QT_UTF8(obs_property_list_item_name(p, i)),
						  obs_property_list_item_string(p, i));
		}
	}

	if (bindToIP) {
		if (obs_property_t *p = obs_properties_get(ppts, "bind_ip")) {
			const size_t count = obs_property_list_item_count(p);
			for (size_t i = 0; i < count; i++)
				bindToIP->addItem(QT_UTF8(obs_property_list_item_name(p, i)),
						  obs_property_list_item_string(p, i));
		}
	}

	obs_properties_destroy(ppts);
}

void OBSBasicSettings::UpdateAdvNetworkGroup()
{
	/* The Advanced page's RTMP-only network options follow the endpoint this app connects with. They used
	 * to follow the Stream page's service combo, whose protocol was re-read from the form fields as the
	 * user typed; the page is gone, so the session's service answers - the card's endpoint is what the
	 * engine will connect to (AGENTS 9.1). obs_service_get_protocol() names it in upper case ("RTMP"). */
	obs_service_t *service_obj = main->GetService();
	const char *service_protocol = service_obj ? obs_service_get_protocol(service_obj) : nullptr;
	bool enabled = service_protocol && (QString::fromUtf8(service_protocol).contains("RTMP", Qt::CaseInsensitive));

	ui->advNetworkDisabled->setVisible(!enabled);

	ui->bindToIPLabel->setVisible(enabled);
	ui->bindToIP->setVisible(enabled);
	ui->dynBitrate->setVisible(enabled);
	ui->ipFamilyLabel->setVisible(enabled);
	ui->ipFamily->setVisible(enabled);
#ifdef _WIN32
	ui->enableNewSocketLoop->setVisible(enabled);
	ui->enableLowLatencyMode->setVisible(enabled);
#endif
}

extern bool MultitrackVideoDeveloperModeEnabled();

void OBSBasicSettings::UpdateMultitrackVideo()
{
	/* The ladder is the switch. A destination is a multitrack-video session when it has a ladder to ask
	 * for - the address its card carries (the setting a built-in service ships), the ladder document its
	 * own profile section carries, or a developer-mode ladder file - and with the card's "Enable GoLive
	 * API" tick on top of that (hasMultitrackLadder asks both), so what this page greys out follows the
	 * cards: switch every destination's provider off and the session is plain connections, each encoding on
	 * the definitions its own card names. The staged model is what is read: Apply writes it, and
	 * the page states the session the user is about to create (AGENTS 9.1: the value lives at the scope the
	 * UI exposes it; 9.2: the widget is the source of truth for what the page offers).
	 *
	 * What is left in this function is the greying of the advanced Output page: the group box, the
	 * provider's disclaimer label and the aggregate/tracks/canvas controls used to live on the Stream
	 * page and are gone with it, so the per-destination cards and this page are the whole surface. */
	const bool developer_mode = MultitrackVideoDeveloperModeEnabled();
	bool any_ladder = false;
	for (const auto &dest : destinationEdits.destinations()) {
		if (!dest.enabled)
			continue;
		if (destinationEdits.hasMultitrackLadder(dest.id, developer_mode)) {
			any_ladder = true;
			break;
		}
	}

	auto update_advanced_output_settings = [&](bool mtv_enabled) {
		auto recording_uses_stream_video_encoder = ui->advOutRecEncoder->currentText() == TEXT_USE_STREAM_ENC;
		auto recording_uses_stream_audio_encoder = ui->advOutRecAEncoder->currentData() == "none";
		auto disable_video = mtv_enabled && !recording_uses_stream_video_encoder;
		auto disable_audio = mtv_enabled && !recording_uses_stream_audio_encoder;

		ui->advOutAEncLabel->setDisabled(disable_audio);
		ui->advOutAEncoder->setDisabled(disable_audio);

		ui->advOutEncLabel->setDisabled(disable_video);
		ui->advOutEncoder->setDisabled(disable_video);

		if (streamEncoderProps)
			streamEncoderProps->SetDisabled(disable_video);
	};

	auto update_advanced_output_audio_tracks = [&](bool mtv_enabled) {
		auto vod_track_enabled = vodTrackCheckbox && vodTrackCheckbox->isChecked();

		auto vod_track_idx_enabled = [&](size_t idx) {
			return vod_track_enabled && vodTrack[idx - 1] && vodTrack[idx - 1]->isChecked();
		};

		auto track1_warning_visible = mtv_enabled &&
					      (ui->advOutTrack1->isChecked() || vod_track_idx_enabled(1));
		auto track1_disabled = track1_warning_visible && !ui->advOutRecTrack1->isChecked();
		ui->advOutTrack1BitrateLabel->setDisabled(track1_disabled);
		ui->advOutTrack1Bitrate->setDisabled(track1_disabled);

		auto track2_warning_visible = mtv_enabled &&
					      (ui->advOutTrack2->isChecked() || vod_track_idx_enabled(2));
		auto track2_disabled = track2_warning_visible && !ui->advOutRecTrack2->isChecked();
		ui->advOutTrack2BitrateLabel->setDisabled(track2_disabled);
		ui->advOutTrack2Bitrate->setDisabled(track2_disabled);

		auto track3_warning_visible = mtv_enabled &&
					      (ui->advOutTrack3->isChecked() || vod_track_idx_enabled(3));
		auto track3_disabled = track3_warning_visible && !ui->advOutRecTrack3->isChecked();
		ui->advOutTrack3BitrateLabel->setDisabled(track3_disabled);
		ui->advOutTrack3Bitrate->setDisabled(track3_disabled);

		auto track4_warning_visible = mtv_enabled &&
					      (ui->advOutTrack4->isChecked() || vod_track_idx_enabled(4));
		auto track4_disabled = track4_warning_visible && !ui->advOutRecTrack4->isChecked();
		ui->advOutTrack4BitrateLabel->setDisabled(track4_disabled);
		ui->advOutTrack4Bitrate->setDisabled(track4_disabled);

		auto track5_warning_visible = mtv_enabled &&
					      (ui->advOutTrack5->isChecked() || vod_track_idx_enabled(5));
		auto track5_disabled = track5_warning_visible && !ui->advOutRecTrack5->isChecked();
		ui->advOutTrack5BitrateLabel->setDisabled(track5_disabled);
		ui->advOutTrack5Bitrate->setDisabled(track5_disabled);

		auto track6_warning_visible = mtv_enabled &&
					      (ui->advOutTrack6->isChecked() || vod_track_idx_enabled(6));
		auto track6_disabled = track6_warning_visible && !ui->advOutRecTrack6->isChecked();
		ui->advOutTrack6BitrateLabel->setDisabled(track6_disabled);
		ui->advOutTrack6Bitrate->setDisabled(track6_disabled);
	};

	/* What a multitrack-video session owns, greyed where it is edited: while any enabled destination has
	 * a ladder to fetch, the stream video and audio encoder pickers, the rescale row and the streaming
	 * audio-track rows are driven by that ladder, so only a recording that reuses them may touch them.
	 * The provider's disclaimer label and the group box that used to gate this were Stream-page widgets
	 * and went with the page; the ladder check above is the rule now, and it reads the staged model
	 * rather than a service combo box (AGENTS 9.1, 9.2). */
	update_advanced_output_settings(any_ladder);
	update_advanced_output_audio_tracks(any_ladder);
}

void OBSBasicSettings::AdvAudioEncodersChanged()
{
	QString streamEncoder = ui->advOutAEncoder->currentData().toString();
	QString recEncoder = ui->advOutRecAEncoder->currentData().toString();

	if (recEncoder == "none")
		recEncoder = streamEncoder;

	UpdateAdvTrackBitrateModeUI();
	PopulateAdvancedBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
				  ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
				 QT_TO_UTF8(streamEncoder), QT_TO_UTF8(recEncoder));

	if (IsSurround(QT_TO_UTF8(ui->channelSetup->currentText())))
		return;

	RestrictResetBitrates({ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
			       ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate},
			      320);
}

void OBSBasicSettings::AdvTrackBitrateModeChanged(bool /*vbr*/)
{
	UpdateAdvTrackBitrateModeUI();
}

void OBSBasicSettings::UpdateAdvTrackBitrateModeUI()
{
	bool aac_selected = ui->advOutAEncoder->currentData().toString() == "CoreAudio_AAC" ||
			    ui->advOutRecAEncoder->currentData().toString() == "CoreAudio_AAC";
	bool available = aac_selected && EncoderAvailable("CoreAudio_AAC");

	QToolButton *track_modes[] = {ui->advOutTrack1BitrateMode, ui->advOutTrack2BitrateMode,
				      ui->advOutTrack3BitrateMode, ui->advOutTrack4BitrateMode,
				      ui->advOutTrack5BitrateMode, ui->advOutTrack6BitrateMode};
	QSpinBox *track_qualities[] = {ui->advOutTrack1Quality, ui->advOutTrack2Quality, ui->advOutTrack3Quality,
				       ui->advOutTrack4Quality, ui->advOutTrack5Quality, ui->advOutTrack6Quality};
	QComboBox *track_bitrates[] = {ui->advOutTrack1Bitrate, ui->advOutTrack2Bitrate, ui->advOutTrack3Bitrate,
				       ui->advOutTrack4Bitrate, ui->advOutTrack5Bitrate, ui->advOutTrack6Bitrate};
	QLabel *track_labels[] = {ui->advOutTrack1BitrateLabel, ui->advOutTrack2BitrateLabel,
				  ui->advOutTrack3BitrateLabel, ui->advOutTrack4BitrateLabel,
				  ui->advOutTrack5BitrateLabel, ui->advOutTrack6BitrateLabel};

	for (size_t i = 0; i < 6; i++) {
		if (!available) {
			QSignalBlocker blocker(track_modes[i]);
			track_modes[i]->setChecked(false);
		}

		bool vbr = available && track_modes[i]->isChecked();

		track_modes[i]->setText(vbr ? "VBR" : "CBR");
		track_modes[i]->setEnabled(available);
		track_modes[i]->setToolTip(
			QTStr(available ? "Basic.Settings.Output.Adv.ABitrateMode.VBR.Tooltip"
					: "Basic.Settings.Output.Adv.ABitrateMode.VBR.Unavailable.Tooltip"));
		track_qualities[i]->setToolTip(QTStr("Basic.Settings.Output.Adv.AQualityTarget.Tooltip"));
		track_qualities[i]->setVisible(vbr);
		track_bitrates[i]->setVisible(!vbr);

		track_labels[i]->setText(vbr ? QTStr("Basic.Settings.Output.AudioQuality")
					     : QTStr("Basic.Settings.Output.AudioBitrate"));
		if (vbr)
			track_labels[i]->setBuddy(track_qualities[i]);
		else
			track_labels[i]->setBuddy(track_bitrates[i]);
	}
}
