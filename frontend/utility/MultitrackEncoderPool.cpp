#include "MultitrackEncoderPool.hpp"

#include <obs.h>
#include <util/base.h>

#include <utility>

MultitrackEncoderPool &MultitrackEncoderPool::instance()
{
	/* A function-local static: the pool outlives every session, because a session is owned by a destination's
	 * runtime entry and those go away when the user destroys a destination, while the encoders of a session
	 * that is still uploading must not. */
	static MultitrackEncoderPool pool;
	return pool;
}

/* The pool's per-entry events, at a level that keeps the log readable.
 *
 * A video rendition is one encoder object, and its key is a JSON identity: a session of three destinations on a
 * five-rendition ladder is 15 create/join/teardown lines, which is noise, not information - the user's words of
 * 2026-11-24: "we are trying to find out and fix why we share a lot less sessions than anticipated, not to log
 * everything to the logfile". Two lines carry the fact at info level: the per-destination summary in
 * MultitrackVideoOutput ("destination 'x' encodes C video encoder(s) for its M rendition(s) and uploads J rendition(s) on
 * encodes a connection before it made") and the fan-out's session totals in AdvancedOutput.
 *
 * The audio set of a ladder is one key per connection (three lines in a three-destination session) and stays at
 * info: it is the line a reader uses to see that the mix is shared, and its count is small. The per-rendition events
 * stay at debug level for the run that has to see them. */
static int poolEventLevel(const std::string &key)
{
	return key.rfind("video:", 0) == 0 ? LOG_DEBUG : LOG_INFO;
}

std::shared_ptr<MultitrackRenditionSet>
MultitrackEncoderPool::acquire(const std::string &key, const std::string &consumer, const std::string &tag,
			       const std::function<bool(MultitrackRenditionSet &)> &create, bool *joined)
{
	if (joined)
		*joined = false;
	if (key.empty() || consumer.empty() || !create)
		return nullptr;

	const std::lock_guard<std::mutex> lock{mutex_};

	auto it = entries_.find(key);
	if (it != entries_.end()) {
		it->second.consumers.insert(consumer);
		if (joined)
			*joined = true;
		blog(poolEventLevel(key),
		     "multitrack encoder pool: destination '%s' joins the rendition set of '%s' (%zu encoder "
		     "object(s) already encoding for: %s) - one encode session serves them all",
		     tag.c_str(), key.c_str(), it->second.set ? it->second.set->encoders.size() : 0,
		     it->second.owner.c_str());
		return it->second.set;
	}

	auto set = std::make_shared<MultitrackRenditionSet>();
	if (!create(*set) || set->encoders.empty()) {
		/* Nothing half-built is left behind: the shared_ptr dies here and takes the encoders the create
		 * callback made with it. */
		blog(LOG_WARNING, "multitrack encoder pool: creating the rendition set of '%s' failed", tag.c_str());
		return nullptr;
	}

	Entry entry;
	entry.set = set;
	entry.consumers.insert(consumer);
	entry.owner = tag;
	entries_.emplace(key, std::move(entry));

	blog(poolEventLevel(key),
	     "multitrack encoder pool: destination '%s' created a rendition set of %zu encoder object(s) "
	     "(%zu encode session(s) for this ladder, keyed by its bitstream identity)",
	     tag.c_str(), set->encoders.size(), set->encoders.size());

	return set;
}

std::shared_ptr<MultitrackRenditionSet> MultitrackEncoderPool::join(const std::string &key, const std::string &consumer)
{
	if (key.empty() || consumer.empty())
		return nullptr;

	const std::lock_guard<std::mutex> lock{mutex_};

	auto it = entries_.find(key);
	if (it == entries_.end())
		return nullptr;

	it->second.consumers.insert(consumer);
	return it->second.set;
}

void MultitrackEncoderPool::release(const std::string &key, const std::string &consumer)
{
	if (key.empty() || consumer.empty())
		return;

	std::shared_ptr<MultitrackRenditionSet> dying;
	std::string owner;
	std::string dying_key; // the entry's key: the entry is erased before the teardown line is printed

	{
		const std::lock_guard<std::mutex> lock{mutex_};

		auto it = entries_.find(key);
		if (it == entries_.end())
			return;

		if (it->second.consumers.erase(consumer) == 0)
			return; /* not a consumer of this key: some other session's release, nothing to do */

		if (!it->second.consumers.empty()) {
			blog(poolEventLevel(it->first),
			     "multitrack encoder pool: a consumer left the rendition set of '%s'; %zu "
			     "connection(s) still upload on it",
			     it->second.owner.c_str(), it->second.consumers.size());
			return;
		}

		owner = it->second.owner;
		dying_key = it->first;
		dying = std::move(it->second.set);
		entries_.erase(it);
	}

	/* Destroyed outside the lock: an encoder's destroy path reaches the plugin and the frame-sync group, and
	 * a create of another destination must not wait behind it. */
	if (dying && dying->encoders.size())
		blog(poolEventLevel(dying_key),
		     "multitrack encoder pool: the rendition set of '%s' is torn down with its last "
		     "consumer (%zu encoder object(s) released)",
		     owner.c_str(), dying->encoders.size());
}

bool MultitrackEncoderPool::rekey(const std::string &old_key, const std::string &new_key, const std::string &consumer)
{
	if (old_key.empty() || new_key.empty() || old_key == new_key)
		return old_key == new_key;

	const std::lock_guard<std::mutex> lock{mutex_};

	auto it = entries_.find(old_key);
	if (it == entries_.end() || it->second.consumers.count(consumer) == 0)
		return false;

	if (entries_.count(new_key) != 0)
		return false;

	Entry entry = std::move(it->second);
	entries_.erase(it);
	entries_.emplace(new_key, std::move(entry));
	return true;
}

size_t MultitrackEncoderPool::consumers(const std::string &key) const
{
	const std::lock_guard<std::mutex> lock{mutex_};
	const auto it = entries_.find(key);
	return it == entries_.end() ? 0 : it->second.consumers.size();
}

std::vector<MultitrackPoolInfo> MultitrackEncoderPool::snapshot() const
{
	const std::lock_guard<std::mutex> lock{mutex_};

	std::vector<MultitrackPoolInfo> out;
	out.reserve(entries_.size());
	for (const auto &entry : entries_) {
		MultitrackPoolInfo info;
		info.key = entry.first;
		info.owner = entry.second.owner;
		info.encoders = entry.second.set ? entry.second.set->encoders.size() : 0;
		info.consumers.assign(entry.second.consumers.begin(), entry.second.consumers.end());
		out.push_back(std::move(info));
	}
	return out;
}
