#pragma once

#include <QByteArray>
#include <QtGlobal>

/* The one reading of the no-focus switch, shared by the two sites that arm it: the main window
 * (OBSBasic::OBSInit) and the Settings dialog (OBSBasicSettings' constructor).
 *
 * The harness arms it for every launch it drives - pg_start_obs exports OBS_PREGATE_NOFOCUS - and the documented
 * human escape hatch is the value "0" (the runner's own rule: `0`, `off`, `no` drop the variable before the
 * launch, test/pre-gate/lib/pregate.ps1). The app must read that **value** with the same rule, not merely the
 * presence of the variable: a review session launched straight at the executable (AGENTS 2a, R mode) carries the
 * variable itself, and "is set" armed LockSetForegroundWindow and the focus-yield filter on a window a person at
 * the desk was trying to click (measured 2026-11-23: OBS_PREGATE_NOFOCUS=0 in the child logged both
 * `pregate: no-focus` lines and the desktop felt locked).
 *
 * So: unset = off, "0"/"off"/"no" = off, anything else = armed. A suite run stays armed because the runner
 * exports "1", and t44-quiet-desktop demands the log line, so a run that lost the lock cannot pass it. */
inline bool pregateNoFocusArmed()
{
	if (!qEnvironmentVariableIsSet("OBS_PREGATE_NOFOCUS"))
		return false;

	const QByteArray value = qgetenv("OBS_PREGATE_NOFOCUS").toLower();
	return !(value == "0" || value == "off" || value == "no");
}
