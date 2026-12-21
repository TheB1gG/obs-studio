#include "GoLiveAPI_Network.hpp"
#include "GoLiveAPI_CensoredJson.hpp"

#include <OBSApp.hpp>
#include <utility/MultitrackVideoError.hpp>
#include <utility/RemoteTextThread.hpp>

#include <obs.hpp>

#include <QMessageBox>
#include <QThreadPool>
#include <nlohmann/json.hpp>
#include <qstring.h>

#include <string>

using json = nlohmann::json;

Qt::ConnectionType BlockingConnectionTypeFor(QObject *object);

namespace {

/* One provider round trip, in as many log lines as it is worth.
 *
 * What used to stand here were two LOG_INFO dumps per request: the censored body on one 1.4 KB line, and the
 * answer **pretty-printed** - 199 lines for one real ladder. Measured 2026-12-06 on this box: opening
 * Settings with three ladder cards wrote 741 of that session's 954 log lines (51 KB, on a 212-line baseline),
 * and closing and re-opening the dialog did it again. A person scanning a log for what a session did cannot
 * read that, and the bytes it repeats are available two better ways: the card's preview renders the
 * document, and the literals are on DEBUG for the one run where somebody needs them.
 *
 * So a request now costs **two** info lines - the address it dialed, and a summary of the answer - with both
 * bodies at DEBUG and compact. The pair is also the witness the gate cases read: `go live: request` prints
 * if and only if a request left the app, which is how "this session ran the ladder file and asked nobody"
 * is proven (t43, t56, t57). A line that prints for every request and nothing else is a channel a case can
 * measure; a pretty dump is a wall.
 *
 * The key travels in the body and never in the address (AGENTS 9.3), so the URL prints in the clear, the body
 * prints censored, and all the info line says about the credential is whether one was present.
 */
void logGoLiveRequest(const QString &url, const json &post)
{
	bool has_key = false;
	if (post.is_object()) {
		const auto auth = post.find("authentication");
		has_key = auth != post.end() && auth->is_string() && !auth->get_ref<const std::string &>().empty();
	}

	blog(LOG_INFO, "go live: request -> %s (%zu byte(s) of body, authentication in the body: %s)",
	     url.toUtf8().constData(), post.dump().size(), has_key ? "yes" : "no");
	blog(LOG_DEBUG, "go live: request body (censored): %s", censoredJson(post).toUtf8().constData());
}

const json *goLiveMember(const json &root, const char *key)
{
	if (!root.is_object())
		return nullptr;
	const auto found = root.find(key);
	if (found == root.end())
		return nullptr;
	return &*found;
}

/* The size of an array the provider sent, one and two levels down (field may be null). Read from the
 * document and not the parsed struct, because the struct is what the client models and these counts are
 * what the provider offered (AGENTS 9.4). */
size_t goLiveArraySize(const json &root, const char *section, const char *field)
{
	const json *node = goLiveMember(root, section);
	if (!node)
		return 0;
	if (field) {
		node = goLiveMember(*node, field);
		if (!node)
			return 0;
	}
	return node->is_array() ? node->size() : 0;
}

QString goLiveString(const json &root, const char *section, const char *field)
{
	const json *node = goLiveMember(root, section);
	if (!node)
		return QStringLiteral("(none)");
	node = goLiveMember(*node, field);
	if (!node || !node->is_string())
		return QStringLiteral("(none)");
	return QString::fromStdString(node->get<std::string>());
}

void logGoLiveAnswer(const QString &url, const json &data, size_t bytes)
{
	/* The four things a reader of a session log asks about an answer: how big it was, how many renditions
	 * and audio tracks it offered, and which config the ingest URL will carry as clientConfigId
	 * (MultitrackVideoOutput.cpp). A top-level status object is the provider's **rejection** shape - a
	 * successful ladder sends none at all (AGENTS 3e) - so `status=(none)` on this line is the happy path
	 * and not a fault, and it is printed that way deliberately: code that expects a status on the success
	 * path reads a field that never arrives. */
	const size_t renditions = goLiveArraySize(data, "encoder_configurations", nullptr);
	const size_t audio = goLiveArraySize(data, "audio_configurations", "live");
	const QString config_id = goLiveString(data, "meta", "config_id");
	const QString status = goLiveString(data, "status", "result");

	blog(LOG_INFO,
	     "go live: answer for %s: %zu byte(s), %zu video rendition(s), %zu audio track(s), config_id=%s, status=%s",
	     url.toUtf8().constData(), bytes, renditions, audio, config_id.toUtf8().constData(),
	     status.toUtf8().constData());
	blog(LOG_DEBUG, "go live: answer body (censored): %s", censoredJson(data).toUtf8().constData());
}

/* A provider answer that is not JSON is a fault worth the log level. It is not a licence to stream on
 * something else: the attempt is discarded, the request is retried (DownloadGoLiveConfigWithRetry,
 * MultitrackVideoOutput.cpp), and a ladder that never arrives refuses its destination - the plain-
 * settings fallback this sentence used to announce was removed on the user's call of 2026-12-17
 * (AGENTS 9.14: a request that cannot be honoured is spoken, never quietly re-decided). */
[[noreturn]] void throwGoLiveParseFallback(const QString &multitrack_video_name, const char *what)
{
	blog(LOG_WARNING,
	     "go live: the provider's answer is not JSON (%s) - this attempt is discarded and the request retried",
	     what);
	throw MultitrackVideoError::warning(
		QTStr("FailedToStartStream.ProviderAnswerUnreadable").arg(multitrack_video_name));
}
} // namespace

void HandleGoLiveApiErrors(QWidget *parent, const json &raw_json, const GoLiveApi::Config &config)
{
	using GoLiveApi::StatusResult;

	if (!config.status)
		return;

	auto &status = *config.status;
	if (status.result == StatusResult::Success)
		return;

	auto warn_continue = [&](QString message) {
		bool ret = false;
		QMetaObject::invokeMethod(
			parent,
			[=] {
				QMessageBox mb(parent);
				mb.setIcon(QMessageBox::Warning);
				mb.setWindowTitle(QTStr("ConfigDownload.WarningMessageTitle"));
				mb.setTextFormat(Qt::RichText);
				mb.setText(message + QTStr("FailedToStartStream.WarningRetry"));
				mb.setStandardButtons(QMessageBox::StandardButton::Yes |
						      QMessageBox::StandardButton::No);
				return mb.exec() == QMessageBox::StandardButton::No;
			},
			BlockingConnectionTypeFor(parent), &ret);
		if (ret)
			throw MultitrackVideoError::cancel();
	};

	auto missing_html = [] {
		return QTStr("FailedToStartStream.StatusMissingHTML").toStdString();
	};

	if (status.result == StatusResult::Unknown) {
		return warn_continue(QTStr("FailedToStartStream.WarningUnknownStatus")
					     .arg(raw_json["status"]["result"].dump().c_str()));

	} else if (status.result == StatusResult::Warning) {
		if (config.encoder_configurations.empty()) {
			throw MultitrackVideoError::warning(status.html_en_us.value_or(missing_html()).c_str());
		}

		return warn_continue(status.html_en_us.value_or(missing_html()).c_str());
	} else if (status.result == StatusResult::Error) {
		throw MultitrackVideoError::critical(status.html_en_us.value_or(missing_html()).c_str());
	}
}

GoLiveApi::Config DownloadGoLiveConfig(QWidget *parent, QString url, const GoLiveApi::PostData &post_data,
				       const QString &multitrack_video_name, std::string *raw)
{
	json post_data_json = post_data;
	logGoLiveRequest(url, post_data_json);

	if (url.isEmpty())
		throw MultitrackVideoError::critical(QTStr("FailedToStartStream.MissingConfigURL"));

	std::string encodeConfigText;
	std::string libraryError;

	std::vector<std::string> headers;
	headers.push_back("Content-Type: application/json");
	bool encodeConfigDownloadedOk = GetRemoteFile(url.toLocal8Bit(), encodeConfigText,
						      libraryError, // out params
						      nullptr,
						      nullptr, // out params (response code and content type)
						      "POST", post_data_json.dump().c_str(), headers,
						      nullptr, // signature
						      5);      // timeout in seconds

	if (!encodeConfigDownloadedOk)
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.ConfigRequestFailed").arg(url, libraryError.c_str()));
	try {
		auto data = json::parse(encodeConfigText);
		/* The document before the struct: a caller that shows what the provider recommends reads
		 * these bytes, because the parse above drops the fields it does not model. Filled before the
		 * status check so a refusal is inspectable too - the provider's rejection shape is in here. */
		if (raw)
			*raw = encodeConfigText;
		logGoLiveAnswer(url, data, encodeConfigText.size());
		GoLiveApi::Config config = data;
		HandleGoLiveApiErrors(parent, data, config);
		return config;

	} catch (const json::exception &e) {
		throwGoLiveParseFallback(multitrack_video_name, e.what());
	}
}

QString MultitrackVideoAutoConfigURL(obs_service_t *service)
{
	/* The address is the service's own setting, taken verbatim.
	 *
	 * A command-line override (--config-url) used to sit in front of this, from the single-service days
	 * when one profile had one stream. This fork gives every destination its own endpoint, and a
	 * destination may negotiate its own ladder: a global switch cannot name more than one of those
	 * addresses, and a launch flag that silently replaces all of them makes the per-destination setting
	 * untestable and the page's field a lie. So the value comes from the destination's service settings,
	 * which is what its card edits (Settings > Output > Streaming), and nothing is appended - the stream
	 * key belongs to the request body (GoLiveApi::PostData::authentication), not to the address.
	 *
	 * A destination that follows the profile's service inherits the service's own address; a destination
	 * with an address of its own - a hand-typed endpoint, or a built-in service overridden for this one
	 * connection - carries it in service_<id>.json, and the `go live: request` line the caller logs is
	 * what names the address a session actually asked - this one is the read, not the round trip, so it
	 * is debug: the function is called on every resolution of an address (a card's restatement, a
	 * session's arming), and repeating the same URL at info per read is how a getter becomes a flood. */
	OBSDataAutoRelease settings = obs_service_get_settings(service);
	const QString url = obs_data_get_string(settings, "multitrack_video_configuration_url");

	blog(LOG_DEBUG, "go live: the configuration address of this service is %s", url.toUtf8().constData());
	return url;
}

std::string DownloadGoLiveConfigRaw(const QString &url, const GoLiveApi::PostData &post_data,
				    const QString &multitrack_video_name)
{
	json post_data_json = post_data;
	logGoLiveRequest(url, post_data_json);

	if (url.isEmpty())
		throw MultitrackVideoError::critical(QTStr("FailedToStartStream.MissingConfigURL"));

	std::string encodeConfigText;
	std::string libraryError;

	std::vector<std::string> headers;
	headers.push_back("Content-Type: application/json");
	const bool downloaded = GetRemoteFile(url.toLocal8Bit(), encodeConfigText, libraryError, nullptr, nullptr,
					      "POST", post_data_json.dump().c_str(), headers, nullptr, 5);

	if (!downloaded)
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.ConfigRequestFailed").arg(url, libraryError.c_str()));

	try {
		auto data = json::parse(encodeConfigText);
		/* The document, unconverted. A surface that shows a recommendation has to read the provider's
		 * bytes (the Config drops the fields it does not model, AGENTS 9.4) and answer the status on its
		 * own - the status handler of the prepare path opens a modal dialog on a parent widget, and a
		 * caller with no parent dies inside BlockingConnectionTypeFor, which dereferences the object to
		 * compare threads. The refusal is the caller's to phrase. */
		logGoLiveAnswer(url, data, encodeConfigText.size());
		return encodeConfigText;
	} catch (const json::exception &e) {
		throwGoLiveParseFallback(multitrack_video_name, e.what());
	}
}

GoLiveDocumentState GoLiveDocumentStateOf(const std::string &raw)
{
	GoLiveDocumentState state;
	if (raw.empty())
		return state;

	json cfg;
	try {
		cfg = json::parse(raw);
	} catch (const json::exception &) {
		/* Not JSON at all: the caller's own read names that fault, and this is not a ladder. */
		return state;
	}

	/* The status object is the provider's rejection shape (AGENTS 3e): a successful ladder carries none at
	 * the top level. It is read through the same enum the prepare path reads, so the two surfaces cannot
	 * disagree about what "the provider was not happy" means, and the provider's own text is forwarded
	 * verbatim (§9.4) - the card has no business rewriting what the provider said. */
	auto status = cfg.find("status");
	if (status != cfg.end() && status->is_object()) {
		GoLiveApi::Status st;
		try {
			st = *status;
		} catch (const json::exception &) {
			st.result = GoLiveApi::StatusResult::Unknown;
		}
		if (st.result != GoLiveApi::StatusResult::Success) {
			state.provider_words = st.html_en_us.has_value()
						       ? QString::fromStdString(*st.html_en_us)
						       : QTStr("FailedToStartStream.StatusMissingHTML");
		}
	}

	auto enc = cfg.find("encoder_configurations");
	state.has_renditions = (enc != cfg.end() && enc->is_array() && !enc->empty());
	return state;
}
