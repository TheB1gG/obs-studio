#include "GoLiveConfigCache.hpp"

#include <algorithm>
#include <utility>

namespace GoLiveConfig {

Cache &Cache::Instance()
{
	/* One cache for the process, built on first use and never torn down: its content is a few documents,
	 * and a function-local static has no order-of-destruction question with the dialog or the pool. */
	static Cache instance;
	return instance;
}

std::string Cache::keyFor(const QString &url, size_t signature) const
{
	/* The address is part of the key even though the claim hash already mixes it in: two destinations that
	 * hash alike must not hand each other an answer, and a collision in a 64-bit-size hash is unlikely but
	 * not impossible - the address makes the pair distinct by construction, not by luck. */
	return url.toStdString() + '\n' + std::to_string(signature);
}

std::optional<std::string> Cache::Take(const QString &url, size_t signature)
{
	const std::string key = keyFor(url, signature);

	/* The lock never spans I/O: every method here touches the map and nothing else, which is what keeps a
	 * pooled fetch (the Put side) from ever waiting on the UI thread that reads it (AGENTS 3c's shape -
	 * take the lock where the data is, not around the work). */
	std::lock_guard<std::mutex> guard(mutex);

	const auto found = entries.find(key);
	if (found == entries.end())
		return std::nullopt;

	const qint64 age = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
										 found->second.taken)
				   .count();
	if (age > kAnswerValidityMs) {
		entries.erase(found);
		return std::nullopt;
	}

	return found->second.document;
}

void Cache::Put(const QString &url, size_t signature, const std::string &document)
{
	if (document.empty())
		return;

	const std::string key = keyFor(url, signature);
	std::lock_guard<std::mutex> guard(mutex);

	if (entries.size() >= kMaxEntries && entries.find(key) == entries.end()) {
		/* Drop the oldest rather than the newest: the entry a card asked for last is the one the page
		 * is about to render again, and the one that has not been asked for in the longest time is
		 * the one nobody is waiting on. */
		const auto oldest = std::min_element(entries.begin(), entries.end(),
						     [](const std::pair<const std::string, Entry> &a,
							const std::pair<const std::string, Entry> &b) {
							     return a.second.taken < b.second.taken;
						     });
		if (oldest != entries.end())
			entries.erase(oldest);
	}

	entries[key] = Entry{document, signature, std::chrono::steady_clock::now()};
}

qint64 Cache::AgeMs(const QString &url, size_t signature) const
{
	const std::string key = keyFor(url, signature);
	std::lock_guard<std::mutex> guard(mutex);

	const auto found = entries.find(key);
	if (found == entries.end())
		return -1;

	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
								     found->second.taken)
		.count();
}

size_t Cache::Count() const
{
	std::lock_guard<std::mutex> guard(mutex);
	return entries.size();
}

void Cache::Clear()
{
	std::lock_guard<std::mutex> guard(mutex);
	entries.clear();
}

void Cache::ExpireAll()
{
	std::lock_guard<std::mutex> guard(mutex);
	/* Move every answer past the window instead of deleting it: the entries stay countable, so a case can
	 * tell "the cache held it and it expired" from "the cache never saw it" - the two states a card must
	 * not answer the same way. */
	const auto past = std::chrono::milliseconds(kAnswerValidityMs) + std::chrono::hours(1);
	for (auto &item : entries)
		item.second.taken -= past;
}

qint64 Cache::TtlMs() const
{
	return kAnswerValidityMs;
}

} // namespace GoLiveConfig
