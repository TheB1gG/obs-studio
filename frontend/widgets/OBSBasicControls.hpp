#pragma once

#include "ui_OBSBasicControls.h"

#include <QFrame>
#include <QPointer>
#include <QScopedPointer>
#include <QString>

#include <memory>

class OBSBasic;

class OBSBasicControls : public QFrame {
	Q_OBJECT

	std::unique_ptr<Ui::OBSBasicControls> ui;

	QScopedPointer<QMenu> streamButtonMenu;
	QPointer<QAction> startStreamAction;
	QPointer<QAction> stopStreamAction;

private slots:
	void StreamingPreparing();
	void StreamingStarting(bool broadcastAutoStart);
	void StreamingStarted(bool withDelay);
	void StreamingStopping();
	void StreamingStopped(bool withDelay);

	void BroadcastStreamReady(bool ready);
	void BroadcastStreamActive();
	void BroadcastStreamStarted(bool autoStop);

	void RecordingStarted(bool pausable);
	void RecordingPaused();
	void RecordingUnpaused();
	void RecordingStopping();
	void RecordingStopped();

	void ReplayBufferStarted();
	void ReplayBufferStopping();
	void ReplayBufferStopped();

	void VirtualCamStarted();
	void VirtualCamStopped();

	void UpdateStudioModeState(bool enabled);

	void EnableBroadcastFlow(bool enabled);
	void EnableReplayBufferButtons(bool enabled);
	void EnableVirtualCamButtons();

public:
	OBSBasicControls(OBSBasic *main);
	inline ~OBSBasicControls() {}

	/* The two positions of the live picture-override pair. One value is both the QButtonGroup id and the
	 * argument of ConfigOverrideModeClicked, so a click and a state read cannot name different modes. */
	enum LiveShapeMode {
		Normal = 0,
		Override = 1,
	};

	/* The pair mirrors the session's live picture state, which the destinations own: OBSBasic decides all
	 * three arguments, the widgets only report them (AGENTS 9.2 - the widget is the source of truth for
	 * what the UI offers, and for nothing else). */
	void SetConfigOverrideState(bool armed, bool enabled, const QString &stateNote = QString());
	void SetConfigOverrideVisible(bool visible);

signals:
	void StreamButtonClicked();
	void KillStreamButtonClicked();
	void BroadcastButtonClicked();
	void RecordButtonClicked();
	void PauseRecordButtonClicked();
	void ReplayBufferButtonClicked();
	void SaveReplayBufferButtonClicked();
	void VirtualCamButtonClicked();
	void VirtualCamConfigButtonClicked();
	void StudioModeButtonClicked();
	void SettingsButtonClicked();
	void ConfigOverrideModeClicked(int mode);

	void StartStreamMenuActionClicked();
	void StopStreamMenuActionClicked();
	void ForceStopStreamMenuActionClicked();
};
