/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>
                          Zachary Lund <admin@computerquip.com>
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

#include "OBSBasic.hpp"
#include "ui-config.h"
#include "ColorSelect.hpp"
#include "OBSBasicControls.hpp"
#include "OBSBasicStats.hpp"
#include "VolControl.hpp"

#ifdef YOUTUBE_ENABLED
#include <docks/YouTubeAppDock.hpp>
#endif
#include <dialogs/NameDialog.hpp>
#include <dialogs/OBSAbout.hpp>
#include <dialogs/OBSBasicAdvAudio.hpp>
#include <dialogs/OBSBasicFilters.hpp>
#include <dialogs/OBSBasicInteraction.hpp>
#include <dialogs/OBSBasicProperties.hpp>
#include <dialogs/OBSBasicTransform.hpp>
#include <models/SceneCollection.hpp>
#include <settings/OBSBasicSettings.hpp>
#include <utility/PregateNoFocus.hpp>
#include <utility/QuickTransition.hpp>
#include <utility/SceneRenameDelegate.hpp>
#if defined(_WIN32) || defined(WHATSNEW_ENABLED)
#include <utility/WhatsNewInfoThread.hpp>
#endif
#include <widgets/OBSProjector.hpp>

#include <OBSStudioAPI.hpp>
#ifdef BROWSER_AVAILABLE
#include <browser-panel.hpp>
#endif
#ifdef ENABLE_WAYLAND
#include <obs-nix-platform.h>
#endif
#include <qt-wrappers.hpp>

#include <QActionGroup>
#include <QApplication>
#include <QAbstractItemModel>
#include <QAbstractProxyModel>
#include <QEvent>
#include <QTimer>
#include <QThread>
#include <QTreeView>
#include <QWidgetAction>

#ifdef _WIN32
#include <sstream>
#endif
#include <string>
#include <unordered_set>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include "Windows.h"
#endif

#include "moc_OBSBasic.cpp"

using namespace std;

extern bool portable_mode;
extern bool disable_3p_plugins;
extern bool opt_studio_mode;
extern bool opt_always_on_top;
extern bool opt_minimize_tray;
extern std::string opt_starting_profile;
extern std::string opt_starting_collection;

extern bool safe_mode;
extern bool opt_start_recording;
extern bool opt_start_replaybuffer;
extern bool opt_start_virtualcam;

extern volatile long insideEventLoop;
extern bool restart;

extern bool EncoderAvailable(const char *encoder);

extern void RegisterTwitchAuth();
extern void RegisterRestreamAuth();
#ifdef YOUTUBE_ENABLED
extern void RegisterYoutubeAuth();
#endif

struct QCef;

extern QCef *cef;
extern bool cef_js_avail;

extern void DestroyPanelCookieManager();
extern void CheckExistingCookieId();

static void AddExtraModulePaths()
{
	string plugins_path, plugins_data_path;
	char *s;

	s = getenv("OBS_PLUGINS_PATH");
	if (s)
		plugins_path = s;

	s = getenv("OBS_PLUGINS_DATA_PATH");
	if (s)
		plugins_data_path = s;

	if (!plugins_path.empty() && !plugins_data_path.empty()) {
#if defined(__APPLE__)
		plugins_path += "/%module%.plugin/Contents/MacOS";
		plugins_data_path += "/%module%.plugin/Contents/Resources";
		obs_add_module_path(plugins_path.c_str(), plugins_data_path.c_str());
#else
		string data_path_with_module_suffix;
		data_path_with_module_suffix += plugins_data_path;
		data_path_with_module_suffix += "/%module%";
		obs_add_module_path(plugins_path.c_str(), data_path_with_module_suffix.c_str());
#endif
	}

	if (portable_mode)
		return;

	char base_module_dir[512];
#if defined(_WIN32)
	int ret = GetProgramDataPath(base_module_dir, sizeof(base_module_dir), "obs-studio/plugins/%module%");
#elif defined(__APPLE__)
	int ret = GetAppConfigPath(base_module_dir, sizeof(base_module_dir), "obs-studio/plugins/%module%.plugin");
#else
	int ret = GetAppConfigPath(base_module_dir, sizeof(base_module_dir), "obs-studio/plugins/%module%");
#endif

	if (ret <= 0)
		return;

	string path = base_module_dir;
#if defined(__APPLE__)
	/* User Application Support Search Path */
	obs_add_module_path((path + "/Contents/MacOS").c_str(), (path + "/Contents/Resources").c_str());

#ifndef __aarch64__
	/* Legacy System Library Search Path */
	char system_legacy_module_dir[PATH_MAX];
	GetProgramDataPath(system_legacy_module_dir, sizeof(system_legacy_module_dir), "obs-studio/plugins/%module%");
	std::string path_system_legacy = system_legacy_module_dir;
	obs_add_module_path((path_system_legacy + "/bin").c_str(), (path_system_legacy + "/data").c_str());

	/* Legacy User Application Support Search Path */
	char user_legacy_module_dir[PATH_MAX];
	GetAppConfigPath(user_legacy_module_dir, sizeof(user_legacy_module_dir), "obs-studio/plugins/%module%");
	std::string path_user_legacy = user_legacy_module_dir;
	obs_add_module_path((path_user_legacy + "/bin").c_str(), (path_user_legacy + "/data").c_str());
#endif
#else
#if ARCH_BITS == 64
	obs_add_module_path((path + "/bin/64bit").c_str(), (path + "/data").c_str());
#else
	obs_add_module_path((path + "/bin/32bit").c_str(), (path + "/data").c_str());
#endif
#endif
}

/* First-party modules considered to be potentially unsafe to load in Safe Mode
 * due to them allowing external code (e.g. scripts) to modify OBS's state. */
static const unordered_set<string> unsafe_modules = {
	"frontend-tools", // Scripting
	"obs-websocket",  // Allows outside modifications
};

static void SetSafeModuleNames()
{
#ifndef SAFE_MODULES
	return;
#else
	string module;
	stringstream modules(SAFE_MODULES);

	while (getline(modules, module, '|')) {
		/* When only disallowing third-party plugins, still add
		 * "unsafe" bundled modules to the safe list. */
		if (disable_3p_plugins || !unsafe_modules.count(module))
			obs_add_safe_module(module.c_str());
	}
#endif
}

extern void setupDockAction(QDockWidget *dock);

OBSBasic::OBSBasic(QWidget *parent) : OBSMainWindow(parent), undo_s(ui), ui(new Ui::OBSBasic)
{
	collections = {};

	setAttribute(Qt::WA_NativeWindow);

#ifdef TWITCH_ENABLED
	RegisterTwitchAuth();
#endif
#ifdef RESTREAM_ENABLED
	RegisterRestreamAuth();
#endif
#ifdef YOUTUBE_ENABLED
	RegisterYoutubeAuth();
#endif

	setAcceptDrops(true);

	setContextMenuPolicy(Qt::CustomContextMenu);

	QEvent::registerEventType(QEvent::User + QEvent::Close);

	api = InitializeAPIInterface(this);

	ui->setupUi(this);
	ui->previewDisabledWidget->setVisible(false);

	/* Set up streaming connections */
	connect(
		this, &OBSBasic::StreamingStarting, this, [this] { this->streamingStarting = true; },
		Qt::DirectConnection);
	connect(
		this, &OBSBasic::StreamingStarted, this, [this] { this->streamingStarting = false; },
		Qt::DirectConnection);
	connect(
		this, &OBSBasic::StreamingStopped, this, [this] { this->streamingStarting = false; },
		Qt::DirectConnection);

	/* Set up recording connections */
	connect(
		this, &OBSBasic::RecordingStarted, this,
		[this]() {
			this->recordingStarted = true;
			this->recordingPaused = false;
		},
		Qt::DirectConnection);
	connect(
		this, &OBSBasic::RecordingPaused, this, [this]() { this->recordingPaused = true; },
		Qt::DirectConnection);
	connect(
		this, &OBSBasic::RecordingUnpaused, this, [this]() { this->recordingPaused = false; },
		Qt::DirectConnection);
	connect(
		this, &OBSBasic::RecordingStopped, this,
		[this]() {
			this->recordingStarted = false;
			this->recordingPaused = false;
		},
		Qt::DirectConnection);

	/* Add controls dock */
	OBSBasicControls *controls = new OBSBasicControls(this);
	controlsDock = new OBSDock(this);
	controlsDock->setObjectName(QString::fromUtf8("controlsDock"));
	controlsDock->setWindowTitle(QTStr("Basic.Main.Controls"));
	/* Parenting is done there so controls will be deleted alongside controlsDock */
	controlsDock->setWidget(controls);
	/* The handle the live picture pair reports its state through (RefreshConfigOverrideControls). Named
	 * apart from the local above because a member shadowed by the variable it is assigned from is a
	 * warning one compiler happens not to print, not a design. */
	controlsBar = controls;
	addDockWidget(Qt::BottomDockWidgetArea, controlsDock);

	connect(controls, &OBSBasicControls::StreamButtonClicked, this, &OBSBasic::StreamActionTriggered);

	connect(controls, &OBSBasicControls::StartStreamMenuActionClicked, this, &OBSBasic::StartStreaming);
	connect(controls, &OBSBasicControls::StopStreamMenuActionClicked, this, &OBSBasic::StopStreaming);
	connect(controls, &OBSBasicControls::ForceStopStreamMenuActionClicked, this, &OBSBasic::ForceStopStreaming);
	connect(controls, &OBSBasicControls::KillStreamButtonClicked, this, &OBSBasic::KillStreamingUngracefully);

	connect(controls, &OBSBasicControls::BroadcastButtonClicked, this, &OBSBasic::BroadcastButtonClicked);

	connect(controls, &OBSBasicControls::RecordButtonClicked, this, &OBSBasic::RecordActionTriggered);
	connect(controls, &OBSBasicControls::PauseRecordButtonClicked, this, &OBSBasic::RecordPauseToggled);

	connect(controls, &OBSBasicControls::ReplayBufferButtonClicked, this, &OBSBasic::ReplayBufferActionTriggered);
	connect(controls, &OBSBasicControls::SaveReplayBufferButtonClicked, this, &OBSBasic::ReplayBufferSave);

	connect(controls, &OBSBasicControls::VirtualCamButtonClicked, this, &OBSBasic::VirtualCamActionTriggered);
	connect(controls, &OBSBasicControls::VirtualCamConfigButtonClicked, this, &OBSBasic::OpenVirtualCamConfig);

	connect(controls, &OBSBasicControls::StudioModeButtonClicked, this, &OBSBasic::TogglePreviewProgramMode);

	connect(controls, &OBSBasicControls::SettingsButtonClicked, this, &OBSBasic::on_action_Settings_triggered);

	/* The live picture pair. Queued on purpose: the click is answered by a live apply that restates the
	 * cards and can re-key encoder pool leases, and none of that belongs on the stack of the button still
	 * emitting its own clicked(). The receiver owns the whole effect - state, log, apply, refusal. */
	connect(controls, &OBSBasicControls::ConfigOverrideModeClicked, this, &OBSBasic::OnConfigOverrideModeClicked,
		Qt::QueuedConnection);

	startingDockLayout = saveState();

	statsDock = new OBSDock();
	statsDock->setObjectName(QStringLiteral("statsDock"));
	statsDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
			       QDockWidget::DockWidgetFloatable);
	statsDock->setWindowTitle(QTStr("Basic.Stats"));
	addDockWidget(Qt::BottomDockWidgetArea, statsDock);
	statsDock->setVisible(false);
	statsDock->setFloating(true);
	statsDock->resize(700, 200);

	copyActionsDynamicProperties();

	qRegisterMetaType<int64_t>("int64_t");
	qRegisterMetaType<uint32_t>("uint32_t");
	qRegisterMetaType<OBSScene>("OBSScene");
	qRegisterMetaType<OBSSceneItem>("OBSSceneItem");
	qRegisterMetaType<OBSSource>("OBSSource");
	qRegisterMetaType<obs_hotkey_id>("obs_hotkey_id");
	qRegisterMetaType<SavedProjectorInfo *>("SavedProjectorInfo *");

	ui->scenes->GetTreeView()->setAttribute(Qt::WA_MacShowFocusRect, false);
	ui->sources->setAttribute(Qt::WA_MacShowFocusRect, false);

	ui->actionSceneListMode->setChecked(true);

	ui->scenes->GetTreeView()->setItemDelegate(new SceneRenameDelegate(ui->scenes));

	auto displayResize = [this]() {
		struct obs_video_info ovi;

		if (obs_get_video_info(&ovi))
			ResizePreview(ovi.base_width, ovi.base_height);

		UpdateContextBarVisibility();
		UpdatePreviewControls();
		dpi = devicePixelRatioF();
	};
	dpi = devicePixelRatioF();

	connect(windowHandle(), &QWindow::screenChanged, displayResize);
	connect(ui->preview, &OBSQTDisplay::DisplayResized, displayResize);

	/* TODO: Move these into window-basic-preview */
	/* Preview Scaling label */
	connect(ui->preview, &OBSBasicPreview::scalingChanged, ui->previewScalePercent,
		&OBSPreviewScalingLabel::PreviewScaleChanged);

	/* Preview Scaling dropdown */
	connect(ui->preview, &OBSBasicPreview::scalingChanged, ui->previewScalingMode,
		&OBSPreviewScalingComboBox::PreviewScaleChanged);

	connect(ui->preview, &OBSBasicPreview::fixedScalingChanged, ui->previewScalingMode,
		&OBSPreviewScalingComboBox::PreviewFixedScalingChanged);

	connect(ui->previewScalingMode, &OBSPreviewScalingComboBox::currentIndexChanged, this,
		&OBSBasic::PreviewScalingModeChanged);

	/* Preview Controls */
	connect(ui->previewXScrollBar, &QScrollBar::sliderMoved, ui->preview, &OBSBasicPreview::xScrollBarChanged);
	connect(ui->previewYScrollBar, &QScrollBar::valueChanged, ui->preview, &OBSBasicPreview::yScrollBarChanged);

	connect(ui->previewZoomInButton, &QPushButton::clicked, ui->preview, &OBSBasicPreview::increaseScalingLevel);
	connect(ui->previewZoomOutButton, &QPushButton::clicked, ui->preview, &OBSBasicPreview::decreaseScalingLevel);

	/* Preview Actions */
	connect(ui->actionScaleWindow, &QAction::triggered, this, &OBSBasic::setPreviewScalingWindow);
	connect(ui->actionScaleCanvas, &QAction::triggered, this, &OBSBasic::setPreviewScalingCanvas);
	connect(ui->actionScaleOutput, &QAction::triggered, this, &OBSBasic::setPreviewScalingOutput);

	connect(ui->actionPreviewZoomIn, &QAction::triggered, ui->preview, &OBSBasicPreview::increaseScalingLevel);
	connect(ui->actionPreviewZoomOut, &QAction::triggered, ui->preview, &OBSBasicPreview::decreaseScalingLevel);
	connect(ui->actionPreviewResetZoom, &QAction::triggered, ui->preview, &OBSBasicPreview::resetScalingLevel);

	connect(this, &OBSBasic::CanvasResized, ui->previewScalingMode, &OBSPreviewScalingComboBox::CanvasResized);
	connect(this, &OBSBasic::OutputResized, ui->previewScalingMode, &OBSPreviewScalingComboBox::OutputResized);

	delete shortcutFilter;
	shortcutFilter = CreateShortcutFilter();
	installEventFilter(shortcutFilter);

	stringstream name;
	name << "OBS " << App()->GetVersionString();
	blog(LOG_INFO, "%s", name.str().c_str());
	blog(LOG_INFO, "---------------------------------");

	UpdateTitleBar();

	connect(ui->scenes->GetTreeView()->itemDelegate(), &QAbstractItemDelegate::closeEditor, this,
		&OBSBasic::SceneNameEdited);

	cpuUsageInfo = os_cpu_usage_info_start();
	cpuUsageTimer = new QTimer(this);
	connect(cpuUsageTimer.data(), &QTimer::timeout, ui->statusbar, &OBSBasicStatusBar::UpdateCPUUsage);
	cpuUsageTimer->start(3000);

	diskFullTimer = new QTimer(this);
	connect(diskFullTimer, &QTimer::timeout, this, &OBSBasic::CheckDiskSpaceRemaining);

	renameScene = new QAction(QTStr("Rename"), ui->scenesDock);
	renameScene->setShortcutContext(Qt::WidgetWithChildrenShortcut);
	connect(renameScene, &QAction::triggered, this, &OBSBasic::EditSceneName);
	ui->scenesDock->addAction(renameScene);

	/* Replace the + toolbar button with a menu button (Add Scene / Add Folder) - in the **Scenes dock only**.
	 * A folder is a row of the tree, so the button that creates one belongs to the surface that shows them:
	 * the Scene Grid dock has no folders at all (its cells are scenes, one per cell, no nesting), and AGENTS 9.2
	 * is the rule that decides what a row may carry - a command the user cannot meaningfully use from that
	 * surface is a command that surface does not have. The grid's + is built in SetupSceneGridToolbar() as the
	 * dock's own action, because it adds a scene *to the grid*: the two buttons share a glyph and not a
	 * QAction, which is AGENTS 9.22 (a command lives on the surface whose state it changes). */
	QWidget *oldBtn = ui->scenesToolbar->widgetForAction(ui->actionAddScene);
	if (oldBtn) {
		ui->scenesToolbar->removeAction(ui->actionAddScene);

		auto *menuBtn = CreateSceneAddMenuButton(oldBtn->parentWidget());
		// Insert before the remove button (same position as old + button)
		ui->scenesToolbar->insertWidget(ui->actionRemoveScene, menuBtn);
	}

	renameSource = new QAction(QTStr("Rename"), ui->sourcesDock);
	renameSource->setShortcutContext(Qt::WidgetWithChildrenShortcut);
	connect(renameSource, &QAction::triggered, this, &OBSBasic::EditSceneItemName);
	ui->sourcesDock->addAction(renameSource);

#ifdef __APPLE__
	renameScene->setShortcut({Qt::Key_Return});
	renameSource->setShortcut({Qt::Key_Return});

	ui->actionRemoveSource->setShortcuts({Qt::Key_Backspace});
	ui->actionRemoveScene->setShortcuts({Qt::Key_Backspace});

	ui->actionCheckForUpdates->setMenuRole(QAction::AboutQtRole);
	ui->action_Settings->setMenuRole(QAction::PreferencesRole);
	ui->actionShowMacPermissions->setMenuRole(QAction::ApplicationSpecificRole);
	ui->actionE_xit->setMenuRole(QAction::QuitRole);
#else
	renameScene->setShortcut({Qt::Key_F2});
	renameSource->setShortcut({Qt::Key_F2});
#endif

#ifdef __linux__
	ui->actionE_xit->setShortcut(Qt::CTRL | Qt::Key_Q);
#endif

	auto addNudge = [this](const QKeySequence &seq, MoveDir direction, int distance) {
		QAction *nudge = new QAction(ui->preview);
		nudge->setShortcut(seq);
		nudge->setShortcutContext(Qt::WidgetShortcut);
		ui->preview->addAction(nudge);
		connect(nudge, &QAction::triggered, [this, distance, direction]() { Nudge(distance, direction); });
	};

	addNudge(Qt::Key_Up, MoveDir::Up, 1);
	addNudge(Qt::Key_Down, MoveDir::Down, 1);
	addNudge(Qt::Key_Left, MoveDir::Left, 1);
	addNudge(Qt::Key_Right, MoveDir::Right, 1);
	addNudge(Qt::SHIFT | Qt::Key_Up, MoveDir::Up, 10);
	addNudge(Qt::SHIFT | Qt::Key_Down, MoveDir::Down, 10);
	addNudge(Qt::SHIFT | Qt::Key_Left, MoveDir::Left, 10);
	addNudge(Qt::SHIFT | Qt::Key_Right, MoveDir::Right, 10);

	/* Setup dock toggle action
	 * And hide all docks before restoring parent geometry */
#define SETUP_DOCK(dock)                                    \
	setupDockAction(dock);                              \
	ui->menuDocks->addAction(dock->toggleViewAction()); \
	dock->setVisible(false);

	SETUP_DOCK(ui->scenesDock);
	SETUP_DOCK(ui->sourcesDock);
	SETUP_DOCK(ui->mixerDock);
	SETUP_DOCK(ui->transitionsDock);
	SETUP_DOCK(controlsDock);
	SETUP_DOCK(statsDock);
#undef SETUP_DOCK

	/* Scene grid dock - hidden by default, toggled via View menu or context menu */
	setupDockAction(ui->sceneGridDock);
	ui->menuDocks->addAction(ui->sceneGridDock->toggleViewAction());
	ui->sceneGridDock->setVisible(false);

	connect(ui->sceneGrid, &QListWidget::currentItemChanged, this,
		[this](QListWidgetItem *current, QListWidgetItem *) {
			/* A rebuild moves the highlight, and that is the grid following the tree - not a user choosing a
			 * scene. Without this guard, restating the rows would publish the scene it just selected back
			 * through the tree (and the graphics thread's read of currentScene) on every model change.
			 *
			 * ActivationPending() is the second guard and the newer one: QAbstractItemView sets the current item
			 * inside mousePressEvent, so a press that goes on to *drag* a cell to another place had already
			 * switched the scene on the way down - the same live-cut defect the Scenes tree fixes here, in the
			 * other dock (measured 2026-12-10). While a press is still not known to be a click, and for the
			 * whole time the right button is down (the menu needs no selection to know what it is about), the
			 * app keeps the scene it has; pressGestureFinished below carries the verdict. */
			if (current && !sceneGridRebuilding && !ui->sceneGrid->ActivationPending())
				ActivateGridCell(current);
		});
	connect(ui->sceneGrid, &SceneGridList::pressGestureFinished, this, [this](const QString &uuid, bool wasDrag) {
		/* The press has said which of the two it was. A rearrange activates nothing: the scene that was
			 * showing keeps showing, which is the point of the whole change. A click activates the cell the
			 * **press** landed on - not whatever is current now, because the rows are rebuilt on the next
			 * event-loop turn and a drag has just moved the highlight onto the cell that must stay unselected. */
		if (wasDrag || sceneGridRebuilding || uuid.isEmpty())
			return;

		for (int i = 0; i < ui->sceneGrid->count(); i++) {
			QListWidgetItem *cell = ui->sceneGrid->item(i);
			if (cell && cell->data(GridSceneUuidRole).toString() == uuid) {
				obs_scene_t *scene =
					static_cast<obs_scene_t *>(cell->data(Qt::UserRole).value<void *>());
				/* A click on the cell that is already the live scene does nothing, exactly as it does
					 * nothing today (currentChanged does not fire for it): the alternative would re-run the
					 * app's scene switch - and outside studio mode, re-trigger a transition. */
				if (scene && scene != ui->scenes->GetCurrentScene())
					ActivateGridCell(cell);
				return;
			}
		}
		blog(LOG_INFO, "Scene Grid: the cell that was clicked is no longer in the grid - nothing was selected");
	});
	connect(ui->sceneGrid, &SceneGridList::cellDragRefused, this, [](const QString &uuid) {
		/* The cursor promised a Move and the widget could not honour it, so the dock says why in the one
		 * sentence the person at the window can read: the All view shows the tree's projection, and its order
		 * is edited in the Scenes dock (AGENTS 9.14 - a refusal of a thing the person asked for is spoken). */
		Q_UNUSED(uuid)
		blog(LOG_INFO,
		     "Scene Grid: dragging a cell reorders only the Manual view - switch to it (right-click the grid) "
		     "to order these cells yourself");
	});

	/* The grid is a **projection of the scene tree**, so the tree's model is the only thing it has to follow,
	 * and the dock being shown is the only thing that can make a stale projection visible. Both are wired here
	 * and nowhere else. Two measured reasons, in this order:
	 *
	 * - visibilityChanged is not a usable population hook. A dock is opened in four ways (the Docks menu, the
	 *   View menu, the scene list's context menu, the restored layout), and the two menu paths do NOT reach
	 *   QDockWidget::setVisible unblocked: setupDockAction (OBSBasic_Docks.cpp) replaces the toggle action's
	 *   slot with one that runs a QSignalBlocker over the dock first, so the signal the person-at-the-desk path
	 *   produces is the one that never fires. Binding the rows to it shipped a dock that opened full from a
	 *   direct setVisible() - which is what the gate called - and empty from the menu, which is what the user
	 *   reported. QShowEvent cannot be blocked that way, so SceneGridList::gridShown is the show half.
	 * - SyncSceneGrid() at each call site is the other half that was missing: the rows were rebuilt on delete,
	 *   rename and reorder, so a scene ADDED while the dock was open never appeared (the collection load adds
	 *   them the same way). The model signals fire for every mutation of the tree, whoever performs it, so a
	 *   future folder feature cannot forget to restate the grid. */
	if (QTreeView *sceneTreeView = ui->scenes->GetTreeView()) {
		/* The source model, not the view's proxy: the search filter hides tree rows, and the grid has no search
		 * box of its own - it shows the scene list, which is what EnumerateScenes walks. A tree that ever stops
		 * filtering answers with its own model, which is the same ground truth. */
		QAbstractItemModel *treeModel = sceneTreeView->model();
		if (QAbstractProxyModel *proxy = qobject_cast<QAbstractProxyModel *>(treeModel))
			treeModel = proxy->sourceModel();
		if (treeModel) {
			auto followTree = [this]() {
				ScheduleSceneGridSync();
			};
			connect(treeModel, &QAbstractItemModel::rowsInserted, this, followTree);
			connect(treeModel, &QAbstractItemModel::rowsRemoved, this, followTree);
			connect(treeModel, &QAbstractItemModel::modelReset, this, followTree);
			connect(treeModel, &QAbstractItemModel::layoutChanged, this, followTree);
			/* A rename writes the item's text, which is a dataChanged and not a row change - the one mutation
			 * the four above miss, and the cell would otherwise keep the name the scene had when the rows were
			 * last built. Filtered to the roles that carry the text: the tree restates a colour or the active
			 * marker through this same signal on every scene switch, and a rebuild per click is not a fact the
			 * grid needs. */
			connect(treeModel, &QAbstractItemModel::dataChanged, this,
				[this](const QModelIndex &, const QModelIndex &, const QVector<int> &roles) {
					if (roles.isEmpty() || roles.contains(Qt::DisplayRole) ||
					    roles.contains(Qt::EditRole))
						ScheduleSceneGridSync();
				});
		}
	}
	connect(ui->sceneGrid, &SceneGridList::gridShown, this, [this]() { ScheduleSceneGridSync(); });

	/* The grid's mode and its manual list are state a person edits with a right-click and a drag, so the widget
	 * owns them; what the app owes every change is the trio the scene tree's layoutChanged already runs for a
	 * folder move - restate the widgets that show the mode, rebuild the rows, write the collection file. Wired
	 * here and nowhere else, so a surface added later (a toolbar entry, a shortcut) cannot forget the third one
	 * and leave the mode living only in memory. */
	connect(ui->sceneGrid, &SceneGridList::modeChanged, this, [this]() {
		RestateSceneGridMode();
		ScheduleSceneGridSync();
		ScheduleSceneGridSave();
	});
	connect(ui->sceneGrid, &SceneGridList::manualListChanged, this, [this]() {
		/* The list moved, so whatever the hint line was apologising for is history: a refusal that stayed on
		 * screen over a list that has since grown is the same lie in the other direction. */
		sceneGridDropRefused = false;
		RestateSceneGridMode();
		ScheduleSceneGridSync();
		ScheduleSceneGridSave();
	});
	connect(ui->sceneGrid, &SceneGridList::sceneDropRejected, this, [this]() { HandleSceneGridDropRejected(); });
	/* What a successful drop did, in the log. The window shows the cells; this is the record that says how many
	 * joined and that the dock also moved its view to reach them - the two facts that make a session readable
	 * after the window is gone (AGENTS 9.14), and the difference between "the grid changed by itself" and
	 * "the grid changed because a person dropped three scenes on it". */
	connect(ui->sceneGrid, &SceneGridList::sceneDroppedToManual, this,
		[this](int added, bool switchedFromAll) { HandleSceneGridDrop(added, switchedFromAll); });

	/* The grid names scenes; only the app knows what a name is. One seam, and it is the tree the cells are built
	 * from, so a drop and a rebuild cannot hold two ideas of one name (AGENTS 9.1: one read, one owner). */
	ui->sceneGrid->SetSceneUuidResolver([this](const QString &name) { return ResolveSceneUuidByName(name); });

	SetupSceneGridContextMenu();

	/* The dock's own two arrows, in place of the tree's pair the toolbar used to carry (see
	 * OBSBasic::SetupSceneGridToolbar). AFTER the menu on purpose: both end in the one writer of the grid's state,
	 * RestateSceneGridMode(), and that writer restates the menu's five actions unguarded - so the build order is
	 * what keeps it from dereferencing actions that do not exist yet. The toolbar's own pair is guarded inside the
	 * writer, because the menu runs its restatement while those two are still null. */
	SetupSceneGridToolbar();

	/* The tree owns the selection and the grid follows it; the reverse direction is the connect above. Read
	 * from the tree rather than from OBSBasic::currentScene, which is the publication the graphics thread
	 * also reads (it is borrowed, so a grid sync must not be the thing that dereferences it). */
	connect(ui->scenes, &SceneTree::sceneSelectionChanged, this, [this]() { SyncSceneGridSelection(); });

	/* The cell metrics are theme values, handed to the view through its qproperty setters; a style re-polish
	 * re-applies them but does not resize the cells already laid out, so a theme change has to re-run the
	 * column math by itself. */
	connect(App(), &OBSApp::StyleChanged, this, [this]() { ui->sceneGrid->RefreshGrid(); });

	// Register shortcuts for Undo/Redo
	ui->actionMainUndo->setShortcut(Qt::CTRL | Qt::Key_Z);
	QList<QKeySequence> shrt;
	shrt << QKeySequence((Qt::CTRL | Qt::SHIFT) | Qt::Key_Z) << QKeySequence(Qt::CTRL | Qt::Key_Y);
	ui->actionMainRedo->setShortcuts(shrt);

	ui->actionMainUndo->setShortcutContext(Qt::ApplicationShortcut);
	ui->actionMainRedo->setShortcutContext(Qt::ApplicationShortcut);

	QPoint curPos;

	//restore parent window geometry
	const char *geometry = config_get_string(App()->GetUserConfig(), "BasicWindow", "geometry");
	if (geometry != NULL) {
		QByteArray byteArray = QByteArray::fromBase64(QByteArray(geometry));
		restoreGeometry(byteArray);

		QRect windowGeometry = normalGeometry();
		if (!WindowPositionValid(windowGeometry)) {
			QRect rect = QGuiApplication::primaryScreen()->geometry();
			setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, size(), rect));
		}

		curPos = pos();
	} else {
		QRect desktopRect = QGuiApplication::primaryScreen()->geometry();
		QSize adjSize = desktopRect.size() / 2 - size() / 2;
		curPos = QPoint(adjSize.width(), adjSize.height());
	}

	QPoint curSize(width(), height());

	QPoint statsDockSize(statsDock->width(), statsDock->height());
	QPoint statsDockPos = curSize / 2 - statsDockSize / 2;
	QPoint newPos = curPos + statsDockPos;
	statsDock->move(newPos);

	ui->actionReleaseNotes->setVisible(true);

	ui->previewDisabledWidget->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(ui->enablePreviewButton, &QPushButton::clicked, this, &OBSBasic::TogglePreview);

	connect(ui->scenes, &SceneTree::scenesReordered, []() { OBSProjector::UpdateMultiviewProjectors(); });
	connect(ui->scenes, &SceneTree::sceneDoubleClicked, this, &OBSBasic::OnSceneDoubleClicked);
	connect(ui->scenes, &SceneTree::sceneSelectionChanged, this, [this]() {
		obs_scene_t *selScene = ui->scenes->GetCurrentScene();
		if (selScene) {
			OBSSource source = obs_scene_get_source(selScene);
			currentScene = selScene;
			SetCurrentScene(source.Get());

			if (vcamEnabled && vcamConfig.type == VCamOutputType::PreviewOutput)
				outputHandler->UpdateVirtualCamOutputSource();

			OnEvent(OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED);
		} else {
			currentScene = nullptr;
		}
		UpdateContextBar();
	});
	connect(ui->scenes, &SceneTree::layoutChanged, this, [this]() { SaveProject(); });
	connect(ui->scenes, &SceneTree::scenesReordered, this, [this]() { SaveProject(); });

	connect(App(), &OBSApp::StyleChanged, this, [this]() { OnEvent(OBS_FRONTEND_EVENT_THEME_CHANGED); });

	QActionGroup *actionGroup = new QActionGroup(this);
	actionGroup->addAction(ui->actionSceneListMode);
	actionGroup->addAction(ui->actionSceneGridMode);

	UpdatePreviewSafeAreas();
	UpdatePreviewSpacingHelpers();
	UpdatePreviewOverflowSettings();
}

/* The + button of the scene row: one button, two commands - add a scene, or add a folder to put scenes in. It
 * replaces the plain actionAddScene button uic made (which is why the row's first entry carries no QAction for
 * a probe to name), and both docks that carry the row build theirs through here so the two cannot drift apart.
 * The menu is parented to the button, so each toolbar gets its own button and its own menu - a QWidget lives in
 * one layout only, and sharing the button across the two docks is not available. */
QToolButton *OBSBasic::CreateSceneAddMenuButton(QWidget *parent)
{
	auto *menuBtn = new QToolButton(parent);
	menuBtn->setIcon(ui->actionAddScene->icon());
	menuBtn->setToolTip(QTStr("Add Scene or Folder"));
	menuBtn->setPopupMode(QToolButton::InstantPopup);
	menuBtn->setProperty("class", "icon-plus");

	auto *addMenu = new QMenu(menuBtn);
	addMenu->addAction(QTStr("AddScene"), this, &OBSBasic::on_actionAddScene_triggered);
	addMenu->addAction(QTStr("Add Folder"), [this]() {
		/* A folder made from this row belongs to nobody: it joins the top level, and a new row there keeps
		 * appending at the end (SceneTree::PlaceCreatedChild) - the front-of-list promise is a folder's
		 * own, and this surface stands outside every folder. */
		QString placeholder = ui->scenes->GetNextFolderName();
		std::string name;
		if (!NameDialog::AskForName(this, QTStr("Basic.Main.AddFolderDlg.Title"),
					    QTStr("Basic.Main.AddFolderDlg.Text"), name, placeholder))
			return;
		if (name.empty())
			return;
		if (!ui->scenes->AddFolder(QString::fromStdString(name))) {
			OBSMessageBox::warning(this, QTStr("NameExists.Title"), QTStr("NameExists.Text"));
			return;
		}
		SaveProject();
		OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
	});
	menuBtn->setMenu(addMenu);

	return menuBtn;
}

#ifdef __APPLE__ // macOS
#define DEFAULT_CONTAINER "hybrid_mov"
#else // Windows/Linux
#define DEFAULT_CONTAINER "hybrid_mp4"
#endif

bool OBSBasic::InitBasicConfigDefaults()
{
	QList<QScreen *> screens = QGuiApplication::screens();

	if (!screens.size()) {
		OBSErrorBox(NULL, "There appears to be no monitors.  Er, this "
				  "technically shouldn't be possible.");
		return false;
	}

	QScreen *primaryScreen = QGuiApplication::primaryScreen();

	/* The canvas is the display, and the output is the canvas: one pair, written once, with no clamp and
	 * no ladder (the user's call of 2026-12-22 - "why does the base canvas start at 1920x1080 and the
	 * scaled output at 1280x720?"). The two rules this replaces were both inherited behaviour: a NEW user
	 * on a panel above 1080p had the base pulled down to 1920x1080 (General/Pre19Defaults was the flag that
	 * kept an old profile on its monitor size), and the output walked a fixed scale ladder until its pixel
	 * count fitted under 1280x720 - which is why a 1920x1080 base answered 1280x720: 1.5 was the first ratio
	 * that fitted. Neither is a setting anyone made, which is the problem with both: AGENTS 9.14 makes an
	 * edited number a promise, and a default that pre-scales to 720p breaks that promise before the person
	 * has asked for anything. Scaling stays available exactly where a person states it - the Video page, an
	 * encoder definition's size, a provider's rendition - and those paths already refuse silently-clamped
	 * claims out loud. */
	uint32_t cx = primaryScreen->size().width();
	uint32_t cy = primaryScreen->size().height();

	cx *= devicePixelRatioF();
	cy *= devicePixelRatioF();

	/* Align the pair to what the video mode will actually store. obs_reset_video() masks the OUTPUT width
	 * to a multiple of 4 and its height to a multiple of 2 ("align to multiple-of-two and SSE alignment
	 * sizes") and leaves the base untouched, so a DPI-truncated odd size would leave the profile naming a
	 * resolution the mix does not run - the same split AGENTS 9.14 exists to prevent, and unreadable from
	 * the Video page. Masking down here, with the stricter of the two widths, keeps the stored number and
	 * the running number one number. */
	cx &= ~3u;
	cy &= ~1u;

	bool changed = false;

	/* ----------------------------------------------------- */
	/* move over old FFmpeg track settings                   */
	if (config_has_user_value(activeConfiguration, "AdvOut", "FFAudioTrack") &&
	    !config_has_user_value(activeConfiguration, "AdvOut", "Pre22.1Settings")) {

		int track = (int)config_get_int(activeConfiguration, "AdvOut", "FFAudioTrack");
		config_set_int(activeConfiguration, "AdvOut", "FFAudioMixes", 1LL << (track - 1));
		config_set_bool(activeConfiguration, "AdvOut", "Pre22.1Settings", true);
		changed = true;
	}

	/* ----------------------------------------------------- */
	/* move over mixer values in advanced if older config */
	if (config_has_user_value(activeConfiguration, "AdvOut", "RecTrackIndex") &&
	    !config_has_user_value(activeConfiguration, "AdvOut", "RecTracks")) {

		uint64_t track = config_get_uint(activeConfiguration, "AdvOut", "RecTrackIndex");
		track = 1ULL << (track - 1);
		config_set_uint(activeConfiguration, "AdvOut", "RecTracks", track);
		config_remove_value(activeConfiguration, "AdvOut", "RecTrackIndex");
		changed = true;
	}

	/* ----------------------------------------------------- */
	/* set twitch chat extensions to "both" if prev version  */
	/* is under 24.1                                         */
	if (config_get_bool(App()->GetUserConfig(), "General", "Pre24.1Defaults") &&
	    !config_has_user_value(activeConfiguration, "Twitch", "AddonChoice")) {
		config_set_int(activeConfiguration, "Twitch", "AddonChoice", 3);
		changed = true;
	}

	/* ----------------------------------------------------- */
	/* "Ignore recommended service settings" is deleted from this app: a service never mutates encoder
	 * settings, so the switch has nothing to ignore (invariant 13 - a ceiling is advisory text). The
	 * migration that used to carry the old simple-mode "enforce bitrate" value into
	 * [Stream1] IgnoreRecommended is gone with it, and both keys are swept: the profile is the interface
	 * between runs, so a stale key reads as a live setting, and MovedOldEnforce is the marker of a
	 * migration nothing performs any more. */
	bool sweptIgnoreRecommended = false;
	for (const char *key : {"IgnoreRecommended", "MovedOldEnforce"}) {
		if (config_has_user_value(activeConfiguration, "Stream1", key)) {
			config_remove_value(activeConfiguration, "Stream1", key);
			sweptIgnoreRecommended = true;
		}
	}
	if (sweptIgnoreRecommended)
		changed = true;

	/* ----------------------------------------------------- */
	/* enforce minimum retry delay of 1 second prior to 27.1 */
	if (config_has_user_value(activeConfiguration, "Output", "RetryDelay")) {
		int retryDelay = config_get_uint(activeConfiguration, "Output", "RetryDelay");
		if (retryDelay < 1) {
			config_set_uint(activeConfiguration, "Output", "RetryDelay", 1);
			changed = true;
		}
	}

	/* ----------------------------------------------------- */
	/* Migrate old container selection (if any) to new key.  */

	auto MigrateFormat = [&](const char *section) {
		bool has_old_key = config_has_user_value(activeConfiguration, section, "RecFormat");
		bool has_new_key = config_has_user_value(activeConfiguration, section, "RecFormat2");
		if (!has_new_key && !has_old_key)
			return;

		string old_format =
			config_get_string(activeConfiguration, section, has_new_key ? "RecFormat2" : "RecFormat");
		string new_format = old_format;
		if (old_format == "ts")
			new_format = "mpegts";
		else if (old_format == "m3u8")
			new_format = "hls";
		else if (old_format == "fmp4")
			new_format = "fragmented_mp4";
		else if (old_format == "fmov")
			new_format = "fragmented_mov";

		if (new_format != old_format || !has_new_key) {
			config_set_string(activeConfiguration, section, "RecFormat2", new_format.c_str());
			changed = true;
		}
	};

	MigrateFormat("AdvOut");

	/* The simple output mode is gone. A profile that still carries its settings has them dropped rather than
	 * translated: its quality presets have no counterpart in [AdvOut] (advanced mode configures the encoder
	 * directly), so inventing values for keys the user never chose would be worse than saying plainly that the
	 * settings are back to their defaults. Removing the keys also keeps the profile clean for the next launch,
	 * and the [Stream1]/[AdvOut] defaults above are what the outputs read from now on. */
	bool droppedSimpleSettings = false;

	if (config_has_user_value(activeConfiguration, "Output", "Mode") &&
	    astrcmpi(config_get_string(activeConfiguration, "Output", "Mode"), "Advanced") != 0)
		droppedSimpleSettings = true;
	config_remove_value(activeConfiguration, "Output", "Mode");

	/* Two keys of the section are not simple-mode settings at all: the replay-buffer file naming fields on the
	 * Advanced settings page were written to [SimpleOutput] and read back from there by the advanced engine.
	 * They keep their meaning without simple mode, so they move to [AdvOut] instead of being dropped. */
	for (const char *key : {"RecRBPrefix", "RecRBSuffix"}) {
		if (!config_has_user_value(activeConfiguration, "SimpleOutput", key))
			continue;
		const char *value = config_get_string(activeConfiguration, "SimpleOutput", key);
		if (value && *value && !config_has_user_value(activeConfiguration, "AdvOut", key))
			config_set_string(activeConfiguration, "AdvOut", key, value);
	}

	static const char *const simple_keys[] = {"ABitrate",
						  "ABitrateMode",
						  "AMDAV1Preset",
						  "AMDPreset",
						  "AQualityTarget",
						  "EnforceBitrate",
						  "FileNameWithoutSpace",
						  "FilePath",
						  "MuxerCustom",
						  "NVENCPreset2",
						  "Preset",
						  "QSVPreset",
						  "RecAudioEncoder",
						  "RecEncoder",
						  "RecFormat2",
						  "RecQuality",
						  "RecRB",
						  "RecRBPrefix",
						  "RecRBSuffix",
						  "RecRBSize",
						  "RecRBTime",
						  "RecTracks",
						  "StreamAudioEncoder",
						  "StreamEncoder",
						  "UseAdvanced",
						  "VBitrate",
						  "VodTrackEnabled",
						  "x264Settings"};

	for (const char *key : simple_keys) {
		const bool carried = (astrcmpi(key, "RecRBPrefix") == 0 || astrcmpi(key, "RecRBSuffix") == 0);
		if (config_has_user_value(activeConfiguration, "SimpleOutput", key) && !carried)
			droppedSimpleSettings = true;
		config_remove_value(activeConfiguration, "SimpleOutput", key);
	}

	if (droppedSimpleSettings) {
		/* Quiet on purpose. This used to announce itself once per profile with a warning line in the log, a
		 * tray bubble and a status-bar line; the keys are dropped, the [AdvOut]/[Stream1] defaults set in this
		 * same function describe what the output is back to, and the announcement only kept coming back on
		 * every profile that had ever been in simple mode. */
		changed = true;
	}

	/* The marker key that gated that notice goes the same way: nothing reads it any more, and leaving it in
	 * basic.ini would be a dead key like the ones above. */
	if (config_has_user_value(activeConfiguration, "General", "SimpleOutputRemoved")) {
		config_remove_value(activeConfiguration, "General", "SimpleOutputRemoved");
		changed = true;
	}

	/* Streaming destinations are the default surface now, so the flag that shipped the page dark is dropped
	 * from profiles that carried it. Nothing reads it any more; leaving it behind would only make the next
	 * reader look for a switch that does not exist. */
	if (config_has_user_value(activeConfiguration, "General", "StreamingDestinationsPage")) {
		config_remove_value(activeConfiguration, "General", "StreamingDestinationsPage");
		changed = true;
	}

	/* MultitrackVideoConfigOverrideEnabled is retired the same way: it was the expert JSON box's own
	 * checkbox, the box is retired, and the document it used to switch on is read on its own presence (a
	 * key no widget can set, read as a gate, is a ladder that silently stops working the moment someone
	 * clears it). Swept from [Stream1] and every [Stream-<id>]: the profile is the interface between
	 * runs, and a stale key reads as a live setting.
	 *
	 * EnableMultitrackVideo is **not** swept, and that is the whole reason this list is one key and not
	 * two. The destination card carries a checkbox that writes it again ("Enable GoLive API"), and
	 * StreamingDestinations::multitrackEnabled reads it in the gate that arms a session - so the sweep
	 * that used to retire it would erase the user's tick from the profile on every load and the session
	 * would come up with the ladder re-armed behind a card that says it is off. A sweep is a retirement:
	 * re-arming a value means deleting its sweep row (AGENTS 9.5). Its default is on, which is what keeps
	 * the profiles that already lost the key streaming as they did. */
	bool sweptMultitrackOverrideEnabled = false;
	for (const char *key : {"MultitrackVideoConfigOverrideEnabled"}) {
		if (config_has_user_value(activeConfiguration, "Stream1", key)) {
			config_remove_value(activeConfiguration, "Stream1", key);
			sweptMultitrackOverrideEnabled = true;
		}
	}
	const size_t num_profile_sections = config_num_sections(activeConfiguration);
	for (size_t i = 0; i < num_profile_sections; i++) {
		const char *section = config_get_section(activeConfiguration, i);
		if (!section || astrcmpi_n(section, "Stream-", 7) != 0)
			continue;
		for (const char *key : {"MultitrackVideoConfigOverrideEnabled"}) {
			if (!config_has_user_value(activeConfiguration, section, key))
				continue;
			config_remove_value(activeConfiguration, section, key);
			sweptMultitrackOverrideEnabled = true;
		}
	}
	if (sweptMultitrackOverrideEnabled)
		changed = true;

	/* E5, the per-destination audio bitrate. The card's "Encode this destination's audio separately" tick
	 * and its bitrate box were retired on 2026-12-15 (the user's call), and with the last widget that wrote
	 * them these two keys lost their reader: StreamingDestinations no longer holds an audio policy at all,
	 * and every connection of a session uploads the profile's number for the mix it carries. A key no
	 * widget can set and no code reads is not a setting (AGENTS 9.5), so it leaves the profile instead of
	 * sitting there as a decision nobody made.
	 *
	 * Unlike the [AdvOut] rescale family below, these two are NOT kept for a downgrade: stock OBS reads no
	 * per-destination audio bitrate, so nothing downstream can misread their absence - while a stale key
	 * would describe a connection this build cannot produce, and nothing would say so.
	 *
	 * The sweep names the card it emptied and what the override claimed. "Why did destination b's audio
	 * come out at the profile's number" is a question the log should answer before it is asked
	 * (AGENTS 9.14: a refusal is spoken). */
	{
		bool sweptAudioBitrate = false;
		auto sweep_audio_bitrate = [&](const char *section, const char *label) {
			const bool has_override =
				config_has_user_value(activeConfiguration, section, "AudioBitrateOverride");
			const bool has_bitrate = config_has_user_value(activeConfiguration, section, "AudioBitrate");
			if (!has_override && !has_bitrate)
				return;
			const bool overridden = config_get_bool(activeConfiguration, section, "AudioBitrateOverride");
			const long long kbps = config_get_int(activeConfiguration, section, "AudioBitrate");
			config_remove_value(activeConfiguration, section, "AudioBitrateOverride");
			config_remove_value(activeConfiguration, section, "AudioBitrate");
			blog(LOG_INFO,
			     "Streaming destination '%s': dropped its audio bitrate override "
			     "(AudioBitrateOverride=%s, AudioBitrate=%lld kb/s) - every connection now uploads "
			     "the profile's stream audio bitrate",
			     label, overridden ? "true" : "false", kbps);
			sweptAudioBitrate = true;
		};
		sweep_audio_bitrate("Stream1", "Stream1");
		const size_t num_audio_sections = config_num_sections(activeConfiguration);
		for (size_t i = 0; i < num_audio_sections; i++) {
			const char *section = config_get_section(activeConfiguration, i);
			if (!section || astrcmpi_n(section, "Stream-", 7) != 0)
				continue;
			sweep_audio_bitrate(section, section + 7);
		}
		if (sweptAudioBitrate)
			changed = true;
	}

	/* ----------------------------------------------------- */
	/* The retired [AdvOut] rescale family.                  */

	/* This build hides the widgets that owned these keys and reads none of them: a track takes the shape its
	 * definition names, or the session's (EncoderShapeSource in EncoderPool.hpp records how a hidden combo
	 * froze the Video page's output size into a profile and had the encoders honour it). The keys stay in the
	 * file untouched, so a downgrade to stock OBS still finds what it expects - which is also why the seeder
	 * that used to sit here is gone: writing OBS_SCALE_BILINEAR into a profile is a write of a value nothing
	 * in this build reads, and an invisible writer is the half of the bug that kept it alive.
	 *
	 * Which ones the profile carries is named under --verbose only (the user's call of 2026-12-20: the
	 * announcement printed on every load of a profile that changed nothing); the scan stays, so a verbose
	 * session still answers "my recording came out at 4K" before it is asked (AGENTS 9.14). */
	{
		QStringList retiredCarried;
		for (const char *key : {"RescaleRes", "StreamFpsDivisor", "RecRescaleRes", "RecFpsDivisor"}) {
			if (QString(config_get_string(activeConfiguration, "AdvOut", key)).trimmed().size() > 0)
				retiredCarried << QString::fromUtf8(key);
		}
		for (const char *key : {"RescaleFilter", "RecRescaleFilter"}) {
			if (config_get_int(activeConfiguration, "AdvOut", key) != 0)
				retiredCarried << QString::fromUtf8(key);
		}
		if (!retiredCarried.isEmpty()) {
			blog(LOG_DEBUG,
			     "[AdvOut] %s: retired rescale/frame-rate keys in this profile are ignored by this "
			     "build - a track whose definition names no shape encodes at the session's frame and "
			     "rate; name a size on the definition's shape row to choose one",
			     retiredCarried.join(QStringLiteral(", ")).toUtf8().constData());
		}
	}

	/* ----------------------------------------------------- */

	if (changed) {
		activeConfiguration.SaveSafe("tmp");
	}

	/* ----------------------------------------------------- */

	config_set_default_bool(activeConfiguration, "Stream1", "MultitrackVideoRequestMaxTracks", false);
	config_set_default_bool(activeConfiguration, "Stream1", "MultitrackVideoMaximumAggregateBitrateAuto", true);
	config_set_default_bool(activeConfiguration, "Stream1", "MultitrackVideoMaximumVideoTracksAuto", true);

	config_set_default_bool(activeConfiguration, "AdvOut", "ApplyServiceSettings", true);
	config_set_default_bool(activeConfiguration, "AdvOut", "UseRescale", false);
	config_set_default_uint(activeConfiguration, "AdvOut", "TrackIndex", 1);
	config_set_default_uint(activeConfiguration, "AdvOut", "VodTrackIndex", 2);
	config_set_default_string(activeConfiguration, "AdvOut", "Encoder", "obs_x264");

	config_set_default_string(activeConfiguration, "AdvOut", "RecType", "Standard");

	config_set_default_string(activeConfiguration, "AdvOut", "RecFilePath", GetDefaultVideoSavePath().c_str());
	config_set_default_string(activeConfiguration, "AdvOut", "RecFormat2", DEFAULT_CONTAINER);
	config_set_default_bool(activeConfiguration, "AdvOut", "RecUseRescale", false);
	config_set_default_uint(activeConfiguration, "AdvOut", "RecTracks", (1 << 0));
	config_set_default_string(activeConfiguration, "AdvOut", "RecEncoder", "none");
	config_set_default_uint(activeConfiguration, "AdvOut", "FLVTrack", 1);
	config_set_default_uint(activeConfiguration, "AdvOut", "StreamMultiTrackAudioMixes", 1);
	config_set_default_bool(activeConfiguration, "AdvOut", "FFOutputToFile", true);
	config_set_default_string(activeConfiguration, "AdvOut", "FFFilePath", GetDefaultVideoSavePath().c_str());
	config_set_default_string(activeConfiguration, "AdvOut", "FFExtension", "mp4");
	config_set_default_uint(activeConfiguration, "AdvOut", "FFVBitrate", 2500);
	config_set_default_uint(activeConfiguration, "AdvOut", "FFVGOPSize", 250);
	config_set_default_bool(activeConfiguration, "AdvOut", "FFUseRescale", false);
	config_set_default_bool(activeConfiguration, "AdvOut", "FFIgnoreCompat", false);
	config_set_default_uint(activeConfiguration, "AdvOut", "FFABitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "FFAudioMixes", 1);

	config_set_default_uint(activeConfiguration, "AdvOut", "Track1Bitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "Track2Bitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "Track3Bitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "Track4Bitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "Track5Bitrate", 160);
	config_set_default_uint(activeConfiguration, "AdvOut", "Track6Bitrate", 160);
	config_set_default_string(activeConfiguration, "AdvOut", "Track1BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track1QualityTarget", 127);
	config_set_default_string(activeConfiguration, "AdvOut", "Track2BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track2QualityTarget", 127);
	config_set_default_string(activeConfiguration, "AdvOut", "Track3BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track3QualityTarget", 127);
	config_set_default_string(activeConfiguration, "AdvOut", "Track4BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track4QualityTarget", 127);
	config_set_default_string(activeConfiguration, "AdvOut", "Track5BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track5QualityTarget", 127);
	config_set_default_string(activeConfiguration, "AdvOut", "Track6BitrateMode", "CBR");
	config_set_default_int(activeConfiguration, "AdvOut", "Track6QualityTarget", 127);

	config_set_default_uint(activeConfiguration, "AdvOut", "RecSplitFileTime", 15);
	config_set_default_uint(activeConfiguration, "AdvOut", "RecSplitFileSize", 2048);

	config_set_default_bool(activeConfiguration, "AdvOut", "RecRB", false);
	config_set_default_uint(activeConfiguration, "AdvOut", "RecRBTime", 20);
	config_set_default_int(activeConfiguration, "AdvOut", "RecRBSize", 512);

	config_set_default_uint(activeConfiguration, "Video", "BaseCX", cx);
	config_set_default_uint(activeConfiguration, "Video", "BaseCY", cy);

	/* don't allow BaseCX/BaseCY to be susceptible to defaults changing */
	if (!config_has_user_value(activeConfiguration, "Video", "BaseCX") ||
	    !config_has_user_value(activeConfiguration, "Video", "BaseCY")) {
		config_set_uint(activeConfiguration, "Video", "BaseCX", cx);
		config_set_uint(activeConfiguration, "Video", "BaseCY", cy);
		config_save_safe(activeConfiguration, "tmp", nullptr);
	}

	config_set_default_string(activeConfiguration, "Output", "FilenameFormatting", "%CCYY-%MM-%DD %hh-%mm-%ss");

	config_set_default_bool(activeConfiguration, "Output", "DelayEnable", false);
	config_set_default_uint(activeConfiguration, "Output", "DelaySec", 20);
	config_set_default_bool(activeConfiguration, "Output", "DelayPreserve", true);

	config_set_default_bool(activeConfiguration, "Output", "Reconnect", true);
	config_set_default_uint(activeConfiguration, "Output", "RetryDelay", 2);
	config_set_default_uint(activeConfiguration, "Output", "MaxRetries", 25);

	config_set_default_string(activeConfiguration, "Output", "BindIP", "default");
	config_set_default_string(activeConfiguration, "Output", "IPFamily", "IPv4+IPv6");
	config_set_default_bool(activeConfiguration, "Output", "NewSocketLoopEnable", false);
	config_set_default_bool(activeConfiguration, "Output", "LowLatencyEnable", false);

	/* The output (scaled) canvas takes the same size as the base canvas. The ladder that used to live
	 * here stepped a fixed list of divisors until the result fitted under 1280x720, which is what made a
	 * fresh profile stream 720p out of a 1080p canvas with nobody deciding it; the array is gone with it,
	 * and the pair above is the one read both lines now write (AGENTS 9.1: one owner for the size, or the
	 * base line and the output line drift apart on the next display that is not 16:9). */
	const uint32_t scale_cx = cx;
	const uint32_t scale_cy = cy;

	config_set_default_uint(activeConfiguration, "Video", "OutputCX", scale_cx);
	config_set_default_uint(activeConfiguration, "Video", "OutputCY", scale_cy);

	/* don't allow OutputCX/OutputCY to be susceptible to defaults
	 * changing */
	if (!config_has_user_value(activeConfiguration, "Video", "OutputCX") ||
	    !config_has_user_value(activeConfiguration, "Video", "OutputCY")) {
		config_set_uint(activeConfiguration, "Video", "OutputCX", scale_cx);
		config_set_uint(activeConfiguration, "Video", "OutputCY", scale_cy);
		config_save_safe(activeConfiguration, "tmp", nullptr);
	}

	config_set_default_uint(activeConfiguration, "Video", "FPSType", 0);
	/* The frame rate is the one Video-page value a fresh profile still does not read from the display - and
	 * upstream keeps 30 because it is the safest rate to publish. 60 is the choice here (the user's call of
	 * 2026-12-22, with the canvas now the panel's own size): the canvas rate IS the encode rate, and it is
	 * what the Go-Live request reports as the live canvas rate, so this line is a delivery decision, not a
	 * cosmetic default. It is a value the reader has an explicit branch for - "60" -> 60/1 in GetFPSCommon -
	 * unlike "30", which reaches 30/1 only through that function's fall-through. FPSType stays 0 (Common),
	 * so FPSInt/FPSNum/FPSDen keep their 30 for the modes a person selects deliberately. */
	config_set_default_string(activeConfiguration, "Video", "FPSCommon", "60");
	config_set_default_uint(activeConfiguration, "Video", "FPSInt", 30);
	config_set_default_uint(activeConfiguration, "Video", "FPSNum", 30);
	config_set_default_uint(activeConfiguration, "Video", "FPSDen", 1);
	config_set_default_string(activeConfiguration, "Video", "ScaleType", "bicubic");
	config_set_default_string(activeConfiguration, "Video", "ColorFormat", "RGBA16F");
	config_set_default_string(activeConfiguration, "Video", "ColorSpace", "709");
	config_set_default_string(activeConfiguration, "Video", "ColorRange", "Partial");
	config_set_default_uint(activeConfiguration, "Video", "SdrWhiteLevel", 300);
	config_set_default_uint(activeConfiguration, "Video", "HdrNominalPeakLevel", 1000);

	config_set_default_string(activeConfiguration, "Audio", "MonitoringDeviceId", "default");
	config_set_default_string(activeConfiguration, "Audio", "MonitoringDeviceName",
				  Str("Basic.Settings.Advanced.Audio.MonitoringDevice"
				      ".Default"));
	config_set_default_uint(activeConfiguration, "Audio", "SampleRate", 48000);
	config_set_default_string(activeConfiguration, "Audio", "ChannelSetup", "Stereo");
	config_set_default_double(activeConfiguration, "Audio", "MeterDecayRate", VOLUME_METER_DECAY_FAST);
	config_set_default_uint(activeConfiguration, "Audio", "PeakMeterType", 0);

	CheckExistingCookieId();

	return true;
}

void OBSBasic::InitBasicConfigDefaults2()
{
	const char *aac_default = "ffmpeg_aac";
	if (EncoderAvailable("CoreAudio_AAC"))
		aac_default = "CoreAudio_AAC";
	else if (EncoderAvailable("libfdk_aac"))
		aac_default = "libfdk_aac";

	config_set_default_string(activeConfiguration, "AdvOut", "AudioEncoder", aac_default);
	config_set_default_string(activeConfiguration, "AdvOut", "RecAudioEncoder", aac_default);
}

bool OBSBasic::InitBasicConfig()
{
	ProfileScope("OBSBasic::InitBasicConfig");

	RefreshProfiles(true);

	const std::string currentProfileName{config_get_string(App()->GetUserConfig(), "Basic", "Profile")};
	const std::optional<OBSProfile> currentProfile = GetProfileByName(currentProfileName);
	const std::optional<OBSProfile> foundProfile = GetProfileByName(opt_starting_profile);

	try {
		if (foundProfile) {
			ActivateProfile(foundProfile.value());
		} else if (currentProfile) {
			ActivateProfile(currentProfile.value());
		} else {
			const OBSProfile &newProfile = CreateProfile(currentProfileName);
			ActivateProfile(newProfile);
		}
	} catch (const std::logic_error &) {
		OBSErrorBox(NULL, "Failed to open basic.ini: %d", -1);
		return false;
	}

	return true;
}

void OBSBasic::InitOBSCallbacks()
{
	ProfileScope("OBSBasic::InitOBSCallbacks");

	signalHandlers.reserve(signalHandlers.size() + 10);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_create", OBSBasic::SourceCreated, this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_remove", OBSBasic::SourceRemoved, this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_activate", OBSBasic::SourceActivated, this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_deactivate", OBSBasic::SourceDeactivated, this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_audio_activate", OBSBasic::SourceAudioActivated,
				    this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_audio_deactivate",
				    OBSBasic::SourceAudioDeactivated, this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "source_rename", OBSBasic::SourceRenamed, this);
	signalHandlers.emplace_back(
		obs_get_signal_handler(), "source_filter_add",
		[](void *data, calldata_t *) {
			QMetaObject::invokeMethod(static_cast<OBSBasic *>(data), "UpdateEditMenu",
						  Qt::QueuedConnection);
		},
		this);
	signalHandlers.emplace_back(
		obs_get_signal_handler(), "source_filter_remove",
		[](void *data, calldata_t *) {
			QMetaObject::invokeMethod(static_cast<OBSBasic *>(data), "UpdateEditMenu",
						  Qt::QueuedConnection);
		},
		this);
	signalHandlers.emplace_back(obs_get_signal_handler(), "canvas_remove", OBSBasic::CanvasRemoved, this);
}

#define STARTUP_SEPARATOR "==== Startup complete ==============================================="
#define SHUTDOWN_SEPARATOR "==== Shutting down =================================================="

#define UNSUPPORTED_ERROR                                                     \
	"Failed to initialize video:\n\nRequired graphics API functionality " \
	"not found.  Your GPU may not be supported."

#define UNKNOWN_ERROR                                                  \
	"Failed to initialize video.  Your GPU may not be supported, " \
	"or your graphics drivers may need to be updated."

static inline void LogEncoders()
{
	constexpr uint32_t hide_flags = OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL;

	auto list_encoders = [](obs_encoder_type type) {
		size_t idx = 0;
		const char *encoder_type;

		while (obs_enum_encoder_types(idx++, &encoder_type)) {
			if (obs_get_encoder_caps(encoder_type) & hide_flags ||
			    obs_get_encoder_type(encoder_type) != type) {
				continue;
			}

			blog(LOG_INFO, "\t- %s (%s)", encoder_type, obs_encoder_get_display_name(encoder_type));
		}
	};

	blog(LOG_INFO, "---------------------------------");
	blog(LOG_INFO, "Available Encoders:");
	blog(LOG_INFO, "  Video Encoders:");
	list_encoders(OBS_ENCODER_VIDEO);
	blog(LOG_INFO, "  Audio Encoders:");
	list_encoders(OBS_ENCODER_AUDIO);
}

/* The pre-gate test hook (see test/pre-gate/README.md): turn "start@18,stop@24,quit@30" into timers that call
 * the very slots the buttons in the UI call, so a scripted run exercises session lifecycle - including the
 * shutdown path, which no force-kill ever reaches. Nothing happens unless the environment names the variable. */
#ifdef _WIN32
/* The pre-gate crash-dialog entry, defined in obs-main.cpp beside the handler that owns the dialog. Declared
 * here rather than in a header because its only caller is the action parser below and obs-main.cpp is the
 * only TU that defines it - the same arrangement as lastCrashLogFile, which obs-main.cpp declares extern
 * across TUs. Gated by the same variable the harness sets, so calling it cannot hang an unattended run:
 * see OBSProbeCrashDialog for why the refusal is a log line and not an override. */
extern void OBSProbeCrashDialog(void);
#endif

void OBSBasic::SchedulePregateActions(const QString &spec)
{
	const QStringList entries = spec.split(',', Qt::SkipEmptyParts);

	for (QString entry : entries) {
		const qsizetype at = entry.lastIndexOf('@');
		if (at <= 0)
			continue;

		QString action = entry.left(at).trimmed().toLower();
		const int secs = entry.mid(at + 1).trimmed().toInt();
		if (secs <= 0 || action.isEmpty())
			continue;

		std::string id;
		const qsizetype colon = action.indexOf(':');
		if (colon != -1) {
			id = action.mid(colon + 1).trimmed().toStdString();
			action.truncate(colon);
		}

		const QByteArray verb = action.toUtf8();
		blog(LOG_INFO, "pregate: '%s' scheduled for t+%d s", verb.constData(), secs);

		QTimer::singleShot(secs * 1000, this, [this, verb, id, secs]() {
			blog(LOG_INFO, "pregate: running '%s' (t+%d s)", verb.constData(), secs);

			if (verb == "quit") {
				close();
			} else if (verb == "stop") {
				StopStreaming();
			} else if (verb == "start") {
				StartStreaming();
			} else if (verb == "rec-stop") {
				StopRecording();
			} else if (verb == "rec-start") {
				StartRecording();
			} else if (verb == "restart-dest") {
				RestartDestination(id);
			} else if (verb == "stop-dest") {
				StopDestination(id);
			} else if (verb == "kill-dest") {
				KillDestinationUngracefully(id);
			} else if (verb == "save-profile") {
				Destinations().Save();
			} else if (verb == "live-shape") {
				/* The main-controls pair, pressed by the harness: the one writer the buttons
				 * and the future hotkey both call, so a gate measures the feature and not a
				 * test-only route. The id carries the mode: "1" is Res override, anything else
				 * is Normal - one spelling each way, so a typo cannot arm by accident. */
				SetAllDestinationsLiveShape(id == "1" || id == "true");
			} else if (verb == "live-shape-state") {
				/* The readable half of the same state: what a connection runs, and whether the
				 * session or the card decided it. A case asserts on this line rather than on a widget,
				 * because the widget is a mirror of it (AGENTS 9.2). */
				const StreamDestinationRuntime *rt = RuntimeForId(id);
				if (!rt) {
					blog(LOG_WARNING,
					     "pregate: live-shape-state asks for an unknown destination '%s'",
					     id.c_str());
				} else {
					blog(LOG_INFO,
					     "pregate: live picture state dest '%s': live=%d running=%d armed=%d "
					     "session_choice=%s multitrack=%d",
					     rt->id.c_str(), rt->isLive() ? 1 : 0, rt->isRunning() ? 1 : 0,
					     LiveShapeArmedFor(*rt) ? 1 : 0,
					     rt->liveShapeArmed.has_value()
						     ? (*rt->liveShapeArmed ? "override" : "normal")
						     : "follow-card",
					     (rt->multitrackActive && rt->multitrackSession) ? 1 : 0);
				}
			} else if (verb == "settings") {
				/* Open the settings dialog through the menu action, the way a user does: that is
				 * the path which populates every page, and the UI probe (AGENTS.md section 8)
				 * rides on it. The dialog is modal, so the quit action of the same run has to be
				 * scheduled after the dialog is closed - probe scripts end with close.
				 *
				 * The top-level witness goes in **before** the call: the window it exists to catch
				 * is created and destroyed inside the dialog's constructor, where no probe step can
				 * reach (the function refuses when OBS_PREGATE_UIPROBE is unset, so a run that only
				 * asks for actions pays nothing). */
				OBSBasicSettings::ArmUiProbeTopLevelWatch();
				on_action_Settings_triggered();
			} else if (verb == "mainprobe") {
				/* Arm the UI probe on THIS window and open no settings dialog. The six
				 * Scenes-dock cases asked for settings@ only because the step chain was a timer on
				 * that dialog: they measured a dock, a tree and a grid, and put a modal Settings
				 * page on the developer's desktop to do it - with nothing on that page ever
				 * asserted on (the report of 2026-12-11). A step that names one of the
				 * dialog's verbs answers MISS under this arm, so switching a case to it cannot
				 * quietly measure less than its script asked for. t44-quiet-desktop keeps
				 * settings@: that modal stealing the keyboard IS the case's subject. */
				OBSBasicSettings::StartMainWindowProbe();
			} else if (verb == "crash") {
				/* Show the real crash dialog on purpose so its three buttons can be gated
				 * (Yes copies the report, Cancel copies the path, No copies nothing) -
				 * test/pre-gate/cases/t96-crash-dialog-clipboard.ps1. The verb refuses inside
				 * the function while the harness suppression is in force, so a case that
				 * forgets to clear OBS_NO_CRASH_DIALOG gets a log line instead of a hung
				 * modal box, and the run still ends on its own. */
#ifdef _WIN32
				OBSProbeCrashDialog();
#else
				blog(LOG_WARNING, "pregate: crash@ is a Windows verb - the crash dialog is a Win32 message box");
#endif
			} else {
				blog(LOG_WARNING, "pregate: unknown action '%s'", verb.constData());
			}
		});
	}
}

#ifdef _WIN32
/* OBS_PREGATE_NOFOCUS-START */
namespace {
/* The Windows half of the quiet desktop (AGENTS.md section 9.10). Qt::WA_ShowWithoutActivating asks Qt not to
 * activate the window it shows, and the harness sets OBS_PREGATE_NOFOCUS to put it on the main window and on
 * the Settings dialog - but a run shows more windows than those two: the stats window, a dock the shared
 * portable config left floating, a message box a driver dismisses. Each of them calls SetForegroundWindow on
 * its way in, and on a box whose foreground lock timeout is 0 (the Windows default on a dev machine) that call
 * wins - the first t44 run named two stolen windows, the main window and the stats window, with the Qt
 * attribute already set on the main window. So this filter does the two things Windows allows from inside the
 * app: it locks the foreground on every window the run shows (LockSetForegroundWindow, and the user's next key
 * press releases that lock, which is why it is re-armed every time), and it hands the keyboard back - the
 * foreground window observed before a show is restored once that show has been processed, and that is the half
 * that bites when the run was launched from the foreground process' own child chain, which is the usual shape
 * for a suite run started from a terminal on the box. Installed only under OBS_PREGATE_NOFOCUS, with qApp as
 * its parent; an unset variable means this filter never exists.
 *
 * test/pre-gate/cases/t44-quiet-desktop.ps1 samples GetForegroundWindow across a run that opens a window and a
 * modal dialog, and fails when a window of the launched process owns the foreground.
 */
class PregateNoFocusFilter : public QObject {
public:
	PregateNoFocusFilter(QWidget *mainWindow, QObject *parent) : QObject(parent), mainWindow(mainWindow) {}

	bool eventFilter(QObject *watched, QEvent *event) override
	{
		QWidget *w = qobject_cast<QWidget *>(watched);
		if (!w || !w->isWindow())
			return false;

		if (event->type() == QEvent::Show) {
			// Who holds the keyboard before this window goes up? That is the window to hand it back to.
			NoteForeground();
			// The cheap path: while the lock holds, a window of this process cannot take the foreground at
			// all. It only bites when this process is allowed to lock (it owns the foreground, e.g. the
			// instant its own window is up), so the yield below is what covers a launch from the foreground
			// process' own child chain - the usual shape for a suite run started from a terminal.
			LockSetForegroundWindow(LSFW_LOCK);
			QTimer::singleShot(0, this, [this]() { YieldForeground(); });
		} else if (event->type() == QEvent::WindowActivate) {
			// Synchronous, not queued: the main window's activation lands while OBSInit is still working, and
			// the event loop does not come back for seconds - that is exactly the window in which a keystroke
			// goes to OBS. The first t44 run measured this: the queued-only build still lost the main window.
			if (w == mainWindow && !mainMinimized) {
				mainMinimized = true;
				// A minimized window is not a foreground candidate at all. Qt applies the startup show state
				// to the first window, and -WindowStyle Minimized asks for exactly that, but OBS restores its
				// saved geometry on the way up, which puts the window back on screen - so the run does it here
				// once, and only once, so a person watching a run (OBS_PREGATE_NOFOCUS=0) never sees it.
				w->showMinimized();
			}
			NoteForeground();
			YieldForeground();
		}
		return false;
	}

private:
	void NoteForeground()
	{
		const HWND fg = GetForegroundWindow();
		DWORD pid = 0;
		if (fg) {
			GetWindowThreadProcessId(fg, &pid);
			if (pid != GetCurrentProcessId())
				foreignFg = fg;
		}
	}

	void YieldForeground()
	{
		const HWND fg = GetForegroundWindow();
		if (!fg)
			return;
		DWORD pid = 0;
		GetWindowThreadProcessId(fg, &pid);
		if (pid == GetCurrentProcessId() && foreignFg && IsWindow(foreignFg) && foreignFg != fg)
			SetForegroundWindow(foreignFg);
	}

	QWidget *mainWindow = nullptr;
	bool mainMinimized = false;
	HWND foreignFg = nullptr;
};
} // namespace
/* OBS_PREGATE_NOFOCUS-END */
#endif

void OBSBasic::OBSInit()
{
	ProfileScope("OBSBasic::OBSInit");

	/* OBS_PREGATE_NOFOCUS-START */
	/* A suite run shares the desktop with a person: the gate runs while the development is livestreamed and
	 * while somebody types in another window, and every window this run opened used to take the keyboard.
	 * This is where the quiet desktop is armed: Qt::WA_ShowWithoutActivating on the main window, the
	 * foreground lock and the yield of PregateNoFocusFilter below (Windows, which is also where the main window
	 * is minimized once, since a minimized window is no foreground candidate at all), and the same attribute on
	 * the Settings dialog (OBSBasicSettings ctor). The harness sets the variable for every launch
	 * (pg_start_obs); OBS_PREGATE_NOFOCUS=0 is the escape hatch for a person watching a run, and the reading of
	 * the value lives in one place (utility/PregateNoFocus.hpp) so a review launched straight at the executable
	 * gets the same hatch instead of the lock.
	 * test/pre-gate/cases/t44-quiet-desktop.ps1 measures the result, and the line below is its fingerprint that
	 * the launched binary carries this code (AGENTS.md section 3). */
	if (pregateNoFocusArmed()) {
		setAttribute(Qt::WA_ShowWithoutActivating, true);
		blog(LOG_INFO, "pregate: no-focus - the main window shows without activating");
#ifdef _WIN32
		LockSetForegroundWindow(LSFW_LOCK);
		qApp->installEventFilter(new PregateNoFocusFilter(this, qApp));
		blog(LOG_INFO, "pregate: no-focus - the foreground is locked against every window this run shows");
#endif
	}
	/* OBS_PREGATE_NOFOCUS-END */

	/* Test-surface hook, not an ad-hoc probe: see test/pre-gate/README.md. A force-killed process never runs
	 * obs_shutdown, which is how the teardown of a running session went untested for two slices. */
	{
		const QByteArray actions = qgetenv("OBS_PREGATE_ACTIONS");
		if (!actions.isEmpty())
			SchedulePregateActions(QString::fromUtf8(actions));
	}

	if (!InitBasicConfig())
		throw "Failed to load basic.ini";
	if (!ResetAudio())
		throw "Failed to initialize audio";

	int ret = 0;

	ret = ResetVideo();

	switch (ret) {
	case OBS_VIDEO_MODULE_NOT_FOUND:
		throw "Failed to initialize video:  Graphics module not found";
	case OBS_VIDEO_NOT_SUPPORTED:
		throw UNSUPPORTED_ERROR;
	case OBS_VIDEO_INVALID_PARAM:
		throw "Failed to initialize video:  Invalid parameters";
	default:
		if (ret != OBS_VIDEO_SUCCESS)
			throw UNKNOWN_ERROR;
	}

	/* load audio monitoring */
	if (obs_audio_monitoring_available()) {
		const char *device_name = config_get_string(activeConfiguration, "Audio", "MonitoringDeviceName");
		const char *device_id = config_get_string(activeConfiguration, "Audio", "MonitoringDeviceId");

		obs_set_audio_monitoring_device(device_name, device_id);

		blog(LOG_INFO, "Audio monitoring device:\n\tname: %s\n\tid: %s", device_name, device_id);
	}

	InitOBSCallbacks();
	InitHotkeys();
	ui->preview->Init();

	/* hack to prevent elgato from loading its own QtNetwork that it tries
	 * to ship with */
#if defined(_WIN32) && !defined(_DEBUG)
	LoadLibraryW(L"Qt6Network");
#endif
	struct obs_module_failure_info mfi;

	/* Safe Mode disables third-party plugins so we don't need to add earch
	 * paths outside the OBS bundle/installation. */
	if (safe_mode || disable_3p_plugins) {
		SetSafeModuleNames();
	} else {
		AddExtraModulePaths();
	}

	/* Modules can access frontend information (i.e. profile and scene collection data) during their initialization, and some modules (e.g. obs-websockets) are known to use the filesystem location of the current profile in their own code.
     
     Thus the profile and scene collection discovery needs to happen before any access to that information (but after intializing global settings) to ensure legacy code gets valid path information.
     */
	RefreshSceneCollections(true);

	blog(LOG_INFO, "---------------------------------");
	obs_load_all_modules2(&mfi);
	blog(LOG_INFO, "---------------------------------");
	obs_log_loaded_modules();
	blog(LOG_INFO, "---------------------------------");
	obs_post_load_modules();

	BPtr<char *> failed_modules = mfi.failed_modules;

#ifdef BROWSER_AVAILABLE
	cef = obs_browser_init_panel();
	cef_js_avail = cef && obs_browser_qcef_version() >= 3;
#endif

	vcamEnabled = (obs_get_output_flags(VIRTUAL_CAM_ID) & OBS_OUTPUT_VIDEO) != 0;
	if (vcamEnabled) {
		emit VirtualCamEnabled();
	}

	UpdateProfileEncoders();

	LogEncoders();

	/* The encoder pool's migrations run when the profile is loaded, which is two seconds BEFORE
	 * obs_load_all_modules2() has registered an encoder (measured 2026-12-04: the load-time pass reported
	 * "[AdvOut] RecEncoder names 'obs_x265', which this build does not register as a video encoder" at
	 * 19:50:42.199 against "Loaded Modules:" at 19:50:44.191). A pass that must ask the registry whether it can
	 * honour a value - and this one refuses to erase a value it cannot - can only be answered here, after the
	 * modules are in and before ResetOutputs() builds the handler the first recording of this session runs on.
	 * Calling it again costs nothing on a profile it has already done: the key is gone, or the reference file
	 * already names a definition, and it returns at once. When it does consume the key the profile has to be
	 * written - the model holds the config pointer, and this is the file's owner (§9.5: a swept key is only
	 * gone once it is gone from disk). */
	if (Destinations().migrateProfileRecorderToOwnDef())
		activeConfiguration.SaveSafe("tmp");

	blog(LOG_INFO, STARTUP_SEPARATOR);

	if (!InitService())
		throw "Failed to initialize service";

	ResetOutputs();
	CreateHotkeys();

	InitPrimitives();

	sceneDuplicationMode = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SceneDuplicationMode");
	swapScenesMode = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SwapScenesMode");
	editPropertiesMode = config_get_bool(App()->GetUserConfig(), "BasicWindow", "EditPropertiesMode");

	if (!opt_studio_mode) {
		SetPreviewProgramMode(config_get_bool(App()->GetUserConfig(), "BasicWindow", "PreviewProgramMode"));
	} else {
		SetPreviewProgramMode(true);
		opt_studio_mode = false;
	}

#define SET_VISIBILITY(name, control)                                                                \
	do {                                                                                         \
		if (config_has_user_value(App()->GetUserConfig(), "BasicWindow", name)) {            \
			bool visible = config_get_bool(App()->GetUserConfig(), "BasicWindow", name); \
			ui->control->setChecked(visible);                                            \
		}                                                                                    \
	} while (false)

	SET_VISIBILITY("ShowListboxToolbars", toggleListboxToolbars);
	SET_VISIBILITY("ShowStatusBar", toggleStatusBar);
#undef SET_VISIBILITY

	bool sourceIconsVisible = config_get_bool(App()->GetUserConfig(), "BasicWindow", "ShowSourceIcons");
	ui->toggleSourceIcons->setChecked(sourceIconsVisible);

	bool contextVisible = config_get_bool(App()->GetUserConfig(), "BasicWindow", "ShowContextToolbars");
	ui->toggleContextBar->setChecked(contextVisible);
	ui->contextContainer->setVisible(contextVisible);
	if (contextVisible)
		UpdateContextBar(true);
	UpdateEditMenu();

	{
		ProfileScope("OBSBasic::Load");
		const std::string sceneCollectionName{
			config_get_string(App()->GetUserConfig(), "Basic", "SceneCollection")};
		std::optional<OBS::SceneCollection> configuredCollection =
			GetSceneCollectionByName(sceneCollectionName);
		std::optional<OBS::SceneCollection> foundCollection = GetSceneCollectionByName(opt_starting_collection);

		if (foundCollection) {
			ActivateSceneCollection(foundCollection.value());
		} else if (configuredCollection) {
			ActivateSceneCollection(configuredCollection.value());
		} else {
			disableSaving--;
			SetupNewSceneCollection(sceneCollectionName);
			disableSaving++;
		}

		if (foundCollection || configuredCollection) {
			disableSaving--;
			OnEvent(OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED);
			OnEvent(OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED);
			OnEvent(OBS_FRONTEND_EVENT_SCENE_CHANGED);
			OnEvent(OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED);
			disableSaving++;
		}
	}

	loaded = true;

	previewEnabled = config_get_bool(App()->GetUserConfig(), "BasicWindow", "PreviewEnabled");

	if (!previewEnabled && !IsPreviewProgramMode())
		QMetaObject::invokeMethod(this, "EnablePreviewDisplay", Qt::QueuedConnection,
					  Q_ARG(bool, previewEnabled));
	else if (!previewEnabled && IsPreviewProgramMode())
		QMetaObject::invokeMethod(this, "EnablePreviewDisplay", Qt::QueuedConnection, Q_ARG(bool, true));

	disableSaving--;

	auto addDisplay = [this](OBSQTDisplay *window) {
		obs_display_add_draw_callback(window->GetDisplay(), OBSBasic::RenderMain, this);

		struct obs_video_info ovi;
		if (obs_get_video_info(&ovi))
			ResizePreview(ovi.base_width, ovi.base_height);
	};

	connect(ui->preview, &OBSQTDisplay::DisplayCreated, addDisplay);

	/* Show the main window, unless the tray icon isn't available
	 * or neither the setting nor flag for starting minimized is set. */
	bool sysTrayEnabled = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayEnabled");
	bool sysTrayWhenStarted = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayWhenStarted");
	bool hideWindowOnStart = QSystemTrayIcon::isSystemTrayAvailable() && sysTrayEnabled &&
				 (opt_minimize_tray || sysTrayWhenStarted);

#ifdef _WIN32
	SetWin32DropStyle(this);

	if (!hideWindowOnStart)
		show();
#endif

	bool alwaysOnTop = config_get_bool(App()->GetUserConfig(), "BasicWindow", "AlwaysOnTop");

#ifdef ENABLE_WAYLAND
	bool isWayland = obs_get_nix_platform() == OBS_NIX_PLATFORM_WAYLAND;
#else
	bool isWayland = false;
#endif

	if (!isWayland && (alwaysOnTop || opt_always_on_top)) {
		SetAlwaysOnTop(this, true);
		ui->actionAlwaysOnTop->setChecked(true);
	} else if (isWayland) {
		if (opt_always_on_top)
			blog(LOG_INFO, "Always On Top not available on Wayland, ignoring.");
		ui->actionAlwaysOnTop->setEnabled(false);
		ui->actionAlwaysOnTop->setVisible(false);
	}

#ifndef _WIN32
	if (!hideWindowOnStart)
		show();
#endif

	/* setup stats dock */
	OBSBasicStats *statsDlg = new OBSBasicStats(statsDock, false);
	statsDock->setWidget(statsDlg);

	/* ----------------------------- */
	/* add custom browser docks      */
#if defined(BROWSER_AVAILABLE) && defined(YOUTUBE_ENABLED)
	YouTubeAppDock::CleanupYouTubeUrls();
#endif

#ifdef BROWSER_AVAILABLE
	if (cef) {
		QAction *action = new QAction(QTStr("Basic.MainMenu.Docks."
						    "CustomBrowserDocks"),
					      this);
		ui->menuDocks->insertAction(ui->scenesDock->toggleViewAction(), action);
		connect(action, &QAction::triggered, this, &OBSBasic::ManageExtraBrowserDocks);
		ui->menuDocks->insertSeparator(ui->scenesDock->toggleViewAction());

		LoadExtraBrowserDocks();
	}
#endif

#ifdef YOUTUBE_ENABLED
	/* setup YouTube app dock */
	if (YouTubeAppDock::IsYTServiceSelected())
		NewYouTubeAppDock();
#endif

	const char *dockStateStr = config_get_string(App()->GetUserConfig(), "BasicWindow", "DockState");

	if (!dockStateStr) {
		on_resetDocks_triggered(true);
	} else {
		QByteArray dockState = QByteArray::fromBase64(QByteArray(dockStateStr));
		if (!restoreState(dockState))
			on_resetDocks_triggered(true);
	}

	bool pre23Defaults = config_get_bool(App()->GetUserConfig(), "General", "Pre23Defaults");
	if (pre23Defaults) {
		bool resetDockLock23 = config_get_bool(App()->GetUserConfig(), "General", "ResetDockLock23");
		if (!resetDockLock23) {
			config_set_bool(App()->GetUserConfig(), "General", "ResetDockLock23", true);
			config_remove_value(App()->GetUserConfig(), "BasicWindow", "DocksLocked");
			config_save_safe(App()->GetUserConfig(), "tmp", nullptr);
		}
	}

	bool docksLocked = config_get_bool(App()->GetUserConfig(), "BasicWindow", "DocksLocked");
	on_lockDocks_toggled(docksLocked);
	ui->lockDocks->blockSignals(true);
	ui->lockDocks->setChecked(docksLocked);
	ui->lockDocks->blockSignals(false);

	bool sideDocks = config_get_bool(App()->GetUserConfig(), "BasicWindow", "SideDocks");
	on_sideDocks_toggled(sideDocks);
	ui->sideDocks->blockSignals(true);
	ui->sideDocks->setChecked(sideDocks);
	ui->sideDocks->blockSignals(false);

	SystemTray(true);

	TaskbarOverlayInit();

#ifdef __APPLE__
	disableColorSpaceConversion(this);
#endif

	bool first_run = config_get_bool(App()->GetUserConfig(), "General", "FirstRun");

	if (!first_run) {
		config_set_bool(App()->GetUserConfig(), "General", "FirstRun", true);
		config_save_safe(App()->GetUserConfig(), "tmp", nullptr);
	}

#if (defined(_WIN32) || defined(__APPLE__)) && (OBS_RELEASE_CANDIDATE > 0 || OBS_BETA > 0)
	/* Automatically set branch to "beta" the first time a pre-release build is run. */
	if (!config_get_bool(App()->GetAppConfig(), "General", "AutoBetaOptIn")) {
		config_set_string(App()->GetAppConfig(), "General", "UpdateBranch", "beta");
		config_set_bool(App()->GetAppConfig(), "General", "AutoBetaOptIn", true);
		config_save_safe(App()->GetAppConfig(), "tmp", nullptr);
	}
#endif
	TimedCheckForUpdates();

	ToggleMixerLayout(config_get_bool(App()->GetUserConfig(), "BasicWindow", "VerticalVolControl"));

	if (config_get_bool(activeConfiguration, "General", "OpenStatsOnStartup"))
		on_stats_triggered();

	OBSBasicStats::InitializeValues();

	/* ----------------------- */
	/* Add multiview menu      */

	ui->viewMenu->addSeparator();

	connect(ui->viewMenu->menuAction(), &QAction::hovered, this, &OBSBasic::updateMultiviewProjectorMenu);
	OBSBasic::updateMultiviewProjectorMenu();

	ui->sources->UpdateIcons();

#if !defined(_WIN32)
	delete ui->actionShowCrashLogs;
	delete ui->actionUploadLastCrashLog;
	delete ui->menuCrashLogs;
	delete ui->actionRepair;
	ui->actionShowCrashLogs = nullptr;
	ui->actionUploadLastCrashLog = nullptr;
	ui->menuCrashLogs = nullptr;
	ui->actionRepair = nullptr;
#if !defined(__APPLE__)
	delete ui->actionCheckForUpdates;
	ui->actionCheckForUpdates = nullptr;
#endif
#endif

#ifdef __APPLE__
	/* Remove OBS' Fullscreen Interface menu in favor of the one macOS adds by default */
	delete ui->actionFullscreenInterface;
	ui->actionFullscreenInterface = nullptr;
#else
	/* Don't show menu to raise macOS-only permissions dialog */
	delete ui->actionShowMacPermissions;
	ui->actionShowMacPermissions = nullptr;
#endif

#if defined(_WIN32) || defined(__APPLE__)
	if (App()->IsUpdaterDisabled()) {
		ui->actionCheckForUpdates->setEnabled(false);
#if defined(_WIN32)
		ui->actionRepair->setEnabled(false);
#endif
	}
#endif

#ifndef WHATSNEW_ENABLED
	delete ui->actionShowWhatsNew;
	ui->actionShowWhatsNew = nullptr;
#endif

	if (safe_mode) {
		ui->actionRestartSafe->setText(QTStr("Basic.MainMenu.Help.RestartNormal"));
	}

	UpdatePreviewProgramIndicators();
	OnFirstLoad();

	if (!hideWindowOnStart)
		activateWindow();

	/* ------------------------------------------- */
	/* display warning message for failed modules  */

	if (mfi.count) {
		QString failed_plugins;

		char **plugin = mfi.failed_modules;
		while (*plugin) {
			failed_plugins += *plugin;
			failed_plugins += "\n";
			plugin++;
		}

		QString failed_msg = QTStr("PluginsFailedToLoad.Text").arg(failed_plugins);
		OBSMessageBox::warning(this, QTStr("PluginsFailedToLoad.Title"), failed_msg);
	}
}

void OBSBasic::OnFirstLoad()
{
	OnEvent(OBS_FRONTEND_EVENT_FINISHED_LOADING);

#ifdef WHATSNEW_ENABLED
	/* Attempt to load init screen if available */
	if (cef) {
		WhatsNewInfoThread *wnit = new WhatsNewInfoThread();
		connect(wnit, &WhatsNewInfoThread::Result, this, &OBSBasic::ReceivedIntroJson, Qt::QueuedConnection);

		introCheckThread.reset(wnit);
		introCheckThread->start();
	}
#endif

	Auth::Load();

	bool showLogViewerOnStartup = config_get_bool(App()->GetUserConfig(), "LogViewer", "ShowLogStartup");

	if (showLogViewerOnStartup)
		on_actionViewCurrentLog_triggered();
}

OBSBasic::~OBSBasic()
{
	/* clear out UI event queue */
	QApplication::sendPostedEvents(nullptr);
	QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

	if (updateCheckThread && updateCheckThread->isRunning())
		updateCheckThread->wait();

	delete screenshotData;
	delete previewProjector;
	delete studioProgramProjector;
	delete previewProjectorSource;
	delete previewProjectorMain;
	delete sourceProjector;
	delete sceneProjectorMenu;
	delete scaleFilteringMenu;
	delete blendingModeMenu;
	delete colorMenu;
	delete colorWidgetAction;
	delete colorSelect;
	delete deinterlaceMenu;
	delete perSceneTransitionMenu;
	delete shortcutFilter;
	delete trayMenu;
	delete programOptions;
	delete program;

	/* XXX: any obs data must be released before calling obs_shutdown.
	 * currently, we can't automate this with C++ RAII because of the
	 * delicate nature of obs_shutdown needing to be freed before the UI
	 * can be freed, and we have no control over the destruction order of
	 * the Qt UI stuff, so we have to manually clear any references to
	 * libobs. */
	delete cpuUsageTimer;
	os_cpu_usage_info_destroy(cpuUsageInfo);

	obs_hotkey_set_callback_routing_func(nullptr, nullptr);
	ClearHotkeys();

	service = nullptr;
	outputHandler.reset();

	delete interaction;
	delete properties;
	delete filters;
	delete transformWindow;
	delete advAudioWindow;
	delete about;
	delete remux;

	obs_display_remove_draw_callback(ui->preview->GetDisplay(), OBSBasic::RenderMain, this);

	obs_enter_graphics();
	gs_vertexbuffer_destroy(box);
	gs_vertexbuffer_destroy(boxLeft);
	gs_vertexbuffer_destroy(boxTop);
	gs_vertexbuffer_destroy(boxRight);
	gs_vertexbuffer_destroy(boxBottom);
	gs_vertexbuffer_destroy(circle);
	gs_vertexbuffer_destroy(actionSafeMargin);
	gs_vertexbuffer_destroy(graphicsSafeMargin);
	gs_vertexbuffer_destroy(fourByThreeSafeMargin);
	gs_vertexbuffer_destroy(leftLine);
	gs_vertexbuffer_destroy(topLine);
	gs_vertexbuffer_destroy(rightLine);
	obs_leave_graphics();

	/* When shutting down, sometimes source references can get in to the
	 * event queue, and if we don't forcibly process those events they
	 * won't get processed until after obs_shutdown has been called.  I
	 * really wish there were a more elegant way to deal with this via C++,
	 * but Qt doesn't use C++ in a normal way, so you can't really rely on
	 * normal C++ behavior for your data to be freed in the order that you
	 * expect or want it to. */
	QApplication::sendPostedEvents(nullptr);

	config_set_int(App()->GetAppConfig(), "General", "LastVersion", LIBOBS_API_VER);
	config_save_safe(App()->GetAppConfig(), "tmp", nullptr);

	config_set_bool(App()->GetUserConfig(), "BasicWindow", "PreviewEnabled", previewEnabled);
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "AlwaysOnTop", ui->actionAlwaysOnTop->isChecked());
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "SceneDuplicationMode", sceneDuplicationMode);
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "SwapScenesMode", swapScenesMode);
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "EditPropertiesMode", editPropertiesMode);
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "PreviewProgramMode", IsPreviewProgramMode());
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "DocksLocked", ui->lockDocks->isChecked());
	config_set_bool(App()->GetUserConfig(), "BasicWindow", "SideDocks", ui->sideDocks->isChecked());
	config_save_safe(App()->GetUserConfig(), "tmp", nullptr);

#ifdef BROWSER_AVAILABLE
	DestroyPanelCookieManager();
	delete cef;
	cef = nullptr;
#endif
}

static inline int AttemptToResetVideo(struct obs_video_info *ovi)
{
	return obs_reset_video(ovi);
}

static inline enum obs_scale_type GetScaleType(ConfigFile &activeConfiguration)
{
	const char *scaleTypeStr = config_get_string(activeConfiguration, "Video", "ScaleType");

	if (astrcmpi(scaleTypeStr, "bilinear") == 0)
		return OBS_SCALE_BILINEAR;
	else if (astrcmpi(scaleTypeStr, "lanczos") == 0)
		return OBS_SCALE_LANCZOS;
	else if (astrcmpi(scaleTypeStr, "area") == 0)
		return OBS_SCALE_AREA;
	else if (astrcmpi(scaleTypeStr, "blerp") == 0)
		return OBS_SCALE_BLERP;
	else if (astrcmpi(scaleTypeStr, "bilinear_lowres") == 0)
		return OBS_SCALE_BILINEAR_LOWRES;
	else if (astrcmpi(scaleTypeStr, "integer_area") == 0)
		return OBS_SCALE_INTEGER_AREA;
	else
		return OBS_SCALE_BICUBIC;
}

static inline enum video_colorspace GetVideoColorSpaceFromName(const char *name)
{
	enum video_colorspace colorspace = VIDEO_CS_SRGB;
	if (name && strcmp(name, "601") == 0)
		colorspace = VIDEO_CS_601;
	else if (name && strcmp(name, "709") == 0)
		colorspace = VIDEO_CS_709;
	else if (name && strcmp(name, "2100PQ") == 0)
		colorspace = VIDEO_CS_2100_PQ;
	else if (name && strcmp(name, "2100HLG") == 0)
		colorspace = VIDEO_CS_2100_HLG;
	else
		/* An unrecognised [Video] ColorSpace has always become sRGB, in silence. The fallback itself
		 * is upstream's and stays - a profile whose key is missing must keep producing a picture.
		 * What was missing is the witness: a profile carrying ColorSpace=2020, a spelling this
		 * function has never known, silently produced sRGB video (matrix 709, transfer
		 * IEC 61966-2-1) whose tags then named a colour nobody had chosen, and the encoder was
		 * blamed for it - the P010 harness wrote exactly that fixture itself before the 601 row
		 * (scratch/tmp/p010-tint-check.ps1). AGENTS 9.14: a request that cannot be honoured is
		 * spoken, on the surface that asked for it. */
		blog(LOG_WARNING,
		     "video mode: [Video] ColorSpace '%s' is not a name this build knows - using sRGB "
		     "(the names are 601, 709, 2100PQ, 2100HLG)",
		     name ? name : "(none)");

	return colorspace;
}

int OBSBasic::ResetVideo()
{
	if (outputHandler && outputHandler->Active()) {
		/* Name the refusal. The caller has already written the new values to the profile by the time this
		 * runs, so a silent return here means the Settings page shows one canvas and the app renders
		 * another - and everything that reads the live picture (the Go-Live request above all) answers
		 * with the one on screen, not the one the user typed. Measured 2026-11-23: after a session whose
		 * stream flag had been left up, a 1280x720@30 -> 3840x2160@60 change was stored and never
		 * applied, with nothing in the log to say so. */
		blog(LOG_WARNING,
		     "video mode not applied: an output is active - stop streaming and recording to change "
		     "resolution or frame rate (the profile keeps the new values, they apply on the next start)");
		return OBS_VIDEO_CURRENTLY_ACTIVE;
	}

	ProfileScope("OBSBasic::ResetVideo");

	struct obs_video_info ovi;
	int ret;

	GetConfigFPS(ovi.fps_num, ovi.fps_den);

	const char *colorSpace = config_get_string(activeConfiguration, "Video", "ColorSpace");
	const char *colorRange = config_get_string(activeConfiguration, "Video", "ColorRange");

	ovi.graphics_module = App()->GetRenderModule();
	ovi.base_width = (uint32_t)config_get_uint(activeConfiguration, "Video", "BaseCX");
	ovi.base_height = (uint32_t)config_get_uint(activeConfiguration, "Video", "BaseCY");
	ovi.output_width = (uint32_t)config_get_uint(activeConfiguration, "Video", "OutputCX");
	ovi.output_height = (uint32_t)config_get_uint(activeConfiguration, "Video", "OutputCY");
	/* The Video "Color Format" setting no longer exists in this fork: the base canvas is always
	 * rendered in the high-fidelity master format so any encoder can down-convert losslessly. */
	ovi.output_format = VIDEO_FORMAT_RGBA16F;
	ovi.colorspace = GetVideoColorSpaceFromName(colorSpace);
	ovi.range = astrcmpi(colorRange, "Full") == 0 ? VIDEO_RANGE_FULL : VIDEO_RANGE_PARTIAL;
	ovi.adapter = config_get_uint(App()->GetUserConfig(), "Video", "AdapterIdx");
	ovi.gpu_conversion = true;
	ovi.scale_type = GetScaleType(activeConfiguration);

	if (ovi.base_width < 32 || ovi.base_height < 32) {
		ovi.base_width = 1920;
		ovi.base_height = 1080;
		config_set_uint(activeConfiguration, "Video", "BaseCX", 1920);
		config_set_uint(activeConfiguration, "Video", "BaseCY", 1080);
	}

	if (ovi.output_width < 32 || ovi.output_height < 32) {
		ovi.output_width = ovi.base_width;
		ovi.output_height = ovi.base_height;
		config_set_uint(activeConfiguration, "Video", "OutputCX", ovi.base_width);
		config_set_uint(activeConfiguration, "Video", "OutputCY", ovi.base_height);
	}

	ret = AttemptToResetVideo(&ovi);
	if (ret == OBS_VIDEO_CURRENTLY_ACTIVE) {
		blog(LOG_WARNING, "Tried to reset when already active");
		return ret;
	}

	if (ret == OBS_VIDEO_SUCCESS) {
		ResizePreview(ovi.base_width, ovi.base_height);
		if (program)
			ResizeProgram(ovi.base_width, ovi.base_height);

		const float sdr_white_level = (float)config_get_uint(activeConfiguration, "Video", "SdrWhiteLevel");
		const float hdr_nominal_peak_level =
			(float)config_get_uint(activeConfiguration, "Video", "HdrNominalPeakLevel");
		obs_set_video_levels(sdr_white_level, hdr_nominal_peak_level);
		OBSBasicStats::InitializeValues();
		OBSProjector::UpdateMultiviewProjectors();

		if (!collections.empty()) {
			const OBS::SceneCollection currentSceneCollection = OBSBasic::GetCurrentSceneCollection();

			bool usingAbsoluteCoordinates = currentSceneCollection.getCoordinateMode() ==
							OBS::SceneCoordinateMode::Absolute;
			OBS::Rect migrationResolution = currentSceneCollection.getMigrationResolution();

			OBS::Rect videoResolution = OBS::Rect(ovi.base_width, ovi.base_height);

			bool canMigrate = usingAbsoluteCoordinates ||
					  (!migrationResolution.isZero() && migrationResolution != videoResolution);

			ui->actionRemigrateSceneCollection->setEnabled(canMigrate);
		} else {
			ui->actionRemigrateSceneCollection->setEnabled(false);
		}

		emit CanvasResized(ovi.base_width, ovi.base_height);
		emit OutputResized(ovi.output_width, ovi.output_height);
	}

	return ret;
}

bool OBSBasic::ResetAudio()
{
	ProfileScope("OBSBasic::ResetAudio");

	struct obs_audio_info2 ai = {};
	ai.samples_per_sec = config_get_uint(activeConfiguration, "Audio", "SampleRate");

	const char *channelSetupStr = config_get_string(activeConfiguration, "Audio", "ChannelSetup");

	if (strcmp(channelSetupStr, "Mono") == 0)
		ai.speakers = SPEAKERS_MONO;
	else if (strcmp(channelSetupStr, "2.1") == 0)
		ai.speakers = SPEAKERS_2POINT1;
	else if (strcmp(channelSetupStr, "4.0") == 0)
		ai.speakers = SPEAKERS_4POINT0;
	else if (strcmp(channelSetupStr, "4.1") == 0)
		ai.speakers = SPEAKERS_4POINT1;
	else if (strcmp(channelSetupStr, "5.1") == 0)
		ai.speakers = SPEAKERS_5POINT1;
	else if (strcmp(channelSetupStr, "7.1") == 0)
		ai.speakers = SPEAKERS_7POINT1;
	else
		ai.speakers = SPEAKERS_STEREO;

	bool lowLatencyAudioBuffering = config_get_bool(App()->GetUserConfig(), "Audio", "LowLatencyAudioBuffering");
	if (lowLatencyAudioBuffering) {
		ai.max_buffering_ms = 20;
		ai.fixed_buffering = true;
	}

	return obs_reset_audio2(&ai);
}

/* A shutdown that does not happen is a refusal, and AGENTS 9.14 says a refusal
 * has to be spoken. OBSBasic::closeEvent returns without closing while a modal
 * dialog or a background session setup owns the thread, and retries once per
 * second - which reads to the person at the window as a hung application. Twice
 * on 2026-12-20 a review instance had to be diagnosed from outside for exactly
 * this reason, with nothing in its log saying what it was waiting for.
 *
 * Called only from closeEvent, so the main thread; the once-per-state filter
 * keeps the per-second retry from burying the one line that answers the
 * question. */
static void reportDeferredClose(const QString &waitingOn)
{
	static QString lastReported;
	if (waitingOn == lastReported)
		return;
	blog(LOG_WARNING, "shutdown: the close is deferred while %s - retrying once per second", qPrintable(waitingOn));
	lastReported = waitingOn;
}

void OBSBasic::closeEvent(QCloseEvent *event)
{
	/* Wait for multitrack video stream to start/finish processing in the background */
	if (setupStreamingGuard.valid() &&
	    setupStreamingGuard.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
		reportDeferredClose(
			QStringLiteral("the session setup of a destination is still running in the background"));
		QTimer::singleShot(1000, this, &OBSBasic::close);
		event->ignore();
		return;
	}

	/* Do not close window if inside of a temporary event loop because we
	 * could be inside of an Auth::LoadUI call.  Keep trying once per
	 * second until we've exit any known sub-loops. */
	if (os_atomic_load_long(&insideEventLoop) != 0) {
		QString waitingOn = QStringLiteral("a nested event loop with no modal widget of its own is running");
		if (QWidget *modal = QApplication::activeModalWidget()) {
			const QString name = modal->objectName();
			waitingOn = name.isEmpty() ? QStringLiteral("the modal dialog '%1' is open")
							     .arg(modal->metaObject()->className())
						   : QStringLiteral("the modal dialog '%1' (%2) is open")
							     .arg(modal->metaObject()->className(), name);
		}
		reportDeferredClose(waitingOn);
		QTimer::singleShot(1000, this, &OBSBasic::close);
		event->ignore();
		return;
	}

#ifdef YOUTUBE_ENABLED
	/* Also don't close the window if the youtube stream check is active */
	if (youtubeStreamCheckThread) {
		QTimer::singleShot(1000, this, &OBSBasic::close);
		event->ignore();
		return;
	}
#endif

	if (isVisible())
		config_set_string(App()->GetUserConfig(), "BasicWindow", "geometry",
				  saveGeometry().toBase64().constData());

	bool confirmOnExit = config_get_bool(App()->GetUserConfig(), "General", "ConfirmOnExit");

	if (confirmOnExit && outputHandler && outputHandler->Active() && !clearingFailed) {
		SetShowing(true);

		QMessageBox::StandardButton button =
			OBSMessageBox::question(this, QTStr("ConfirmExit.Title"), QTStr("ConfirmExit.Text"));

		if (button == QMessageBox::No) {
			event->ignore();
			restart = false;
			return;
		}
	}

	if (remux && !remux->close()) {
		event->ignore();
		restart = false;
		return;
	}

	QWidget::closeEvent(event);
	if (!event->isAccepted())
		return;

	blog(LOG_INFO, SHUTDOWN_SEPARATOR);

	closing = true;

	/* While closing, a resize event to OBSQTDisplay could be triggered.
	 * The graphics thread on macOS dispatches a lambda function to be
	 * executed asynchronously in the main thread. However, the display is
	 * sometimes deleted before the lambda function is actually executed.
	 * To avoid such a case, destroy displays earlier than others such as
	 * deleting browser docks. */
	ui->preview->DestroyDisplay();
	if (program)
		program->DestroyDisplay();

	if (outputHandler->VirtualCamActive())
		outputHandler->StopVirtualCam();

	if (introCheckThread)
		introCheckThread->wait();
	if (whatsNewInitThread)
		whatsNewInitThread->wait();
	if (updateCheckThread)
		updateCheckThread->wait();
	if (logUploadThread)
		logUploadThread->wait();
	if (devicePropertiesThread && devicePropertiesThread->isRunning()) {
		devicePropertiesThread->wait();
		devicePropertiesThread.reset();
	}

	QApplication::sendPostedEvents(nullptr);

	signalHandlers.clear();

	Auth::Save();
	SaveProjectNow();
	auth.reset();

	delete extraBrowsers;

	config_set_string(App()->GetUserConfig(), "BasicWindow", "DockState", saveState().toBase64().constData());

#ifdef BROWSER_AVAILABLE
	if (cef)
		SaveExtraBrowserDocks();

	ClearExtraBrowserDocks();
#endif

	OnEvent(OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN);

	disableSaving++;

	/* Clear all scene data (dialogs, widgets, widget sub-items, scenes,
	 * sources, etc) so that all references are released before shutdown */
	ClearSceneData();

	OnEvent(OBS_FRONTEND_EVENT_EXIT);

	// Destroys the frontend API so plugins can't continue calling it
	obs_frontend_set_callbacks_internal(nullptr);
	api = nullptr;

	QMetaObject::invokeMethod(App(), "quit", Qt::QueuedConnection);
}

bool OBSBasic::nativeEvent(const QByteArray &, void *message, qintptr *)
{
#ifdef _WIN32
	const MSG &msg = *static_cast<MSG *>(message);
	switch (msg.message) {
	case WM_MOVE:
		for (OBSQTDisplay *const display : findChildren<OBSQTDisplay *>()) {
			display->OnMove();
		}
		break;
	case WM_DISPLAYCHANGE:
		for (OBSQTDisplay *const display : findChildren<OBSQTDisplay *>()) {
			display->OnDisplayChange();
		}
	}
#else
	UNUSED_PARAMETER(message);
#endif

	return false;
}

void OBSBasic::changeEvent(QEvent *event)
{
	if (event->type() == QEvent::WindowStateChange) {
		QWindowStateChangeEvent *stateEvent = (QWindowStateChangeEvent *)event;

		if (isMinimized()) {
			if (trayIcon && trayIcon->isVisible() && sysTrayMinimizeToTray()) {
				ToggleShowHide();
				return;
			}

			if (previewEnabled)
				EnablePreviewDisplay(false);
		} else if (stateEvent->oldState() & Qt::WindowMinimized && isVisible()) {
			if (previewEnabled)
				EnablePreviewDisplay(true);
		}
	}
}

void OBSBasic::GetFPSCommon(uint32_t &num, uint32_t &den) const
{
	const char *val = config_get_string(activeConfiguration, "Video", "FPSCommon");

	if (strcmp(val, "10") == 0) {
		num = 10;
		den = 1;
	} else if (strcmp(val, "20") == 0) {
		num = 20;
		den = 1;
	} else if (strcmp(val, "24 NTSC") == 0) {
		num = 24000;
		den = 1001;
	} else if (strcmp(val, "25 PAL") == 0) {
		num = 25;
		den = 1;
	} else if (strcmp(val, "29.97") == 0) {
		num = 30000;
		den = 1001;
	} else if (strcmp(val, "48") == 0) {
		num = 48;
		den = 1;
	} else if (strcmp(val, "50 PAL") == 0) {
		num = 50;
		den = 1;
	} else if (strcmp(val, "59.94") == 0) {
		num = 60000;
		den = 1001;
	} else if (strcmp(val, "60") == 0) {
		num = 60;
		den = 1;
	} else {
		num = 30;
		den = 1;
	}
}

void OBSBasic::GetFPSInteger(uint32_t &num, uint32_t &den) const
{
	num = (uint32_t)config_get_uint(activeConfiguration, "Video", "FPSInt");
	den = 1;
}

void OBSBasic::GetFPSFraction(uint32_t &num, uint32_t &den) const
{
	num = (uint32_t)config_get_uint(activeConfiguration, "Video", "FPSNum");
	den = (uint32_t)config_get_uint(activeConfiguration, "Video", "FPSDen");
}

void OBSBasic::GetFPSNanoseconds(uint32_t &num, uint32_t &den) const
{
	num = 1000000000;
	den = (uint32_t)config_get_uint(activeConfiguration, "Video", "FPSNS");
}

void OBSBasic::GetConfigFPS(uint32_t &num, uint32_t &den) const
{
	uint32_t type = config_get_uint(activeConfiguration, "Video", "FPSType");

	if (type == 1) //"Integer"
		GetFPSInteger(num, den);
	else if (type == 2) //"Fraction"
		GetFPSFraction(num, den);
	/*
	 * 	else if (false) //"Nanoseconds", currently not implemented
	 *		GetFPSNanoseconds(num, den);
	 */
	else
		GetFPSCommon(num, den);
}

config_t *OBSBasic::Config() const
{
	return activeConfiguration;
}

void OBSBasic::UpdateEditMenu()
{
	QModelIndexList items = GetAllSelectedSourceItems();
	int totalCount = items.count();
	size_t filter_count = 0;

	if (totalCount == 1) {
		OBSSceneItem sceneItem = ui->sources->Get(GetTopSelectedSourceItem());
		OBSSource source = obs_sceneitem_get_source(sceneItem);
		filter_count = obs_source_filter_count(source);
	}

	bool allowPastingDuplicate = !!clipboard.size();
	for (size_t i = clipboard.size(); i > 0; i--) {
		const size_t idx = i - 1;
		OBSWeakSource &weak = clipboard[idx].weak_source;
		if (obs_weak_source_expired(weak)) {
			clipboard.erase(clipboard.begin() + idx);
			continue;
		}
		OBSSourceAutoRelease strong = obs_weak_source_get_source(weak.Get());
		if (allowPastingDuplicate && obs_source_get_output_flags(strong) & OBS_SOURCE_DO_NOT_DUPLICATE)
			allowPastingDuplicate = false;
	}

	int videoCount = 0;
	bool canTransformMultiple = false;
	for (int i = 0; i < totalCount; i++) {
		OBSSceneItem item = ui->sources->Get(items.value(i).row());
		OBSSource source = obs_sceneitem_get_source(item);
		const uint32_t flags = obs_source_get_output_flags(source);
		const bool hasVideo = (flags & OBS_SOURCE_VIDEO) != 0;
		if (hasVideo && !obs_sceneitem_locked(item))
			canTransformMultiple = true;

		if (hasVideo)
			videoCount++;
	}
	const bool canTransformSingle = videoCount == 1 && totalCount == 1;

	OBSSceneItem curItem = GetCurrentSceneItem();
	bool locked = curItem && obs_sceneitem_locked(curItem);

	ui->actionCopySource->setEnabled(totalCount > 0);
	ui->actionEditTransform->setEnabled(canTransformSingle && !locked);
	ui->actionCopyTransform->setEnabled(canTransformSingle);
	ui->actionPasteTransform->setEnabled(canTransformMultiple && hasCopiedTransform && videoCount > 0);
	ui->actionCopyFilters->setEnabled(filter_count > 0);
	ui->actionPasteFilters->setEnabled(!obs_weak_source_expired(copyFiltersSource) && totalCount > 0);
	ui->actionPasteRef->setEnabled(!!clipboard.size());
	ui->actionPasteDup->setEnabled(allowPastingDuplicate);

	ui->actionMoveUp->setEnabled(totalCount > 0);
	ui->actionMoveDown->setEnabled(totalCount > 0);
	ui->actionMoveToTop->setEnabled(totalCount > 0);
	ui->actionMoveToBottom->setEnabled(totalCount > 0);

	ui->actionResetTransform->setEnabled(canTransformMultiple);
	ui->actionRotate90CW->setEnabled(canTransformMultiple);
	ui->actionRotate90CCW->setEnabled(canTransformMultiple);
	ui->actionRotate180->setEnabled(canTransformMultiple);
	ui->actionFlipHorizontal->setEnabled(canTransformMultiple);
	ui->actionFlipVertical->setEnabled(canTransformMultiple);
	ui->actionFitToScreen->setEnabled(canTransformMultiple);
	ui->actionStretchToScreen->setEnabled(canTransformMultiple);
	ui->actionCenterToScreen->setEnabled(canTransformMultiple);
	ui->actionVerticalCenter->setEnabled(canTransformMultiple);
	ui->actionHorizontalCenter->setEnabled(canTransformMultiple);
}

void OBSBasic::UpdateTitleBar()
{
	stringstream name;

	const char *profile = config_get_string(App()->GetUserConfig(), "Basic", "Profile");
	const char *sceneCollection = config_get_string(App()->GetUserConfig(), "Basic", "SceneCollection");

	name << "OBS ";
	if (previewProgramMode)
		name << "Studio ";

	name << App()->GetVersionString(false);
	if (safe_mode)
		name << " (" << Str("TitleBar.SafeMode") << ")";
	if (App()->IsPortableMode())
		name << " - " << Str("TitleBar.PortableMode");

	name << " - " << Str("TitleBar.Profile") << ": " << profile;
	name << " - " << Str("TitleBar.Scenes") << ": " << sceneCollection;

	setWindowTitle(QT_UTF8(name.str().c_str()));
}

OBSBasic *OBSBasic::Get()
{
	return reinterpret_cast<OBSBasic *>(App()->GetMainWindow());
}

void OBSBasic::SetDisplayAffinity(QWindow *window)
{
	if (!SetDisplayAffinitySupported())
		return;

	bool hideFromCapture = config_get_bool(App()->GetUserConfig(), "BasicWindow", "HideOBSWindowsFromCapture");

	// Don't hide projectors, those are designed to be visible / captured
	if (window->property("isOBSProjectorWindow") == true)
		return;

#ifdef _WIN32
	HWND hwnd = (HWND)window->winId();

	DWORD curAffinity;
	if (GetWindowDisplayAffinity(hwnd, &curAffinity)) {
		if (hideFromCapture && curAffinity != WDA_EXCLUDEFROMCAPTURE)
			SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
		else if (!hideFromCapture && curAffinity != WDA_NONE)
			SetWindowDisplayAffinity(hwnd, WDA_NONE);
	}

#else
	// TODO: Implement for other platforms if possible. Don't forget to
	// implement SetDisplayAffinitySupported too!
	UNUSED_PARAMETER(hideFromCapture);
#endif
}

void OBSBasic::OnEvent(enum obs_frontend_event event)
{
	if (api)
		api->on_event(event);
}

OBSPromptResult OBSBasic::PromptForName(const OBSPromptRequest &request, const OBSPromptCallback &callback)
{
	OBSPromptResult result;

	for (;;) {
		result.success = false;

		if (request.withOption && !request.optionPrompt.empty()) {
			result.optionValue = request.optionValue;

			result.success = NameDialog::AskForNameWithOption(
				this, request.title.c_str(), request.prompt.c_str(), result.promptValue,
				request.optionPrompt.c_str(), result.optionValue,
				(request.promptValue.empty() ? nullptr : request.promptValue.c_str()));

		} else {
			result.success = NameDialog::AskForName(
				this, request.title.c_str(), request.prompt.c_str(), result.promptValue,
				(request.promptValue.empty() ? nullptr : request.promptValue.c_str()));
		}

		if (!result.success) {
			break;
		}

		if (result.promptValue.empty()) {
			OBSMessageBox::warning(this, QTStr("NoNameEntered.Title"), QTStr("NoNameEntered.Text"));
			continue;
		}

		if (!callback(result)) {
			OBSMessageBox::warning(this, QTStr("NameExists.Title"), QTStr("NameExists.Text"));
			continue;
		}

		break;
	}

	return result;
}
