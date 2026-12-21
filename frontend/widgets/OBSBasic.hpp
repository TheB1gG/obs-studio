/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>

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

#include "ui_OBSBasic.h"
#include "OBSMainWindow.hpp"

/* Named rather than relied on through ui_OBSBasic.h: OBSBasic's own declarations speak SceneGridList::Mode (the
 * dock's menu switches it, SyncSceneGrid() filters by it), and a header that uses a type states where it comes
 * from. */
#include <components/SceneGridList.hpp>

#include <OBSApp.hpp>
#include <oauth/Auth.hpp>
#include <utility/BasicOutputHandler.hpp>
#include <utility/OBSCanvas.hpp>
#include <utility/StreamingDestinations.hpp>
#include <utility/StreamDestinationRuntime.hpp>
#include <utility/VCamConfig.hpp>
#include <utility/platform.hpp>
#include <utility/undo_stack.hpp>
#include <QListWidget>
#include <QCloseEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QDropEvent>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QScreen>
/* Named by CreateSceneAddMenuButton's declaration below. MSVC reached the type through another header and
 * never said so; gcc with Qt6 does not, and because OBSBasic.hpp is included by most of the frontend, one
 * absent include decided whether the whole Linux build compiled - measured 2026-12-21 as `'QToolButton' does
 * not name a type` in every TU that includes this header (AGENTS 3a's missing-include class: name the
 * dependency, do not rely on a transitive one). */
#include <QToolButton>

#include <obs-frontend-internal.hpp>
#include <obs.hpp>
#include <qt-wrappers.hpp>

#include <graphics/matrix4.h>
#include <util/platform.h>
#include <util/threading.h>
#include <util/util.hpp>

#include <QSystemTrayIcon>

#include <deque>

extern volatile bool recording_paused;

class ColorSelect;
class OBSAbout;
class OBSBasicAdvAudio;
class OBSBasicControls;
class OBSBasicFilters;
class OBSBasicInteraction;
class OBSBasicProperties;
class OBSBasicTransform;
class OBSLogViewer;
class OBSMissingFiles;
class OBSProjector;
class VolControl;
#ifdef YOUTUBE_ENABLED
class YouTubeAppDock;
#endif
class QMessageBox;
class QWidgetAction;
struct QuickTransition;

namespace OBS {
class SceneCollection;
struct Rect;
} // namespace OBS

#define DESKTOP_AUDIO_1 Str("DesktopAudioDevice1")
#define DESKTOP_AUDIO_2 Str("DesktopAudioDevice2")
#define AUX_AUDIO_1 Str("AuxAudioDevice1")
#define AUX_AUDIO_2 Str("AuxAudioDevice2")
#define AUX_AUDIO_3 Str("AuxAudioDevice3")
#define AUX_AUDIO_4 Str("AuxAudioDevice4")

#define SIMPLE_ENCODER_X264 "x264"
#define SIMPLE_ENCODER_X264_LOWCPU "x264_lowcpu"
#define SIMPLE_ENCODER_QSV "qsv"
#define SIMPLE_ENCODER_QSV_AV1 "qsv_av1"
#define SIMPLE_ENCODER_NVENC "nvenc"
#define SIMPLE_ENCODER_NVENC_AV1 "nvenc_av1"
#define SIMPLE_ENCODER_NVENC_HEVC "nvenc_hevc"
#define SIMPLE_ENCODER_AMD "amd"
#define SIMPLE_ENCODER_AMD_HEVC "amd_hevc"
#define SIMPLE_ENCODER_AMD_AV1 "amd_av1"
#define SIMPLE_ENCODER_APPLE_H264 "apple_h264"
#define SIMPLE_ENCODER_APPLE_HEVC "apple_hevc"

#define PREVIEW_EDGE_SIZE 10

enum class ProjectorType;

enum class QtDataRole {
	OBSRef = Qt::UserRole,
	OBSSignals,
};

struct SavedProjectorInfo {
	ProjectorType type;
	int monitor;
	std::string geometry;
	std::string name;
	bool alwaysOnTop;
	bool alwaysOnTopOverridden;
};

struct SourceCopyInfo {
	OBSWeakSource weak_source;
	bool visible;
	obs_sceneitem_crop crop;
	obs_transform_info transform;
	obs_blending_method blend_method;
	obs_blending_type blend_mode;
};

struct OBSProfile {
	std::string name;
	std::string directoryName;
	std::filesystem::path path;
	std::filesystem::path profileFile;
};

struct OBSPromptResult {
	bool success;
	std::string promptValue;
	bool optionValue;
};

struct OBSPromptRequest {
	std::string title;
	std::string prompt;
	std::string promptValue;
	bool withOption;
	std::string optionPrompt;
	bool optionValue;
};

using OBSPromptCallback = std::function<bool(const OBSPromptResult &result)>;

using OBSProfileCache = std::map<std::string, OBSProfile>;
using SceneCollection = OBS::SceneCollection;
using OBSSceneCollectionCache = std::unordered_map<std::string, SceneCollection>;

template<typename T> static T GetOBSRef(QListWidgetItem *item)
{
	return item->data(static_cast<int>(QtDataRole::OBSRef)).value<T>();
}

template<typename T> static void SetOBSRef(QListWidgetItem *item, T &&val)
{
	item->setData(static_cast<int>(QtDataRole::OBSRef), QVariant::fromValue(val));
}

static inline bool SourceMixerHidden(obs_source_t *source)
{
	OBSDataAutoRelease priv_settings = obs_source_get_private_settings(source);
	bool hidden = obs_data_get_bool(priv_settings, "mixer_hidden");

	return hidden;
}

static inline void SetSourceMixerHidden(obs_source_t *source, bool hidden)
{
	OBSDataAutoRelease priv_settings = obs_source_get_private_settings(source);
	obs_data_set_bool(priv_settings, "mixer_hidden", hidden);
}

static inline bool SourceVolumeLocked(obs_source_t *source)
{
	OBSDataAutoRelease priv_settings = obs_source_get_private_settings(source);
	bool lock = obs_data_get_bool(priv_settings, "volume_locked");

	return lock;
}

#ifdef _WIN32
static inline void UpdateProcessPriority()
{
	const char *priority = config_get_string(App()->GetAppConfig(), "General", "ProcessPriority");
	if (priority && strcmp(priority, "Normal") != 0)
		SetProcessPriority(priority);
}

static inline void ClearProcessPriority()
{
	const char *priority = config_get_string(App()->GetAppConfig(), "General", "ProcessPriority");
	if (priority && strcmp(priority, "Normal") != 0)
		SetProcessPriority("Normal");
}
#else
#define UpdateProcessPriority() \
	do {                    \
	} while (false)
#define ClearProcessPriority() \
	do {                   \
	} while (false)
#endif

class OBSBasic : public OBSMainWindow {
	Q_OBJECT
	Q_PROPERTY(QIcon imageIcon READ GetImageIcon WRITE SetImageIcon DESIGNABLE true)
	Q_PROPERTY(QIcon colorIcon READ GetColorIcon WRITE SetColorIcon DESIGNABLE true)
	Q_PROPERTY(QIcon slideshowIcon READ GetSlideshowIcon WRITE SetSlideshowIcon DESIGNABLE true)
	Q_PROPERTY(QIcon audioInputIcon READ GetAudioInputIcon WRITE SetAudioInputIcon DESIGNABLE true)
	Q_PROPERTY(QIcon audioOutputIcon READ GetAudioOutputIcon WRITE SetAudioOutputIcon DESIGNABLE true)
	Q_PROPERTY(QIcon desktopCapIcon READ GetDesktopCapIcon WRITE SetDesktopCapIcon DESIGNABLE true)
	Q_PROPERTY(QIcon windowCapIcon READ GetWindowCapIcon WRITE SetWindowCapIcon DESIGNABLE true)
	Q_PROPERTY(QIcon gameCapIcon READ GetGameCapIcon WRITE SetGameCapIcon DESIGNABLE true)
	Q_PROPERTY(QIcon cameraIcon READ GetCameraIcon WRITE SetCameraIcon DESIGNABLE true)
	Q_PROPERTY(QIcon textIcon READ GetTextIcon WRITE SetTextIcon DESIGNABLE true)
	Q_PROPERTY(QIcon mediaIcon READ GetMediaIcon WRITE SetMediaIcon DESIGNABLE true)
	Q_PROPERTY(QIcon browserIcon READ GetBrowserIcon WRITE SetBrowserIcon DESIGNABLE true)
	Q_PROPERTY(QIcon groupIcon READ GetGroupIcon WRITE SetGroupIcon DESIGNABLE true)
	Q_PROPERTY(QIcon sceneIcon READ GetSceneIcon WRITE SetSceneIcon DESIGNABLE true)
	Q_PROPERTY(QIcon defaultIcon READ GetDefaultIcon WRITE SetDefaultIcon DESIGNABLE true)
	Q_PROPERTY(QIcon audioProcessOutputIcon READ GetAudioProcessOutputIcon WRITE SetAudioProcessOutputIcon
			   DESIGNABLE true)

	friend class OBSAbout;
	friend class OBSBasicPreview;
	friend class OBSBasicStatusBar;
	friend class OBSBasicSourceSelect;
	friend class OBSBasicSettings;
	friend class Auth;
	friend class ExtraBrowsersModel;
	friend class OBSYoutubeActions;
	friend struct BasicOutputHandler;
	friend struct OBSStudioAPI;
	friend class ScreenshotObj;

	enum class MoveDir { Up, Down, Left, Right };

	enum DropType {
		DropType_RawText,
		DropType_Text,
		DropType_Image,
		DropType_Media,
		DropType_Html,
		DropType_Url,
	};

	enum ContextBarSize { ContextBarSize_Minimized, ContextBarSize_Reduced, ContextBarSize_Normal };

	enum class CenterType {
		Scene,
		Vertical,
		Horizontal,
	};

	/* -------------------------------------
	 * MARK: - General
	 * -------------------------------------
	 */
private:
	obs_frontend_callbacks *api = nullptr;
	std::vector<OBSSignal> signalHandlers;

	bool loaded = false;
	bool closing = false;

	// TODO: Remove, orphaned variable
	bool copyVisible = true;
	// TODO: Unused thread pointer, remove.
	QScopedPointer<QThread> devicePropertiesThread;

	QScopedPointer<QThread> logUploadThread;

	ConfigFile activeConfiguration;

	/* The streaming destinations of the active profile (service + video tracks per destination).
	 * Reloaded whenever a profile is activated; see LoadStreamingDestinations(). */
	StreamingDestinations streamingDestinations;

	/* Runtime mirror of that list - one entry per destination, or one unnamed entry while the profile
	 * still uses the single-stream layout. See frontend/utility/StreamDestinationRuntime.hpp. */
	std::vector<StreamDestinationRuntime> streamRuntimes;

	std::unique_ptr<Ui::OBSBasic> ui;

	void OnEvent(enum obs_frontend_event event);

	bool InitBasicConfigDefaults();
	void InitBasicConfigDefaults2();
	bool InitBasicConfig();

	void InitOBSCallbacks();

	void OnFirstLoad();

	void GetFPSCommon(uint32_t &num, uint32_t &den) const;
	void GetFPSInteger(uint32_t &num, uint32_t &den) const;
	void GetFPSFraction(uint32_t &num, uint32_t &den) const;
	void GetFPSNanoseconds(uint32_t &num, uint32_t &den) const;
	void GetConfigFPS(uint32_t &num, uint32_t &den) const;

	OBSPromptResult PromptForName(const OBSPromptRequest &request, const OBSPromptCallback &callback);

	// TODO: Remove, orphaned instance method
	void NewProject();
	// TODO: Remove, orphaned instance method
	void LoadProject();

public slots:
	void UpdateEditMenu();

public:
	/* `undo_s` needs to be declared after `ui` to prevent an uninitialized
	 * warning for `ui` while initializing `undo_s`. */
	undo_stack undo_s;

	explicit OBSBasic(QWidget *parent = 0);
	virtual ~OBSBasic();

	virtual void OBSInit() override;

	virtual config_t *Config() const override;

	int ResetVideo();
	bool ResetAudio();

	void UpdateTitleBar();

	static OBSBasic *Get();

	void SetDisplayAffinity(QWindow *window);

	inline bool Closing() { return closing; }

protected:
	virtual void closeEvent(QCloseEvent *event) override;
	virtual bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
	virtual void changeEvent(QEvent *event) override;

	/* -------------------------------------
	 * MARK: - OAuth
	 * -------------------------------------
	 */
private:
	std::shared_ptr<Auth> auth;

public:
	inline Auth *GetAuth() { return auth.get(); }

	/* -------------------------------------
	 * MARK: - OBSBasic_Browser
	 * -------------------------------------
	 */
private:
	QPointer<QWidget> extraBrowsers;

#ifdef BROWSER_AVAILABLE
	QPointer<QAction> extraBrowserMenuDocksSeparator;

	QList<std::shared_ptr<QDockWidget>> extraBrowserDocks;
	QStringList extraBrowserDockNames;
	QStringList extraBrowserDockTargets;

	void ClearExtraBrowserDocks();
	void LoadExtraBrowserDocks();
	void SaveExtraBrowserDocks();
	void ManageExtraBrowserDocks();
	void AddExtraBrowserDock(const QString &title, const QString &url, const QString &uuid, bool firstCreate);
#endif

public:
	static void InitBrowserPanelSafeBlock();

	/* -------------------------------------
	 * MARK: - OBSBasic_Clipboard
	 * -------------------------------------
	 */
private:
	std::deque<SourceCopyInfo> clipboard;
	OBSWeakSourceAutoRelease copyFiltersSource;
	obs_transform_info copiedTransformInfo;
	obs_sceneitem_crop copiedCropInfo;
	bool hasCopiedTransform = false;
	int copySourceTransitionDuration;
	OBSWeakSourceAutoRelease copySourceTransition;

private slots:
	void on_actionCopySource_triggered();
	void on_actionPasteRef_triggered();
	void on_actionPasteDup_triggered();

	void on_actionCopyFilters_triggered();
	void on_actionPasteFilters_triggered();
	void AudioMixerCopyFilters();
	void AudioMixerPasteFilters();
	void SourcePasteFilters(OBSSource source, OBSSource dstSource);

	void SceneCopyFilters();
	void ScenePasteFilters();

	void on_actionCopyTransform_triggered();
	void on_actionPasteTransform_triggered();

public:
	OBSWeakSource copyFilter;
	void CreateFilterPasteUndoRedoAction(const QString &text, obs_source_t *source, obs_data_array_t *undo_array,
					     obs_data_array_t *redo_array);

	/* -------------------------------------
	 * MARK: - OBSBasic_ContextToolbar
	 * -------------------------------------
	 */
private:
	ContextBarSize contextBarSize = ContextBarSize_Normal;

	void SourceToolBarActionsSetEnabled();

	void copyActionsDynamicProperties();

private slots:
	void on_toggleContextBar_toggled(bool visible);

public slots:
	void ShowContextBar();
	void HideContextBar();

	void ClearContextBar();
	void UpdateContextBar(bool force = false);
	void UpdateContextBarDeferred(bool force = false);
	void UpdateContextBarVisibility();

	/* -------------------------------------
	 * MARK: - OBSBasic_Docks
	 * -------------------------------------
	 */
private:
	QList<QPointer<QDockWidget>> oldExtraDocks;
	QStringList oldExtraDockNames;
	QPointer<QDockWidget> statsDock;
	QByteArray startingDockLayout;
	QStringList extraDockNames;
	QList<std::shared_ptr<QDockWidget>> extraDocks;

	QStringList extraCustomDockNames;
	QList<QPointer<QDockWidget>> extraCustomDocks;

	QPointer<OBSDock> controlsDock;
	/* The bar itself. Held beside its dock because the live picture pair on it reports state the session
	 * owns: OBSBasic is the only writer of that state (AGENTS 9.2), so it has to be able to reach the
	 * widgets that show it. A QPointer because the dock outlives no shutdown: a refresh during teardown
	 * must find nothing rather than a half-destroyed bar. */
	QPointer<OBSBasicControls> controlsBar;

public:
	QAction *AddDockWidget(QDockWidget *dock);
	void AddDockWidget(QDockWidget *dock, Qt::DockWidgetArea area, bool extraBrowser = false);
	void RemoveDockWidget(const QString &name);
	bool IsDockObjectNameUsed(const QString &name);
	void AddCustomDockWidget(QDockWidget *dock);

private slots:
	void on_resetDocks_triggered(bool force = false);
	void on_lockDocks_toggled(bool lock);
	void on_sideDocks_toggled(bool side);

	void RepairOldExtraDockName();
	void RepairCustomExtraDockName();

	/* -------------------------------------
	 * MARK: - OBSBasic_Dropfiles
	 * -------------------------------------
	 */
private:
	void AddDropSource(const char *file, DropType image);
	void AddDropURL(const char *url, QString &name, obs_data_t *settings, const obs_video_info &ovi);
	void ConfirmDropUrl(const QString &url);
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragLeaveEvent(QDragLeaveEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dropEvent(QDropEvent *event) override;

	/* -------------------------------------
	 * MARK: - OBSBasic_Hotkeys
	 * -------------------------------------
	 */
private:
	QPointer<QObject> shortcutFilter;
	obs_hotkey_id statsHotkey = 0;
	obs_hotkey_id screenshotHotkey = 0;
	obs_hotkey_id sourceScreenshotHotkey = 0;

	obs_hotkey_pair_id streamingHotkeys, recordingHotkeys, pauseHotkeys, replayBufHotkeys, vcamHotkeys,
		togglePreviewHotkeys, contextBarHotkeys;
	obs_hotkey_id forceStreamingStopHotkey, splitFileHotkey, addChapterHotkey;

	void InitHotkeys();
	void CreateHotkeys();
	void ClearHotkeys();

	static void HotkeyTriggered(void *data, obs_hotkey_id id, bool pressed);

private slots:
	void ProcessHotkey(obs_hotkey_id id, bool pressed);
	void ResetStatsHotkey();

	/* -------------------------------------
	 * MARK: - OBSBasic_Icons
	 * -------------------------------------
	 */
private:
	QIcon imageIcon;
	QIcon colorIcon;
	QIcon slideshowIcon;
	QIcon audioInputIcon;
	QIcon audioOutputIcon;
	QIcon desktopCapIcon;
	QIcon windowCapIcon;
	QIcon gameCapIcon;
	QIcon cameraIcon;
	QIcon textIcon;
	QIcon mediaIcon;
	QIcon browserIcon;
	QIcon groupIcon;
	QIcon sceneIcon;
	QIcon defaultIcon;
	QIcon audioProcessOutputIcon;

	QIcon GetImageIcon() const;
	QIcon GetColorIcon() const;
	QIcon GetSlideshowIcon() const;
	QIcon GetAudioInputIcon() const;
	QIcon GetAudioOutputIcon() const;
	QIcon GetDesktopCapIcon() const;
	QIcon GetWindowCapIcon() const;
	QIcon GetGameCapIcon() const;
	QIcon GetCameraIcon() const;
	QIcon GetTextIcon() const;
	QIcon GetMediaIcon() const;
	QIcon GetBrowserIcon() const;
	QIcon GetDefaultIcon() const;
	QIcon GetAudioProcessOutputIcon() const;

private slots:
	void SetImageIcon(const QIcon &icon);
	void SetColorIcon(const QIcon &icon);
	void SetSlideshowIcon(const QIcon &icon);
	void SetAudioInputIcon(const QIcon &icon);
	void SetAudioOutputIcon(const QIcon &icon);
	void SetDesktopCapIcon(const QIcon &icon);
	void SetWindowCapIcon(const QIcon &icon);
	void SetGameCapIcon(const QIcon &icon);
	void SetCameraIcon(const QIcon &icon);
	void SetTextIcon(const QIcon &icon);
	void SetMediaIcon(const QIcon &icon);
	void SetBrowserIcon(const QIcon &icon);
	void SetGroupIcon(const QIcon &icon);
	void SetSceneIcon(const QIcon &icon);
	void SetDefaultIcon(const QIcon &icon);
	void SetAudioProcessOutputIcon(const QIcon &icon);

public:
	QIcon GetSourceIcon(const char *id) const;
	QIcon GetGroupIcon() const;
	QIcon GetSceneIcon() const;

	/* -------------------------------------
	 * MARK: - OBSBasic_MainControls
	 * -------------------------------------
	 */
private:
	QPointer<OBSBasicInteraction> interaction;
	QPointer<OBSBasicProperties> properties;
	QPointer<OBSBasicTransform> transformWindow;
	QPointer<OBSBasicAdvAudio> advAudioWindow;
	QPointer<OBSBasicFilters> filters;
	QPointer<OBSAbout> about;
	QPointer<OBSLogViewer> logView;
	QPointer<QWidget> stats;
	QPointer<QWidget> remux;
	QPointer<QWidget> importer;
	QPointer<QAction> showHide;
	QPointer<QAction> exit;

	QPointer<QMenu> scaleFilteringMenu;
	QPointer<QMenu> blendingMethodMenu;
	QPointer<QMenu> blendingModeMenu;
	QPointer<QMenu> colorMenu;
	QPointer<QMenu> deinterlaceMenu;

	QPointer<QWidgetAction> colorWidgetAction;
	QPointer<ColorSelect> colorSelect;

	QList<QDialog *> visDialogs;
	QList<QDialog *> modalDialogs;
	QList<QMessageBox *> visMsgBoxes;

	QList<QPoint> visDlgPositions;

	void UploadLog(const char *subdir, const char *file, const bool crash);
	void CloseDialogs();
	void EnumDialogs();

private slots:
	void on_actionMainUndo_triggered();
	void on_actionMainRedo_triggered();
	void ToggleAlwaysOnTop();

	void SetShowing(bool showing);

	void ToggleShowHide();

	void on_actionShowAbout_triggered();

	void on_actionFullscreenInterface_triggered();
	void on_actionRemux_triggered();
	void on_action_Settings_triggered();
	void on_actionShowMacPermissions_triggered();
	void on_actionAdvAudioProperties_triggered();
	void on_actionShowLogs_triggered();
	void on_actionUploadCurrentLog_triggered();
	void on_actionUploadLastLog_triggered();
	void on_actionViewCurrentLog_triggered();
	void on_actionCheckForUpdates_triggered();
	void on_actionRepair_triggered();
	void on_actionShowWhatsNew_triggered();
	void on_actionRestartSafe_triggered();

	void on_actionShowCrashLogs_triggered();
	void on_actionUploadLastCrashLog_triggered();

	void on_OBSBasic_customContextMenuRequested(const QPoint &pos);

	void on_actionHelpPortal_triggered();
	void on_actionWebsite_triggered();
	void on_actionDiscord_triggered();
	void on_actionReleaseNotes_triggered();

	void on_actionShowSettingsFolder_triggered();
	void on_actionShowProfileFolder_triggered();

	void on_actionAlwaysOnTop_triggered();

	void on_toggleListboxToolbars_toggled(bool visible);
	void on_toggleStatusBar_toggled(bool visible);

	void on_stats_triggered();

	void on_resetUI_triggered();

	void logUploadFinished(const QString &text, const QString &error);
	void crashUploadFinished(const QString &text, const QString &error);
	void openLogDialog(const QString &text, const bool crash);

	void updateCheckFinished();

public:
	void ResetUI();

	void CreateInteractionWindow(obs_source_t *source);
	void CreateFiltersWindow(obs_source_t *source);
	void CreateEditTransformWindow(obs_sceneitem_t *item);
	void CreatePropertiesWindow(obs_source_t *source);

	/* The footer line of a ladder request: one home for the sentence, called from the prepare's
	 * worker thread (queued - MultitrackVideoOutput.cpp retries its provider request) and from the
	 * prepare's main-thread answer (BasicOutputHandler.cpp, which owns the line's end state). The
	 * bar says what Start is waiting for while the request retries itself - the user's call of
	 * 2026-12-17, which also removed the plain-settings fallback these retries replaced. */
	void NoteLadderFetchRetry(const QString &destination, int retry, int retries);
	void NoteLadderFetchRefused(const QString &destination);
	void ClearLadderFetchNote();

	/* -------------------------------------
	 * MARK: - OBSBasic_OutputHandler
	 * -------------------------------------
	 */
private:
	std::unique_ptr<BasicOutputHandler> outputHandler;
	std::optional<std::pair<uint32_t, uint32_t>> lastOutputResolution;

	int disableOutputsRef = 0;

	/* The one answer the taskbar overlay, the tray icon and the profile menu consult on every
	 * transition: is any output of the app still running.
	 *
	 * The streaming half is the session's own runtime record, never the handler's flags: a
	 * connection's libobs active flag clears about 0.35 s after the stop signal the frontend has
	 * already handled (the Q13 measurement, quoted again at ServeDeferredStreamStart), and the
	 * stop reports decide "the session is over" from the runtime entries they have just put back to
	 * Stopped. Asking a flag here would answer for a connection that already ended - which is the
	 * stuck red dot the user reported on 2026-12-17: OBSBasic::StopStreaming() runs OnDeactivate()
	 * synchronously while its outputs are still winding down, and the later report that clears the
	 * dot can be kept from running by an entry that will never emit a stop signal (retired by
	 * RetirePreparingDestinations on the user's stop). The recording, replay-buffer and
	 * virtual-camera halves follow the handler, whose outputs those transitions are about. */
	inline bool OutputsUpForIndicators()
	{
		if (RunningDestinationCount() > 0)
			return true;
		if (!outputHandler)
			return false;
		return outputHandler->RecordingActive() || outputHandler->ReplayBufferActive() ||
		       outputHandler->VirtualCamActive();
	}

	/* A stop is the user's last word about every connection of the session (Q42). An entry the
	 * prepare phase left at Preparing has no output to stop and emits no stop signal of its own;
	 * counted as a running connection it holds the session - and with it the Stop control's meaning,
	 * the sleep inhibition, the profile menu and the taskbar dot - open for a connection that cannot
	 * report. Defined in OBSBasic_Streaming.cpp beside the stop paths that call it. */
	void RetirePreparingDestinations(const char *cause);

	inline void OnActivate(bool force = false)
	{
		if (ui->profileMenu->isEnabled() || force) {
			ui->profileMenu->setEnabled(false);
			App()->IncrementSleepInhibition();
			UpdateProcessPriority();

			struct obs_video_info ovi;
			obs_get_video_info(&ovi);
			lastOutputResolution = {ovi.base_width, ovi.base_height};

			TaskbarOverlaySetStatus(TaskbarOverlayStatusActive);
			if (trayIcon && trayIcon->isVisible()) {
#ifdef __APPLE__
				QIcon trayMask = QIcon(":/res/images/tray_active_macos.svg");
				trayMask.setIsMask(true);
				trayIcon->setIcon(QIcon::fromTheme("obs-tray", trayMask));
#else
				trayIcon->setIcon(
					QIcon::fromTheme("obs-tray-active", QIcon(":/res/images/tray_active.png")));
#endif
			}
		}
	}

	inline void OnDeactivate()
	{
		/* The permanent witness for the indicator trio (the user report of 2026-12-17: the taskbar's
		 * red dot survived a stopped stream): this line names the two inputs that decide the dot, so a
		 * stuck indicator reads off the session log without a reproduction. The overlay itself logs its
		 * transitions in platform-windows.cpp. */
		blog(LOG_INFO,
		     "[taskbar] deactivation asked: connections running %zu, outputs up %d, profile menu enabled %d",
		     RunningDestinationCount(), OutputsUpForIndicators() ? 1 : 0, ui->profileMenu->isEnabled() ? 1 : 0);

		const bool outputsUp = OutputsUpForIndicators();

		if (!outputsUp) {
			/* The indicators answer to the live set alone: a red dot over a dead stream is the
			 * incoherence, and the dot and the tray icon come down together even when the menu's
			 * proxy state is out of step on some other path (the pair below stays guarded by it,
			 * because the sleep-inhibition counter is incremented on that same proxy's transition
			 * and an unpaired decrement would un-inhibit a running session). */
			TaskbarOverlaySetStatus(TaskbarOverlayStatusInactive);
			if (trayIcon && trayIcon->isVisible()) {
#ifdef __APPLE__
				QIcon trayIconFile = QIcon(":/res/images/obs_macos.svg");
				trayIconFile.setIsMask(true);
#else
				QIcon trayIconFile = QIcon(":/res/images/obs.png");
#endif
				trayIcon->setIcon(QIcon::fromTheme("obs-tray", trayIconFile));
			}
		}

		if (!outputsUp && !ui->profileMenu->isEnabled()) {
			ui->profileMenu->setEnabled(true);
			App()->DecrementSleepInhibition();
			ClearProcessPriority();
		} else if (outputsUp && trayIcon && trayIcon->isVisible()) {
			if (os_atomic_load_bool(&recording_paused)) {
#ifdef __APPLE__
				QIcon trayIconFile = QIcon(":/res/images/obs_paused_macos.svg");
				trayIconFile.setIsMask(true);
#else
				QIcon trayIconFile = QIcon(":/res/images/obs_paused.png");
#endif
				trayIcon->setIcon(QIcon::fromTheme("obs-tray-paused", trayIconFile));
				TaskbarOverlaySetStatus(TaskbarOverlayStatusPaused);
			} else {
#ifdef __APPLE__
				QIcon trayIconFile = QIcon(":/res/images/tray_active_macos.svg");
				trayIconFile.setIsMask(true);
#else
				QIcon trayIconFile = QIcon(":/res/images/tray_active.png");
#endif
				trayIcon->setIcon(QIcon::fromTheme("obs-tray-active", trayIconFile));
				TaskbarOverlaySetStatus(TaskbarOverlayStatusActive);
			}
		}
	}

	bool IsFFmpegOutputToURL() const;
	bool OutputPathValid();
	void OutputPathInvalidMessage();

	// TODO: Unimplemented, remove.
	void SetupEncoders();
	// TODO: Unimplemented, remove.
	void TempFileOutput(const char *path, int vBitrate, int aBitrate);
	// TODO: Unimplemented, remove.
	void TempStreamOutput(const char *url, const char *key, int vBitrate, int aBitrate);

public:
	bool Active() const;
	void ResetOutputs();

	inline void EnableOutputs(bool enable)
	{
		if (enable) {
			if (--disableOutputsRef < 0)
				disableOutputsRef = 0;
		} else {
			disableOutputsRef++;
		}
	}

	const char *GetCurrentOutputPath();

private slots:
	void ResizeOutputSizeOfSource();

	/* -------------------------------------
	 * MARK: - OBSBasic_Preview
	 * -------------------------------------
	 */
private:
	bool previewEnabled = true;
	QPointer<QTimer> nudge_timer;
	bool recent_nudge = false;

	gs_vertbuffer_t *box = nullptr;
	gs_vertbuffer_t *boxLeft = nullptr;
	gs_vertbuffer_t *boxTop = nullptr;
	gs_vertbuffer_t *boxRight = nullptr;
	gs_vertbuffer_t *boxBottom = nullptr;
	gs_vertbuffer_t *circle = nullptr;

	gs_vertbuffer_t *actionSafeMargin = nullptr;
	gs_vertbuffer_t *graphicsSafeMargin = nullptr;
	gs_vertbuffer_t *fourByThreeSafeMargin = nullptr;
	gs_vertbuffer_t *leftLine = nullptr;
	gs_vertbuffer_t *topLine = nullptr;
	gs_vertbuffer_t *rightLine = nullptr;

	int previewX = 0, previewY = 0;
	int previewCX = 0, previewCY = 0;
	float previewScale = 0.0f;
	bool drawSafeAreas = false;

	QColor selectionColor;
	QColor cropColor;
	QColor hoverColor;

	bool drawSpacingHelpers = true;

	float dpi = 1.0;

	void DrawBackdrop(float cx, float cy);
	void InitPrimitives();
	void UpdatePreviewScalingMenu();

	void Nudge(int dist, MoveDir dir);

	void UpdateProjectorHideCursor();
	void UpdateProjectorAlwaysOnTop(bool top);
	void ResetProjectors();

	void UpdatePreviewSafeAreas();

	QColor GetCropColor() const;
	QColor GetHoverColor() const;

	void UpdatePreviewSpacingHelpers();

	float GetDevicePixelRatio();

	void UpdatePreviewOverflowSettings();
	void UpdatePreviewControls();

	/* OBS Callbacks */
	static void RenderMain(void *data, uint32_t cx, uint32_t cy);

	void ResizePreview(uint32_t cx, uint32_t cy);

private slots:
	void PreviewScalingModeChanged(int value);

	void ColorChange();

	void EnablePreview();
	void DisablePreview();

	void setPreviewScalingWindow();
	void setPreviewScalingCanvas();
	void setPreviewScalingOutput();

	void on_actionLockPreview_triggered();

	void on_scalingMenu_aboutToShow();

	void on_preview_customContextMenuRequested();
	void on_previewDisabledWidget_customContextMenuRequested();

	void EnablePreviewDisplay(bool enable);
	void TogglePreview();

public:
	inline void GetDisplayRect(int &x, int &y, int &cx, int &cy)
	{
		x = previewX;
		y = previewY;
		cx = previewCX;
		cy = previewCY;
	}

	QColor GetSelectionColor() const;

signals:
	void CanvasResized(uint32_t width, uint32_t height);
	void OutputResized(uint32_t width, uint32_t height);

	/* Preview signals */
	void PreviewZoomIn();
	void PreviewZoomOut();
	void PreviewResetZoom();

	/* -------------------------------------
	 * MARK: - OBSBasic_Profiles
	 * -------------------------------------
	 */
private:
	OBSProfileCache profiles{};

	void SetupNewProfile(const std::string &profileName);
	void SetupDuplicateProfile(const std::string &profileName);
	void SetupRenameProfile(const std::string &profileName);

	const OBSProfile &CreateProfile(const std::string &profileName);
	void RemoveProfile(OBSProfile profile);

	void ChangeProfile();

	void RefreshProfileCache();

	void RefreshProfiles(bool refreshCache = false);

	void ActivateProfile(const OBSProfile &profile, bool reset = false);
	void UpdateProfileEncoders();
	std::vector<std::string> GetRestartRequirements(const ConfigFile &config) const;
	void ResetProfileData();

public:
	inline const OBSProfileCache &GetProfileCache() const noexcept { return profiles; };

	const OBSProfile &GetCurrentProfile() const;
	void LoadStreamingDestinations();
	/* Hand the destination model the frontend's answer to "does something running still name this id" -
	 * a live connection is a reference to its own id, and the id may not be reused underneath it (Q22).
	 * LoadStreamingDestinations() calls it before the model is loaded, and the settings page calls it after
	 * it publishes its staged copy, whose probe points into the dialog. */
	void InstallDestinationIdProbe();
	StreamingDestinations &Destinations() { return streamingDestinations; }
	void RefreshStreamRuntimes();
	StreamDestinationRuntime *CurrentRuntime();
	/* The destination served by the output handler's own stream output: the first enabled one of the profile
	 * (Q42). Its session-level side effects - broadcast state, the "preparing" messages - are the ones the
	 * single-stream code paths were written for. */
	StreamDestinationRuntime *PrimaryRuntime();
	/* The runtime entry of one destination id, used by the per-destination outputs. */
	StreamDestinationRuntime *RuntimeForId(std::string_view id);
	/* The runtime entries themselves - the output handler walks them to reach the per-destination
	 * multitrack-video sessions each one owns (E6), and to clear their state when a session ends. */
	std::vector<StreamDestinationRuntime> &Runtimes() { return streamRuntimes; }
	void NoteDestinationStarted(const std::string &id);
	void NoteDestinationStopped(const std::string &id, long long code, const QString &error = {});
	/* A destination's connection has gone down: its share of a shared encoder group goes with it, so the
	 * group is destroyed when its last consumer leaves. The handler owns the groups; this is only the door
	 * into them for the signal handlers that live in AdvancedOutput.cpp. */
	void ReleaseSharedGroupConsumer(std::string_view id);
	/* The reconnect of an extra destination reaches the status bar through here: the output handler owns
	 * that connection and its signal handlers, so the widget never points at an entry that can disappear. */
	void NoteDestinationReconnect(const std::string &id, long long seconds);
	void NoteDestinationReconnected(const std::string &id);
	/* Hand the current set of session connections to the status bar (which of them are up, which one is
	 * between attempts). Called on every session transition. */
	void PushStreamConnections();
	/* Q13 (ii): the visible feedback of one destination failing while the rest of the session keeps
	 * streaming. Deliberately not a dialog: a modal in the middle of a running session blocks the work the
	 * other destinations are still doing. */
	void ReportDestinationFailure(const StreamDestinationRuntime &runtime, long long code, bool killed,
				      const QString &error, bool shared_encoder_failure = false);
	/* Correlated drops: when several connections fail within a few seconds the shared cause is the uplink, so
	 * the messages collapse into one line instead of a stack per destination. */
	qint64 lastDestinationFailureMs = 0;
	int destinationFailureRun = 0;
	size_t LiveDestinationCount() const;
	size_t EnabledDestinationCount() const;
	/* Destinations that belong to the running session: live, or still working their way through setup and
	 * the handshake. Q13: the session exists as long as this count is above zero, which is what keeps one
	 * failed connection from ending a session whose other connections are still going. */
	size_t RunningDestinationCount() const;
	/* End one connection of the session the way the skull button does it: a reset of the RTMP socket without
	 * any end-of-stream data, so the ingest sees a hard drop. An empty id means the first destination. The
	 * session itself comes down through the normal stop path once nothing is left (Q13). */
	void KillDestinationUngracefully(std::string id = {});
	/* Stop one connection of the session by destination id, leaving the others uploading (Q13), and bring
	 * one back while the rest of the session runs (the restart action of a failure notice). */
	void StopDestination(std::string id, bool force = false);
	bool RestartDestination(const std::string &id);
	/* The start of a restart that arrived while the connection was up: called on the GUI thread from the
	 * stop signal of that connection, once its share of the encoder group has been released. */
	void ServePendingDestinationRestart(std::string_view id);
	/* The pre-gate hook: schedule UI-level actions ("start@18,stop@24,quit@30") from the environment; see
	 * test/pre-gate/README.md. */
	void SchedulePregateActions(const QString &spec);
	/* What the widgets that show the session need: one entry per destination that is live or still
	 * attempting, with its output, its state and its reconnect counter. Copies on purpose - a widget ticks
	 * on its own and must not hold on to the runtime vector. With includeStopped the destinations that
	 * belong to a running session but are not uploading come along too (marked stopped): that is where a
	 * restart action has to be offered. */
	struct StreamSessionEntry {
		std::string id;
		std::string name;
		OBSOutput output;
		StreamDestinationRuntime::State state = StreamDestinationRuntime::State::Stopped;
		int reconnectAttempt = 0;
		bool reconnecting = false;
		bool stopped = false;
		/* The encoder this destination is fed by and the bitrate it was started with - what the card's
		 * advisory line shows and what a harness reads from the per-destination log line at start. */
		std::string encoderName;
		long long appliedKbps = 0;
		/* S0: why a connection of a running session is down, empty when it is up. The card renders it
		 * beside its state so a refusal is readable without opening the log. */
		std::string failureReason;
	};
	std::vector<StreamSessionEntry> StreamSessionSnapshot(bool includeStopped = false) const;

	std::optional<OBSProfile> GetProfileByName(const std::string &profileName) const;
	std::optional<OBSProfile> GetProfileByDirectoryName(const std::string &directoryName) const;

private slots:
	void on_actionNewProfile_triggered();
	void on_actionDupProfile_triggered();
	void on_actionRenameProfile_triggered();
	void on_actionRemoveProfile_triggered(bool skipConfirmation = false);
	void on_actionImportProfile_triggered();
	void on_actionExportProfile_triggered();

public slots:
	bool CreateNewProfile(const QString &name);
	bool CreateDuplicateProfile(const QString &name);
	void DeleteProfile(const QString &profileName);

	/* -------------------------------------
	 * MARK: - OBSBasic_Projectors
	 * -------------------------------------
	 */
private:
	std::vector<OBSProjector *> projectors;
	QPointer<QMenu> previewProjector;
	QPointer<QMenu> previewProjectorSource;
	QPointer<QMenu> previewProjectorMain;

	void updateMultiviewProjectorMenu();
	void ClearProjectors();
	OBSProjector *OpenProjector(obs_source_t *source, int monitor, ProjectorType type);

	obs_data_array_t *SaveProjectors();
	void LoadSavedProjectors(obs_data_array_t *savedProjectors);

private slots:
	void OpenSavedProjector(SavedProjectorInfo *info);

	void OpenPreviewProjector();
	void OpenSourceProjector();
	void OpenMultiviewProjector();
	void OpenSceneProjector();

	void OpenPreviewWindow();
	void OpenSourceWindow();
	void OpenSceneWindow();
	void openMultiviewWindow();

public:
	void DeleteProjector(OBSProjector *projector);

	static QList<QString> GetProjectorMenuMonitorsFormatted();
	template<typename Receiver, typename... Args>
	static void AddProjectorMenuMonitors(QMenu *parent, Receiver *target, void (Receiver::*slot)(Args...))
	{
		auto projectors = GetProjectorMenuMonitorsFormatted();
		for (int i = 0; i < projectors.size(); i++) {
			QString str = projectors[i];
			QAction *action = parent->addAction(str, target, slot);
			action->setProperty("monitor", i);
		}
	}

	/* -------------------------------------
	 * MARK: - OBSBasic_Recording
	 * -------------------------------------
	 */
private:
	QPointer<QTimer> diskFullTimer;
	bool recordingStopping = false;
	bool recordingStarted = false;
	bool isRecordingPausable = false;
	bool recordingPaused = false;

	void AutoRemux(QString input, bool no_show = false);
	void UpdateIsRecordingPausable();

	bool LowDiskSpace();
	void DiskSpaceMessage();

private slots:
	void on_actionShow_Recordings_triggered();

	/* Record action (start/stop) slot */
	void RecordActionTriggered();

	/* Record pause (pause/unpause) slot */
	void RecordPauseToggled();

public slots:
	void StartRecording();
	void StopRecording();

	void RecordingStart();
	void RecordStopping();
	void RecordingStop(int code, QString last_error);
	void RecordingFileChanged(QString lastRecordingPath);

	void PauseRecording();
	void UnpauseRecording();

	void CheckDiskSpaceRemaining();

	bool RecordingActive();

signals:
	/* Recording signals */
	void RecordingStarted(bool pausable = false);
	void RecordingPaused();
	void RecordingUnpaused();
	void RecordingStopping();
	void RecordingStopped();

	/* -------------------------------------
	 * MARK: - OBSBasic_ReplayBuffer
	 * -------------------------------------
	 */
private:
	bool replayBufferStopping = false;
	std::string lastReplay;

public slots:
	void ShowReplayBufferPauseWarning();
	void StartReplayBuffer();
	void StopReplayBuffer();

	void ReplayBufferStart();
	void ReplayBufferSave();
	void ReplayBufferSaved();
	void ReplayBufferStopping();
	void ReplayBufferStop(int code);

	bool ReplayBufferActive();

private slots:
	/* Replay Buffer action (start/stop) slot */
	void ReplayBufferActionTriggered();

signals:
	/* Replay Buffer signals */
	void ReplayBufEnabled(bool enabled);
	void ReplayBufStarted();
	void ReplayBufStopping();
	void ReplayBufStopped();

	/* -------------------------------------
	 * MARK: - OBSBasic_SceneCollections
	 * -------------------------------------
	 */
private:
	OBSDataAutoRelease collectionModuleData;
	long disableSaving = 1;
	bool projectChanged = false;
	bool clearingFailed = false;

	QPointer<OBSMissingFiles> missDialog;

	OBSSceneCollectionCache collections;

	void DisableRelativeCoordinates(bool disable);
	void CreateDefaultScene(bool firstStart);
	void Save(SceneCollection &collection);
	void LoadData(obs_data_t *data, SceneCollection &collection);
	void Load(SceneCollection &collection);

	void ClearSceneData();
	void LogScenes();
	void SaveProjectNow();
	void ShowMissingFilesDialog(obs_missing_files_t *files);

	void SetupNewSceneCollection(const std::string &collectionName);
	void SetupDuplicateSceneCollection(const std::string &collectionName);
	void SetupRenameSceneCollection(const std::string &collectionName);

	SceneCollection &CreateSceneCollection(const std::string &collectionName);
	void RemoveSceneCollection(SceneCollection collection);

	bool CreateDuplicateSceneCollection(const QString &name);
	void DeleteSceneCollection(const QString &name);
	void ChangeSceneCollection();

	void RefreshSceneCollectionCache();

	void RefreshSceneCollections(bool refreshCache = false);
	void ActivateSceneCollection(SceneCollection &collection);

public slots:
	void DeferSaveBegin();
	void DeferSaveEnd();

	void SaveProjectDeferred();
	void SaveProject();

	bool CreateNewSceneCollection(const QString &name);

private slots:
	void on_actionShowMissingFiles_triggered();

	void on_actionNewSceneCollection_triggered();
	void on_actionDupSceneCollection_triggered();
	void on_actionRenameSceneCollection_triggered();
	void on_actionRemoveSceneCollection_triggered(bool skipConfirmation = false);
	void on_actionImportSceneCollection_triggered();
	void on_actionExportSceneCollection_triggered();
	void on_actionRemigrateSceneCollection_triggered();

public:
	inline bool SavingDisabled() const { return disableSaving; }

	inline const OBSSceneCollectionCache &GetSceneCollectionCache() const noexcept { return collections; };

	SceneCollection &GetCurrentSceneCollection();

	std::optional<SceneCollection> GetSceneCollectionByName(const std::string &collectionName) const;
	std::optional<SceneCollection> GetSceneCollectionByFileName(const std::string &fileName) const;

	/* -------------------------------------
	 * MARK: - OBSBasic_Canvases
	 * -------------------------------------
	 */
private:
	std::vector<OBS::Canvas> canvases;

	static void CanvasRemoved(void *data, calldata_t *params);

public:
	const std::vector<OBS::Canvas> &GetCanvases() const noexcept { return canvases; }

	const OBS::Canvas &AddCanvas(const std::string &name, obs_video_info *ovi = nullptr, int flags = 0);

public slots:
	bool RemoveCanvas(OBSCanvas canvas);

	/* The canvases a scene collection loaded live in `canvases` for the life of the window, and a quit
	 * that does not close the window reaches obs_shutdown() while this window is still alive - the
	 * census inside obs_free_data then counts them "were remaining" and their blocks are counted as
	 * leaks afterwards. This releases them at the one point that always runs before the core goes
	 * away: ~OBSApp, before obs_shutdown(). Idempotent - the member's own destructor does the same
	 * when ~OBSBasic does run before the shutdown. */
	void ReleaseLoadedCanvases();

	/* -------------------------------------
	 * MARK: - OBSBasic_SceneItems
	 * -------------------------------------
	 */
private:
	QPointer<QMenu> sourceProjector;
	QPointer<QAction> renameSource;

	void CreateFirstRunSources();

	OBSSceneItem GetSceneItem(QListWidgetItem *item);
	OBSSceneItem GetCurrentSceneItem();

	bool QueryRemoveSource(obs_source_t *source);
	int GetTopSelectedSourceItem();

	void GetAudioSourceFilters();
	void GetAudioSourceProperties();

	QModelIndexList GetAllSelectedSourceItems();

	// TODO: Move back to transitions
	QMenu *CreateVisibilityTransitionMenu(bool visible);
	void CenterSelectedSceneItems(const CenterType &centerType);

	/* OBS Callbacks */
	static void SourceCreated(void *data, calldata_t *params);
	static void SourceRemoved(void *data, calldata_t *params);
	static void SourceActivated(void *data, calldata_t *params);
	static void SourceDeactivated(void *data, calldata_t *params);
	static void SourceAudioActivated(void *data, calldata_t *params);
	static void SourceAudioDeactivated(void *data, calldata_t *params);
	static void SourceRenamed(void *data, calldata_t *params);

	void AddSource(const char *id);
	QMenu *CreateAddSourcePopupMenu();
	void AddSourcePopupMenu(const QPoint &pos);

private slots:
	void RenameSources(OBSSource source, QString newName, QString prevName);

	void ActivateAudioSource(OBSSource source);
	void DeactivateAudioSource(OBSSource source);

	void ReorderSources(OBSScene scene);
	void RefreshSources(OBSScene scene);

	void SetDeinterlacingMode();
	void SetDeinterlacingOrder();

	void SetScaleFilter();

	void SetBlendingMethod();
	void SetBlendingMode();

	void MixerRenameSource();

	void on_actionRotate90CW_triggered();
	void on_actionRotate90CCW_triggered();
	void on_actionRotate180_triggered();
	void on_actionFlipHorizontal_triggered();
	void on_actionFlipVertical_triggered();
	void on_actionFitToScreen_triggered();
	void on_actionStretchToScreen_triggered();
	void on_actionCenterToScreen_triggered();
	void on_actionVerticalCenter_triggered();
	void on_actionHorizontalCenter_triggered();

	void on_actionEditTransform_triggered();

	void on_sources_customContextMenuRequested(const QPoint &pos);

	// Source Context Buttons
	void on_sourcePropertiesButton_clicked();
	void on_sourceFiltersButton_clicked();
	void on_sourceInteractButton_clicked();

	void on_actionAddSource_triggered();
	void on_actionRemoveSource_triggered();
	void on_actionInteract_triggered();
	void on_actionSourceProperties_triggered();
	void on_actionSourceUp_triggered();
	void on_actionSourceDown_triggered();

	void on_actionMoveUp_triggered();
	void on_actionMoveDown_triggered();
	void on_actionMoveToTop_triggered();
	void on_actionMoveToBottom_triggered();

	void on_toggleSourceIcons_toggled(bool visible);

	void OpenFilters(OBSSource source = nullptr);
	void OpenProperties(OBSSource source = nullptr);
	void OpenInteraction(OBSSource source = nullptr);
	void OpenEditTransform(OBSSceneItem item = nullptr);

public:
	void ResetAudioDevice(const char *sourceId, const char *deviceId, const char *deviceDesc, int channel);

	QMenu *AddDeinterlacingMenu(QMenu *menu, obs_source_t *source);
	QMenu *AddScaleFilteringMenu(QMenu *menu, obs_sceneitem_t *item);
	QMenu *AddBlendingMethodMenu(QMenu *menu, obs_sceneitem_t *item);
	QMenu *AddBlendingModeMenu(QMenu *menu, obs_sceneitem_t *item);
	QMenu *AddBackgroundColorMenu(QMenu *menu, QWidgetAction *widgetAction, ColorSelect *select,
				      obs_sceneitem_t *item);
	void CreateSourcePopupMenu(int idx, bool preview);

	/* -------------------------------------
	 * MARK: - OBSBasic_Scenes
	 * -------------------------------------
	 */
private:
	QPointer<QMenu> sceneProjectorMenu;
	QPointer<QAction> renameScene;
	std::atomic<obs_scene_t *> currentScene = nullptr;
	OBSWeakSource lastScene;
	OBSWeakSource swapScene;
	/* Set while SyncSceneGrid() rebuilds the rows, so the selection it moves does not travel back into the tree
	 * as a scene change the user never asked for - and so the model signals the rebuild itself causes cannot
	 * re-arm the restatement (ScheduleSceneGridSync). */
	bool sceneGridRebuilding = false;
	bool sceneGridSyncQueued = false;
	/* One collection write per burst, not per signal: a drop that joins the list *and* moves the view emits
	 * twice (modeChanged, manualListChanged) and both answers used to write the file - a person dragging five
	 * scenes paid five JSON rewrites for one decision. */
	bool sceneGridSaveQueued = false;

	/* The grid's command surface: the two modes, and the three edits the Manual list supports. Built **once** and
	 * each named, for two reasons that are the same reason: the dock's right-click menu is the only way a person
	 * reaches any of this, and a menu rebuilt on every request is a surface the UI probe cannot address (AGENTS 8
	 * rule 1) - the actions are the state, the menu is only where they are shown. Triggered programmatically, they
	 * are exactly what a click does, which is what round 161's lesson asks a gate to drive. */
	QAction *sceneGridShowAllAction = nullptr;
	QAction *sceneGridShowManualAction = nullptr;
	QAction *sceneGridAddCurrentAction = nullptr;
	QAction *sceneGridRemoveAction = nullptr;
	QAction *sceneGridClearAction = nullptr;
	/* The dock's two arrows. They are **this dock's** commands and not the Scenes dock's: the toolbar used to
	 * carry ui->actionSceneUp / actionSceneDown, so the arrows under a grid that has its own order moved the
	 * tree's order instead (reported 2026-12-10) - a person clicking here saw the Scenes list change and never
	 * touched it. Named like the menu's, for the same two reasons (AGENTS 8 rule 1): the probe addresses them,
	 * and a gate that presses the QAction is pressing what a click presses. */
	QAction *sceneGridUpAction = nullptr;
	QAction *sceneGridDownAction = nullptr;
	/* The dock's +. The Scenes dock's entry is a folder-aware menu button, because a folder is a row of the tree;
	 * this grid has no folders at all, so its + is a plain add-scene whose press also puts the scene on the grid
	 * (AddSceneToGrid). Same glyph, different command - which is why it is its own QAction and not the tree's
	 * (AGENTS 9.22), and named for the same probe reason as the two arrows above. */
	QAction *sceneGridAddAction = nullptr;
	QMenu *sceneGridMenu = nullptr;

	/* Why the hint line is speaking. There is one refusal left, and it is the honest kind: the drag was real but
	 * named no scene this collection has. Kept as state rather than as a timed flash, because a message that
	 * vanishes in three seconds is a message a person can miss while they are looking at the thing they just
	 * dragged. */
	bool sceneGridDropRefused = false;

	void SetupSceneGridContextMenu();
	/* Take the tree's two arrows out of this dock's toolbar and put the dock's own pair in their place
	 * (SceneGridList::MoveCurrentSceneUp/Down). The icons come from ui->actionSceneUp/Down so the two docks keep
	 * one look; the commands, their enablement and what they move are this dock's. */
	void SetupSceneGridToolbar();
	/* One arrow press: reorder the grid's own list, and say out loud when the view has no list to reorder
	 * (AGENTS 9.14 - a press that does nothing and says nothing teaches a person the button is decorative). */
	void MoveGridScene(bool up);
	/* The dock's +: create a scene, and in the Manual view add it to **this dock's** list - the All view shows
	 * every scene and needs no help, the Manual view shows only what the list holds, so without the append the
	 * press would create a cell the person who pressed cannot see. Named rather than a lambda so the probe and a
	 * gate can press the same command a click presses (AGENTS 8 rule 1). */
	void AddSceneToGrid();

public:
	/* These two are public for one reason: the UI probe addresses them (AGENTS 8 rule 1). A gate has to
	 * create a scene through the same commands the Scenes dock's +, the Edit menu and a folder's context
	 * menu run, and a second copy written for the harness would measure the copy instead of the product. */
	/* The one add-scene flow, shared by the tree's +, the grid's + and a folder's context menu: ask a name,
	 * refuse an empty or a taken one, create, make current, put it on the undo stack. Returns the new scene's
	 * UUID, empty when nothing was made - the return is what lets a second surface finish its own half instead
	 * of running a second copy of the flow.
	 *
	 * folderPath is the folder the asking surface stands in: a folder's context menu passes the folder it was
	 * opened on, every other surface passes nothing and the scene joins the top level. givenName is the probe's
	 * seam (AGENTS 8 rule 1) - a step chain cannot answer a modal it must not block on, so a gate names the
	 * scene and the flow skips only the asking, not a single check after it. */
	QString AddSceneWithDialog(const QString &folderPath = {}, const QString &givenName = {});
	/* The creation half of that flow, reached by every surface once a name has been accepted: record the
	 * undo entry, make the scene, place its row through the tree's one rule, make it current. Split out so
	 * the asking and the creating stay one mechanism each (AGENTS 9.14) and a step chain can take the second
	 * without the first. */
	QString AddSceneNamed(const std::string &name, const QString &folderPath = {});

private:
	/* The folder the next scene this app creates belongs in, read once by AddScene(OBSSource) - the one place
	 * a scene's row is made. That insert cannot be handed the target as an argument, because the row is created
	 * from libobs's source_create signal, whose callback knows only the source; the signal fires synchronously
	 * inside obs_scene_create (WaitConnection() is a DirectConnection on the GUI thread), so the member is set,
	 * read and cleared within one call and never outlives it. Empty means the top level. */
	QString newSceneFolderPath;
	/* The one writer of every widget the grid's mode decides - both menu check marks, the enablement of the
	 * three list edits, and the hint line. Called from the build and from every path that changes or *restores*
	 * the mode, because setChecked() fires no signal for the state it already holds (AGENTS 9.19). */
	void RestateSceneGridMode();
	void SetSceneGridMode(SceneGridList::Mode mode);
	/* The two announcements a drop makes (AGENTS 9.14: a session must be readable from its log, and a refusal
	 * must be spoken): what joined, and the one case where nothing could. */
	void HandleSceneGridDrop(int added, bool switchedFromAll);
	void HandleSceneGridDropRejected();
	/* Coalesce the collection write the grid's signals ask for - see sceneGridSaveQueued. */
	void ScheduleSceneGridSave();
	/* A dragged name is not an identity; the scene's UUID is. This is the resolver the grid is handed, and it
	 * reads the same tree the cells are built from so a drop and a rebuild cannot disagree. */
	QString ResolveSceneUuidByName(const QString &name) const;
	/* Drop the manual list's entries whose scene is not in the collection. Called from the load, where the
	 * scene set is final - never from a row rebuild, which also runs while the tree is still being filled. */
	void PruneSceneGridManualList();

	void LoadSceneListOrder(obs_data_array_t *array);
	obs_data_array_t *SaveSceneListOrder();
	void ChangeSceneIndex(bool relative, int idx, int invalidIdx);

	void MoveSceneItem(enum obs_order_movement movement, const QString &action_name);

	/* OBS Callbacks */
	static void SceneReordered(void *data, calldata_t *params);
	static void SceneRefreshed(void *data, calldata_t *params);
	static void SceneItemAdded(void *data, calldata_t *params);

public slots:
	void on_actionResetTransform_triggered();

private slots:
	void AddSceneItem(OBSSceneItem item);
	void AddScene(OBSSource source);
	void RemoveScene(OBSSource source);

	void DuplicateSelectedScene();
	void RemoveSelectedScene();

	SourceTreeItem *GetItemWidgetFromSceneItem(obs_sceneitem_t *sceneItem);

	void on_actionSceneFilters_triggered();

	void on_scenes_customContextMenuRequested(const QPoint &pos);

	void GridActionClicked();
	void on_actionSceneListMode_triggered();
	void on_actionSceneGridMode_triggered();
	void SyncSceneGrid();
	void SyncSceneGridSelection();
	/* Make a cell's scene the program scene, the one way the grid speaks to the scene list. Called from the
	 * grid's currentItemChanged when the change is a user's own (not a rebuild, not a press whose gesture has
	 * not answered yet) and from that gesture's release when it turned out to be a click - which is why it is a
	 * function and not the body of one connect: the two callers ask the same question of the same cell, and the
	 * answer must not be written twice. */
	void ActivateGridCell(QListWidgetItem *cell);
	/* Queue one restatement of the grid's rows onto the next event-loop turn. Every change to the scene list
	 * and every show of the dock runs through this, so the grid has ONE way to be filled in - see the connect
	 * in the constructor for why neither QDockWidget::visibilityChanged nor a per-call-site sync is it. */
	void ScheduleSceneGridSync();
	QToolButton *CreateSceneAddMenuButton(QWidget *parent);
	void on_actionAddScene_triggered();
	void on_actionRemoveScene_triggered();
	void on_actionSceneUp_triggered();
	void on_actionSceneDown_triggered();
	void OnSceneDoubleClicked();

	void MoveSceneToTop();
	void MoveSceneToBottom();

	void EditSceneName();
	void EditSceneItemName();

	void SceneNameEdited(QWidget *editor);
	void OpenSceneFilters();

public:
	static OBSData BackupScene(obs_scene_t *scene, std::vector<obs_source_t *> *sources = nullptr);
	static inline OBSData BackupScene(obs_source_t *scene_source, std::vector<obs_source_t *> *sources = nullptr)
	{
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		return BackupScene(scene, sources);
	}

	OBSScene GetCurrentScene();

	inline OBSSource GetCurrentSceneSource()
	{
		OBSScene curScene = GetCurrentScene();
		return OBSSource(obs_scene_get_source(curScene));
	}

	void CreateSceneUndoRedoAction(const QString &action_name, OBSData undo_data, OBSData redo_data);

	/* -------------------------------------
	 * MARK: - OBSBasic_Screenshots
	 * -------------------------------------
	 */
private:
	QPointer<QObject> screenshotData;
	std::string lastScreenshot;

private slots:
	void Screenshot(OBSSource source_ = nullptr);
	void ScreenshotSelectedSource();
	void ScreenshotProgram();
	void ScreenshotScene();

	/* -------------------------------------
	 * MARK: - OBSBasic_Service
	 * -------------------------------------
	 */
private:
	OBSService service;

	bool InitService();

public:
	obs_service_t *GetService();
	void SetService(obs_service_t *service);
	/* R3: the service the profile-level streaming dependents resolve to - the first enabled
	 * destination's, with the profile's own service as the fallback for a profile without
	 * destinations. The frontend API, OAuth and the YouTube dock all read through this one answer. */
	OBSService StreamingDependentService();

	void SaveService();
	bool LoadService();

	/* -------------------------------------
	 * MARK: - OBSBasic_StatusBar
	 * -------------------------------------
	 */
private:
	QPointer<QTimer> cpuUsageTimer;
	os_cpu_usage_info_t *cpuUsageInfo = nullptr;

public:
	inline double GetCPUUsage() const { return os_cpu_usage_info_query(cpuUsageInfo); }
	void ShowStatusBarMessage(const QString &message);

	/* -------------------------------------
	 * MARK: - OBSBasic_Streaming
	 * -------------------------------------
	 */
private:
	std::shared_future<void> setupStreamingGuard;
	bool streamingStopping = false;
	bool streamingStarting = false;
	/* A Stop the user clicked while a Start's prepare still had a provider request in flight. The
	 * session it names has started no output, so no stop signal will ever arrive to bring it down, and
	 * the setup continuation must not answer a cancelled Start by putting that stream on the wire - and
	 * relighting the taskbar dot the Stop had just cleared (the user report of 2026-12-17; the drop is
	 * spoken in finish_stream_setup, and test/pre-gate/cases/t100-stop-during-prepare.ps1 gates it).
	 * Set by both stop entry points; the next StartStreaming clears it, that click being a new
	 * session's word. */
	bool streamStopRequested = false;
	/* A Start that arrives while the session of the previous Start is still winding down is not a mis-click:
	 * it is the user asking for the next session, and ServeDeferredStreamStart() runs it once the session
	 * has really released its encoders. A Stop (of any kind, including the one on quit) clears the request,
	 * so the user's last word wins. The deadline is when the request was armed, which is what bounds the
	 * retries of the serve. */
	bool pendingStreamStart = false;
	qint64 pendingStreamStartMs = 0;
	void ServeDeferredStreamStart();

	/* The sentence the last live picture-override request left behind, shown in the pair's tooltip so a
	 * refusal is readable at the window and not only in the log (AGENTS 9.14: a request the engine will not
	 * honour is spoken). Cleared by the next request that is honoured, so it never outlives the press that
	 * caused it. */
	QString liveShapeNote;
	// The ungraceful-kill request is kept per destination (StreamDestinationRuntime::killRequested) rather
	// than as one flag for the whole session: killing one connection must not silence the failure report of
	// another connection that dies at the same moment.

public slots:
	void DisplayStreamStartError();
	void StartStreaming();
	void StopStreaming();
	void ForceStopStreaming();
	void KillStreamingUngracefully();
	void ApplyDestinationReconnect(bool &enabled, int &retryDelaySec, int &maxRetries);

	void StreamDelayStarting(int sec);
	void StreamDelayStopping(int sec);

	void StreamingStart();
	void StreamStopping();
	void StreamingStop(int errorcode, QString last_error);

	bool StreamingActive();

	// Applies safe multitrack video config override changes to an active stream without restarting it (see
	// MultitrackVideoOutput::ApplyConfigOverride). Returns false when no change was applied.
	bool ApplyMultitrackConfigOverride(const std::string &json, std::string *failure_reason);

	/* The live picture override behind the main-controls pair (Normal / Res override).
	 *
	 * ONE writer for the state and its effect. SetDestinationLiveShape arms one connection - and moves the
	 * encoders that are already running, through the live apply that the ladder already has; SetAllDestinations-
	 * LiveShape is what a click of the pair calls; LiveShapeArmedFor answers, in one place, the question the
	 * buttons, the card and a later hotkey all ask: the session's choice when one was made, the stored
	 * authorship when it was not.
	 *
	 * A refusal leaves the state exactly as it was, returns false and writes the sentence into *failure_reason
	 * for the caller to speak - a request the engine cannot honour is never silent (AGENTS 9.14), and never a
	 * half-applied change on one connection of a session. */
	bool SetDestinationLiveShape(const std::string &destId, bool armed, std::string *failure_reason);
	void SetAllDestinationsLiveShape(bool armed);
	/* Non-const because the answer reads the profile's destination model and its encoder pool, and that
	 * object is reached through the app's only (mutable) accessor. */
	bool LiveShapeArmedFor(const StreamDestinationRuntime &runtime);
	void RefreshConfigOverrideControls();

	// Toggles the burned-in resolution debug overlay on all active multitrack canvases.
	void SetMultitrackDebugOverlay(bool enabled, int corner, int size);

private slots:
	/* The main-controls pair asked for one of its two positions (OBSBasicControls::LiveShapeMode). Queued on
	 * the connect so a click cannot re-enter the button's own signal stack while the apply restates the
	 * cards. */
	void OnConfigOverrideModeClicked(int mode);

	/* Stream action (start/stop) slot */
	void StreamActionTriggered();

signals:
	/* Streaming signals */
	void StreamingPreparing();
	void StreamingStarting(bool broadcastAutoStart);
	void StreamingStarted(bool withDelay = false);
	void StreamingStopping();
	void StreamingStopped(bool withDelay = false);

	/* -------------------------------------
	 * MARK: - OBSBasic_StudioMode
	 * -------------------------------------
	 */
private:
	QPointer<QMenu> studioProgramProjector;
	QPointer<QWidget> programWidget;
	QPointer<QVBoxLayout> programLayout;
	QPointer<QLabel> programLabel;
	QPointer<QWidget> programOptions;
	QPointer<OBSQTDisplay> program;
	OBSWeakSource lastProgramScene;

	bool editPropertiesMode = false;
	bool sceneDuplicationMode = true;

	OBSWeakSource programScene;
	volatile bool previewProgramMode = false;

	obs_hotkey_pair_id togglePreviewProgramHotkeys = 0;

	int programX = 0, programY = 0;
	int programCX = 0, programCY = 0;
	float programScale = 0.0f;

	void CreateProgramDisplay();
	void CreateProgramOptions();
	void SetPreviewProgramMode(bool enabled);
	void ResizeProgram(uint32_t cx, uint32_t cy);
	static void RenderProgram(void *data, uint32_t cx, uint32_t cy);

	void UpdatePreviewProgramIndicators();

private slots:
	void EnablePreviewProgram();
	void DisablePreviewProgram();

	void ProgramViewContextMenuRequested();

	void OpenStudioProgramProjector();
	void OpenStudioProgramWindow();

	/* Studio Mode toggle slot */
	void TogglePreviewProgramMode();

public:
	OBSSource GetProgramSource();

	inline bool IsPreviewProgramMode() const { return os_atomic_load_bool(&previewProgramMode); }

signals:
	/* Studio Mode signal */
	void PreviewProgramModeChanged(bool enabled);

	/* -------------------------------------
	 * MARK: - OBSBasic_SysTray
	 * -------------------------------------
	 */
private:
	QScopedPointer<QSystemTrayIcon> trayIcon;
	QPointer<QAction> sysTrayStream;
	QPointer<QAction> sysTrayRecord;
	QPointer<QAction> sysTrayReplayBuffer;
	QPointer<QAction> sysTrayVirtualCam;
	QPointer<QMenu> trayMenu;

	bool sysTrayMinimizeToTray();
	void updateSysTrayProjectorMenu();

private slots:
	void IconActivated(QSystemTrayIcon::ActivationReason reason);

public:
	void SysTrayNotify(const QString &text, QSystemTrayIcon::MessageIcon n);

	void SystemTrayInit();
	void SystemTray(bool firstStarted);

	/* -------------------------------------
	 * MARK: - OBSBasic_Transitions
	 * -------------------------------------
	 */
private:
	std::vector<OBSDataAutoRelease> safeModeTransitions;
	QPointer<QPushButton> transitionButton;
	QPointer<QMenu> perSceneTransitionMenu;
	obs_source_t *fadeTransition;
	obs_source_t *cutTransition;
	std::vector<QuickTransition> quickTransitions;
	bool swapScenesMode = true;

	obs_hotkey_id transitionHotkey = 0;

	int quickTransitionIdCounter = 1;
	bool overridingTransition = false;

	QSlider *tBar;
	bool tBarActive = false;

	OBSSource prevFTBSource = nullptr;

	void InitDefaultTransitions();
	void InitTransition(obs_source_t *transition);
	obs_source_t *FindTransition(const char *name);
	OBSSource GetCurrentTransition();
	obs_data_array_t *SaveTransitions();
	void LoadTransitions(obs_data_array_t *transitions, obs_load_source_cb cb, void *private_data);

	void AddQuickTransitionId(int id);
	void AddQuickTransition();
	void AddQuickTransitionHotkey(QuickTransition *qt);
	void RemoveQuickTransitionHotkey(QuickTransition *qt);
	void LoadQuickTransitions(obs_data_array_t *array);
	obs_data_array_t *SaveQuickTransitions();
	void ClearQuickTransitionWidgets();
	void RefreshQuickTransitions();
	// TODO: Remove orphaned method.
	void DisableQuickTransitionWidgets();
	void EnableTransitionWidgets(bool enable);
	void CreateDefaultQuickTransitions();

	QuickTransition *GetQuickTransition(int id);
	int GetQuickTransitionIdx(int id);
	QMenu *CreateTransitionMenu(QWidget *parent, QuickTransition *qt);
	void ClearQuickTransitions();
	void QuickTransitionClicked();
	void QuickTransitionChange();
	void QuickTransitionChangeDuration(int value);
	void QuickTransitionRemoveClicked();

	OBSSource GetOverrideTransition(OBSSource source);
	int GetOverrideTransitionDuration(OBSSource source);

	QMenu *CreatePerSceneTransitionMenu();

	void SetCurrentScene(obs_scene_t *scene, bool force = false);

	void PasteShowHideTransition(obs_sceneitem_t *item, bool show, obs_source_t *tr, int duration);

public slots:
	void SetCurrentScene(OBSSource scene, bool force = false);

	void SetTransition(OBSSource transition);
	void OverrideTransition(OBSSource transition);
	void TransitionToScene(OBSScene scene, bool force = false);
	void TransitionToScene(OBSSource scene, bool force = false, bool quickTransition = false, int quickDuration = 0,
			       bool black = false, bool manual = false);

private slots:
	void AddTransition(const char *id);
	void RenameTransition(OBSSource transition);

	void TransitionClicked();
	void TransitionStopped();
	void TransitionFullyStopped();
	void TriggerQuickTransition(int id);

	void TBarChanged(int value);
	void TBarReleased();

	void on_transitions_currentIndexChanged(int index);
	void on_transitionAdd_clicked();
	void on_transitionRemove_clicked();
	void on_transitionProps_clicked();
	void on_transitionDuration_valueChanged();

	void ShowTransitionProperties();
	void HideTransitionProperties();

public:
	int GetTransitionDuration();
	int GetTbarPosition();

	/* -------------------------------------
	 * MARK: - OBSBasic_Updater
	 * -------------------------------------
	 */
private:
	QScopedPointer<QThread> whatsNewInitThread;
	QScopedPointer<QThread> updateCheckThread;
	QScopedPointer<QThread> introCheckThread;

	void TimedCheckForUpdates();
	void CheckForUpdates(bool manualUpdate);

	void MacBranchesFetched(const QString &branch, bool manualUpdate);
	void ReceivedIntroJson(const QString &text);
	void ShowWhatsNew(const QString &url);

	/* -------------------------------------
	 * MARK: - OBSBasic_VirtualCam
	 * -------------------------------------
	 */
private:
	bool vcamEnabled = false;
	VCamConfig vcamConfig;
	bool restartingVCam = false;

public slots:
	void StartVirtualCam();
	void StopVirtualCam();

	void OnVirtualCamStart();
	void OnVirtualCamStop(int code);

	bool VirtualCamActive();

private slots:
	void UpdateVirtualCamConfig(const VCamConfig &config);
	void RestartVirtualCam(const VCamConfig &config);
	void RestartingVirtualCam();

	/* Virtual Cam action (start/stop) slots */
	void VirtualCamActionTriggered();

	void OpenVirtualCamConfig();

public:
	inline bool VCamEnabled() const { return vcamEnabled; }

signals:
	/* Virtual Camera signals */
	void VirtualCamEnabled();
	void VirtualCamStarted();
	void VirtualCamStopped();

	/* -------------------------------------
	 * MARK: - OBSBasic_VolControl
	 * -------------------------------------
	 */
private:
	std::vector<VolControl *> volumes;

	void UpdateVolumeControlsDecayRate();
	void UpdateVolumeControlsPeakMeterType();
	void ClearVolumeControls();
	void VolControlContextMenu();
	void ToggleVolControlLayout();
	void ToggleMixerLayout(bool vertical);

private slots:
	void HideAudioControl();
	void UnhideAllAudioControls();
	void ToggleHideMixer();

	void on_vMixerScrollArea_customContextMenuRequested();
	void on_hMixerScrollArea_customContextMenuRequested();

	void LockVolumeControl(bool lock);

	void on_actionMixerToolbarAdvAudio_triggered();
	void on_actionMixerToolbarMenu_triggered();

	void StackedMixerAreaContextMenuRequested();

public:
	void RefreshVolumeColors();

	/* -------------------------------------
	 * MARK: - OBSBasic_YouTube
	 * -------------------------------------
	 */

private:
	bool autoStartBroadcast = true;
	bool autoStopBroadcast = true;
	bool broadcastActive = false;
	bool broadcastReady = false;
	QPointer<QThread> youtubeStreamCheckThread;

#ifdef YOUTUBE_ENABLED
	QPointer<YouTubeAppDock> youtubeAppDock;
	uint64_t lastYouTubeAppDockCreationTime = 0;

	void YoutubeStreamCheck(const std::string &key);
	void ShowYouTubeAutoStartWarning();
	void YouTubeActionDialogOk(const QString &broadcast_id, const QString &stream_id, const QString &key,
				   bool autostart, bool autostop, bool start_now);
#endif

	void BroadcastButtonClicked();
	void SetBroadcastFlowEnabled(bool enabled);

public:
#ifdef YOUTUBE_ENABLED
	void NewYouTubeAppDock();
	void DeleteYouTubeAppDock();
	YouTubeAppDock *GetYouTubeAppDock();
#endif

public slots:
	void SetupBroadcast();

signals:
	/* Broadcast Flow signals */
	void BroadcastFlowEnabled(bool enabled);
	void BroadcastStreamReady(bool ready);
	void BroadcastStreamActive();
	void BroadcastStreamStarted(bool autoStop);
};
