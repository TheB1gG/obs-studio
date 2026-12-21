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
#include "OBSBasicControls.hpp"
#include "OBSBasicStatusBar.hpp"

#include <components/UIValidation.hpp>
#ifdef YOUTUBE_ENABLED
#include <docks/YouTubeAppDock.hpp>
#include <utility/YoutubeApiWrappers.hpp>
#endif

#include <utility/EncoderPool.hpp>

#include <qt-wrappers.hpp>

#include <nlohmann/json.hpp>

#include <QDateTime>
#include <QTimer>

#include <cstring>

#define STREAMING_START "==== Streaming Start ==============================================="
#define STREAMING_STOP "==== Streaming Stop ================================================"

/* Q13 (ii): two or more connections dropping inside this window are reported as one correlated failure - the
 * likely cause is then the uplink rather than the destinations, and one line per destination would hide it. */
static constexpr qint64 failure_collapse_window_ms = 5000;

/* How long a deferred streaming start waits for the previous session to release its encoders, and how often
 * it asks. The bound is above the 6.2 s a held connection was measured at, so a session that does not come
 * free is reported rather than retried forever. */
static constexpr qint64 deferred_stream_start_bound_ms = 8000;
static constexpr int deferred_stream_start_retry_ms = 100;

void OBSBasic::DisplayStreamStartError()
{
	QString message = !outputHandler->lastError.empty() ? QTStr(outputHandler->lastError.c_str())
							    : QTStr("Output.StartFailedGeneric");

	emit StreamingStopped();

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	QMessageBox::critical(this, QTStr("Output.StartStreamFailed"), message);
}

/* Q14: a destination may use its own reconnect values instead of the profile-wide ones. The session runs a
 * single stream today, and that stream belongs to the first enabled destination (Q42), so this is the entry
 * consulted here; the multi-destination loop will call the same resolver once per destination. Without an
 * override the values are left exactly as they were read from [Output], which is what keeps the behaviour of
 * a profile with the flag off identical. */
void OBSBasic::ApplyDestinationReconnect(bool &enabled, int &retryDelaySec, int &maxRetries)
{
	StreamDestinationRuntime *runtime = CurrentRuntime();
	if (!runtime || runtime->id.empty())
		return;

	const StreamingDestinations::ReconnectPolicy policy = streamingDestinations.reconnectPolicy(runtime->id);
	if (!policy.overridden)
		return;

	enabled = policy.enabled;
	retryDelaySec = static_cast<int>(policy.retryDelaySec);
	maxRetries = static_cast<int>(policy.maxRetries);
	blog(LOG_INFO, "streaming destination '%s' overrides reconnect: %s, retry every %d s, %d attempts",
	     runtime->name.c_str(), enabled ? "enabled" : "disabled", retryDelaySec, maxRetries);
}

/* Slice 2b: the outputs of the extra destinations report through these. They keep the runtime model and the
 * log right about how many connections are up; the session-level decision is made by StreamingStop, which the
 * stop report routes into so that the session comes down with its last connection instead of its first (Q13). */
void OBSBasic::NoteDestinationStarted(const std::string &id)
{
	StreamDestinationRuntime *runtime = RuntimeForId(id);
	if (!runtime)
		return;

	runtime->state = StreamDestinationRuntime::State::Live;
	runtime->reconnectAttempt = 0;
	runtime->failureReason.clear();
	blog(LOG_INFO, "streaming destination '%s' is live (%zu of %zu enabled destinations up)", runtime->name.c_str(),
	     LiveDestinationCount(), EnabledDestinationCount());
	if (!runtime->encoderName.empty())
		blog(LOG_INFO, "streaming destination '%s': encoder '%s', applied bitrate %lld kb/s",
		     runtime->name.c_str(), runtime->encoderName.c_str(), runtime->appliedKbps);
	PushStreamConnections();
}

void OBSBasic::NoteDestinationStopped(const std::string &id, long long code, const QString &error)
{
	StreamDestinationRuntime *runtime = RuntimeForId(id);
	if (!runtime)
		return;
	const char *previousState = runtime->stateName();
	/* A connection the user killed through the skull button is not a failure, and its marker belongs to
	 * this destination alone: it must not turn another destination's real drop into a silent stop. */
	const bool killed = runtime->killRequested;
	runtime->killRequested = false;
	runtime->state = StreamDestinationRuntime::State::Stopped;
	runtime->output = nullptr;
	runtime->service = nullptr;
	runtime->encoderGroupId.clear();
	runtime->reconnectAttempt = 0;
	/* S0: the reason, kept for the card. A destination that drops while the session goes on was reported by
	 * a status-bar line that disappears in eight seconds and a log line the user has to open a file for. */
	if (code != OBS_OUTPUT_SUCCESS && !killed) {
		if (!error.isEmpty())
			runtime->failureReason = error.toUtf8().constData();
		else
			runtime->failureReason = QT_TO_UTF8(QTStr("Basic.Streaming.FailureReason.Dropped"));
	}
	blog(LOG_INFO, "streaming destination '%s' stopped after %s, code %lld%s (%zu of %zu enabled destinations up)",
	     runtime->name.c_str(), previousState, code, killed ? " - killed ungracefully" : "", LiveDestinationCount(),
	     EnabledDestinationCount());
	PushStreamConnections();

	/* Only a stop that leaves nothing of the session up has to bring the session down. While another
	 * destination is still attempting or uploading this was a per-destination failure, and StreamingStop
	 * must not run: it reports the destination of its own signal through CurrentRuntime(), which would
	 * otherwise pick up that other destination's entry. When this is the last connection every entry is
	 * already stopped, which is exactly the case its own report skips.
	 *
	 * The runtime count alone again, for the reason spelled out at the other test in StreamingStop(): the
	 * handler still reports the connection that is ending - here the primary output, whose active flag
	 * clears only after this queued report runs - so asking it holds the session open for a connection that
	 * is already gone, and the session would never come down. */
	if (outputHandler && RunningDestinationCount() > 0) {
		blog(LOG_INFO,
		     "streaming session continues after destination '%s' went down: %zu of %zu enabled destinations still attempting or uploading",
		     runtime->name.c_str(), RunningDestinationCount(), EnabledDestinationCount());
		ReportDestinationFailure(*runtime, code, killed, error);
		return;
	}

	/* The stream flag is the session's, not this connection's (Q13), and this is the report that can see the
	 * session go empty when the primary's own stop arrived first: that handler found these connections still
	 * up and left the flag up, and no extra's report touched it. A flag left true refuses
	 * OBSBasic::ResetVideo() for the rest of the app's life - which is how a canvas and frame-rate change
	 * applied after such a session silently stopped taking effect (measured 2026-11-23). */
	if (outputHandler)
		outputHandler->SyncStreamFlagWithSession();

	StreamingStop(killed ? OBS_OUTPUT_SUCCESS : static_cast<int>(code), QString());
}

void OBSBasic::ReleaseSharedGroupConsumer(std::string_view id)
{
	if (outputHandler)
		outputHandler->ReleaseSharedGroupConsumer(id);
}

/* The status bar shows the session, so every transition pushes the current connection list and the reconnect
 * reports of the extra destinations are routed through here (the handler owns their signals). */
void OBSBasic::PushStreamConnections()
{
	if (!ui || !ui->statusbar)
		return;

	std::vector<OBSBasicStatusBar::StreamConnectionInfo> list;
	for (const auto &entry : StreamSessionSnapshot())
		list.push_back({entry.id, entry.name, entry.output, entry.reconnecting});

	ui->statusbar->SetStreamConnections(list);
}

void OBSBasic::NoteDestinationReconnect(const std::string &id, long long seconds)
{
	if (StreamDestinationRuntime *runtime = RuntimeForId(id)) {
		runtime->state = StreamDestinationRuntime::State::Reconnecting;
		runtime->reconnectAttempt++;
		blog(LOG_INFO, "streaming destination '%s' is reconnecting (attempt %d, next try in %lld s)",
		     runtime->name.c_str(), runtime->reconnectAttempt, seconds);
	}

	if (ui && ui->statusbar)
		ui->statusbar->NoteStreamReconnect(id, static_cast<int>(seconds));
}

void OBSBasic::NoteDestinationReconnected(const std::string &id)
{
	if (StreamDestinationRuntime *runtime = RuntimeForId(id)) {
		if (runtime->state == StreamDestinationRuntime::State::Reconnecting)
			runtime->state = StreamDestinationRuntime::State::Live;
		runtime->reconnectAttempt = 0;
		runtime->failureReason.clear();
		blog(LOG_INFO, "streaming destination '%s' reconnected", runtime->name.c_str());
	}

	if (ui && ui->statusbar)
		ui->statusbar->NoteStreamReconnectSuccess(id);
}

/* Q13 (ii): a destination that fails while the rest of the session keeps uploading has to be visible without a
 * dialog. A modal in the middle of a running session would block the work the other connections are still doing,
 * and what the user needs here is to see which destination is gone - not to confirm anything. The restart action
 * itself lives in the stats window's section for that destination. */
void OBSBasic::ReportDestinationFailure(const StreamDestinationRuntime &runtime, long long code, bool killed,
					const QString &error, bool shared_encoder_failure)
{
	/* Nothing to report for a connection the user stopped or killed themselves, nor while the session as a
	 * whole is coming down - that cascade ends every connection and is reported by the session's own stop
	 * path, which is the case a dialog is right for. */
	if (killed || streamingStopping || code == OBS_OUTPUT_SUCCESS)
		return;

	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (lastDestinationFailureMs != 0 && now - lastDestinationFailureMs <= failure_collapse_window_ms)
		++destinationFailureRun;
	else
		destinationFailureRun = 1;
	lastDestinationFailureMs = now;

	QString text;
	const QString name = QT_UTF8(runtime.name.c_str());

	if (shared_encoder_failure) {
		/* An encoder or HDR problem is not this destination's: the connections of a session share the
		 * encoder group, so saying which destination reported it would blame the wrong one. */
		text = QTStr("Basic.Streaming.EncoderFailureShared");
		if (!error.isEmpty())
			text += QStringLiteral(" (") + error + QStringLiteral(")");
	} else if (destinationFailureRun >= 2) {
		/* Several connections failing within a few seconds have one likely cause between them - the
		 * uplink - and a stack of per-destination lines would hide that. One line, counting them. */
		text = QTStr("Basic.Streaming.DestinationsDropped").arg(QString::number(destinationFailureRun));
	} else if (!error.isEmpty()) {
		text = QTStr("Basic.Streaming.DestinationDroppedWithReason").arg(name, error);
	} else {
		text = QTStr("Basic.Streaming.DestinationDropped").arg(name);
	}

	blog(LOG_WARNING, "streaming session: %s", QT_TO_UTF8(text));

	if (ui && ui->statusbar)
		ui->statusbar->showMessage(text, 8000);

	/* The window may be in the tray while a session runs; the status bar line would go unseen. */
	if (!isVisible())
		SysTrayNotify(text, QSystemTrayIcon::Warning);
}

void OBSBasic::StartStreaming()
{
	if (outputHandler->StreamingActive() || RunningDestinationCount() > 0) {
		/* The session that is coming down still owns its connections - an extra destination keeps
		 * StreamingActive() true until its stop signal arrives, which on a quick restart is after this
		 * click. Say so: without this line a Start that lands in that window looks exactly like an OBS
		 * that has stopped responding.
		 *
		 * The request must not be lost: a session that is coming down defers it, and
		 * ServeDeferredStreamStart() runs it once the connections are down and their encoders are
		 * released, which is what pressing Stop and Start in a row means. A session that is up refuses
		 * the click, because there is nothing to wait for; the two cases say different things, which is
		 * what makes the window readable in a log. */
		if (streamingStopping) {
			pendingStreamStart = true;
			pendingStreamStartMs = QDateTime::currentMSecsSinceEpoch();
			blog(LOG_INFO, "start streaming deferred: the previous session is still winding down");
		} else {
			blog(LOG_INFO, "start streaming refused: a streaming session is already running");
		}
		return;
	}

	/* A new session's own word: a Stop that cancelled the previous attempt has been honoured (the drop
	 * in finish_stream_setup), and this click starts fresh. */
	streamStopRequested = false;

	/* A new session reports its failures on their own: correlated drops of the previous one must not collapse
	 * into this session's first message. */
	destinationFailureRun = 0;
	lastDestinationFailureMs = 0;
	if (disableOutputsRef)
		return;

	if (auth && auth->broadcastFlow()) {
		if (!broadcastActive && !broadcastReady) {
			QMessageBox no_broadcast(this);
			no_broadcast.setText(QTStr("Output.NoBroadcast.Text"));
			QPushButton *SetupBroadcast =
				no_broadcast.addButton(QTStr("Basic.Main.SetupBroadcast"), QMessageBox::YesRole);
			no_broadcast.setDefaultButton(SetupBroadcast);
			no_broadcast.addButton(QTStr("Close"), QMessageBox::NoRole);
			no_broadcast.setIcon(QMessageBox::Information);
			no_broadcast.setWindowTitle(QTStr("Output.NoBroadcast.Title"));
			no_broadcast.exec();

			if (no_broadcast.clickedButton() == SetupBroadcast)
				QMetaObject::invokeMethod(this, "SetupBroadcast");
			return;
		}
	}

	emit StreamingPreparing();

	if (sysTrayStream) {
		sysTrayStream->setEnabled(false);
		sysTrayStream->setText("Basic.Main.PreparingStream");
	}

	if (StreamDestinationRuntime *runtime = CurrentRuntime()) {
		runtime->state = StreamDestinationRuntime::State::Preparing;
		runtime->reconnectAttempt = 0;
	}

	/* A start that came back false never produced a connection, and nothing will ever report one down:
	 * obs_output_start() hands back info.start()'s bool and emits no signal whatever when it is false
	 * (obs_output_actual_start in libobs/obs-output.c), so the stop report that normally retires a
	 * connection - NoteDestinationStopped, the writer that brings a runtime entry back to Stopped - never
	 * runs for it. This function moved the entry to Preparing above, so without closing it here the entry
	 * sits in that state for the rest of the app's life and the two surfaces that answer "am I streaming"
	 * disagree forever: DisplayStreamStartError() emits StreamingStopped, which puts the button back to
	 * "Start Streaming", while the guard at the top of this function counts every non-Stopped entry as the
	 * session and answers every later press with "start streaming refused: a streaming session is already
	 * running" (measured 2026-12-13 on a real Twitch Go-Live start whose 1440p60 HEVC rendition the driver
	 * refused at create with NV_ENC_ERR_INVALID_PARAM: the GUI idle, the log refusing, and the session's
	 * three video and one audio encoder objects held until OBS was closed).
	 *
	 * Close the entry the way the refusal inside SetupStreaming closes its own connection (the
	 * primaryRefused branch), and end the session's ownership of what this start built: the prepared flag
	 * and the cached ladder go exactly as StopStreaming() leaves them, because the session is over and its
	 * next start has to ask the provider with the card as it now stands (AGENTS 9.14). The session object
	 * itself keeps its own owner - PrepareStreaming() discards the leftovers of a start that never emitted
	 * its stop signal, and ~MultitrackVideoOutput returns the pool leases - so nothing here duplicates a
	 * teardown whose ordering that code already guarantees. */
	auto abandon_stream_start = [this](const char *stage) {
		StreamDestinationRuntime *runtime = CurrentRuntime();
		if (!runtime)
			return;

		const char *previous = runtime->stateName();
		const bool was_running = runtime->isRunning();

		runtime->state = StreamDestinationRuntime::State::Stopped;
		runtime->output = nullptr;
		runtime->service = nullptr;
		runtime->encoderGroupId.clear();
		runtime->reconnectAttempt = 0;
		runtime->restartPending = false;
		runtime->multitrackActive = false;
		runtime->multitrackPrepared = false;
		runtime->multitrackDocumentJson.clear();
		if (!outputHandler->lastError.empty())
			runtime->failureReason = outputHandler->lastError;

		if (was_running) {
			blog(LOG_INFO,
			     "streaming destination '%s' never came up: %s, entry closed after %s (%zu of %zu enabled "
			     "destinations up)",
			     runtime->name.c_str(), stage, previous, LiveDestinationCount(), EnabledDestinationCount());
		}
		PushStreamConnections();
	};

	/* The continuation of the multitrack fan-out, CAPTURED BY VALUE. SetupStreaming hands this std::function
	 * to the prepare callbacks and StartStreaming() then returns (it only stores the future in
	 * setupStreamingGuard): with a provider to ask, the continuation runs later, from the GUI event loop, after
	 * this frame is gone - a [&] capture then reads the abandoned-lambda reference off a dead stack and the call
	 * lands in CurrentRuntime with a garbage `this` (crash c0000005 2026-12-17 05-49-10, hit by t100 once the
	 * ladder retries widened the async window from milliseconds to seconds; closeEvent's wait-for-guard does not
	 * cover it, because the crash needs no dying window - only a dead frame). Everything the body touches is a
	 * member or the by-value abandon_stream_start; the local it also named, `service`, is the member. */
	auto finish_stream_setup = [this, abandon_stream_start](bool setupStreamingResult) {
		if (!setupStreamingResult) {
			abandon_stream_start("the session setup was refused");
			DisplayStreamStartError();
			return;
		}

		/* A Stop the user clicked while this setup still waited on a provider request is the last word
		 * on this session (Q42): it stopped connections that had never started, so no stop signal will
		 * ever arrive to report it down, and answering that Stop by starting now would put a stream on
		 * the wire the person at the window already cancelled - and relight the taskbar dot the Stop had
		 * just cleared (the user report of 2026-12-17; t100-stop-during-prepare.ps1 gates the drop and
		 * the absence of any publish). The prepared session tears down the way the start-failure path
		 * above already tears down: abandon closes the entry, and ~MultitrackVideoOutput returns the pool
		 * leases (AGENTS 9.16). No dialog: this is not a failure the user did not ask for. */
		if (streamStopRequested) {
			blog(LOG_WARNING,
			     "streaming start dropped: a Stop landed while this session was still preparing");
			abandon_stream_start("the Stop the user requested during the prepare");
			emit StreamingStopped();
			if (sysTrayStream) {
				sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
				sysTrayStream->setEnabled(true);
			}
			return;
		}

		OnEvent(OBS_FRONTEND_EVENT_STREAMING_STARTING);

		SaveProject();

		emit StreamingStarting(autoStartBroadcast);

		if (sysTrayStream)
			sysTrayStream->setText("Basic.Main.Connecting");

		if (!outputHandler->StartStreaming(service)) {
			abandon_stream_start("the connection did not start");
			DisplayStreamStartError();
			return;
		}

		if (StreamDestinationRuntime *runtime = CurrentRuntime()) {
			if (outputHandler->PrimaryRefused()) {
				/* The first destination's connection was refused at setup: it has no output to point at,
				 * and marking it Connecting would keep a dead connection counted as part of the session. */
				runtime->state = StreamDestinationRuntime::State::Stopped;
			} else {
				runtime->state = StreamDestinationRuntime::State::Connecting;
				/* The first destination is served by the handler's own output (Q42); its runtime entry keeps
				 * a reference to it so that the per-destination widgets - and the per-destination stop,
				 * restart and kill - can reach the connection instead of only the extra ones. The service is not
				 * assigned here any more: the handler recorded the destination's own service when it resolved it,
				 * and putting the profile service back would make the entry disagree with the connection. */
				runtime->output = outputHandler->StreamingOutput();
			}
			PushStreamConnections();
		}

		if (autoStartBroadcast) {
			emit BroadcastStreamStarted(autoStopBroadcast);
			broadcastActive = true;
		}

		bool recordWhenStreaming =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
		if (recordWhenStreaming)
			StartRecording();

		bool replayBufferWhileStreaming =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
		if (replayBufferWhileStreaming)
			StartReplayBuffer();

#ifdef YOUTUBE_ENABLED
		if (!autoStartBroadcast)
			OBSBasic::ShowYouTubeAutoStartWarning();
#endif
	};

	/* The first number to look at when a stream is congested. Logged per destination because where the
	 * value comes from depends on the profile mode and on whether the destination has its own video
	 * tracks, and that is not visible from the number alone. */
	for (const auto &destination : streamingDestinations.destinations()) {
		if (!destination.enabled)
			continue;
		const auto bandwidth = streamingDestinations.bitrateFor(destination.id);
		blog(LOG_INFO, "streaming destination '%s' will upload %lld kbps (video %lld, audio %lld)",
		     destination.name.c_str(), bandwidth.videoKbps + bandwidth.audioKbps, bandwidth.videoKbps,
		     bandwidth.audioKbps);
	}

	setupStreamingGuard = outputHandler->SetupStreaming(service, finish_stream_setup);
}

/* A stop is the user's last word about every connection of the session (Q42). An entry the prepare
 * phase left at Preparing - the ladder request in flight, a prepare refused before its connection
 * existed, a restart abandoned mid-fetch - has no output to stop and emits no stop signal, so counted
 * as a running connection it holds the session down forever: OBSBasic::StreamingStop()'s per-
 * destination guard returns early while any entry runs, and with it the session-down block never
 * reaches OnDeactivate() - which is the shape of the red taskbar dot that survived the Stop the user
 * reported on 2026-12-17. The restart continuation guards on this very state (AdvancedOutput.cpp), so
 * retiring it also cancels the late connection cleanly. */
void OBSBasic::RetirePreparingDestinations(const char *cause)
{
	size_t retired = 0;
	for (auto &runtime : streamRuntimes) {
		if (runtime.state != StreamDestinationRuntime::State::Preparing)
			continue;
		runtime.state = StreamDestinationRuntime::State::Stopped;
		runtime.output = nullptr;
		runtime.service = nullptr;
		runtime.encoderGroupId.clear();
		++retired;
	}
	if (retired)
		blog(LOG_INFO,
		     "streaming session: %zu destination(s) still preparing were retired by %s - they had no connection to bring down, and a counted one holds the session and its indicators open for a connection that cannot report",
		     retired, cause);
}

/* The footer of a ladder request (the one home for the line; AGENTS 9.1: one reader, one writer).
 * The retry sits behind four provider requests of up to five seconds each, so "Start is spinning"
 * needs its sentence before the connection is refused: the status bar's own message row, the same
 * channel the per-connection reconnect notes use. Called from the GUI thread - the prepare's worker
 * queues through QMetaObject (MultitrackVideoOutput.cpp), and the prepare's answer already runs
 * here (BasicOutputHandler.cpp). */
void OBSBasic::NoteLadderFetchRetry(const QString &destination, int retry, int retries)
{
	if (!ui || !ui->statusbar)
		return;
	const QString text = QTStr("Basic.StatusBar.LadderFetchRetry").arg(destination).arg(retry).arg(retries);
	blog(LOG_INFO, "status bar: %s", text.toUtf8().constData());
	ui->statusbar->showMessage(text);
}

void OBSBasic::NoteLadderFetchRefused(const QString &destination)
{
	if (!ui || !ui->statusbar)
		return;
	const QString text = QTStr("Basic.StatusBar.LadderFetchRefused").arg(destination);
	blog(LOG_INFO, "status bar: %s", text.toUtf8().constData());
	/* Timed, not persistent: the refusal outlives the moment, but a message left over from a
	 * connection the user has since restarted would be a lie - the card keeps the reason (S0),
	 * the log keeps the sentences, the bar is the notice. */
	ui->statusbar->showMessage(text, 20000);
}

void OBSBasic::ClearLadderFetchNote()
{
	if (!ui || !ui->statusbar)
		return;
	ui->statusbar->clearMessage();
}

void OBSBasic::StopStreaming()
{
	SaveProject();

	/* The user's last word (Q42), recorded before anything else so the in-flight setup continuation
	 * reads it (finish_stream_setup) and the prepare-phase Stop drops instead of late-starting. */
	streamStopRequested = true;

	/* The user's Stop is the last word about every connection (Q42): entries the prepare phase
	 * still holds at Preparing have no output to stop and will emit no stop signal, and counted as
	 * running they would hold the session - and the taskbar dot, the tray icon and the profile
	 * menu - open forever (measured 2026-12-17: a session stopped while its ladder fetch was in
	 * flight kept the red taskbar icon on). */
	RetirePreparingDestinations("the user's Stop");

	if (outputHandler->StreamingActive())
		outputHandler->StopStreaming(streamingStopping);

	// special case: force reset broadcast state if
	// no autostart and no autostop selected
	if (!autoStartBroadcast && !broadcastActive) {
		broadcastActive = false;
		autoStartBroadcast = true;
		autoStopBroadcast = true;
		broadcastReady = false;
	}

	if (autoStopBroadcast) {
		broadcastActive = false;
		broadcastReady = false;
	}

	emit BroadcastStreamReady(broadcastReady);

	OnDeactivate();

	bool recordWhenStreaming = config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
	bool keepRecordingWhenStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops");
	if (recordWhenStreaming && !keepRecordingWhenStreamStops)
		StopRecording();

	bool replayBufferWhileStreaming =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
	bool keepReplayBufferStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops");
	if (replayBufferWhileStreaming && !keepReplayBufferStreamStops)
		StopReplayBuffer();
}

void OBSBasic::ForceStopStreaming()
{
	SaveProject();

	/* The same last word as the ordinary Stop (see above). */
	streamStopRequested = true;

	/* The same retirement as the ordinary Stop: the force path is taken when the graceful one did
	 * not drain the session, and a phantom Preparing entry is exactly the shape that produces. */
	RetirePreparingDestinations("the forced Stop");

	if (outputHandler->StreamingActive())
		outputHandler->StopStreaming(true);

	// special case: force reset broadcast state if
	// no autostart and no autostop selected
	if (!autoStartBroadcast && !broadcastActive) {
		broadcastActive = false;
		autoStartBroadcast = true;
		autoStopBroadcast = true;
		broadcastReady = false;
	}

	if (autoStopBroadcast) {
		broadcastActive = false;
		broadcastReady = false;
	}

	emit BroadcastStreamReady(broadcastReady);

	OnDeactivate();

	bool recordWhenStreaming = config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
	bool keepRecordingWhenStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops");
	if (recordWhenStreaming && !keepRecordingWhenStreamStops)
		StopRecording();

	bool replayBufferWhileStreaming =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
	bool keepReplayBufferStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops");
	if (replayBufferWhileStreaming && !keepReplayBufferStreamStops)
		StopReplayBuffer();
}

void OBSBasic::KillDestinationUngracefully(std::string id)
{
	StreamDestinationRuntime *primary = PrimaryRuntime();
	StreamDestinationRuntime *runtime = id.empty() ? primary : RuntimeForId(id);
	if (!runtime) {
		blog(LOG_WARNING, "KillDestinationUngracefully: no runtime entry for destination '%s'", id.c_str());
		return;
	}

	/* An extra destination holds its own output through its runtime entry (slice 2b); the first destination
	 * is served by the output handler's stream output (Q42). A destination that has no connection of its own
	 * has no socket to reset. */
	const bool primaryRuntime = (runtime == primary);
	if (!runtime->output && !primaryRuntime) {
		blog(LOG_INFO, "streaming destination '%s' has no connection of its own to kill",
		     runtime->name.c_str());
		return;
	}

	OBSOutputAutoRelease output = runtime->output ? OBSOutputAutoRelease(obs_output_get_ref(runtime->output))
						      : outputHandler->StreamingOutput();
	if (!output) {
		blog(LOG_WARNING, "KillDestinationUngracefully: nothing to abort for destination '%s'",
		     runtime->name.c_str());
		return;
	}

	runtime->killRequested = true;
	blog(LOG_WARNING, "Killing streaming destination '%s' ungracefully (simulated crash)", runtime->name.c_str());

	// Abruptly kill the RTMP session of this one destination (RST close, no end-of-stream data). Its own
	// "stop" signal settles the destination, and the session goes down with the last of its connections
	// (Q13) - nothing session-level happens here.
	const bool abortable = obs_output_active(output);
	obs_output_abort_stream(output);

	/* obs_output_abort_stream only reaches an output that is already uploading or mid-reconnect (its
	 * active() test covers both). A destination stuck in a handshake - the case a kill is most often asked
	 * for - is neither, so it has to be pulled down the way a stop during connect does it. */
	if (!abortable) {
		blog(LOG_INFO, "streaming destination '%s' was still connecting, force-stopping it instead",
		     runtime->name.c_str());
		obs_output_force_stop(output);
	}
}

/* Per-destination actions for the widgets that show the session (the stats window rows, and later the
 * hotkeys): one connection stopped on its own, one brought back, and the snapshot both of them render. */
void OBSBasic::StopDestination(std::string id, bool force)
{
	if (!outputHandler)
		return;

	StreamDestinationRuntime *runtime = id.empty() ? PrimaryRuntime() : RuntimeForId(id);
	if (!runtime) {
		blog(LOG_WARNING, "StopDestination: no runtime entry for destination '%s'", id.c_str());
		return;
	}

	blog(LOG_INFO, "stopping the connection of streaming destination '%s'%s", runtime->name.c_str(),
	     force ? " (forced)" : "");

	/* Counting as still running until its own stop signal arrives is what keeps the session alive while the
	 * other connections are up (Q13) - the transition is reported by the signal, not here. */
	runtime->state = StreamDestinationRuntime::State::Stopping;
	/* The user's stop of this connection outranks a restart requested earlier for it. */
	runtime->restartPending = false;
	outputHandler->StopDestination(runtime->id, force);
	PushStreamConnections();
}

bool OBSBasic::RestartDestination(const std::string &id)
{
	StreamDestinationRuntime *runtime = id.empty() ? PrimaryRuntime() : RuntimeForId(id);
	if (!runtime) {
		blog(LOG_WARNING, "RestartDestination: no runtime entry for destination '%s'", id.c_str());
		return false;
	}
	if (!runtime->enabled) {
		blog(LOG_INFO, "streaming destination '%s' is disabled, so it does not get a connection back",
		     runtime->name.c_str());
		return false;
	}
	if (!outputHandler || !outputHandler->StreamingActive()) {
		/* Nothing of the session is left to attach to: starting again means starting a session, which is
		 * the normal StartStreaming path with all of its encoder setup. */
		blog(LOG_INFO, "streaming destination '%s' cannot be restarted on its own: the session has ended",
		     runtime->name.c_str());
		return false;
	}

	/* The connection is up, so restarting it means taking it down first: the output's stop is
	 * asynchronous, and the start belongs to that stop's signal (ServePendingDestinationRestart), which
	 * is also the point where this destination's share of its encoder group has been released - a start
	 * issued here would re-join the group while its old consumer is still counted. A restart that
	 * arrives while a stop is already in flight is served by that same stop: nothing to request again. */
	if (runtime->isRunning()) {
		/* StopDestination() clears restartPending on purpose - a stop the user asked for outranks a
		 * restart requested earlier - so the flag is set only after the stop has been requested: setting
		 * it before is what made this restart a no-op (the stop half ate its own request, and the stop
		 * signal then found nothing to serve). A destination already Stopping is served by that stop, so
		 * there is nothing to request here at all. */
		if (runtime->state != StreamDestinationRuntime::State::Stopping) {
			blog(LOG_INFO,
			     "restarting the connection of streaming destination '%s': its stop first, "
			     "the start follows when that stop lands",
			     runtime->name.c_str());
			StopDestination(runtime->id, false);
		} else {
			blog(LOG_INFO,
			     "restarting the connection of streaming destination '%s' behind the stop "
			     "already in flight",
			     runtime->name.c_str());
		}
		runtime->restartPending = true;
		PushStreamConnections();
		return true;
	}

	const bool started = outputHandler->StartDestination(runtime->id);
	PushStreamConnections();
	return started;
}

/* The start half of a restart that was asked for while the connection was up. Runs on the GUI thread, from
 * the stop signal of the connection that has come down, after its share of the encoder group was released:
 * the start re-reads the destination's settings, which is what a restart is for. */
void OBSBasic::ServePendingDestinationRestart(std::string_view id)
{
	StreamDestinationRuntime *runtime = RuntimeForId(id);
	if (!runtime || !runtime->restartPending)
		return;
	runtime->restartPending = false;

	if (!outputHandler || !outputHandler->StreamingActive()) {
		blog(LOG_INFO,
		     "streaming destination '%s' does not get its restart: the session ended with the "
		     "connection the restart was asked for",
		     runtime->name.c_str());
		PushStreamConnections();
		return;
	}

	blog(LOG_INFO, "serving the restart of streaming destination '%s' now that its stop has landed",
	     runtime->name.c_str());
	outputHandler->StartDestination(runtime->id);
	PushStreamConnections();
}

std::vector<OBSBasic::StreamSessionEntry> OBSBasic::StreamSessionSnapshot(bool includeStopped) const
{
	std::vector<StreamSessionEntry> entries;
	const bool sessionLive = outputHandler && outputHandler->StreamingActive();

	for (const auto &runtime : streamRuntimes) {
		if (!runtime.enabled)
			continue;

		const bool running = runtime.isRunning();
		/* A destination that is not part of a live session has nothing to show: after the session ended,
		 * the entries stay in the list to remember their configuration, not to be reported as down. */
		if (!running && !(includeStopped && sessionLive))
			continue;

		StreamSessionEntry entry;
		entry.id = runtime.id;
		entry.name = runtime.name;
		entry.output = runtime.output;
		entry.state = runtime.state;
		entry.reconnectAttempt = runtime.reconnectAttempt;
		entry.reconnecting = runtime.output ? obs_output_reconnecting(runtime.output) : false;
		entry.stopped = !running;
		entry.encoderName = runtime.encoderName;
		entry.appliedKbps = runtime.appliedKbps;
		entry.failureReason = runtime.failureReason;
		entries.push_back(std::move(entry));
	}

	return entries;
}

void OBSBasic::KillStreamingUngracefully()
{
	if (!outputHandler->StreamingActive())
		return;

	blog(LOG_INFO,
	     "Force-killing the streaming session ungracefully (simulated crash): %zu connection(s) of %zu enabled destinations",
	     RunningDestinationCount(), EnabledDestinationCount());

	// Make sure automatic restart does not bring the stream back up
	for (auto &runtime : streamRuntimes) {
		if (runtime.multitrackActive && runtime.multitrackSession)
			runtime.multitrackSession->SetRestartOnError(false);
	}

	/* Killing the session means killing each of its connections separately: every one of them gets its own
	 * abort and its own OBS_OUTPUT_KILLED marker, so a killed connection is never mistaken for a dropped
	 * one. The ids are collected first because aborting an output can report its stop right away, which
	 * moves runtime entries to "stopped" while this loop is still running. */
	std::vector<std::string> ids;
	ids.reserve(streamRuntimes.size());
	for (const auto &runtime : streamRuntimes) {
		if (runtime.isRunning())
			ids.push_back(runtime.id);
	}

	for (const auto &id : ids)
		KillDestinationUngracefully(id);

	/* Outputs that cannot abort themselves (an output type without an abort implementation) still have to
	 * go down with the session; a second stop of an output that is already down does nothing. */
	outputHandler->StopExtraDestinations(true);
}

void OBSBasic::StreamDelayStarting(int sec)
{
	emit StreamingStarted(true);

	if (StreamDestinationRuntime *runtime = CurrentRuntime())
		runtime->state = StreamDestinationRuntime::State::DelayStarting;

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StopStreaming"));
		sysTrayStream->setEnabled(true);
	}

	ui->statusbar->StreamDelayStarting(sec);

	OnActivate();
}

void OBSBasic::StreamDelayStopping(int sec)
{
	emit StreamingStopped(true);

	if (StreamDestinationRuntime *runtime = CurrentRuntime())
		runtime->state = StreamDestinationRuntime::State::DelayStopping;

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	ui->statusbar->StreamDelayStopping(sec);

	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPING);
}

void OBSBasic::StreamingStart()
{
	emit StreamingStarted();

	if (StreamDestinationRuntime *runtime = CurrentRuntime()) {
		runtime->state = StreamDestinationRuntime::State::Live;
		runtime->output = outputHandler->StreamingOutput();
		runtime->failureReason.clear();
		blog(LOG_INFO, "Streaming destination '%s' is live (%zu of %zu enabled destinations up)",
		     runtime->name.c_str(), LiveDestinationCount(), EnabledDestinationCount());
		if (!runtime->encoderName.empty())
			blog(LOG_INFO, "streaming destination '%s': encoder '%s', applied bitrate %lld kb/s",
			     runtime->name.c_str(), runtime->encoderName.c_str(), runtime->appliedKbps);
	}
	OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
	ui->statusbar->StreamStarted(output);

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StopStreaming"));
		sysTrayStream->setEnabled(true);
	}

#ifdef YOUTUBE_ENABLED
	if (!autoStartBroadcast) {
		// get a current stream key
		obs_service_t *service_obj = GetService();
		OBSDataAutoRelease settings = obs_service_get_settings(service_obj);
		std::string key = obs_data_get_string(settings, "stream_id");
		if (!key.empty() && !youtubeStreamCheckThread) {
			youtubeStreamCheckThread = CreateQThread([this, key] { YoutubeStreamCheck(key); });
			youtubeStreamCheckThread->setObjectName("YouTubeStreamCheckThread");
			youtubeStreamCheckThread->start();
		}
	}
#endif

	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STARTED);

	OnActivate();

#ifdef YOUTUBE_ENABLED
	if (YouTubeAppDock::IsYTServiceSelected())
		youtubeAppDock->IngestionStarted();
#endif

	/* The pair reports the session, so the session telling everyone it is up is the moment to say what it
	 * runs: which picture each live connection carries is decided by the definitions and the runtime state,
	 * and the buttons must be true the instant the bar is usable rather than after the first click. */
	RefreshConfigOverrideControls();

	blog(LOG_INFO, STREAMING_START);
}

void OBSBasic::StreamStopping()
{
	emit StreamingStopping();

	if (StreamDestinationRuntime *runtime = CurrentRuntime())
		runtime->state = StreamDestinationRuntime::State::Stopping;

	if (sysTrayStream)
		sysTrayStream->setText(QTStr("Basic.Main.StoppingStreaming"));

	streamingStopping = true;
	/* A Stop is the user's last word about the session: a start deferred during an earlier stop must not
	 * survive it. This signal fires on every way the session comes down - the Stop button, the force stop,
	 * the ungraceful kill, a quit - so it also covers OBS closing with a deferred request pending. */
	pendingStreamStart = false;
	/* Same rule for a per-destination restart that is waiting for its stop: the session is going down, so
	 * no destination is to be brought back by a request made before the Stop. */
	for (StreamDestinationRuntime &rt : streamRuntimes)
		rt.restartPending = false;

	/* Same reason as the start: the bar is about to lose its connections, and a pair that still claims a
	 * live destination runs the override after the last one came down is a widget lying about state. */
	RefreshConfigOverrideControls();

	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPING);
}

void OBSBasic::StreamingStop(int code, QString last_error)
{
	/* Q13: the session is the set of connections of the session, not its first one. A connection going
	 * down while another is still up is a per-destination failure and must not touch anything that
	 * describes the session; the session comes down with the last connection, which is decided below by
	 * asking the output handler what it still has running. Remembering whether the user asked for the stop
	 * keeps a stop of the whole session from producing failure dialogs for the connections that were
	 * already dropping when it was pressed. */
	const bool userRequestedStop = streamingStopping;

	/* The first connection's share of its encoder group goes with it: a group whose last consumer was the
	 * primary is destroyed now, while the session - and any group the extras still consume - lives on. */
	if (const StreamDestinationRuntime *primary = PrimaryRuntime()) {
		outputHandler->ReleaseSharedGroupConsumer(primary->id);
		/* The group is free again, so this is the point where a restart asked for while this connection
		 * was up may bring it back. */
		ServePendingDestinationRestart(primary->id);
	}

	const char *errorDescription = "";
	DStr errorMessage;
	bool use_last_error = false;
	bool encode_error = false;
	bool should_reconnect = false;

	// An ungraceful kill requested via the skull button must behave exactly like clicking "Stop Streaming":
	// no error dialog, no reconnect handling -- just a clean stop.
	// The marker string is written by plugins/obs-outputs' abort path (see rtmp_stream_abort), so a stop
	// event carrying it is one of ours even if this destination's request flag was consumed elsewhere. The
	// flag is per destination: a killed connection never silences the failure report of another one.
	StreamDestinationRuntime *killedRuntime = CurrentRuntime();
	const bool ungracefulKill = last_error.contains(QStringLiteral("Stream killed ungracefully")) ||
				    (killedRuntime && killedRuntime->killRequested);
	if (ungracefulKill) {
		if (killedRuntime)
			killedRuntime->killRequested = false;
		code = OBS_OUTPUT_SUCCESS;
	}

	/* Ignore stream key error for a multitrack-video session while its internal reconnect handling is
	 * active - per destination, on the connection this stop is about. */
	if (code == OBS_OUTPUT_INVALID_STREAM && killedRuntime && killedRuntime->multitrackActive &&
	    killedRuntime->multitrackSession && killedRuntime->multitrackSession->RestartOnError()) {
		code = OBS_OUTPUT_SUCCESS;
		should_reconnect = true;
	}

	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
		errorDescription = Str("Output.ConnectFail.BadPath");
		break;

	case OBS_OUTPUT_CONNECT_FAILED:
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.ConnectFailed");
		break;

	case OBS_OUTPUT_INVALID_STREAM:
		errorDescription = Str("Output.ConnectFail.InvalidStream");
		break;

	case OBS_OUTPUT_ENCODE_ERROR:
		encode_error = true;
		break;

	case OBS_OUTPUT_HDR_DISABLED:
		errorDescription = Str("Output.ConnectFail.HdrDisabled");
		break;

	default:
	case OBS_OUTPUT_ERROR:
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.Error");
		break;

	case OBS_OUTPUT_DISCONNECTED:
		/* doesn't happen if output is set to reconnect.  note that
		 * reconnects are handled in the output, not in the UI */
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.Disconnected");
	}

	if (use_last_error && !last_error.isEmpty())
		dstr_printf(errorMessage, "%s\n\n%s", errorDescription, QT_TO_UTF8(last_error));
	else
		dstr_copy(errorMessage, errorDescription);

	/* The destination this signal belongs to. An entry that is already stopped is skipped, which is what
	 * keeps the last extra destination - routed through this same function - from re-logging the first one.
	 * Declared outside the if, because the failure report further down has to know which connection this
	 * particular signal was about. */
	StreamDestinationRuntime *runtime = CurrentRuntime();
	const bool stopped_here = runtime && runtime->state != StreamDestinationRuntime::State::Stopped;
	if (stopped_here) {
		const char *previousState = runtime->stateName();
		runtime->state = StreamDestinationRuntime::State::Stopped;
		runtime->output = nullptr;
		runtime->service = nullptr;
		runtime->encoderGroupId.clear();
		/* S0: why this connection went down, in the words the card shows. The encode-error code is the
		 * shape a hardware encoder's refusal takes: a multitrack rendition dies at its first frame when
		 * the adapter's concurrent-session cap is used up, the output reports an encode error, and the
		 * destination sat at "stopped" with no sentence beside it - measured 2026-11-23, three Twitch
		 * cards asked for 15 encode sessions on an adapter that grants 12, the third died at
		 * NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY, and the UI's answer was a state number. The counts are in
		 * the fan-out's budget line; the card carries the conclusion. */
		if (encode_error)
			runtime->failureReason = QT_TO_UTF8(QTStr("Basic.Streaming.FailureReason.EncodeError"));
		else if (!ungracefulKill && code != OBS_OUTPUT_SUCCESS)
			runtime->failureReason =
				QString::fromUtf8(static_cast<const char *>(errorMessage)).toUtf8().constData();
		if (should_reconnect)
			runtime->reconnectAttempt++;
		else
			runtime->reconnectAttempt = 0;
		blog(LOG_INFO, "Streaming destination '%s' stopped after %s (%zu of %zu enabled destinations up)",
		     runtime->name.c_str(), previousState, LiveDestinationCount(), EnabledDestinationCount());
	}

	/* The bar shows the session, so it has to learn about this connection going down even when the session
	 * itself continues. */
	PushStreamConnections();

	/* Q13 (b): one connection going down does not end the session while other destinations of the session
	 * are still up. Nothing that describes the session as a whole may change here - not the status bar,
	 * not the tray entry, not the frontend/websocket event, and not the recording or replay-buffer
	 * coupling. They all follow the session, which ends with the last connection. A destination that is
	 * still working on its handshake counts as a connection of the session even though libobs does not
	 * call its output active yet, which is what the runtime count is for.
	 *
	 * The runtime count decides this alone - outputHandler->StreamingActive() must not be part of the test.
	 * When a connection's stop signal reaches this handler, libobs still flags that very output as active:
	 * measured on the multi-destination path, the primary output's active flag clears about 0.35 s after
	 * its own stop signal has already been handled here. Asking the handler whether the session is still
	 * running therefore answers with the connection that is ending right now, the session never comes down
	 * with its last connection, and the block below - the status bar, the tray entry, streamingStopping,
	 * OBS_FRONTEND_EVENT_STREAMING_STOPPED, OnDeactivate() and the log separator - is skipped. The runtimes
	 * are the session's own record and are current at this point: this connection was set to Stopped above. */
	const size_t stillRunning = RunningDestinationCount();
	if (stillRunning > 0) {
		blog(LOG_INFO,
		     "streaming session continues after a destination went down: %zu of %zu enabled destinations still attempting or uploading",
		     stillRunning, EnabledDestinationCount());
		/* Q13 (ii): the session goes on, so this is reported as a message rather than a dialog - and a
		 * drop that leaves the session running has to be reported, or the user only notices it when a
		 * connection they expected to be live never shows up. */
		if (stopped_here)
			ReportDestinationFailure(*runtime, code, ungracefulKill, QT_UTF8(errorMessage),
						 encode_error || code == OBS_OUTPUT_HDR_DISABLED);
		return;
	}

	ui->statusbar->StreamStopped();

	emit StreamingStopped();

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	/* An output that never got as far as starting emits no stop signal, so its runtime entry would be
	 * left saying "connecting" after the session is over. Everything that is not live and not already
	 * going down is simply stopped with the session. */
	for (auto &runtime : streamRuntimes) {
		if (runtime.state == StreamDestinationRuntime::State::Preparing ||
		    runtime.state == StreamDestinationRuntime::State::Connecting)
			runtime.state = StreamDestinationRuntime::State::Stopped;
	}

	streamingStopping = false;
	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPED);

	OnDeactivate();

#ifdef YOUTUBE_ENABLED
	if (YouTubeAppDock::IsYTServiceSelected())
		youtubeAppDock->IngestionStopped();
#endif

	blog(LOG_INFO, STREAMING_STOP);

	if (encode_error) {
		QString msg = last_error.isEmpty() ? QTStr("Output.StreamEncodeError.Msg")
						   : QTStr("Output.StreamEncodeError.Msg.LastError").arg(last_error);
		OBSMessageBox::information(this, QTStr("Output.StreamEncodeError.Title"), msg);

	} else if (code != OBS_OUTPUT_SUCCESS && !userRequestedStop && isVisible()) {
		/* Q13 (ii): only a stop that nobody asked for is worth a modal. When the user stopped the
		 * session themselves, connections that were already dropping on the way down must not pop an
		 * error window on top of a stream they just ended. */
		OBSMessageBox::information(this, QTStr("Output.ConnectFail.Title"), QT_UTF8(errorMessage));

	} else if (code != OBS_OUTPUT_SUCCESS && !userRequestedStop && !isVisible()) {
		SysTrayNotify(QT_UTF8(errorDescription), QSystemTrayIcon::Warning);
	}

	// Reset broadcast button state/text
	if (!broadcastActive)
		SetBroadcastFlowEnabled(auth && auth->broadcastFlow());

	/* The session's connections are down, so a Start that landed during the wind-down can go ahead -
	 * through ServeDeferredStreamStart(), not directly: libobs takes the outputs and their encoders down a
	 * little after the stop signal that reaches this handler, and starting inside that window re-attaches
	 * an active encoder (the function says what that costs). Queued, so this stop's own bookkeeping
	 * finishes first. The reconnect branch is the same request for a different reason, and one stop must
	 * not produce two sessions. */
	if (pendingStreamStart) {
		QTimer::singleShot(0, this, [this] { ServeDeferredStreamStart(); });
	} else if (should_reconnect)
		QMetaObject::invokeMethod(this, "StartStreaming", Qt::QueuedConnection);
}

void OBSBasic::ServeDeferredStreamStart()
{
	if (!pendingStreamStart)
		return;

	/* The stop signal that armed this request is emitted before libobs has finished taking the session's
	 * outputs and encoders down: measured on the multi-destination path, a connection's active flag clears
	 * about 0.35 s after its own stop signal has been handled in StreamingStop() - the same lag Q13
	 * documents there. Starting inside that window is not harmless: SetupStreaming() re-attaches the shared
	 * encoders and every call in that path is refused ("Cannot apply a new video_t object while the encoder
	 * is active", "tried to set audio encoder 0 on output \"adv_stream\" while the output is still
	 * active!"), after which the stream output fails to start and the session the user asked for is lost
	 * with an error dialog. So the request is retried on the UI thread by timer - never by sleeping, the UI
	 * thread is what the click came from - and given up on with a warning past the bound: a session that
	 * has not come free in 8 s (above the 6.2 s a held connection was measured at) is something to report,
	 * not something to keep queueing behind. */
	const qint64 waited = QDateTime::currentMSecsSinceEpoch() - pendingStreamStartMs;

	if (outputHandler->StreamingActive() || RunningDestinationCount() > 0) {
		if (waited < deferred_stream_start_bound_ms) {
			QTimer::singleShot(deferred_stream_start_retry_ms, this,
					   [this] { ServeDeferredStreamStart(); });
			return;
		}

		pendingStreamStart = false;
		blog(LOG_WARNING,
		     "the deferred streaming start was dropped: the previous session had not released its encoders within %lld ms",
		     (long long)deferred_stream_start_bound_ms);
		return;
	}

	pendingStreamStart = false;
	blog(LOG_INFO, "serving the streaming start the winding-down session had deferred, after %lld ms",
	     (long long)waited);
	StartStreaming();
}

void OBSBasic::StreamActionTriggered()
{
	if (outputHandler->StreamingActive()) {
		bool confirm = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingStream");

#ifdef YOUTUBE_ENABLED
		if (isVisible() && auth && IsYouTubeService(auth->service()) && autoStopBroadcast) {
			QMessageBox::StandardButton button = OBSMessageBox::question(
				this, QTStr("ConfirmStop.Title"), QTStr("YouTube.Actions.AutoStopStreamingWarning"),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No)
				return;

			confirm = false;
		}
#endif
		if (confirm && isVisible()) {
			QMessageBox::StandardButton button =
				OBSMessageBox::question(this, QTStr("ConfirmStop.Title"), QTStr("ConfirmStop.Text"),
							QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No)
				return;
		}

		StopStreaming();
	} else {
		if (!UIValidation::NoSourcesConfirmation(this))
			return;

		Auth *auth = GetAuth();

		auto action = (auth && auth->external()) ? StreamSettingsAction::ContinueStream
							 : UIValidation::StreamSettingsConfirmation(this, service);
		switch (action) {
		case StreamSettingsAction::ContinueStream:
			break;
		case StreamSettingsAction::OpenSettings:
			on_action_Settings_triggered();
			return;
		case StreamSettingsAction::Cancel:
			return;
		}

		bool confirm = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStartingStream");

		bool bwtest = false;

		if (this->auth) {
			OBSDataAutoRelease settings = obs_service_get_settings(service);
			bwtest = obs_data_get_bool(settings, "bwtest");
			// Disable confirmation if this is going to open broadcast setup
			if (auth && auth->broadcastFlow() && !broadcastReady && !broadcastActive)
				confirm = false;
		}

		if (bwtest && isVisible()) {
			QMessageBox::StandardButton button = OBSMessageBox::question(this, QTStr("ConfirmBWTest.Title"),
										     QTStr("ConfirmBWTest.Text"));

			if (button == QMessageBox::No)
				return;
		} else if (confirm && isVisible()) {
			QMessageBox::StandardButton button =
				OBSMessageBox::question(this, QTStr("ConfirmStart.Title"), QTStr("ConfirmStart.Text"),
							QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No)
				return;
		}

		StartStreaming();
	}
}

bool OBSBasic::StreamingActive()
{
	if (!outputHandler)
		return false;
	return outputHandler->StreamingActive();
}

bool OBSBasic::ApplyMultitrackConfigOverride(const std::string &json, std::string *failure_reason)
{
	const StreamDestinationRuntime *primary = PrimaryRuntime();
	if (!outputHandler || !primary || !primary->multitrackActive || !primary->multitrackSession) {
		if (failure_reason)
			*failure_reason = "no multitrack video stream is active";
		return false;
	}

	return primary->multitrackSession->ApplyConfigOverride(json, failure_reason);
}

/* The two transports, defined with the rest of the machinery below. Declared here because the writer the
 * controls call is the reader of both, and a leaf does not get to decide where its caller sits in the file. */
static bool ApplyLiveShapeToSession(OBSBasic *main, StreamDestinationRuntime &rt, std::string *failure_reason);
static bool ApplyLiveShapeToPlainEncoders(OBSBasic *main, StreamDestinationRuntime &rt, std::string *failure_reason);

/* The one answer to "which picture does this connection run". The session's choice, when the pair made one,
 * outranks the card; otherwise the card's own tick is the author (LiveShapeArmedForDef in EncoderPool is that
 * rule - this only asks it of the definitions the connection actually runs, so a card fed by someone else's
 * encoders never reads as armed). The buttons, the card row, the log line and the future hotkey all ask THIS. */
bool OBSBasic::LiveShapeArmedFor(const StreamDestinationRuntime &runtime)
{
	const std::optional<bool> choice = runtime.liveShapeArmed;

	const StreamingDestinations &destinations = Destinations();
	const EncoderRefs refs = destinations.encoderRefs(runtime.id);
	if (!refs.error.empty() || !refs.present)
		return false;

	const EncoderPool &pool = destinations.encoderPool();
	if (!pool.usable())
		return false;

	/* A Go-Live card names no definition of its own (§9.13): the renditions it uploads are the provider's
	 * rows, and the definitions that own them are the card's ladder rules - the list the create path
	 * reads (BasicOutputHandler -> EncoderPool::ladderOverrides). Asking only the card's own list
	 * answered "no claim" for every ladder connection, so the pair refused a press on a card whose
	 * track row had been ticked and filled: the refusal was true of the list it read and false of the
	 * session it was asked about (measured 2026-12-20). */
	std::vector<std::string> defIds = refs.video;
	if (defIds.empty()) {
		for (const LadderOverrideRule &rule : pool.ladderOverrides(runtime.id, std::nullopt))
			defIds.push_back(rule.defId);
	}

	for (const std::string &defId : defIds) {
		const EncoderDef *def = pool.find(defId);
		if (def && LiveShapeArmedForDef(choice, *def))
			return true;
	}
	return false;
}

bool OBSBasic::SetDestinationLiveShape(const std::string &destId, bool armed, std::string *failure_reason)
{
	StreamDestinationRuntime *runtime = RuntimeForId(destId);
	if (!runtime) {
		if (failure_reason)
			*failure_reason = "the destination is not part of this session";
		return false;
	}

	const std::optional<bool> previous = runtime->liveShapeArmed;
	runtime->liveShapeArmed = armed;

	std::string reason;
	bool ok = true;

	/* Asked of the card before any encoder is touched: a press with an empty override row is a request for a
	 * picture nobody authored, and the answer has to name the row to tick rather than let the buttons stand
	 * there claiming a state nothing runs. */
	if (armed && !LiveShapeArmedFor(*runtime)) {
		reason = "no definition this connection runs claims an override picture - fill the card's "
			 "resolution override row (a size or a frame rate) first";
		ok = false;
	} else if (runtime->isRunning() && runtime->output) {
		ok = (runtime->multitrackActive && runtime->multitrackSession)
			     ? ApplyLiveShapeToSession(this, *runtime, &reason)
			     : ApplyLiveShapeToPlainEncoders(this, *runtime, &reason);
	}

	if (!ok) {
		/* The refusal changes nothing at all - not the encoders, and not the state that asked for it. A
		 * destination left "armed" on a request the engine rejected is the silent-clamp shape this fork
		 * keeps paying for (AGENTS 9.14), and the buttons would lie about it until the next start. */
		runtime->liveShapeArmed = previous;
		blog(LOG_WARNING, "live picture: destination '%s' keeps the %s picture - %s", destId.c_str(),
		     (previous.value_or(false) ? "override" : "normal"), reason.c_str());
		liveShapeNote = QString::fromUtf8(reason.c_str());
		if (failure_reason)
			*failure_reason = reason;
		RefreshConfigOverrideControls();
		return false;
	}

	liveShapeNote.clear();
	if (runtime->isRunning() && runtime->output)
		blog(LOG_INFO, "live picture: destination '%s' now runs the %s picture on its running encoders",
		     destId.c_str(), armed ? "override" : "normal");
	else
		blog(LOG_INFO, "live picture: destination '%s' will run the %s picture when it starts", destId.c_str(),
		     armed ? "override" : "normal");

	RefreshConfigOverrideControls();
	return true;
}

void OBSBasic::SetAllDestinationsLiveShape(bool armed)
{
	std::vector<StreamDestinationRuntime> &runtimes = Runtimes();

	size_t moved = 0;
	size_t refused = 0;
	std::string lastReason;

	for (StreamDestinationRuntime &entry : runtimes) {
		if (!entry.enabled)
			continue;
		std::string reason;
		if (SetDestinationLiveShape(entry.id, armed, &reason)) {
			moved++;
		} else {
			refused++;
			lastReason = std::move(reason);
		}
	}

	/* One press, one session-wide sentence: a pair that moved nothing says why, and a pair that moved some
	 * connections and refused others gives both counts. "It did not work" is nothing to act on; the refused
	 * connection's own line above names the destination and the reason it was refused. */
	if (moved == 0 && refused == 0) {
		blog(LOG_WARNING, "live picture: this session has no enabled destination to arm");
	} else if (refused > 0 && moved == 0) {
		blog(LOG_WARNING, "live picture: no connection took the %s picture - %s", armed ? "override" : "normal",
		     lastReason.c_str());
	} else if (refused > 0) {
		blog(LOG_WARNING, "live picture: %zu connection(s) took the %s picture, %zu refused - %s", moved,
		     armed ? "override" : "normal", refused, lastReason.c_str());
	}

	RefreshConfigOverrideControls();
}

void OBSBasic::OnConfigOverrideModeClicked(int mode)
{
	SetAllDestinationsLiveShape(mode == OBSBasicControls::Override);
}

void OBSBasic::RefreshConfigOverrideControls()
{
	if (!controlsBar)
		return;

	std::vector<StreamDestinationRuntime> &runtimes = Runtimes();

	size_t live = 0;
	size_t armed = 0;
	for (const StreamDestinationRuntime &entry : runtimes) {
		if (!entry.enabled)
			continue;
		if (entry.isLive())
			live++;
		if (LiveShapeArmedFor(entry))
			armed++;
	}

	/* The row is on the bar whether or not something streams: pressing it before the stream is how a person
	 * decides what the NEXT session encodes (and how a hotkey will reach it), so hiding it while idle would
	 * take away the half of its job that needs no connection at all. */
	controlsBar->SetConfigOverrideVisible(true);

	QString note;
	if (!liveShapeNote.isEmpty())
		note = QTStr("Basic.Main.ConfigOverride.Refused").arg(liveShapeNote);
	else if (live == 0)
		note = QTStr("Basic.Main.ConfigOverride.Idle");
	else if (armed == 0)
		note = QTStr("Basic.Main.ConfigOverride.Normal.Running");
	else if (armed < live)
		note = QTStr("Basic.Main.ConfigOverride.Partial")
			       .arg(static_cast<int>(armed))
			       .arg(static_cast<int>(live));
	else
		note = QTStr("Basic.Main.ConfigOverride.Override.Running");

	controlsBar->SetConfigOverrideState(armed > 0, !runtimes.empty(), note);
}

/* ===========================================================================
 * The live picture override - the Normal / Res override pair of the main controls.
 *
 * WHO OWNS WHAT. A destination's two pictures are authored on its definitions (the rescale row and the
 * override row of the card's track table); which one the running session uses is runtime state
 * (StreamDestinationRuntime::liveShapeArmed). A click therefore never writes a profile - it decides, per
 * connection, which of the authored claims the encoders carry. A session that is not up yet keeps the decision
 * for the create path (AdvancedOutput::ResolveDestinationEncoder reads the same flag), which is the same
 * promise the card's tick makes, honoured on both routes.
 *
 * Two transports, one rule set:
 *   - a multitrack-video connection moves through MultitrackVideoOutput::ApplyConfigOverride, which already
 *     owns the live machinery: the staggered resize that keeps NVENC sessions from resetting in the same tick,
 *     the keyframe-boundary divisor that keeps sibling tracks aligned, the live scaler rebind - and the
 *     refusals that make it safe (a rendition other destinations share is not moved, AGENTS 9.16; the colour
 *     trio stays restart-only). Restating the picture in a document is what that function was written for; a
 *     second live-apply path would be a second owner of that keyframe grid.
 *   - a plain connection moves with the same three live primitives, straight to the encoders it runs.
 *     ApplyEncoderShapeSize is NOT reused there: it also writes the color_* settings, a restart-time change the
 *     ladder path deliberately leaves deferred, and pushing it into a running encoder would give the two
 *     transports two different ideas of what "live" covers (AGENTS 9.20).
 *
 * Every refusal is spoken and leaves the state exactly as it was: no half-armed connection, no silent clamp
 * (AGENTS 9.14).
 */

/* The definitions a card runs its video encoders from, in wire order - AGENTS 9.13: the array index IS the track
 * index, so a definition and an encoder slot are paired by position and by nothing else. A card that names none
 * of its own is fed by the profile's shared pair, which no single card may move: that answer is a refusal here,
 * not an empty list the caller has to remember to check. */
static std::vector<std::string> LiveShapeVideoDefs(OBSBasic *main, const StreamDestinationRuntime &rt,
						   std::string *failure_reason)
{
	const EncoderRefs refs = main->Destinations().encoderRefs(rt.id);
	if (!refs.error.empty()) {
		if (failure_reason)
			*failure_reason = "its encoder references cannot be read: " + refs.error;
		return {};
	}
	if (!refs.present || refs.video.empty()) {
		if (failure_reason)
			*failure_reason = "this connection runs on encoders the card does not name of its own, "
					  "so no card can move their picture - give the destination definitions "
					  "first";
		return {};
	}
	return refs.video;
}

/* The picture one slot runs, as the live machinery consumes it, and validated. fromDef/fromLiveDef is the same
 * pair the create path reads, so a click and a session start cannot disagree about what the two buttons mean
 * (AGENTS 9.14: one mechanism per computation). A filter name the encoder table does not know is a refusal that
 * names it - never an entry the apply-side parser throws on, and never a silent drop. */
static bool LiveShapeForSlot(const EncoderDef &def, const std::optional<bool> &sessionChoice,
			     EncoderShapeRequest *shape, std::string *failure_reason)
{
	*shape = LiveShapeArmedForDef(sessionChoice, def) ? EncoderShapeRequest::fromLiveDef(def)
							  : EncoderShapeRequest::fromDef(def);

	if (!shape->scaleType.empty() && !EncoderShapeScaleType(shape->scaleType)) {
		if (failure_reason)
			*failure_reason = "the definition names a filter the encoder cannot use: " + shape->scaleType;
		return false;
	}
	return true;
}

/* The session's ladder, restated with the picture the pair selects.
 *
 * The base is always the document the provider answered with (GetGoLiveConfigJson), never the document the last
 * apply left behind: each button recomputes from the same original, so Normal and Res override are two
 * determinations of one state rather than an undo/redo stack that drifts when a press lands twice.
 *
 * Only the picture fields are written. The codec, the colour trio, the canvas index and the settings object stay
 * the session's own - which is what keeps the apply's own guards meaningful: a changed type is its
 * "deferred until restart" case, a changed identity on a shared rendition is its refusal, and neither is reachable
 * from a button that moves only size, rate and filter. */
static bool BuildLiveShapeDocument(MultitrackVideoOutput &session, const EncoderPool &pool, const std::string &cardId,
				   const std::optional<bool> &sessionChoice, std::string *out_json,
				   std::string *failure_reason)
{
	const auto fail = [failure_reason](const std::string &reason) {
		if (failure_reason)
			*failure_reason = reason;
		return false;
	};

	std::string base = session.GetGoLiveConfigJson();
	if (base.empty())
		base = session.ActiveLadderDocument();
	if (base.empty())
		return fail("this session carries no ladder document to restate");

	nlohmann::json doc;
	try {
		doc = nlohmann::json::parse(base);
	} catch (const nlohmann::json::exception &e) {
		return fail(std::string("the session's ladder document cannot be parsed: ") + e.what());
	}

	if (!doc.is_object() || !doc.contains("encoder_configurations") || !doc["encoder_configurations"].is_array())
		return fail("the session's ladder document carries no video encoder configurations");

	nlohmann::json &videos = doc["encoder_configurations"];

	/* Row-driven, not list-driven. A Go-Live card owns only the renditions its definitions mirror or
	 * override, while the session's document carries every rendition the provider answered with - so the
	 * positional pairing this used to do refused a ladder card outright ("the connection runs 5 video
	 * track(s) while the card names 1 definition(s)") and, where the counts happened to agree, could
	 * write one rendition's picture onto another's row. The match is the create path's own
	 * (`MultitrackVideoMatchLadderRow` -> `ladder_override_for`), so a press and a start cannot
	 * disagree about which definition owns which row, and a row no definition owns keeps the
	 * provider's picture instead of being guessed at (AGENTS 9.14). */
	const std::vector<LadderOverrideRule> rules = pool.ladderOverrides(cardId, sessionChoice);

	size_t moved = 0;
	for (nlohmann::json &entry : videos) {
		const LadderOverrideRule *rule = MultitrackVideoMatchLadderRow(rules, entry);
		if (!rule)
			continue;

		const EncoderDef *def = pool.find(rule->defId);
		if (!def)
			return fail("the encoder definition '" + rule->defId + "' is not in the pool");

		EncoderShapeRequest shape;
		if (!LiveShapeForSlot(*def, sessionChoice, &shape, failure_reason))
			return false;

		if (shape.namesSize()) {
			entry["width"] = shape.width;
			entry["height"] = shape.height;
		}
		if (shape.namesFps())
			entry["framerate"] = {{"numerator", shape.fpsNum}, {"denominator", shape.fpsDen}};
		if (!shape.scaleType.empty())
			entry["gpu_scale_type"] = shape.scaleType;
		++moved;
	}

	/* A restatement that moved no row is a refusal, and it names the row that has to be ticked: the
	 * pair's own claim ("this connection runs the override picture") must not stand on a document
	 * nothing changed (AGENTS 9.14). */
	if (moved == 0)
		return fail("no rendition of this session's ladder is owned by a definition of this card that "
			    "claims an override picture - tick a track row's resolution override and give "
			    "it a size or a frame rate first");

	blog(LOG_INFO,
	     "live picture: restated %zu of %zu ladder row(s) with the %s picture; the rest keep "
	     "the provider's",
	     moved, videos.size(), sessionChoice.value_or(false) ? "override" : "normal");

	*out_json = doc.dump();
	return true;
}

static bool ApplyLiveShapeToSession(OBSBasic *main, StreamDestinationRuntime &rt, std::string *failure_reason)
{
	const auto fail = [failure_reason](const std::string &reason) {
		if (failure_reason)
			*failure_reason = reason;
		return false;
	};

	const EncoderPool &pool = main->Destinations().encoderPool();
	if (!pool.usable())
		return fail("the encoder pool is unusable: " + pool.loadError());

	std::string json;
	if (!BuildLiveShapeDocument(*rt.multitrackSession, pool, rt.id, rt.liveShapeArmed, &json, failure_reason))
		return false;

	/* The apply's own sentence travels on unchanged - a shared rendition naming the restart that would make it
	 * safe, an output that is not active yet, a document it cannot diff - rather than being paraphrased
	 * here, because it names the machinery that refused. */
	std::string reason;
	if (!rt.multitrackSession->ApplyConfigOverride(json, &reason))
		return fail(reason);
	return true;
}

/* The plain transport: the three live-safe primitives, straight to the encoders this connection runs.
 *
 * The size goes through resolveEncoderShape - the read-only half of the same arithmetic the create path runs -
 * so a click cannot produce a size the card never stated. Colour is NOT touched (see the block header). The
 * frame rate is staged at the keyframe boundary for the four plugins that consume a pending divisor and applied
 * at once for the rest: the ladder's rule, repeated here because it is the rule and this path has no ladder to
 * inherit it from. */
static bool ApplyLiveShapeToPlainEncoders(OBSBasic *main, StreamDestinationRuntime &rt, std::string *failure_reason)
{
	const auto fail = [failure_reason](const std::string &reason) {
		if (failure_reason)
			*failure_reason = reason;
		return false;
	};

	/* Every connection runs on the encoders of the definitions its card names (AGENTS 9.13), so there is no
	 * shared-fed connection left to protect from a per-destination picture change: the refusal that stood
	 * here named the state that is retired, and the pool read below is the only precondition left. */
	const EncoderPool &pool = main->Destinations().encoderPool();
	if (!pool.usable())
		return fail("the encoder pool is unusable: " + pool.loadError());

	const std::vector<std::string> videoDefs = LiveShapeVideoDefs(main, rt, failure_reason);
	if (videoDefs.empty())
		return false;

	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return fail("the video mode is not available to divide a frame rate from");

	for (size_t i = 0; i < videoDefs.size(); i++) {
		/* Borrowed, as every obs_output_get_video_encoder2 read in this tree is: the getter stores, it
		 * does not hand over, so releasing what it returns would drop a reference nobody took (§3b). */
		obs_encoder_t *encoder = obs_output_get_video_encoder2(rt.output, i);
		if (!encoder) {
			char line[192];
			snprintf(line, sizeof(line),
				 "the connection does not carry a video encoder in slot %zu, so its picture "
				 "cannot be moved",
				 i + 1);
			return fail(line);
		}

		const EncoderDef *def = pool.find(videoDefs[i]);
		if (!def)
			return fail("the encoder definition '" + videoDefs[i] + "' is not in the pool");

		EncoderShapeRequest shape;
		if (!LiveShapeForSlot(*def, rt.liveShapeArmed, &shape, failure_reason))
			return false;

		const EncoderShapeResolved resolved = resolveEncoderShape(shape, ovi);
		obs_encoder_set_scaled_size(encoder, resolved.scaled() ? resolved.cx : 0,
					    resolved.scaled() ? resolved.cy : 0);

		const std::optional<obs_scale_type> scale = EncoderShapeScaleType(shape.scaleType);
		if (scale)
			obs_encoder_set_gpu_scale_type(encoder, *scale);

		const uint32_t divisor = EncoderShapeFrameRateDivisor(ovi, shape);
		/* The plugin id, not the codec name: the rule this mirrors tests `obs_x264`/`obs_nvenc_...`,
		 * and obs_encoder_get_codec answers "h264"/"hevc"/"av1" - matching on that took the immediate
		 * branch for an x264 encode (measured 2026-12-08, the line printed "(now)"), which resets the
		 * frame-skip counter off the keyframe grid and drifts this track's keyframes from its
		 * siblings. The def carries the id the encoder was created from. */
		const char *type = def->type.c_str();
		const bool boundaryDivisor = strstr(type, "x264") != nullptr || strstr(type, "x265") != nullptr ||
					     strstr(type, "qsv11") != nullptr || strstr(type, "nvenc") != nullptr;

		if (boundaryDivisor) {
			obs_encoder_set_pending_frame_rate_divisor(encoder, divisor);
		} else if (!obs_encoder_update_frame_rate_divisor(encoder, divisor)) {
			char line[192];
			snprintf(line, sizeof(line),
				 "%s could not take the new frame rate; its old rate stays active until the "
				 "connection restarts",
				 obs_encoder_get_name(encoder));
			return fail(line);
		}

		/* What the press asked this encoder for, in one line: the size, the filter, the divisor, and
		 * whether the rate waits for the keyframe grid. A request that is not spoken is a request nobody
		 * can set against the wire (AGENTS 9.14) - and the wire is what the gate reads. */
		const std::string sizeText = resolved.scaled()
						     ? std::to_string(resolved.cx) + "x" + std::to_string(resolved.cy)
						     : "the canvas";
		blog(LOG_INFO, "live picture: encoder '%s' takes %s, filter %s, frame-rate divisor %u (%s)",
		     obs_encoder_get_name(encoder), sizeText.c_str(),
		     shape.scaleType.empty() ? "the encoder's own" : shape.scaleType.c_str(), divisor,
		     boundaryDivisor ? "at the next keyframe" : "now");
	}

	return true;
}

void OBSBasic::SetMultitrackDebugOverlay(bool enabled, int corner, int size)
{
	if (const StreamDestinationRuntime *primary = PrimaryRuntime()) {
		if (primary->multitrackSession)
			primary->multitrackSession->SetDebugOverlay(enabled, corner, size);
	}
}

extern std::string DeserializeConfigText(const char *value);
