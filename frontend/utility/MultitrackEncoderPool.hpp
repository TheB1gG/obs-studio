#pragma once

#include <obs.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

/* The pool that makes one encoded bitstream serve every connection that asks for it (S1).
 *
 * WHY. A multitrack-video destination encodes the ladder it was handed: one encoder object per video
 * rendition. An object is what a hardware encoder opens a session on, so three destinations that each fetched
 * the same five-rendition ladder from the same provider paid for fifteen NVENC sessions and asked an adapter that
 * grants twelve (measured 2026-11-23: the third destination died at NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY,
 * "Too many concurrent sessions"). The three bitstreams are byte-for-byte identical - same codec, same size,
 * same frame rate, same GOP, same settings, same canvas, same colour - so encoding them twice is a cost with
 * no benefit: the encoder produces one packet stream and libobs fans it out to every attached output through
 * the callback list on the encoder (obs-encoder.c: send_off_encoder_packet walks encoder->callbacks), which is
 * the same mechanism the plain path uses to share one definition's encoder between the destinations that name
 * it (AdvancedOutput::AcquireSharedEncoder).
 *
 * WHAT. The unit of sharing is **one rendition (one rendition)**, keyed by the bitstream identity of that rendition: the
 * codec, the resolution, the frame rate and the keyframe interval (the user's rule of 2026-11-24), plus the
 * canvas the picture comes from and the colour format. The first consumer of a key creates the encoder object;
 * every later consumer attaches its output to the object that exists. Its frame-sync view needs **no membership
 * call**: obs_encoder_start_internal registers the consumer's view at start, inherited when the encoder was
 * already producing - the shape libobs's consumer-view API (S2) was built for. obs_encoder_group_add_shared is
 * the API for a member a view must *count*; calling it for a joiner refused every fan-out (round 54), because
 * obs_output_start returns while the connect is still in flight and the shared encoder is not producing yet.
 *
 * WHY THE RENDITION AND NOT THE LADDER. S1 keyed the whole ladder, so sharing needed two destinations to have
 * byte-identical ladders - and destinations whose canvas claims differ never do, because the provider shapes a
 * ladder per claim and the top rendition always differs. Measured 2026-11-23 on three Twitch cards: 15 video encodes
 * over 11 distinct rendition identities, **nothing** shared, four renditions encoded twice, on an adapter that grants
 * eight concurrent sessions. Keying per rendition is what reaches the intended size (15 encodes -> 7 sessions).
 * Whole-ladder granularity was not a free choice either: an encoder belonged to one group, and a session mixing
 * shared renditions with its own put its fresh encoders into a group whose readiness can never be reached - the
 * shared members count for the group's owner, so the fresh ones drop every frame at the group gate in
 * receive_video(). The per-consumer view of S2 is what removed that obstacle.
 *
 * A shared rendition encodes with the settings of the consumer that **created** it (one object, one bitstream): the
 * bitrate/preset/bf the provider named for the first card serve every later card that asked for the same
 * resolution, frame rate and keyframe interval at a different quality. That trade is the user's call; it buys
 * the adapter's sessions.
 *
 * LIFETIME. The pool owns one strong reference per encoder object, and every session keeps a shared handle to
 * the set, so an object is destroyed when its last consumer is gone. A session hands its set back at the point
 * its objects die, which is after its output has been stopped (MultitrackVideoOutput::ReleaseOnMainThread), and
 * the encoder references drop after the output's own references - the ordering AGENTS §3b requires, because a
 * registered encoder whose plugin is already unloaded is a call through freed code. */

/* One pool entry: the encoder object(s) that answer one key. A video rendition's set holds exactly one encoder and
 * **no group** - the frame-sync group is the consumer's own view, and a rendition shared by several consumers is
 * registered on each of those views by libobs at start (obs_encoder_start_internal, inherited = !first). The
 * audio set of a ladder is a multi-object entry, also without a group. */
struct MultitrackRenditionSet {
	std::vector<OBSEncoderAutoRelease> encoders;
};

/* What the pool looks like to the UI and to the log: the sharing a user has to be able to see. */
struct MultitrackPoolInfo {
	std::string key;
	std::string owner; /* the destination whose tag the encoder objects are named after */
	size_t encoders = 0;
	std::vector<std::string> consumers;
};

class MultitrackEncoderPool {
public:
	static MultitrackEncoderPool &instance();

	/* Returns the set owned by `key`, creating it with `create` when this is the first consumer.
	 * `joined` reports which of the two happened, so the caller can log the difference. An empty shared_ptr
	 * means `create` failed; nothing is left registered. `consumer` is a session's own name for itself and
	 * has to be distinct per set of outputs that share the encoders (a stream dump is a second consumer of
	 * the same ladder, and releasing it must not drop the encoders the stream is still uploading). */
	std::shared_ptr<MultitrackRenditionSet> acquire(const std::string &key, const std::string &consumer,
							const std::string &tag,
							const std::function<bool(MultitrackRenditionSet &)> &create,
							bool *joined);

	/* Joins a set that already exists (the stream dump of a session uploads on its stream's encoders, so it
	 * is a consumer of the same key and not a second copy). Returns empty when the key is not in the pool:
	 * a join never creates. */
	std::shared_ptr<MultitrackRenditionSet> join(const std::string &key, const std::string &consumer);

	/* Drops `consumer` from `key`; the set is destroyed when its last consumer leaves. */
	void release(const std::string &key, const std::string &consumer);

	/* Moves an entry to a new key (S1: a live apply reconfigured the encoders of a set, and the key names
	 * their bitstream identity, so the key has to follow the shape that now runs). Returns false when the
	 * old key is not in the pool, the consumer is not on it, or the new key already exists - in every one of
	 * those cases nothing moved, and a key that describes a shape that does not run is the thing this
	 * function exists to prevent. */
	bool rekey(const std::string &old_key, const std::string &new_key, const std::string &consumer);

	/* How many consumers `key` has right now (0 when it is not in the pool). */
	size_t consumers(const std::string &key) const;

	std::vector<MultitrackPoolInfo> snapshot() const;

private:
	struct Entry {
		std::shared_ptr<MultitrackRenditionSet> set;
		std::set<std::string> consumers;
		std::string owner;
	};

	mutable std::mutex mutex_;
	std::map<std::string, Entry> entries_;
};
