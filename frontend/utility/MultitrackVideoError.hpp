#pragma once

#include <QString>
#include <QRegularExpression>

#include <string>

struct MultitrackVideoError {
	static MultitrackVideoError critical(QString error);
	static MultitrackVideoError warning(QString error);
	static MultitrackVideoError cancel();

	enum struct Type {
		Critical,
		Warning,
		Cancel,
	};

	const Type type;
	const QString error;
};

/* The plain-text form of an error's message, for blog() and nothing else.
 *
 * The FailedToStartStream.* locale strings are rich text written for the stream-start failure dialog:
 * FailedToStartStream.ConfigRequestFailed carries a literal "<br><br>" between the URL and the HTTP
 * error. The dialog and the card's reason label render that markup (a QLabel with rich text detects it),
 * but the per-destination refusal path hands the same string to blog() - a plain-text log the gates
 * grep - so the tags printed into the session log of 2026-12-16:
 * "streaming destination 'twitch' not prepared as a multitrack-video session: Could not fetch config
 *  from https://ingest.twitch.tv/api/v3/GetClientConfiguration<br><br>HTTP error: Resolving timed out..."
 * The surfaces that render keep the markup; the log gets this copy. */
inline std::string MultitrackVideoErrorLogText(const MultitrackVideoError &error)
{
	static const QRegularExpression break_tag(QStringLiteral("<br\\s*/?>"),
						  QRegularExpression::CaseInsensitiveOption);
	QString text = error.error;
	text.replace(break_tag, QStringLiteral(" "));
	return text.toUtf8().toStdString();
}
