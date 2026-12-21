#pragma once

#include <QString>

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>

/* A memory of what a provider answered a ladder request, kept for the life of the process.
 *
 * WHY THE PAGE NEEDS ONE. The destination card asks its provider by itself: opening Settings queues one
 * request per card that carries an address and a key (QueueLadderFetchForOpenPage), so a profile of three
 * ladder cards dials three providers every time the dialog opens. What stops the second question is
 * destinationLadderAskSignatures - and that is a member of the dialog, so it dies with it: closing Settings
 * and opening it again forgets that the identical question was answered seconds ago. Measured on this box
 * 2026-12-06: one dialog open with three real ladder cards wrote 741 log lines and asked the provider three
 * times; the same three cards asked again on the next open with nothing changed in between.
 *
 * WHAT MAKES AN ANSWER REUSABLE. The provider states that a ladder and the temporary publish key that comes
 * back with it are valid for 48 hours, so an answer of that age is not a stale thing to render - the card
 * shows the same bytes it would have shown had the request gone out. The entry is keyed on the **claim**
 * (the address, the key, the size and rate claimed, the ceilings, the VOD copy, the live canvas - the same
 * reads ladderAskHash folds), so "nothing has changed" is decided on what the provider is being told, and
 * any edit that moves the claim is a different key and a real request (AGENTS 9.14).
 *
 * WHAT THIS CACHE DOES NOT SERVE. Two things ask with intent, and neither reads it: the **stream start**
 * (PrepareMultitrackSession) and a **press of the card's Fetch button**. A stream is the one moment the
 * answer has to be the provider's newest word - the provider is not deterministic (measured 2026-11-23: two
 * identical Go-Live requests 86 s apart returned different ladders, AGENTS 9.16) - and a press is a person
 * asking, which is allowed to ask again (AGENTS 9.14). Both still put their answer here, so the next
 * automatic ask of the same claim is the one that costs nothing.
 *
 * IN MEMORY ONLY, ON PURPOSE. The document carries `ingest_endpoints[].authentication` - a credential the
 * provider issued for this client (AGENTS 9.3) - so nothing here touches the profile, a cache file or any
 * other home a person would have to clean up. The cost is honest and small: a restart asks once again.
 */

namespace GoLiveConfig {

/* How long an answer may serve an automatic ask, in milliseconds - the provider's own 48 hours. */
constexpr qint64 kAnswerValidityMs = 48LL * 60 * 60 * 1000;

/* The ceiling on what one run remembers. Every committed edit of a typed key makes a new signature, and an
 * answer nobody asks with again is not worth its kilobytes: the oldest entry leaves when the map is full. */
constexpr size_t kMaxEntries = 32;

struct Entry {
	std::string document;
	size_t signature = 0;
	std::chrono::steady_clock::time_point taken{};
};

class Cache {
public:
	Cache(const Cache &) = delete;
	Cache &operator=(const Cache &) = delete;

	static Cache &Instance();

	/* The document for exactly this address and this claim, or nullopt when nothing fresh is stored.
	 * An entry older than the validity window is reported as absent, and it is removed on the way out: a
	 * question that expired has no more right to an answer than one that was never asked. */
	std::optional<std::string> Take(const QString &url, size_t signature);

	/* Remember an answer the caller accepted. Only a document that arrived and parsed belongs here; a
	 * transport failure or a refusal is the caller's to report, never a thing to serve twice. */
	void Put(const QString &url, size_t signature, const std::string &document);

	/* Milliseconds since the answer for this pair was received, or -1 when none is stored. Read by the
	 * card's log line and the probe, so "it was served from cache" is a number and not a feeling. */
	qint64 AgeMs(const QString &url, size_t signature) const;

	size_t Count() const;
	void Clear();

	/* Test surface for the probe only (AGENTS 8 rule 1): age every entry out without deleting it, so a
	 * case can score the expiry path - the entries stay countable, and every Take answers absent. */
	void ExpireAll();

	qint64 TtlMs() const;

private:
	Cache() = default;
	~Cache() = default;

	std::string keyFor(const QString &url, size_t signature) const;

	mutable std::mutex mutex;
	std::map<std::string, Entry> entries;
};

} // namespace GoLiveConfig
