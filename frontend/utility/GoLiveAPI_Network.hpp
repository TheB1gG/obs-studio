#pragma once

#include "models/multitrack-video.hpp"

#include <obs.hpp>

#include <QString>

#include <string>

/** Returns either GO_LIVE_API_PRODUCTION_URL or a command line override. */
QString MultitrackVideoAutoConfigURL(obs_service_t *service);

class QWidget;

/* The provider's answer to the ladder request.
 *
 * `raw`, when given, receives the bytes exactly as the provider sent them. The parsed Config drops every
 * field the client does not model, so a surface that shows what a provider recommends (the destination card's
 * preview) must read the document, not the struct: the encoder extras inside each `settings` object are the
 * bytes the encoder receives, and a summary rebuilt from the struct would state numbers the engine never got. */
GoLiveApi::Config DownloadGoLiveConfig(QWidget *parent, QString url, const GoLiveApi::PostData &post_data,
				       const QString &multitrack_video_name, std::string *raw = nullptr);

/* The provider's document, with no dialog anywhere in the path.
 *
 * DownloadGoLiveConfig answers a provider status that is not "success" by asking a parent widget in a modal
 * Yes/No: that is the prepare path, which has a parent and a stream about to start. A surface that only shows
 * a recommendation has neither, and passing no parent is not an option - the warning branch dereferences the
 * parent to compare threads. So this entry stops at the document: the caller reads the provider's own state
 * with GoLiveDocumentStateOf and answers on its own surface. The request's own failures throw the same
 * MultitrackVideoError the prepare path catches; the document is returned unconverted, because the Config
 * drops the fields a preview shows (AGENTS 9.4).
 */
std::string DownloadGoLiveConfigRaw(const QString &url, const GoLiveApi::PostData &post_data,
				    const QString &multitrack_video_name);

/* What the provider's document says about itself, read from the bytes and not from the struct.
 *
 * The prepare path answers a status with a modal dialog: it has a parent widget, and a stream is about to
 * start. A destination card's fetch has neither - it passes no parent, and a refusal there is a line on the
 * card - and it must not enter that path at all: the warning branch calls `BlockingConnectionTypeFor` on the
 * parent, which dereferences the object to compare threads, so a pooled fetch with no parent dies inside it
 * (t46's provider rejection measured the crash, c0000005 in qt6core.dll on the fetch thread). The card
 * downloads through `DownloadGoLiveConfigRaw` and asks this instead: `provider_words`
 * carries the provider's own text whenever the document reports a status that is not "success", and
 * `has_renditions` says whether the document contains a single rendition to show.
 *
 * A document that reports a fault and names no rendition is not a ladder: a card that previewed it would tell
 * the user the provider recommended nothing at all. An empty `raw` (the request died before a document
 * arrived) answers with no renditions and no words, which the caller reads as "the request already said why"; a
 * document that is not JSON at all answers the same way, its fault belonging to the caller's own read.
 */
struct GoLiveDocumentState {
	QString provider_words;
	bool has_renditions = false;
};

GoLiveDocumentState GoLiveDocumentStateOf(const std::string &raw);
