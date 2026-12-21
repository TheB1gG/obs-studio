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

#include <components/UIValidation.hpp>
#include <dialogs/OBSRemux.hpp>

#include <qt-wrappers.hpp>

#include <QDesktopServices>
#include <QFileInfo>

void OBSBasic::on_actionShow_Recordings_triggered()
{
	const char *type = config_get_string(activeConfiguration, "AdvOut", "RecType");
	const char *adv_path = strcmp(type, "Standard")
				       ? config_get_string(activeConfiguration, "AdvOut", "FFFilePath")
				       : config_get_string(activeConfiguration, "AdvOut", "RecFilePath");
	QDesktopServices::openUrl(QUrl::fromLocalFile(adv_path));
}

#define RECORDING_START "==== Recording Start ==============================================="
#define RECORDING_STOP "==== Recording Stop ================================================"

extern volatile bool replaybuf_active;

void OBSBasic::AutoRemux(QString input, bool no_show)
{
	auto config = Config();

	bool autoRemux = config_get_bool(config, "Video", "AutoRemux");

	if (!autoRemux)
		return;

	const char *recType = config_get_string(config, "AdvOut", "RecType");
	if (astrcmpi(recType, "FFmpeg") == 0)
		return;

	if (input.isEmpty())
		return;

	QFileInfo fi(input);
	QString suffix = fi.suffix();

	/* do not remux if lossless */
	if (suffix.compare("avi", Qt::CaseInsensitive) == 0) {
		return;
	}

	QString path = fi.path();

	QString output = input;
	output.resize(output.size() - suffix.size());

	const obs_encoder_t *videoEncoder = obs_output_get_video_encoder(outputHandler->fileOutput);
	const char *vCodecName = obs_encoder_get_codec(videoEncoder);
	const char *format = config_get_string(config, "AdvOut", "RecFormat2");

	/* Retain original container for fMP4/fMOV */
	if (strncmp(format, "fragmented", 10) == 0) {
		output += "remuxed." + suffix;
	} else if (strcmp(vCodecName, "prores") == 0) {
		output += "mov";
	} else {
		output += "mp4";
	}

	OBSRemux *remux = new OBSRemux(QT_TO_UTF8(path), this, true);
	if (!no_show)
		remux->show();
	remux->AutoRemux(input, output);
}

void OBSBasic::StartRecording()
{
	if (outputHandler->RecordingActive()) {
		/* Same window as the streaming start: the recorder from the previous cycle has not finished
		 * winding down, and a Start click in that window is dropped without a trace. */
		blog(LOG_INFO, "start recording refused: the previous recording is still winding down");
		return;
	}
	if (disableOutputsRef)
		return;

	/* The profile's recorder is a card like any other now (B25), and a card carries the switch the
	 * extras have always had: [Recording-1] Enabled. "Off" means the Record button has nothing it is
	 * allowed to start, and the refusal is spoken rather than silent (§9.14) - a button that does
	 * nothing when pressed teaches a person that the tick box is decorative. The other recordings are
	 * deliberately not started in its place: every home of a recording session - the status bar, the
	 * elapsed title, the frontend API's "the recording output", the auto-remux of the finished file -
	 * hangs off this one output, so a session of nothing but extras is engine work, not a check box. */
	if (auto recConfig = Config(); config_has_user_value(recConfig, "Recording-1", "Enabled") &&
				       !config_get_bool(recConfig, "Recording-1", "Enabled")) {
		blog(LOG_INFO,
		     "start recording refused: the profile's recorder is switched off on the Recordings page");
		OBSMessageBox::information(this, QTStr("Basic.Main.StartRecording.Disabled.Title"),
					   QTStr("Basic.Main.StartRecording.Disabled.Text"));
		return;
	}

	if (!OutputPathValid()) {
		OutputPathInvalidMessage();
		return;
	}

	if (!IsFFmpegOutputToURL() && LowDiskSpace()) {
		DiskSpaceMessage();
		return;
	}

	/* A recorder whose reference the profile cannot honour is refused here, on the surface the person is
 * standing at, in the words that surface has. The handler carries the facts (AdvancedOutput's
 * constructor runs inside a Qt slot, so it must not throw); this renders one translated sentence that
 * names the recording by the name the Recordings page shows and the track by its position on the wire.
 * What it does not print is the pool's 32-hex key or a file name - nobody can read those at the window,
 * and the first version of this dialog printed exactly that ("some encoder def is referenced and then a
 * ID but as used I have no idea what that ID is telling me", 2026-12-05). The log keeps both, where a
 * key can be looked up (AGENTS 9.11), and the sentence says which page fixes it (AGENTS 9.14). */
	if (outputHandler) {
		const RecordingRefusal refusal = outputHandler->RecordingRefusalInfo();
		if (refusal) {
			QString card = QString::fromStdString(refusal.cardName);
			if (card.isEmpty())
				card = QTStr("Basic.Settings.Output.Recordings.Name.Default")
					       .arg(QString::fromStdString(refusal.cardId));
			const QString track = refusal.audioTrack ? QTStr("Basic.Main.StartRecording.Refused.AudioTrack")
									   .arg(int(refusal.trackIndex + 1))
								 : QTStr("Basic.Main.StartRecording.Refused.VideoTrack")
									   .arg(int(refusal.trackIndex + 1));
			const QString encoder = QString::fromStdString(refusal.defLabel.empty() ? refusal.encoderType
												: refusal.defLabel);
			/* Each sentence carries exactly the place-markers it needs, and this switch is the
			 * one place that knows how many: handing three arguments to a two-marker string made
			 * Qt substitute nothing and log "QString::arg: 1 argument(s) missing in '%1' cannot
			 * start: its %2 is set to use an encoder…" beside the dialog (measured 2026-12-05,
			 * in the very session whose wording this round is about - three of the four
			 * sentences carried fewer markers than the old single call passed arguments). */
			const char *key = "Basic.Main.StartRecording.Refused.MissingDef";
			QString text;
			switch (refusal.reason) {
			case RecordingRefusal::Reason::RefsUnreadable:
				key = "Basic.Main.StartRecording.Refused.ReferenceUnreadable";
				text = QTStr(key).arg(card);
				break;
			case RecordingRefusal::Reason::PoolUnreadable:
				key = "Basic.Main.StartRecording.Refused.PoolUnreadable";
				text = QTStr(key).arg(card);
				break;
			case RecordingRefusal::Reason::EncoderCreateFailed:
				key = "Basic.Main.StartRecording.Refused.EncoderCreateFailed";
				text = QTStr(key).arg(card, track, encoder);
				break;
			case RecordingRefusal::Reason::MissingDef:
			case RecordingRefusal::Reason::None:
				text = QTStr(key).arg(card, track);
				break;
			}
			blog(LOG_ERROR, "start recording refused: recording '%s' (%s)", card.toUtf8().constData(), key);
			OBSMessageBox::information(this, QTStr("Basic.Main.StartRecording.Refused.Title"),
						   text + QStringLiteral("\n\n") +
							   QTStr("Basic.Main.StartRecording.Refused.LogHint"));
			return;
		}
	}

	OnEvent(OBS_FRONTEND_EVENT_RECORDING_STARTING);

	SaveProject();

	outputHandler->StartRecording();
}

void OBSBasic::RecordStopping()
{
	emit RecordingStopping();

	if (sysTrayRecord)
		sysTrayRecord->setText(QTStr("Basic.Main.StoppingRecording"));

	recordingStopping = true;
	OnEvent(OBS_FRONTEND_EVENT_RECORDING_STOPPING);
}

void OBSBasic::StopRecording()
{
	SaveProject();

	if (outputHandler->RecordingActive())
		outputHandler->StopRecording(recordingStopping);

	OnDeactivate();
}

void OBSBasic::RecordingStart()
{
	ui->statusbar->RecordingStarted(outputHandler->fileOutput);
	emit RecordingStarted(isRecordingPausable);

	if (sysTrayRecord)
		sysTrayRecord->setText(QTStr("Basic.Main.StopRecording"));

	recordingStopping = false;
	OnEvent(OBS_FRONTEND_EVENT_RECORDING_STARTED);

	if (!diskFullTimer->isActive())
		diskFullTimer->start(1000);

	OnActivate();

	blog(LOG_INFO, RECORDING_START);
}

void OBSBasic::RecordingStop(int code, QString last_error)
{
	ui->statusbar->RecordingStopped();
	emit RecordingStopped();

	if (sysTrayRecord)
		sysTrayRecord->setText(QTStr("Basic.Main.StartRecording"));

	blog(LOG_INFO, RECORDING_STOP);

	if (code == OBS_OUTPUT_UNSUPPORTED && isVisible()) {
		OBSMessageBox::critical(this, QTStr("Output.RecordFail.Title"), QTStr("Output.RecordFail.Unsupported"));

	} else if (code == OBS_OUTPUT_ENCODE_ERROR && isVisible()) {
		QString msg = last_error.isEmpty()
				      ? QTStr("Output.RecordError.EncodeErrorMsg")
				      : QTStr("Output.RecordError.EncodeErrorMsg.LastError").arg(last_error);
		OBSMessageBox::warning(this, QTStr("Output.RecordError.Title"), msg);

	} else if (code == OBS_OUTPUT_NO_SPACE && isVisible()) {
		OBSMessageBox::warning(this, QTStr("Output.RecordNoSpace.Title"), QTStr("Output.RecordNoSpace.Msg"));

	} else if (code != OBS_OUTPUT_SUCCESS && isVisible()) {

		const char *errorDescription;
		DStr errorMessage;
		bool use_last_error = true;

		errorDescription = Str("Output.RecordError.Msg");

		if (use_last_error && !last_error.isEmpty())
			dstr_printf(errorMessage, "%s<br><br>%s", errorDescription, QT_TO_UTF8(last_error));
		else
			dstr_copy(errorMessage, errorDescription);

		OBSMessageBox::critical(this, QTStr("Output.RecordError.Title"), QT_UTF8(errorMessage));

	} else if (code == OBS_OUTPUT_UNSUPPORTED && !isVisible()) {
		SysTrayNotify(QTStr("Output.RecordFail.Unsupported"), QSystemTrayIcon::Warning);

	} else if (code == OBS_OUTPUT_NO_SPACE && !isVisible()) {
		SysTrayNotify(QTStr("Output.RecordNoSpace.Msg"), QSystemTrayIcon::Warning);

	} else if (code != OBS_OUTPUT_SUCCESS && !isVisible()) {
		SysTrayNotify(QTStr("Output.RecordError.Msg"), QSystemTrayIcon::Warning);
	} else if (code == OBS_OUTPUT_SUCCESS) {
		if (outputHandler) {
			std::string path = outputHandler->lastRecordingPath;
			QString str = QTStr("Basic.StatusBar.RecordingSavedTo");
			ShowStatusBarMessage(str.arg(QT_UTF8(path.c_str())));
		}
	}

	OnEvent(OBS_FRONTEND_EVENT_RECORDING_STOPPED);

	if (diskFullTimer->isActive())
		diskFullTimer->stop();

	AutoRemux(outputHandler->lastRecordingPath.c_str());

	OnDeactivate();
}

void OBSBasic::RecordingFileChanged(QString lastRecordingPath)
{
	QString str = QTStr("Basic.StatusBar.RecordingSavedTo");
	ShowStatusBarMessage(str.arg(lastRecordingPath));

	AutoRemux(lastRecordingPath, true);
}

void OBSBasic::RecordActionTriggered()
{
	if (outputHandler->RecordingActive()) {
		bool confirm = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingRecord");

		if (confirm && isVisible()) {
			QMessageBox::StandardButton button = OBSMessageBox::question(
				this, QTStr("ConfirmStopRecord.Title"), QTStr("ConfirmStopRecord.Text"),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No)
				return;
		}
		StopRecording();
	} else {
		if (!UIValidation::NoSourcesConfirmation(this))
			return;

		StartRecording();
	}
}

bool OBSBasic::RecordingActive()
{
	if (!outputHandler)
		return false;
	return outputHandler->RecordingActive();
}

void OBSBasic::PauseRecording()
{
	if (!isRecordingPausable || !outputHandler || !outputHandler->fileOutput ||
	    os_atomic_load_bool(&recording_paused))
		return;

	obs_output_t *output = outputHandler->fileOutput;

	if (obs_output_pause(output, true)) {
		os_atomic_set_bool(&recording_paused, true);
		outputHandler->NoteRecordingPauseToggled(true);

		emit RecordingPaused();

		ui->statusbar->RecordingPaused();

		TaskbarOverlaySetStatus(TaskbarOverlayStatusPaused);
		if (trayIcon && trayIcon->isVisible()) {
#ifdef __APPLE__
			QIcon trayIconFile = QIcon(":/res/images/obs_paused_macos.svg");
			trayIconFile.setIsMask(true);
#else
			QIcon trayIconFile = QIcon(":/res/images/obs_paused.png");
#endif
			trayIcon->setIcon(QIcon::fromTheme("obs-tray-paused", trayIconFile));
		}

		OnEvent(OBS_FRONTEND_EVENT_RECORDING_PAUSED);

		if (os_atomic_load_bool(&replaybuf_active))
			ShowReplayBufferPauseWarning();
	}
}

void OBSBasic::UnpauseRecording()
{
	if (!isRecordingPausable || !outputHandler || !outputHandler->fileOutput ||
	    !os_atomic_load_bool(&recording_paused))
		return;

	obs_output_t *output = outputHandler->fileOutput;

	if (obs_output_pause(output, false)) {
		os_atomic_set_bool(&recording_paused, false);
		outputHandler->NoteRecordingPauseToggled(false);

		emit RecordingUnpaused();

		ui->statusbar->RecordingUnpaused();

		TaskbarOverlaySetStatus(TaskbarOverlayStatusActive);
		if (trayIcon && trayIcon->isVisible()) {
#ifdef __APPLE__
			QIcon trayIconFile = QIcon(":/res/images/tray_active_macos.svg");
			trayIconFile.setIsMask(true);
#else
			QIcon trayIconFile = QIcon(":/res/images/tray_active.png");
#endif
			trayIcon->setIcon(QIcon::fromTheme("obs-tray-active", trayIconFile));
		}

		OnEvent(OBS_FRONTEND_EVENT_RECORDING_UNPAUSED);
	}
}

void OBSBasic::RecordPauseToggled()
{
	if (!isRecordingPausable || !outputHandler || !outputHandler->fileOutput)
		return;

	obs_output_t *output = outputHandler->fileOutput;
	bool enable = !obs_output_paused(output);

	if (enable)
		PauseRecording();
	else
		UnpauseRecording();
}

void OBSBasic::UpdateIsRecordingPausable()
{
	const char *recType = config_get_string(activeConfiguration, "AdvOut", "RecType");
	bool shared = true;

	if (astrcmpi(recType, "FFmpeg") == 0) {
		shared = config_get_bool(activeConfiguration, "AdvOut", "FFOutputToFile");
	} else {
		/* Ask the engine's question, not the retired key's. The recorder encodes on something of its own
		 * when the primary card names a definition OR when [AdvOut] RecEncoder still names a codec, which is
		 * what StreamingDestinations::profileRecorderHasOwnEncoder answers in AdvancedOutput's own order.
		 * Reading the key alone stopped working with the sweep of 2026-12-04: the migrated profile's recorder
		 * has a definition and no key, so this fell to the registered "none" default and greyed Pause
		 * Recording out on a file no other output writes (§9.14). */
		shared = !Destinations().profileRecorderHasOwnEncoder();
	}

	isRecordingPausable = !shared;

	/* Spoken, because the Pause control's enabled state is the only thing the user sees of this decision, and a
	 * wrong answer reads as a broken button rather than as a model question (§9.14; the shape of the 2026-12-04
	 * report, where a retired key was left with a live reader). Name which answer it is and what it rests on. */
	blog(LOG_INFO, "recording: pause %s (%s)", isRecordingPausable ? "enabled" : "disabled",
	     shared ? "the file shares an encoder or an output with something else"
		    : "the recorder encodes on an object only it uses");
}

#define MBYTE (1024ULL * 1024ULL)
#define MBYTES_LEFT_STOP_REC 50ULL
#define MAX_BYTES_LEFT (MBYTES_LEFT_STOP_REC * MBYTE)

void OBSBasic::DiskSpaceMessage()
{
	blog(LOG_ERROR, "Recording stopped because of low disk space");

	OBSMessageBox::critical(this, QTStr("Output.RecordNoSpace.Title"), QTStr("Output.RecordNoSpace.Msg"));
}

bool OBSBasic::LowDiskSpace()
{
	const char *path;

	path = GetCurrentOutputPath();
	if (!path)
		return false;

	uint64_t num_bytes = os_get_free_disk_space(path);

	if (num_bytes < (MAX_BYTES_LEFT))
		return true;
	else
		return false;
}

void OBSBasic::CheckDiskSpaceRemaining()
{
	if (LowDiskSpace()) {
		StopRecording();
		StopReplayBuffer();

		DiskSpaceMessage();
	}
}
