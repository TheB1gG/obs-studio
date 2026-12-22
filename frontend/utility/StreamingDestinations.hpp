#pragma once

#include "EncoderPool.hpp"

#include <obs.hpp>
#include <util/config-file.h>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class QString;

/* A single streaming destination: one service (server + key), its own video tracks and, once the
 * engine supports it, its own multitrack-video session.
 *
 * The id is the stable handle: it names the per-destination files (service_<id>.json,
 * stream_<id>.json) and the ini section ([Stream-<id>]), and it is what other destinations use in
 * "shared_from"/"copied_from" references. It is generated once and never edited, which is what keeps
 * those references and file names valid; the display name is free-form text for the UI only. */
struct StreamingDestination {
	std::string id;
	std::string name;
	bool enabled = true;
	/* True for the destination imported from the previous single-stream layout: its non-video keys
	 * still live in [Stream1] and are only written into [Stream-<id>] when the user changes one. */
	bool inherits_legacy_section = false;

	/* Where this destination gets its endpoint (the service it uploads to). Exactly one of the two
	 * flags, or neither:
	 *   owns_service            - service_<id>.json describes it; the user gave this destination a
	 *                             server/key of its own on the Output page
	 *   follows_profile_service - the profile's default service (service.json, the file the Stream
	 *                             settings page writes) describes it
	 *   neither                 - nothing configured: the destination cannot be started
	 * The two flags are deliberately separate from inherits_legacy_section: that one also says whether
	 * the other [Stream-<id>] keys fall back to [Stream1], and detaching an endpoint must not silently
	 * change where the reconnect values come from. An imported destination carries
	 * inherits_legacy_section, which implies following the profile's service, so a profile that used
	 * the single-service layout keeps streaming where it always did until the card says otherwise. */
	bool owns_service = false;
	bool follows_profile_service = false;

	/* A service edit that has not reached the disk yet. The settings dialog stages everything behind
	 * Apply/OK and drops it on Cancel, so the flags above are already updated in memory while the file
	 * write is still pending - which is what lets the page show the new endpoint in its header line
	 * before anything has been written. */
	enum class PendingService : unsigned char {
		None,  /* nothing staged */
		Write, /* write service_<id>.json from the two fields below */
		Remove /* delete the file; the destination follows whatever is left */
	};
	PendingService pending_service = PendingService::None;
	std::string service_type;     /* "rtmp_custom", "rtmp_common", ... */
	std::string service_settings; /* the settings object as JSON */

	std::string serviceFileName() const;
	std::string tracksFileName() const;
	/* The reference file that names the encoder defs this destination's slots are fed by: ids only,
	 * array position is the wire slot. */
	std::string encoderRefsFileName() const { return "stream_encoder_" + id + ".json"; }
	/* The provider document this card fetched, when a surface keeps one on disk. Nothing writes it today
	 * (the session's answer lives in memory and in the card's own override key), but
	 * profileDataFileNames() in OBSBasic_Profiles.cpp treats the family as one of this destination's files -
	 * so a file of that name belongs to this card, is copied with the profile, and must die with the card. */
	std::string providerFileName() const { return "provider_" + id + ".json"; }
	std::string iniSection() const;
};

/* Owns the destination list of one profile. Pure data layer: it reads and writes profile files and
 * the profile ini, creates no outputs and reads no encoder state, so it is inert until the UI and the
 * output handler start using it. */
class StreamingDestinations {
public:
	/* Where the destination list itself lives in basic.ini. */
	static constexpr const char *list_section = "Streaming";
	static constexpr const char *list_key = "Destinations";
	static constexpr const char *retired_key = "Retired";

	/* Keys inside [Stream-<id>]. */
	static constexpr const char *name_key = "Name";
	static constexpr const char *enabled_key = "Enabled";
	static constexpr const char *inherits_key = "Inherits";
	/* Which endpoint a destination uploads to, as described by the two flags of StreamingDestination:
	 * OwnService names service_<id>.json, FollowsProfileService names the profile's service.json.
	 * Written by Save() only once the user has chosen; a destination with neither key is not
	 * configured and cannot be started. */
	static constexpr const char *own_service_key = "OwnService";
	static constexpr const char *follows_profile_key = "FollowsProfileService";
	/* The legacy picture-rate override of one destination. The card's "Encode this destination's video
	 * separately" tick wrote these two keys and the engine built a video encoder of its own for that one
	 * connection; the tick is retired (2026-12-15) and a card now names a **definition**, which is the one
	 * thing the encoder path reads (AGENTS 9.13). The keys stay readable for exactly one reason:
	 * migrateVideoBitrateOverrides() consumes them on load and makes the definition the switch describes,
	 * which is what keeps an old profile streaming at the rate it streamed at (AGENTS 9.11). Nothing in
	 * this build writes them. */
	static constexpr const char *video_bitrate_override_key = "VideoBitrateOverride";
	static constexpr const char *video_bitrate_key = "VideoBitrate";
	/* E5 (the per-destination audio bitrate) is retired with its widget: AudioBitrateOverride and
	 * AudioBitrate are named here only so the profile-load sweep in OBSBasic.cpp removes them - every
	 * connection uploads the profile's shared stream audio, and a key no widget can set and no code
	 * reads is not a setting (AGENTS 9.5). */
	/* The audio a destination uploads, per card. Each key falls back to the profile-wide [AdvOut] value
	 * the advanced Output page has always written - TrackIndex (the one mix of a single-track
	 * connection), StreamMultiTrackAudioMixes (the mixes of a multi-track one), VodTrackEnabled and
	 * VodTrackIndex (the VOD copy) - so a card that never touched its row keeps streaming exactly what
	 * it streamed before, and the row prints the number that is in force (AGENTS 9.1: the value lives at
	 * the scope the UI exposes it, and the engine reads the same scope). */
	static constexpr const char *audio_track_index_key = "AudioTrackIndex";
	static constexpr const char *audio_tracks_key = "AudioTracks";
	static constexpr const char *vod_track_enabled_key = "VodTrackEnabled";
	static constexpr const char *vod_track_index_key = "VodTrackIndex";
	/* The profile's own streaming encoder, read where it actually lives: [AdvOut]/Encoder for the plugin id
	 * and streamEncoder.json for the settings object. AdvancedOutput creates it as `videoStreaming`, so it
	 * is the encoder a connection that names no video definition uploads on, the encoder the recorder takes
	 * for "same as stream", what a ladder that cannot be fetched leaves behind - and the seed every private
	 * def this dialog makes starts from. It is NOT a definition: until 2026-12-04 the model synthesised it
	 * into the pool under the fixed id "profile_stream_video", which put an entry in the definitions list
	 * that no file defined, that could not be deleted, and that three cards encoded on without any card
	 * being able to change it. The value stays (and keeps being written, so a downgrade to stock OBS
	 * streams what this fork streams); the fake row is gone, and a card that ran on it now names a
	 * definition of its own - see migrateSharedCardsToOwnDefs. nullopt when the profile names no encoder at
	 * all, which leaves the plugin's own defaults in force. */
	struct ProfileStreamEncoder {
		std::string type;
		nlohmann::ordered_json settings;
	};
	std::optional<ProfileStreamEncoder> profileStreamEncoder() const;
	/* The one mechanism that turns that seed into a definition, so the load-time pass and the card's
	 * "use an encoder of its own" button cannot drift apart (AGENTS 9.14: one mechanism per computation).
	 * The def carries the profile's codec and settings verbatim and **no shape claim**, so the first thing
	 * a card encodes on its own is exactly what it encoded before and the picture and the rate stay the
	 * session's. nullopt when the profile names no codec: a definition with no encoder behind it would be
	 * a lie, and the caller says why rather than writing one (AGENTS 9.11). Stages into the pool; the
	 * caller owns the save, because a dialog edit is staged until Apply (AGENTS 9.1). */
	std::optional<std::string> seedVideoDefFromProfile(const std::string &label, long long kbps = 0);
	/* The definition the profile's stream encoder now mirrors, for the legacy sync in write(): the first
	 * video definition of the first enabled card. nullptr when no card names one, which is the case in
	 * which the profile still streams with streamEncoder.json alone and that file must not be touched. */
	const EncoderDef *profileStreamingDef() const;
	/* The profile's own *recording* encoder, read where it lives: [AdvOut]/RecEncoder for the plugin id and
	 * recordEncoder.json for the settings object. AdvancedOutput creates it as `videoRecording`
	 * (AdvancedOutput.cpp:183), so it is what the recorder the Record button starts encodes with when that card
	 * names no definition of its own, and what every extra recording shares when it names none ("one encode
	 * shared by several files", AdvancedOutput.cpp:3007). Until 2026-12-04 its only editor was the Recording
	 * tab's own encoder combo, which that round hid while leaving write() saving it - a live codec with no
	 * surface that shows or changes it, which is what a profile recorded x265 "nowhere configured" for two
	 * months (AGENTS 9.11). The recording twin of migrateSharedCardsToOwnDefs moves this value into a
	 * definition the card can edit and consumes the key; nullopt is OBS's own "record with the streaming
	 * encoder" (the literal "none", and the profile's default), which is not a codec id and seeds nothing. */
	struct ProfileRecordingEncoder {
		std::string type;
		nlohmann::ordered_json settings;
	};
	std::optional<ProfileRecordingEncoder> profileRecordingEncoder() const;
	/* Whether the recorder the Record button starts encodes on an object of its OWN, in the engine's order:
	 * the primary card's reference file names a definition (AdvancedOutput.cpp's `namesOwnDef`), or
	 * [AdvOut] RecEncoder still carries a codec the migration has not consumed. This is the question
	 * OBSBasic::UpdateIsRecordingPausable answers, and it is not the same question as "is the key set":
	 * migrateProfileRecorderToOwnDef sweeps the key, so a recorder that encodes on its own definition read
	 * as OBS's "none" default after 2026-12-04 and greyed the Pause Recording action out on a file no other
	 * output was writing. A pause is refused on a shared encode because pausing it would stall the stream
	 * with it (§9.14: when a value moves, every reader of it moves with it). */
	bool profileRecorderHasOwnEncoder() const;
	/* One-time upgrade of the recorder's orphaned [AdvOut] RecEncoder + recordEncoder.json pair into a
	 * definition the profile recorder's card names and edits - see the definition for what it does and why it
	 * is safe to call twice. Public because the pass has to ask the encoder registry "does this build register
	 * that codec", and the profile is loaded ~2 s before obs_load_all_modules2() has registered anything
	 * (measured 2026-12-04: the load-time attempt logged "[AdvOut] RecEncoder names 'obs_x265', which this
	 * build does not register as a video encoder" at 19:50:42.199 while "Loaded Modules:" printed at
	 * 19:50:44.191) - so OBSBasic::OBSInit runs it again after LogEncoders() and before ResetOutputs(), which
	 * is also the point the first recording of the session can still be shaped by it. Returns true when it
	 * consumed the key, which is the caller's cue to persist the profile (the model holds the config pointer, not
	 * the file - OBSBasic::OBSInit calls activeConfiguration.SaveSafe for it). */
	bool migrateProfileRecorderToOwnDef();
	/* Q14: a destination may reconnect differently from the rest of the profile. ReconnectOverride is
	 * the switch, so the three values below only mean anything when it is true; without it the
	 * destination follows the profile-wide [Output] values that the hidden Advanced dialog edits.
	 * Only the values differ per destination - the attempt counter, the backoff timer and the thread
	 * that waits on it already belong to one output each inside libobs. */
	static constexpr const char *reconnect_override_key = "ReconnectOverride";
	static constexpr const char *reconnect_key = "Reconnect";
	static constexpr const char *retry_delay_key = "RetryDelay";
	static constexpr const char *max_retries_key = "MaxRetries";
	/* The five RTMP socket options of one connection. Their profile-wide home is the [Output] section that
	 * Settings > Advanced > Network edits, and these are those same key names - the card and the Advanced
	 * page are one feature with two surfaces, and a value never lives in both. A destination that wants an
	 * answer other than the profile's carries them in its own section under NetworkOverride, which is the
	 * shape of the reconnect keys above and is there for the same reason: a value the user sets per
	 * destination is stored per destination (AGENTS 9.1). Every default matches what OBSBasic registers for
	 * [Output] and what the RTMP plugin registers for its own output (rtmp_stream_defaults), so a card that
	 * never touched its switch cannot change what a session does. */
	static constexpr const char *bind_ip_key = "BindIP";
	static constexpr const char *ip_family_key = "IPFamily";
	static constexpr const char *dyn_bitrate_key = "DynamicBitrate";
	static constexpr const char *socket_loop_key = "NewSocketLoopEnable";
	static constexpr const char *low_latency_key = "LowLatencyEnable";
	static constexpr const char *network_override_key = "NetworkOverride";
	/* The profile-wide streaming section those defaults live in. */
	static constexpr const char *profile_section = "Output";

	using list_type = std::vector<StreamingDestination>;

	void Load(config_t *profile_config, const std::filesystem::path &profile_dir);
	/* Write the model to disk: the ini keys, the JSON file of every listed destination, and the file
	 * removals recorded by destroy(). Structural edits (create/rename/enable/destroy) only touch memory,
	 * so the settings dialog can stage them behind Apply/OK and drop them on Cancel. */
	bool Save();

	const list_type &destinations() const { return destinations_; }
	StreamingDestination *find(std::string_view id);
	const StreamingDestination *find(std::string_view id) const;

	/* ids are ASCII, short and filesystem-safe: [a-z0-9_-], at most 32 characters. */
	static bool validId(std::string_view id);
	/* "twitch" -> "twitch", or "twitch_2" if that name is **held** (see idReserved). Also used to
	 * normalise a user-typed name. */
	std::string makeId(std::string_view base) const;

	/* ---- What makes an id unavailable, and what makes it available again (Q22) ----------------------
	 *
	 * WHY A NAME WAS EVER BURNED. The id is the address of a card's state: the [Stream-<id>] section, the
	 * service_/stream_/stream_encoder_/provider_ files, the encoder definitions that say "this rendition belongs
	 * to that card", and any other card's shared_from track that points at it. Hand that address to a second
	 * destination while any of them still exists and a stale reference resolves to an unrelated card - which
	 * is what Q22 forbids. The rule that shipped was the cheap form of it: destroy() appended every removed
	 * id to [Streaming] Retired= and **nothing ever removed an entry**, because libobs offered no
	 * config_remove_section and the burn list stood in for deleting the section. The name was gone forever -
	 * measured 2026-12-19 on the review profile, where a card deleted two sessions earlier still held
	 * "twitch_2" out of the Add dialog with four unread lines of its own section as the only witness.
	 *
	 * WHAT CHANGED. Retirement is now **computed from the state**, not accumulated by history: an id is held
	 * while something can still reach it, and Save() erases what the delete owns (files, section, definition
	 * claims) so that normally nothing can. The persisted list stays as the belt - destroy() still records
	 * the id, and a delete that could not clear everything keeps it there, naming the holder in the log. The
	 * fail-safe direction is deliberate: anything this class cannot check (a pool that failed to parse, a
	 * connection the session still has up) keeps the id burned rather than freeing it. */
	bool idTaken(std::string_view id) const;
	bool idRetired(std::string_view id) const;
	/* The whole answer: the id is held if it is listed, retired, or anything still names it. The Add
	 * dialog's suggestion and the typed-id check both read this, so the list cannot suggest a name that the
	 * same dialog would refuse. */
	bool idReserved(std::string_view id) const;
	/* Why an id is still held, in the words a refusal and the log carry. Empty when the id is free. */
	std::vector<std::string> idHolders(std::string_view id) const;
	/* What the model still holds **beside the list** for one id, whether or not a card lives under it.
	 *
	 * Three homes, each keyed by the id string rather than by the card: the staged reference file, the
	 * ladder preview its fetch brought back, and the [Stream-<id>] keys the page staged. The card struct
	 * itself goes with destinations_, so anything left in these three is a claim about a card that no
	 * longer exists - and since the delete now frees the id (this file's computed retirement), the NEXT
	 * card under that name reads them as its own. Measured 2026-12-19 on the review profile: a destination
	 * removed, applied and added back under the same id answered "no endpoint yet" in its Service section
	 * and `17160 kbps • 3 tracks` in its header, because the preview and the staged address of its
	 * predecessor still said what that card's provider had answered - and the next Apply would have
	 * flushed those staged keys into the new card's section.
	 *
	 * Answered per id and not per card on purpose: a reader that resolved the card first could not see a
	 * leak for an id nobody holds, which is the exact state the delete has to prove empty. */
	struct CardSideState {
		bool refs_present = false;
		bool refs_staged = false;
		size_t refs_video = 0;
		size_t refs_audio = 0;
		size_t refs_renditions = 0;
		bool preview = false;
		size_t preview_renditions = 0;
		std::vector<std::string> staged_keys;
	};
	CardSideState cardSideState(std::string_view id) const;
	/* The definitions the pool still carries that the app fabricated for a card nobody names any more -
	 * the seed `Add destination` and the load pass make (`<display name> video`, no shape claim). The
	 * delete's witness beside `cardSideState()`: a removed card leaves its own defs behind otherwise, and
	 * the next card under that name is handed its predecessor's encoder. */
	std::vector<std::string> unownedFabricatedDefs() const;
	/* The frontend's answer to "does something **running** still name this id" - a destination whose
	 * connection is up, an encoder lease the session holds. The data layer cannot see the runtime, and the
	 * burn decision has to. Installed before Load() (which prunes the list) by both models that use one. */
	using ExternalIdHolderProbe = std::function<void(std::string_view id, std::vector<std::string> &out)>;
	void setExternalIdHolderProbe(ExternalIdHolderProbe probe) { id_holder_probe_ = std::move(probe); }
	/* Load() swept the leftover of its own earlier delete (a section nothing reads). The caller's cue to
	 * persist the profile, exactly as importLegacyLayout() is. */
	bool sweptRetiredState() const { return swept_retired_state_; }
	/* Hand the pruned list to [Streaming] Retired=. Only the object that persists the profile calls this -
	 * OBSBasic right after a load, beside its SaveSafe. The settings dialog must not: its Apply reaches
	 * Save(), which writes the key itself, and a page the user cancelled has no business rewriting the
	 * profile behind them (§9.12: a field's signal writes memory, the dialog's Apply writes the profile). */
	void writeRetiredListToProfile();

	/* Creates an empty destination (no video tracks yet - a new destination is filled by fetching
	 * the service's own recommendation, not by copying another destination). An empty requested_id
	 * derives one from the display name. Nothing is written until Save() is called. */
	StreamingDestination *create(std::string_view base, const std::string &display_name, QString *error);
	StreamingDestination *createWithId(std::string_view requested_id, const std::string &display_name,
					   QString *error);
	bool setDisplayName(std::string_view id, const std::string &display_name);
	bool setEnabled(std::string_view id, bool enabled);
	/* Order of the list = order shown in the UI, and "first enabled destination" is what the legacy
	 * API and the websocket status report (Q42), so reordering is a real feature, not cosmetics. */
	bool reorder(const std::vector<std::string> &ids);
	/* Refuses while another destination references this one, so a shared encoder never ends up defined
	 * by a missing destination. The files are only deleted by the next Save(). */
	bool destroy(std::string_view id, QString *error);

	/* Files this profile needs for clone/export/import, beside the always-present ones. */
	std::vector<std::string> profileFileNames() const;

	/* Short human-readable summaries for the settings page: "<service type> / <provider or server>"
	 * (empty when nothing is configured yet) and the number of video tracks in the JSON file. */
	std::string serviceDescription(std::string_view id) const;
	size_t trackCount(std::string_view id) const;

	/* What one destination puts on the wire, in kbps, so the page can show it.
	 *
	 * The number is the rate the connection can **peak** at, not the rate it aims at: a VBR or ABR encode
	 * uploads up to its ceiling (`EncoderUploadBitrateKbps`), and a bandwidth budget built from averages
	 * is a budget the wire can outgrow.
	 *
	 * Video, in the order the sources are consulted: the destination's own video tracks (the shape a
	 * profile written by the old per-destination layout carries), then the encoder **definitions** this
	 * card references - one encode per slot, which is the plan a multi-track card runs - then the
	 * card's legacy bitrate override (read-only, and migrated into a definition on load), then the shared
	 * advanced-mode encoder file (and a profile still in simple mode keeps it in [SimpleOutput]); the last
	 * two are reported with `shared_video` / `own_encoder` so the value is not mistaken for what the
	 * card's tracks say. Audio is the referenced audio defs, then the profile's streaming audio: the
	 * per-destination audio bitrate override is retired (2026-12-15), so no card number is read here.
	 *
	 * What a destination uploads is its own copy: sharing an encoder saves encoding time, not bandwidth.
	 * A card whose provider ladder owns the connection costs the ladder's renditions, and the settings
	 * page folds that over this breakdown (`ApplyLadderCost`) - the model cannot see a ladder the dialog
	 * fetched, so the fold lives where the card is. */
	struct BitrateBreakdown {
		long long videoKbps = 0;
		long long audioKbps = 0;
		bool shared_video = false;
		/* True when the video number is the destination's own, because the destination asked for an
		 * encoder of its own; the number is then not something another connection shares. */
		bool own_encoder = false;
		/* True when the numbers are the sum of the definitions this card references - its own
		 * encodes, each at its peak - which is neither the shared encoder's number nor a
		 * per-track file's. */
		bool owns_encodes = false;
	};
	BitrateBreakdown bitrateFor(std::string_view id) const;

	/* The legacy video bitrate override of one destination, kept READ-ONLY for the load migration and the
	 * cost line - see the key's comment above. A destination that wants a picture rate of its own names a
	 * definition and edits its bitrate there (the card's Tracks section, the encoder-definitions pane);
	 * that is the only route the encoder path reads, so there is no setter here (AGENTS 9.13). It only
	 * speaks for a destination that has no video tracks of its own, where the per-track values of
	 * stream_<id>.json already add up to a bitrate. */
	struct VideoBitratePolicy {
		bool overridden = false;
		long long kbps = 0;
	};
	VideoBitratePolicy videoBitratePolicy(std::string_view id) const;
	/* What the shared stream encoder uploads: the bitrate the profile's advanced video encoder settings
	 * write into streamEncoder.json (0 when the file or the field is missing). */
	long long profileVideoBitrateKbps() const;

	/* E5, the per-destination audio bitrate override, is retired (2026-12-15): every connection of a
	 * session uploads the profile's shared stream audio encoders, and what differs per card is which
	 * mixes go up - AudioTrackSelection below - never what they cost. AdvancedOutput no longer asks, and
	 * the keys are swept by the profile loader that owns the file (OBSBasic.cpp, AGENTS 9.5). */

	/* The audio this destination uploads, on its card: which of the six mixes go up, and whether the
	 * service's VOD copy rides along. The card's row takes one of two shapes, because a named provider
	 * and a hand-typed endpoint answer different questions - the advanced Output page said the same
	 * thing with the two pages of a stacked widget:
	 *
	 *   radios 1-6 - this connection uploads one mix, chosen by number. That is what a provider the
	 *     list names takes, and what a WHIP endpoint takes (its output negotiates one audio section);
	 *   checkboxes 1-6 - one track per mix ticked, in tick order on the wire. A hand-typed endpoint
	 *     (rtmp_custom) is where that belongs: nobody but the user knows what its ingest understands,
	 *     and the tracks are the endpoint's own support, not the provider API's (AGENTS 3e).
	 *
	 * The VOD row - a second copy of one mix, the shape Twitch takes - exists only for a service that
	 * supports one, the same list the output handler checks (ServiceSupportsVodTrack).
	 *
	 * Every number resolves with the profile's [AdvOut] value behind the card's own key, so a profile
	 * that never wrote these rows streams what it always streamed, and `own_*` says which of the three
	 * the card wrote - the state the row's tooltip, the card's cost line and the session log name. */
	struct AudioTrackSelection {
		int mixer_idx = 1;          /* 1..6: the mix a one-track connection uploads */
		unsigned mask = 0;          /* the mixes a multi-track connection uploads; 0 = the one-mix state */
		bool multi = false;         /* the checkbox shape (a hand-typed endpoint) */
		bool vod_available = false; /* the endpoint's service takes a VOD copy at all */
		bool vod_enabled = false;
		int vod_idx = 1; /* 1..6 */
		bool own_mixer = false;
		bool own_mask = false;
		bool own_vod = false;
		/* Why the answer is "no copy", filled only when it is: the service takes none, the copy is
		 * switched off, no mix number was named, the copy names the mix that is already going up, the
		 * copy names a mix the card uploads beside it. A card's unticked box, the cost line and the
		 * session's `vod track none` all say the same words for five different states, and a hand-typed
		 * endpoint behind a developer switch cannot tell them apart from the window: a number the user
		 * edited that is not honoured has to name its reason (AGENTS 9.14), and a session has to be
		 * readable from its log (AGENTS 9.11). */
		std::string vod_refusal;
	};
	AudioTrackSelection audioTrackSelection(std::string_view id) const;
	/* Resolved for the engine, in the units a connection is wired with: the mixer of the single track
	 * (1..6, never 0), the mix mask (0 = upload the single mixer), and the VOD copy's mixer (1..6, and
	 * 0 for "no copy": a service that takes none, a card that switched it off, or a copy of the mix
	 * that is already going up - the three cases the advanced page's own rule lists). */
	int audioTrackMixerIdx(std::string_view id) const;
	unsigned audioTrackMask(std::string_view id) const;
	int vodTrackMixerIdx(std::string_view id) const;
	/* The mixes this card uploads, as the **list** the wire numbers them in: the set bits of the mask in
	 * ascending order, or the single mix of [AdvOut] TrackIndex when the card names no mask (the answer is
	 * never empty while a config is loaded - a connection always carries one track). The VOD copy is not in
	 * it: that is a second track of one mix, named by vodTrackMixerIdx, and folding it in would put one
	 * encoder on two wire slots, which is the rule that function already guards.
	 *
	 * This is the one answer to "which tracks does this card upload". The cost line, the count beside it and
	 * the definitions pane's auto-population all read it, because three loops over the same bitmask is how a
	 * card comes to print a number its connection does not carry (AGENTS 9.14). */
	std::vector<int> audioTrackMixes(std::string_view id) const;
	/* The bitrate the profile declares for one mix (1..6) - the number the cost line sums. Clamped to what
	 * the codec delivers is a different question, and the encoder's own answer is
	 * ProfileTrackAudioBitrate (audio-encoders.hpp). 0 for a mix the profile never named. */
	long long audioMixBitrate(int mix) const;
	/* The words of the refusal, for the session line that prints `vod track none`: empty when a copy
	 * exists, and empty for a card that never touched the row - it asked for nothing, so "no copy"
	 * needs no explanation. */
	std::string vodTrackRefusal(std::string_view id) const;
	/* The writes of the card's row. An out-of-range mixer writes nothing: a radio row always answers
	 * 1..6, and 0 arriving here means a caller that has no row to read. */
	void setAudioTrackMixer(std::string_view id, int idx);
	void setAudioTrackMask(std::string_view id, unsigned mask);
	void setVodTrackPolicy(std::string_view id, bool enabled, int idx);
	/* global.ini's EnableCustomServerVodTrack, handed in by the frontend at load: the developer escape
	 * that lets a hand-typed endpoint state a VOD copy (the escape the advanced page already has). The
	 * storage layer does not read the app's config, so the answer arrives as a flag, and its default
	 * is the config's own default - off - so nothing moves for a profile that never set it. */
	void setVodTrackForCustomServer(bool enabled, config_t *profile_config);
	bool vodTrackForCustomServer() const { return vod_for_custom_server_; }
	/* The switch's read, shared by every caller (OBSBasic::LoadStreamingDestinations, the destinations page's
	 * staged model, the advanced Output page): global.ini's EnableCustomServerVodTrack, or the same key in a
	 * profile's [General]. Pass the profile config, and the per-profile form works without a global write. */
	static bool vodTrackSwitchEnabled(config_t *profile_config);

	/* The profile's encoder definition pool (encoders.json) and what each destination references
	 * (stream_encoder_<id>.json): the storage half of per-destination encoder settings. A destination
	 * that names defs encodes what the defs say, verbatim; one that names none runs the legacy paths. */
	const EncoderPool &encoderPool() const { return pool_; }
	EncoderPool &encoderPool() { return pool_; }
	EncoderRefs encoderRefs(std::string_view id) const;
	/* Staged in memory, written by Save(): the slot lists of one destination's reference file. */
	void setEncoderVideoRefs(std::string_view id, std::vector<std::string> ids);
	void setEncoderAudioRefs(std::string_view id, std::vector<std::string> ids);
	/* Stage the defs this card's ladder uploads, in the provider's rendition order - the durable twin of the
	 * dialog's fetched-rendition map, and the only record that survives a reopen for a rendition the fetch matched
	 * onto a definition another card created (EncoderRefs::renditions). Staged like the slot lists:
	 * Apply writes it, Cancel drops it. */
	void setLadderRenditionRefs(std::string_view id, std::vector<std::string> ids);

	/* How the reference graph uses one def: slotCount is the number of wire positions naming it (one def on
	 * two slots is two encoder objects and two encode passes), cardCount the distinct destinations among
	 * them. The pair is what every count in the UI prints - a bare number hides which is which (D12 = (c)).
	 * The names must not be "slots": Qt's qtmetamacros.h defines `#define slots slots` outside moc runs,
	 * and MSVC rejects a member declared with that macro-ized name. */
	struct EncoderUse {
		long long slotCount = 0;
		long long cardCount = 0;
	};
	EncoderUse encoderUse(std::string_view def_id) const;

	/* encoderOwnership() went with the card's video tick (2026-12-15): it answered from the reference list
	 * or from the retired VideoBitrateOverride switch, nothing called it, and a reader of a retired setting
	 * is how that setting outlives its widget (AGENTS 9.5). Who encodes is EncoderRefs::video - see
	 * encoderUse() and defUsage() above, which every real consumer reads. */

	/* Every slot that names a def: which card, which list, which position - the "in use by N slots on
	 * M cards" count and the delete-in-use refusal both read this. A card whose provider ladder arms the
	 * video contributes its **audio** slots only: its video list is the seed entry, not a track (AGENTS
	 * 9.13), and counting it is what held a Go-Live card's definition undeletable. */
	struct DefUsage {
		std::string destId;
		bool video = true;
		int slot = 0;
	};
	std::vector<DefUsage> defUsage(std::string_view defId) const;
	/* Drop a removed definition out of every card's video list. Called by both pool-removal paths so a def
	 * cannot leave a dangling id behind (AGENTS 9.13: a slot is absent, never null). */
	void purgeDefFromVideoRefs(std::string_view def_id);
	/* The audio a destination's stream carries: the profile's selected mixes, plus the VOD track copy
	 * for a service that uses one. */
	long long streamingAudioKbps(std::string_view id) const;
	/* The same enumeration as a count, because the card's multi-track info line answers "how many
	 * tracks", and a second rule for the same list would drift from the bitrate one. 0 means the
	 * profile selects no mix at all, which is not a stream. */
	int streamingAudioTrackCount(std::string_view id) const;
	/* The video tracks this destination will upload, counted the same way for the card, the probe and the
	 * session: the greatest of its own tracks file (trackCount), the slot list in its encoder reference
	 * (EncoderRefs::video - B11 wires every slot), and the renditions of its ladder
	 * (ladderVideoTrackCount), floored at 1 because a connection with no video track is not a stream: the
	 * card that names nothing is a state the load pass repairs (migrateSharedCardsToOwnDefs), and the floor
	 * only reports it before that pass could - the profile's stream encoder is a seed, never a track
	 * (AGENTS 9.13). One rule, because the card's tracks line and the wire have
	 * to be countable against each other - and the ladder is the widest of the three because the session
	 * obeys it: the fan-out puts a destination in multitrackIds on hasMultitrackLadder and
	 * PrepareMultitrackSession attaches one encoder per rendition, so a card whose provider answered with five
	 * renditions uploads five video tracks whatever its slot list says (AGENTS 9.13, 9.16).
	 * The developer-mode flag arrives as an argument for the reason it does for the two reads below: the
	 * storage layer does not reach the app's command line. */
	size_t videoTrackCount(std::string_view id, bool developer_mode) const;
	/* The renditions of this card's ladder, in the precedence a prepare resolves them: the document this
	 * dialog's request brought back (ladderPreviewRenditionCount - the answer to the claim the card
	 * carries now), else the video defs a fetch staged in the pool with origin "provider:<id>" and Apply
	 * wrote (B2, the answer that survives a reopen), else the encoder_configurations of the profile's
	 * stored document, else - in developer mode - of the destination's ladder file. Counted only
	 * while this card is armed to stream a ladder (hasMultitrackLadder is the fan-out's own test), so defs
	 * an earlier Apply left in the pool answer 0 for a card whose Go-Live switch is off, which is the
	 * state of that connection: it runs the profile's one encode. */
	size_t ladderVideoTrackCount(std::string_view id, bool developer_mode) const;
	/* The loader-safe twin of the count above, and the predicate the encoder reference files are decided
	 * by: does this card's connection run on a provider ladder, judged from what is ON DISK - a video def
	 * this card's fetch staged (origin "provider:<id>"), the profile's stored ladder document, or the
	 * developer-mode ladder file - with the card's Go-Live tick in front of all three.
	 *
	 * It exists because ladderVideoTrackCount() gates on hasMultitrackLadder(), which resolves the address
	 * a BUILT-IN service ships through the service registry - and StreamingDestinations::Load() runs before
	 * obs_load_all_modules2() registers rtmp-services. Measured on this round's first builds: a Twitch card
	 * with six staged renditions reported "the ladder on disk holds 0 rendition(s)" beside
	 * `service type 'rtmp_common' is not available`, and the pass that removes a Go-Live card's seeded
	 * definition removed nothing. AGENTS 9.5's loader rule, one level deeper than the file had it: a helper
	 * that looks file-based can ask a registry for you.
	 *
	 * The LOAD reader. Its sibling below is the reader for the widgets, and the two differ on purpose:
	 * migrateSharedCardsToOwnDefs() decides what a reference file keeps and must see only what is on
	 * disk, while a card must also show a ladder its provider has answered with but the user has not
	 * Applied yet. A card whose provider has never answered at all has no ladder anywhere, is judged
	 * plain, and keeps its own definition; the first fetch that stages renditions makes the next load
	 * sweep it. */
	bool providerLadderArmsVideoOnDisk(std::string_view id, bool developer_mode) const;
	/* Does this card's connection run on a provider ladder, judged from everything the DIALOG holds -
	 * what is on disk, plus the ladder a fetch brought back and the user has not Applied.
	 *
	 * This is the predicate the widgets answer from. The two are not interchangeable in either
	 * direction: the load pass may not read a preview, because a fetched answer is not a setting and a
	 * recommendation must not delete a reference file nobody confirmed (the user's rule of 2026-12-19 -
	 * a fetch recommends, Apply is what overwrites), while a card judged on disk alone cannot show the
	 * ladder it was just given, which is the report this exists for: after fetching, "the only video
	 * track there is still 2160p60 av1" while the header line had already moved - the header counts the
	 * preview through ladderVideoTrackCount() and the rows did not (AGENTS 9.1: one derived state, one
	 * owner, restated on every change of the values it derives from). */
	bool providerLadderArmsVideoInDialog(std::string_view id, bool developer_mode) const;
	/* Whether this card is **authored** as a Go-Live card right now - judged from the user's decision, not
	 * from the provider's answer: the tick is on and the endpoint has a ladder to ask for (or a
	 * developer-mode file to read). The pair is the session's own arming rule (multitrackEnabled() &&
	 * multitrackLadderSourcePresent(), the body of hasMultitrackLadder), which is why the card cannot be
	 * judged on less: a ticked card whose provider stays silent is a connection the session REFUSES (AGENTS
	 * 9.13, the plain-settings fallback removed on the user's call of 2026-12-17), so offering its plain
	 * authoring controls while the answer is pending is AGENTS 9.2's control whose every answer is "the
	 * ladder says no". Measured 2026-12-19 through the one gap in providerLadderArmsVideoInDialog(): the
	 * person switched the provider on, and until the answer arrived - which a dead round trip means never -
	 * the Tracks section kept the profile's seeded definition with Add and Remove Video Track beside it,
	 * which is the report this exists for ("user enables golive but sees old non golive settings for
	 * renditions").
	 *
	 * What stays behind providerLadderArmsVideoInDialog() is the HALF that destroys something: dropping the
	 * seeded video reference (dropSeededVideoRefsForLadderCard) waits for renditions that actually exist, because
	 * a recommendation may not take a track away from a card the user might still untick. */
	bool providerLadderOwnsVideoRoute(std::string_view id, bool developer_mode) const;
	/* Drop the video references the app itself seeded onto a card that has just been given a ladder, in
	 * the DIALOG's staged model - so the card stops displaying a track no route attaches the moment the
	 * provider answers, instead of waiting for a restart to run migrateSharedCardsToOwnDefs().
	 *
	 * It is the load pass's ladder branch with the same classifier (seeded_def_origin, or the legacy
	 * fingerprint of isAppSeededVideoDef) and the same limit: only the app's own fabrication goes, never
	 * a definition a person authored, because that one is the plan for the connection this card runs the
	 * moment its endpoint is the user's own RTMP server or the Go-Live tick is off.
	 *
	 * It writes NOTHING to disk: the reference files are written by Save(), which is what the dialog's
	 * Apply calls. That is the half of the user's rule of 2026-12-19 that keeps a fetch a recommendation
	 * - Apply commits it, Cancel drops it, and the definition stays in the pool either way. Returns the
	 * number of references dropped, which the caller logs. */
	size_t dropSeededVideoRefsForLadderCard(std::string_view id, bool developer_mode);
	std::string serviceType(std::string_view id) const;
	/* The protocol of the endpoint a destination publishes to, as its service reports it ("rtmp",
	 * "srt", "rist", "whip"); empty when nothing describes an endpoint. The per-destination form of the
	 * question the old `allowsMultiTrack()` answered from the profile's service, which in a session of
	 * several endpoints decides one card's tracks by another card's protocol. */
	std::string serviceProtocol(std::string_view id) const;
	/* Can an endpoint of this protocol carry more than one audio track?
	 *
	 * This is the endpoint's own support and nothing to do with the GoLive API (AGENTS 3e): SRT and RIST
	 * carry per-codec tracks in MPEG-TS; RTMP carries them in the enhanced-RTMP multitrack packets this
	 * fork's muxer writes (flv-mux.c's AUDIO_PACKETTYPE_MULTITRACK and MULTITRACKTYPE_MANY_TRACKS,
	 * rtmp-stream.h's audio_headers[MAX_OUTPUT_AUDIO_ENCODERS]) - the same connection that already
	 * publishes a multitrack-video ladder's several video tracks. WHIP is the exception: whip-output.cpp
	 * reads obs_output_get_audio_encoder(output, 0) and offers one audio section, so a second mix has
	 * nowhere to go. Whether an ingest understands the representation is the user's judgement, so this
	 * answers the wire's capacity and never blocks a selection. */
	static bool protocolAllowsMultiTrackAudio(const char *protocol);
	bool allowsMultiTrackAudio(std::string_view id) const;

	/* What one destination uploads to, however it is described: a staged edit while the settings dialog
	 * holds one, otherwise the destination's own service_<id>.json, otherwise the profile's service.json
	 * when the destination follows it. Everything is empty when nothing describes it - such a destination
	 * cannot be started, which is the state a freshly added one is in until the user gives it an
	 * endpoint. The provider/server split mirrors what the service settings of libobs hold: a provider
	 * picked from the list of a known service fills in the ingest itself, a custom server is typed. */
	struct ServiceEndpoint {
		std::string type;     /* rtmp_custom, rtmp_common, whip_custom, ... */
		std::string provider; /* settings.service */
		std::string server;   /* settings.server */
		std::string key;      /* settings.key */
		bool configured = false;
	};
	ServiceEndpoint serviceEndpoint(std::string_view id) const;

	/* Which of the two descriptions this destination uses, and what the profile's default service is
	 * (the file the Stream settings page writes) for the page to name it. A destination with neither
	 * flag is unconfigured; profileServiceAvailable() says whether there is a default to follow. */
	bool ownsService(std::string_view id) const;
	bool followsProfileService(std::string_view id) const;
	bool profileServiceAvailable() const;
	ServiceEndpoint profileServiceEndpoint() const;

	/* Give a destination an endpoint of its own: settings_json is the service settings object as JSON
	 * (the same shape the profile's service.json holds), so every field a service type needs survives -
	 * the card editor only builds it, the model owns the file. Staged in memory until Save() writes
	 * service_<id>.json, like every other change the settings dialog makes.
	 * Refuses (and reports through conflicting_id) when another destination already uploads to the same
	 * place with the same key - Q31: two destinations may serve the same provider, never the same
	 * stream, and the second connection would only get an ingest's "already live" error. */
	bool setService(std::string_view id, const std::string &type, const std::string &settings_json,
			std::string *conflicting_id, QString *error);
	/* Take the destination's own endpoint away again. follow_profile_service puts it back on the
	 * profile's default service; with false it ends up with no endpoint at all. The file is deleted by
	 * Save(), not here, so Cancel keeps the previous state. Following the profile's default service is
	 * refused the same way setService() refuses, naming the destination that already uploads there. */
	bool clearService(std::string_view id, bool follow_profile_service, std::string *conflicting_id,
			  QString *error);

	/* One setting of a destination's service, read and written without the caller having to know the
	 * endpoint's shape. This exists for the multitrack ladder address: every destination negotiates a
	 * ladder of its own, the address is a service setting (GoLiveAPI_Network.cpp reads it verbatim), so
	 * the destination's card edits it here and it lands in that destination's service_<id>.json.
	 *
	 * A destination that follows the profile's service has no settings of its own for the key to live
	 * in, so the first write stages the service it resolves to now - its type and its settings as they
	 * stand - as the destination's own and carries the key on top of that. That is what "this
	 * destination has an address of its own" means in storage, and setService() gets to refuse an
	 * endpoint that duplicates another destination's stream exactly as the page's endpoint editor does.
	 * An empty value removes the key, which puts the destination back on the address its service ships. */
	std::string serviceSetting(std::string_view id, const char *key) const;
	bool setServiceSetting(std::string_view id, const char *key, const std::string &value,
			       std::string *conflicting_id, QString *error);
	/* The same key read with **no fall-through at all**: only what this destination's own
	 * service_<id>.json - or a staged edit of it - carries. serviceSetting() answers from the service
	 * the endpoint resolves to, which is not this destination's value twice over: for a card that
	 * follows the profile it is the profile's settings, and for a card that owns a built-in provider it
	 * is the fields rtmp-common.c copies out of services.json into the service it creates. A widget
	 * that asks "did the user write this on this card" must not read that: the ladder-address box came
	 * up ticked on every built-in card, and un-ticking it cleared a value the file never held (t68).
	 * The address a session dials is the other read - multitrackLadderAddress(), own first, shipped
	 * second (AGENTS 9.1) - so keep the two: one answers the user, the other the stream. */
	std::string ownServiceSetting(std::string_view id, const char *key) const;

	/* The ladder is the switch. A destination is a multitrack-video session when it has a ladder to ask
	 * for: the address its card carries - multitrackLadderAddress(), the destination's own value first (a
	 * staged edit counts) and else the address its service ships, which is what a built-in provider carries
	 * in services.json and what the stream start dials - or, in developer mode, a hand-authored ladder of
	 * its own, carried as a file path or as the profile's own document. Nothing else gates a session: the
	 * retired EnableMultitrackVideo bool had no per-card widget, and one global switch cannot name the
	 * several ladders a page of destinations asks for (AGENTS 9.1). The ladder's own video-track count
	 * decides how many tracks go on the wire, and a refused fetch falls back to the plain path, so there is
	 * no switch left to reach for. */
	std::string multitrackLadderAddress(std::string_view id) const;
	/* The order the two sources are taken in, stated once: what the destination carries of its own, else
	 * what its service ships. The model's read above is a call to this. The settings page has to answer the
	 * same question about its *staged* values - the endpoint the user just typed, before Apply wrote it -
	 * and if it copies the rule instead, the card's Fetch button and the stream start disagree about
	 * whether an address exists, which is the drift AGENTS 9.1 forbids. */
	static std::string multitrackLadderAddressFrom(const std::string &own, const std::string &shipped);

	/* The hand-authored ladder document: this destination's MultitrackVideoConfigOverride, and the
	 * [Stream1] key of the same name for a destination that inherits that section (configString() resolves
	 * both, so one call is the whole rule). It is the twin of the developer-mode ladder file - the same
	 * document, carried in the profile instead of a path - and the ladder the Stream tab's retired expert
	 * JSON box used to write. A destination with a custom service (no provider address) and no ladder file
	 * has no other ladder to read, so the document counts as a ladder: the box's replacement (the
	 * per-destination track table) has not landed, and a profile that carried one kept streaming plain RTMP
	 * with its ladder ignored (measured 2026-11-21: the session's only multitrack line was the retirement
	 * note). Read as a document, never applied to anything: it is the encoder set, not a preference.
	 *
	 * Two facts the reader has to carry, both learned from a session that streamed to a real provider:
	 *
	 * - The box stored its text **wrapped**: {"text":"<the document>"} - its writer was SaveConfigText
	 *   (config_set_string of a one-member obs_data) and its reader was DeserializeConfigText
	 *   (obs_data_get_string(data, "text")). The reader re-added for the profile key read the raw value,
	 *   so the wrapper reached the provider-document parser, which found one member named "text" and no
	 *   encoder_configurations; the session logged "MultitrackVideoOutput: Missing video encoder
	 *   configurations" and the destination streamed plain RTMP with the profile's encoder and the
	 *   profile's stream key, while the provider - which names the ingest endpoint and, in
	 *   endpoint.authentication, the key the publish uses - was never asked (measured 2026-11-22 on the
	 *   twitch_test profile, 4953 bytes of wrapper). The wrapper is unwrapped here; a raw document written
	 *   into the profile by hand (the shape the gate fixtures carry) keeps working.
	 *
	 * - A document with no encoder_configurations is not a ladder: it arms nothing (hasMultitrackLadder)
	 *   and feeds nothing (PrepareMultitrackSession), and the state says which of the three cases a caller
	 *   is in, so the session's log names the reason a destination streams plainly instead of leaving a
	 *   silent fallback behind (AGENTS 9.11: a session must be readable from its log). */
	enum class LadderDocumentState : int {
		None,       /* the profile carries no document */
		Usable,     /* a provider document with encoder configurations */
		NotALadder, /* a document that parses and carries none - the retired box's half-written state */
	};
	LadderDocumentState multitrackLadderDocumentState(std::string_view id) const;
	/* The document itself, in the provider's shape; empty unless the state is Usable. */
	std::string multitrackLadderDocument(std::string_view id) const;
	/* The rendition count of the two ladders nobody fetched: the profile's stored document, and in developer
	 * mode the destination's ladder file. Both are the plan a prepare runs - the document goes to
	 * PrepareMultitrackSession as custom_config, the file is read as written - and create_video_encoders
	 * attaches one encoder per encoder_configurations entry, so a card that reports its ladder has to
	 * count that same array (AGENTS 9.14: the number on the card is the number on the wire). Absent, not
	 * an array, unparseable, or unreadable all answer 0: the provider's document is input, and a widget's
	 * read must not fault on a shape it did not expect - the asymmetry t44 pins for the fetch. */
	size_t ladderDocumentRenditionCount(std::string_view id) const;
	size_t ladderFileRenditionCount(std::string_view id) const;

	/* A ladder document judged from its own text, with no destination and no profile in the way: the
	 * same parser the session reads (ladderDocumentOf - which unwraps the {"text":"…"} shape the retired
	 * Stream-tab box wrote and requires a non-empty encoder_configurations), so the control that accepts a
	 * file and the code that runs it cannot disagree about what a ladder is (AGENTS 9.14: one mechanism per
	 * computation). The import control classifies with these before it writes anything, and the card's
	 * state line and the gate case read the same verdict the prepare will act on. */
	static LadderDocumentState ladderDocumentStateOf(const std::string &document);
	static size_t ladderDocumentRenditionCountOf(const std::string &document);

	/* The per-destination ladder import - the provider-shaped JSON a person hands this card.
	 *
	 * It is the authoring surface of a key this fork has always **read** and never **offered**: the Stream
	 * tab's expert JSON box was retired together with its widget (AGENTS 9.11 keeps its reader because the
	 * value was the only way to express the setting), and since then the only way to give a hand-typed
	 * endpoint a ladder was to edit basic.ini by hand. The document lands in this destination's
	 * MultitrackVideoConfigOverride - the key BasicOutputHandler feeds as custom_config when the destination
	 * carries no provider address to ask, behind the developer-mode file and behind the provider - and the
	 * path it came from lands in MultitrackVideoConfigOverrideSource, which is display only: a path names a
	 * machine (AGENTS 9.21), so nothing that decides a stream reads it.
	 *
	 * Only a custom endpoint is offered this control (isCustomEndpoint). Where a provider ships the
	 * ladder, the provider is its author, and a stored document beside it is exactly the state that
	 * outranked a live GetClientConfiguration request in the 2026-11-22 session.
	 *
	 * Clearing stores the empty string rather than removing the key: the config API has no erase, and
	 * every reader of this key already treats an empty value as absent (ladderDocumentStateOf answers
	 * None), which is the one state the card, the cost line and the session have to agree on. */
	void setMultitrackLadderDocument(std::string_view id, const std::string &document,
					 const std::string &source_path);
	void clearMultitrackLadderDocument(std::string_view id);
	std::string multitrackLadderDocumentSource(std::string_view id) const;

	/* Is this destination's endpoint one the person typed, rather than a provider OBS ships? The predicate
	 * that owns the ladder-import control's visibility (AGENTS 9.2: the row is built for every card and
	 * shown by this rule, never by a build-time test of the endpoint). A destination with no endpoint yet
	 * counts as custom: it is not a predefined service, and the entry it becomes is the own-server one -
	 * the same card the two Add buttons already author tracks for. */
	bool isCustomEndpoint(std::string_view id) const;
	/* The ladder this dialog's card fetched from its provider, as the staged model holds it: the
	 * provider's document, in memory with the dialog as its life, never written to the profile. A fourth
	 * home, and the one the counts read first - it is the answer to the claim the card carries now, and
	 * the prepare path dials the same request with the same claim at stream start, so the card's number
	 * and the encoders on the wire are answers to one question (AGENTS 9.14). The count is the size of
	 * encoder_configurations, the same array a prepare attaches one video encoder per entry of; a
	 * document that is empty, unparseable or carries no such array answers 0. */
	void setLadderPreview(std::string_view id, std::string document);
	void clearLadderPreview(std::string_view id);
	std::string ladderPreviewDocument(std::string_view id) const;
	size_t ladderPreviewRenditionCount(std::string_view id) const;
	bool hasMultitrackLadder(std::string_view id, bool developer_mode) const;
	/* The destination's own Go-Live tick: [Stream-<id>] EnableMultitrackVideo, the key the retired
	 * card checkbox used to write. It is back because the widget is back (AGENTS 9.11 - a value that is
	 * the only way to express a setting keeps its reader), and the loader stopped sweeping it: a key
	 * erased on load cannot be re-armed by a checkbox, the sweep **is** the retirement (AGENTS 9.5).
	 *
	 * The default is **on**, and that is not a preference - it is the migration. Every profile written
	 * before this tick existed has already lost the key to the sweep, and a reader that answered "off"
	 * for an absent key would take the multitrack session away from every destination that asks a
	 * provider today. The tick is therefore the opt-out a user reaches for, not a switch a profile has
	 * to survive.
	 *
	 * A profile key and not a service setting, deliberately: setServiceSetting() on a card that follows
	 * the profile stages the profile's whole service - stream key included - as the card's own, so a
	 * checkbox that only switches a feature off would detach a card that never wanted its own endpoint.
	 * The value is per destination either way (AGENTS 9.1). */
	bool multitrackEnabled(std::string_view id) const;
	/* What the card's "Enable GoLive API" tick **shows**. The stored key when the profile carries one; the
	 * default is the endpoint's own answer - multitrackLadderSourcePresent(), "is there a ladder to ask for
	 * (or to read)". A provider that ships no address and an endpoint the user typed by hand have no API to
	 * request anything from, so the switch starts off there and ticking it is how that destination is given
	 * an address; a service that ships one (Twitch/IVS), a card that was handed an address, and a destination
	 * with a developer-mode ladder file or a usable profile ladder keep the historic on.
	 *
	 * This changes no stream. The arming rule is multitrackEnabled() && multitrackLadderSourcePresent(), so
	 * the two reads answer the same for every destination that has a ladder, and for one that has none the
	 * engine's answer was already "plain session" - the pair is what t55 pins. The widget stops offering a
	 * request that could only refuse (AGENTS 9.2: the widget is the source of truth for what the UI offers,
	 * so it has to say what is true), and no profile written before this default moves. */
	bool multitrackTickState(std::string_view id, bool developer_mode) const;
	/* The same question as hasMultitrackLadder with the tick ignored: does this destination carry a
	 * ladder at all - an address to ask, a developer-mode ladder file, a usable profile document. The
	 * session's log keys on the pair, because a destination with a ladder whose card switched the API
	 * off is a decision that has to be named, and one that has no ladder is simply a plain stream. */
	bool multitrackLadderSourcePresent(std::string_view id, bool developer_mode) const;

	/* The service object of a destination, built from whatever describes it (a staged edit included, so
	 * the settings page can preview a destination that has not been written yet). Every destination needs
	 * one to start. Null when nothing describes it or its service type is not registered. */
	OBSService createService(std::string_view id) const;

	/* Resolved reconnect policy of one destination: the profile-wide [Output] values, replaced by the
	 * destination's own while ReconnectOverride is set. The defaults are registered by OBSBasic on every
	 * profile, so reading [Output] without a user value still gives what the output would use. */
	struct ReconnectPolicy {
		bool overridden = false;
		bool enabled = true;
		long long retryDelaySec = 2;
		long long maxRetries = 25;
	};
	ReconnectPolicy reconnectPolicy(std::string_view id) const;
	/* The profile-wide values an override replaces - what every destination without an override uses. */
	ReconnectPolicy profileReconnectPolicy() const;
	void setReconnectPolicy(std::string_view id, const ReconnectPolicy &policy);

	/* The five socket options of one RTMP connection, resolved for a destination: the profile-wide [Output]
	 * values that Settings > Advanced > Network edits, replaced by the destination's own keys while its card
	 * carries NetworkOverride.
	 *
	 * One switch for the group rather than five, because the five are one decision - which adapter this
	 * connection leaves by, and how it paces itself once it is open. A card that overrode bind_ip alone while
	 * inheriting the profile's family and pacing would describe a route nobody can name, and the log could not
	 * say which half came from where.
	 *
	 * The value vocabulary is the RTMP plugin's own (rtmp-stream.c's rtmp_update), and the card offers exactly
	 * the plugin's lists:
	 *   bind_ip            "default" (let the system route it), or an address the host has - the plugin treats
	 *                      an empty value and "default" alike, so neither can bind to nothing.
	 *   ip_family          "IPv4", "IPv6" or "IPv4+IPv6"; the plugin reads a hint only from the two
	 *                      four-character spellings, so "IPv4+IPv6" means "no preference" rather than both.
	 *   dynamic_bitrate    dyn_bitrate - refused by the plugin when the video encoder lacks
	 *                      OBS_ENCODER_CAP_DYN_BITRATE or when the output carries a streaming delay.
	 *   network_optimizations  new_socket_loop_enabled - Windows only, and forced off for an rtmps:// path.
	 *   tcp_pacing         low_latency_mode_enabled  - Windows only.
	 *
	 * An RTMP output reads all five; an SRT, RIST or WHIP endpoint opens its own socket and reads none of them
	 * (AGENTS 3e: a capability question has one owner), which is the rule the card renders. */
	struct NetworkPolicy {
		bool overridden = false;
		std::string bind_ip = "default";
		std::string ip_family = "IPv4+IPv6";
		bool dynamic_bitrate = false;
		bool network_optimizations = false;
		bool tcp_pacing = false;
	};
	NetworkPolicy networkPolicy(std::string_view id) const;
	/* What Settings > Advanced > Network edits, and what every destination without the override follows. Read
	 * from [Output] on every call rather than remembered, so a card whose switch is off follows a value the
	 * user changed on the Advanced page a second ago - that is the reason the page stays. */
	NetworkPolicy profileNetworkPolicy() const;
	void setNetworkPolicy(std::string_view id, const NetworkPolicy &policy);

	/* Non-video settings access, with the [Stream1] fallback for the imported destination.
	 *
	 * The fallback is the empty string, not nullptr: the common answer for a destination that carries no
	 * value of its own - which is every destination that asks a provider for its ladder - used to be a null
	 * pointer, and assigning that to a std::string is undefined: OBS took an access violation inside the CRT
	 * under BasicOutputHandler::PrepareMultitrackSession at stream start, with no log line naming the
	 * destination (obs64 31.1.2, 2026-11-18, Crash 2026-11-18 23-05-13.txt). Callers that want to tell "not
	 * set" from "set empty" ask for nullptr explicitly. */
	const char *configString(std::string_view id, const char *key, const char *fallback = "") const;
	bool configBool(std::string_view id, const char *key, bool fallback = false) const;
	long long configInt(std::string_view id, const char *key, long long fallback = 0) const;
	void setConfigString(std::string_view id, const char *key, const char *value);
	void setConfigBool(std::string_view id, const char *key, bool value);
	void setConfigInt(std::string_view id, const char *key, long long value);
	/* Does this destination carry a value of its own for 'key' - its [Stream-<id>] section, or the
	 * [Stream1] of a destination imported from the single-service layout? The three readers above answer
	 * "the value, with the fallback"; a row that has to say which source its number came from needs
	 * this one. config_has_user_value() means "the item exists in the profile", not "the user changed it
	 * this session" (AGENTS 9.5), which is exactly what a per-card override asks. */
	bool hasConfigValue(std::string_view id, const char *key) const;

	/* Stage the profile-key edits instead of writing them through - for the one object of this class that
	 * is not the profile: the settings dialog's `destinationEdits`.
	 *
	 * Load() takes the profile's own config handle (`main->Config()`), which the running application also
	 * reads, so a card widget that wrote a [Stream-<id>] key through setConfigBool at signal time changed
	 * the LIVE profile: a stream started after a Cancel ran with the value the person had just cancelled,
	 * reopening the dialog showed the cancelled value back (the read answers from the same handle), and the
	 * next Apply/OK - on this or any other page - saved that handle into basic.ini (OBSBasicSettings's
	 * SaveSettings runs config_save_safe(main->Config())). The report this closes: "enabling and disabling
	 * gets saved even though I pressed cancel in the settings".
	 *
	 * With staging on, the three setters record the value in memory, the four readers answer it before the
	 * config - so the card's restatement, the fetch's guards, the Apply gate and the probe all see exactly
	 * what the widgets show - and Save() is what writes it through, which is Apply/OK. Cancel destroys the
	 * dialog and with it the record, leaving the handle untouched. AGENTS 9.12's rule one storey down: a
	 * field's signal writes memory, the dialog's Apply writes the profile, and Cancel must still be able to
	 * drop everything.
	 *
	 * Only the dialog arms it. A published model never runs with it on: OBSBasicSettings::
	 * SaveDestinationsSettings clears the flag on the copy it hands OBSBasic, because a runtime writer that
	 * expected its key to reach the profile would otherwise have the edit held in an object nobody saves. */
	void setStagingProfileKeys(bool on);
	/* How many keys are waiting to be written: named in the log when a close without Apply drops them, and
	 * what a case asserts beside the profile file's unchanged bytes. */
	size_t stagedProfileKeyCount() const;

	/* One-time import of the pre-multi-destination layout: copies service.json to
	 * service_<id>.json and marks the destination as inheriting [Stream1]. The old files are left
	 * in place and unread, matching how [SimpleOutput] is handled when simple mode is dropped. */
	bool importLegacyLayout();

private:
	std::vector<std::string> ids() const;
	/* Is this profile using advanced output? Decides where the audio bitrates live. */
	/* Does this destination's service take the extra VOD audio track? */
	bool usesVodTrack(std::string_view id) const;
	/* Does the tracks file of 'from' reference 'target' (shared_from / copied_from)? */
	bool references(std::string_view from, std::string_view target) const;
	void writeTracksFile(const StreamingDestination &dest) const;
	/* Every file that carries the destination's id: the four families the profile copy list names
	 * (service_/stream_/stream_encoder_/provider_, see profileDataFileNames in OBSBasic_Profiles.cpp) plus
	 * the .bak/.tmp obs_data_save_json_safe can leave behind. Answered from the **disk**, not from memory:
	 * an id that is about to be reused must not adopt a file the delete missed (AGENTS 9.21). */
	std::vector<std::string> idFiles(std::string_view id) const;
	void removeDestinationFiles(std::string_view id) const;
	/* Does the profile config hold a [Stream-<id>] section? libobs enumerates sections but has no lookup,
	 * so this is the walk. */
	bool sectionExists(const std::string &section) const;
	/* Everything that still names one id - one walk, two uses: the burn decision reads whether it is empty,
	 * the refusal and the log read the sentences. Two readers with two walks is how a delete starts freeing
	 * a name that the dialog still refuses. */
	struct IdState {
		bool section = false;
		std::vector<std::string> files;
		std::vector<std::string> definitions;
		std::vector<std::string> track_refs;
		std::vector<std::string> external;
		/* The pool exists but did not parse, so no definition could be checked: nothing may be freed on
		 * top of an unchecked question. */
		bool unknown = false;

		bool empty() const
		{
			return !section && files.empty() && definitions.empty() && track_refs.empty() &&
			       external.empty() && !unknown;
		}
		/* Only the section is left: the signature of this class's own unfinished delete, and the one
		 * shape the loader may sweep. A hand-written section of a card nobody destroyed is not that (it is
		 * not retired), and a file or a definition is not something a loader deletes behind the user. */
		bool sectionOnly() const
		{
			return section && files.empty() && definitions.empty() && track_refs.empty() &&
			       external.empty() && !unknown;
		}
		std::vector<std::string> describe() const;
	};
	IdState idState(std::string_view id) const;
	/* Drop the [Streaming] Retired= entries that hold nothing any more (see the public block). */
	void releaseRetiredIds();
	std::filesystem::path pathOf(const std::string &file_name) const;
	/* What describes one destination's endpoint, and therefore where a connection uploads to: a staged
	 * edit while the settings dialog holds one, its own service_<id>.json while owns_service is set, the
	 * profile's service.json while the destination follows it (an imported destination does through
	 * inherits_legacy_section, which is what keeps a single-service profile uploading where it always
	 * did), or nothing at all - a destination with no endpoint cannot be started. Same fallback idea as
	 * configString()/configBool()/configInt() reading the [Stream1] section. */
	enum class ServiceSource : unsigned char { None, ProfileFile, OwnFile, Staged };
	struct ServiceLookup {
		ServiceSource source = ServiceSource::None;
		std::filesystem::path file; /* the file the source names, empty otherwise */
	};
	ServiceLookup serviceLookup(const StreamingDestination &dest) const;
	/* The endpoint of one destination as it stands right now: the staged fields or the file. */
	ServiceEndpoint fileServiceEndpoint(const StreamingDestination &dest) const;
	void writeServiceFile(const StreamingDestination &dest) const;
	void removeServiceFile(const StreamingDestination &dest) const;
	/* Q31: does any other destination upload to this same place with this same key? Names the one that
	 * does. 'except_id' is the destination being changed, which is of course allowed to keep its own. */
	bool sameServiceAndKey(const ServiceEndpoint &candidate, std::string_view except_id,
			       std::string *conflicting_id) const;

	config_t *config_ = nullptr;
	/* One [Stream-<id>] key the dialog changed and the profile has not been given yet. The type is kept
	 * because the three readers ask for three different answers, and a key has exactly one writer. */
	struct StagedProfileKey {
		enum class Kind : unsigned char { Bool, Int, String };
		Kind kind = Kind::Bool;
		bool boolean = false;
		long long integer = 0;
		std::string string;
	};
	/* See setStagingProfileKeys(): the dialog's copy writes keys here, the readers answer from here first,
	 * and Save() (Apply/OK) is what puts them into config_. */
	bool staging_profile_keys_ = false;
	/* section ("Stream-<id>") -> key -> value, keyed exactly as the setters compute it. A map of maps
	 * because configString() hands out the staged string's c_str() and map nodes are stable. */
	std::map<std::string, std::map<std::string, StagedProfileKey>> staged_profile_keys_;
	const StagedProfileKey *stagedProfileKey(std::string_view id, const char *key) const;
	void stageProfileKey(std::string_view id, const char *key, StagedProfileKey value);
	/* Write every staged key into config_ and clear the record. Save() runs it as its first act, so an
	 * Apply that is refused before anything is written (the live shared-group tier) keeps the staged state
	 * and keeps saying the edit is uncommitted. */
	void flushStagedProfileKeys();
	/* The frontend's reading of global.ini's EnableCustomServerVodTrack, for the audio row of a
	 * hand-typed card (see setVodTrackForCustomServer). Off is the config's own default. */
	bool vod_for_custom_server_ = false;

	/* One card destroy() has removed from the list and Save() has yet to erase. The **name** rides beside
	 * the id because the delete has to recognise the definition the app made for that card - which is
	 * labelled `<display name> video` - and the card itself is gone from destinations_ by then, so an
	 * id-only record could not tell a predecessor's seed from a stranger's (AGENTS 9.11: only the app's own
	 * fabrication may be deleted). */
	struct PendingRemoval {
		std::string id;
		std::string name;
	};

	std::filesystem::path dir_;
	list_type destinations_;
	std::vector<std::string> retired_;
	/* The one writer of [Streaming] Retired=: an empty list removes the key instead of leaving an empty
	 * line behind (§9.5 - a retired thing sweeps its keys, and a key nobody can read anything from is
	 * noise in the file a person opens). Save() calls it as its commit, writeRetiredListToProfile() for
	 * the load-time prune, so the two paths cannot disagree about what the key holds. */
	void setRetiredListKey();
	/* Set when Load() swept the section its own earlier delete left behind: the caller's cue to persist
	 * the profile, the same shape importLegacyLayout() returns. */
	bool swept_retired_state_ = false;
	/* See setExternalIdHolderProbe(): what the running session still names. */
	ExternalIdHolderProbe id_holder_probe_;
	/* Destinations destroy() has taken off the list and Save() has yet to erase: their files, their
	 * section, their side state (below) and the definitions the app fabricated for them. */
	std::vector<PendingRemoval> pending_removals_;
	/* Drop everything the model holds for one id BESIDE destinations_: the staged reference list, the
	 * ladder preview, and the [Stream-<id>] keys the page staged. Called by destroy() when the card leaves
	 * the list and again by Save()'s erase sweep, which owns the state a profile carried before this
	 * existed. Three homes, one writer, so the card's counts, the delete's refusal and the probe's witness
	 * cannot describe three different cards (AGENTS 9.1's one owner, AGENTS 9.5's sweep rule). */
	void eraseCardSideState(std::string_view id);
	/* The delete's answer for the definitions the app made for one card: the seed it was given
	 * (`<name> video`, origin "seeded" or the older fingerprint isAppSeededVideoDef recognises) when
	 * **nothing** names it any more - no live card's slot or rendition list, and not the entry the profile's
	 * stream encoder mirrors. A definition a person authored, renamed, gave a shape, or that another card
	 * still names is left in the pool and stays deletable in the pane (AGENTS 9.11: the app may delete what
	 * the app fabricated, never what the user wrote). Returns how many left the pool. */
	size_t eraseCardFabricatedDefs(const PendingRemoval &removal);
	/* The reference-graph check EncoderPool::removeDef() puts on its caller: does any **live** card name
	 * this definition - as a video slot, an audio slot, or a rendition of its ladder. Used by the census above
	 * and by the delete, so the two cannot disagree about what "left over" means (AGENTS 9.14: one
	 * mechanism per computation). */
	bool defNamedByAnyCard(std::string_view def_id) const;

	/* The profile's encoder definition pool and each destination's reference file, staged in memory
	 * between Load() and Save(). */
	EncoderPool pool_;
	std::map<std::string, EncoderRefs> refs_;
	/* The ladder a card of the settings dialog fetched from its provider, by destination: the provider's
	 * own document, in memory only. The dialog is its life - a preview that outlived the page that showed
	 * it would read as a setting - and nothing here is ever written to the profile. It is a ladder home
	 * beside the stored document and the developer-mode file, and the card's counts read it first: the
	 * provider's answer to the claim the card carries right now. One model, one read, so the card's
	 * number, the probe's witness and the ladder line cannot be three views (AGENTS 9.1). */
	std::map<std::string, std::string> ladder_previews_;

	/* One-time format upgrade: a VideoBitrateOverride without a reference file becomes a private def
	 * seeded from streamEncoder.json plus the override's bitrate (the D11 migration of U0). */
	void migrateVideoBitrateOverrides();
	/* One-time reference upgrade: a video slot that named that alias takes a definition of its own,
	 * seeded from it. A destination track names a real encode, and the profile's encoder is no longer
	 * a track a card can pick (the user's call of 2026-12-01, decision A) - so a stored reference to
	 * it is migrated, not left dangling at an entry no picker offers. */
	void migrateProfileAliasRefs();
	/* The invariant behind decision A, not an upgrade any more (the user's call of 2026-12-04, completed
	 * 2026-12-13): **every streaming destination encodes on a definition of its own.** The profile's stream
	 * encoder - [AdvOut]/Encoder plus streamEncoder.json - is the seed a new definition is made from and the
	 * legacy mirror write() keeps for a downgrade; it is never a connection a card runs on. A card whose
	 * video list is empty therefore gains one definition seeded from that encoder (the same codec, the same
	 * settings, no shape claim, so the picture and the rate stay the session's: a migration must not change
	 * what goes on the wire - AGENTS 9.14).
	 *
	 * This runs on **every** load and is idempotent by its own output: a card that names at least one video
	 * definition is left exactly as it is, so the pass repairs the hole without ever refilling a list on
	 * purpose. The old one-time gate (the retired "profile_stream_video" entry still being in the pool) is
	 * what let a card created after that sweep, or a card emptied through the picker's head entry, stream on
	 * the profile's encoder in silence while its card said so - the state the user's report of 2026-12-13
	 * named impossible. The entry is still swept when a profile carries it (AGENTS 9.5).
	 *
	 * Two states are left alone and become loud instead: a reference file that cannot be read (refused at
	 * start naming the id, never rewritten here), and a profile that names no codec to seed from - there is
	 * nothing honest to write, so the card keeps an empty list and the engine refuses the connection rather
	 * than encoding on something nobody chose (AGENTS 9.14: a request that cannot be honoured is spoken).
	 *
	 * A fourth state is left alone on purpose: a card whose provider **ladder** carries the video. There
	 * the session attaches the renditions, an empty own list is the honest state, and refilling it would
	 * put back a reference the user deleted (AGENTS 9.13). */
	void migrateSharedCardsToOwnDefs();
};
