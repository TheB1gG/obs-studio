#include "StreamingDestinations.hpp"

#include <util/base.h>
#include <util/config-file.h>
#include <util/dstr.h> /* astrcmpi, for the recorder's "none" - the same test AdvancedOutput.cpp:133 makes */

#include <OBSApp.hpp>

#include <QString>
#include <QStringList> /* the holder list of a reserved id joins into one log line and one refusal */

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
/* Named, not inherited: nlohmann/json.hpp happens to pull <optional> in, and Apple's libc++ is the standard
 * library that does not (AGENTS 3a: the transitive include is the one that breaks on the macOS legs). */
#include <optional>

namespace {

constexpr const char *legacy_service_file = "service.json";
constexpr const char *legacy_encoder_file = "streamEncoder.json";
/* The pool id the profile's stream encoder used to be synthesised under, and the id the two migrations
 * below still recognise in a stored reference file. It is a fact of the file format now, not of the model:
 * the entry is retired (2026-12-04), the value it stood for is read from [AdvOut]/Encoder and
 * streamEncoder.json instead, and migrateSharedCardsToOwnDefs sweeps a persisted copy out of encoders.json. */
constexpr const char *retired_profile_def_id = "profile_stream_video";
/* The authorship tag seedVideoDefFromProfile() stamps on a definition the app made for itself. It is not
 * a kind of def and no widget sets it: it is the marker that lets migrateSharedCardsToOwnDefs() remove
 * the app's own fabrication and keep a person's. EncoderDef::origin's other values are set by a surface
 * the user operated - "user" (a card's Add, the pane's New), "provider:<id>" (a ladder fetch),
 * "profile-track", "recording" - so this value names the one entry in the pool nobody authored, which is
 * the distinction §9.11 demands before anything is deleted from a user's profile. */
constexpr const char *seeded_def_origin = "seeded";

/* Is this definition the app's own fabrication rather than a person's?
 *
 * The new marker is seeded_def_origin, which only seedVideoDefFromProfile writes. It is not enough on its
 * own: every profile built before this round carries its seeded definitions as origin "user", because that
 * is what the seeding path used to write - measured on the review profile right after this round's first
 * build, where the four phantom rows all read `"origin": "user", "type": "obs_nvenc_av1_tex"` and the sweep
 * decided nothing. Those profiles are the ones the user is actually looking at, so the older shape has to be
 * recognised too, from the fingerprint the seeding path leaves behind:
 *
 *   kind video, origin "user", no provider row (it is not a ladder rendition), no override mode, NO shape
 *   claim at all (width, height and the frame-rate numerator all unset - which is why the card drew it at
 *   the session canvas), and the label the seed is always given: the card's display name plus " video".
 *
 * The label is the discriminator that matters, and it is what makes this safe: a definition the card's Add
 * button makes is named "<codec> (<card name>)" (CreateTrackEncoderDef), a different shape of string
 * entirely, and a person who renamed a seeded one or gave it a size is describing a def they had decided
 * about, so it is kept. Keeping a phantom is a cosmetic miss; deleting an authoring is the §9.11 loss this
 * rule exists to avoid - and a wrong call here is recoverable regardless, because the sweep drops the
 * REFERENCE and leaves the definition in encoders.json, listed and deletable in the definitions pane. */
bool isAppSeededVideoDef(const EncoderDef &def, const std::string &card_name)
{
	if (def.kind != "video" || def.origin != "user")
		return false;
	if (!def.providerRow.empty() || def.overrides())
		return false;
	if (def.width != 0 || def.height != 0 || def.framerateNum > 0)
		return false;
	return def.label == card_name + " video";
}

/* The census form of the same question. The delete knows the card's display name and asks the strict form
 * above; a witness that has to answer "is some card's ghost still in the pool" has no name to offer, so it
 * accepts the label's SHAPE - "<something> video", the string the seed always writes - and keeps every other
 * guard of the strict form (no provider row, no override mode, no shape claim). It does not stretch to a
 * renamed definition: a rename is what a person's decision looks like on this entry, and the pane lists such
 * a def by name, so the census stays silent about it and says nothing the user would call a mistake. */
bool isAppSeededVideoDefGhost(const EncoderDef &def)
{
	constexpr std::string_view suffix = " video";
	if (def.kind != "video" || def.label.size() <= suffix.size())
		return false;
	if (def.label.compare(def.label.size() - suffix.size(), suffix.size(), suffix) != 0)
		return false;
	if (def.origin == seeded_def_origin)
		return true;
	return isAppSeededVideoDef(def, def.label.substr(0, def.label.size() - suffix.size()));
}
/* The profile recorder's encoder and the card that owns it. [AdvOut]/RecEncoder names the plugin id and
 * recordEncoder.json carries the settings object; AdvancedOutput creates `videoRecording` from that pair
 * (AdvancedOutput.cpp:183), and migrateProfileRecorderToOwnDef consumes it into a definition the card can edit.
 * The section and file names are the ones OBSBasicSettings_Recordings.cpp already writes
 * (RecordingSectionName / RecordingRefsFile) and the engine already reads; they are repeated here because the pass
 * runs at profile load, where that page's file-local helpers are out of reach - a rename has to move both, and the
 * two files cite each other for that reason. */
constexpr const char *legacy_recorder_encoder_file = "recordEncoder.json";
constexpr const char *primary_recording_section = "Recording-1";
constexpr const char *primary_recording_refs_file = "recording_encoder.json";
constexpr const char *legacy_stream_section = "Stream1";
constexpr const char *schema_version_key = "schema_version";
constexpr const char *video_tracks_key = "video_tracks";

bool idCharOk(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

/* The ini list keys hold comma-separated ids. Blank entries are ignored so a trailing comma in a
 * hand-edited basic.ini does not invent an empty destination. */
std::vector<std::string> splitList(const char *value)
{
	std::vector<std::string> out;
	if (!value)
		return out;

	const std::string text{value};
	size_t pos = 0;
	while (pos <= text.size()) {
		size_t comma = text.find(',', pos);
		if (comma == std::string::npos)
			comma = text.size();

		std::string item = text.substr(pos, comma - pos);
		const auto not_space = [](unsigned char c) {
			return std::isspace(c) == 0;
		};
		item.erase(item.begin(), std::find_if(item.begin(), item.end(), not_space));
		item.erase(std::find_if(item.rbegin(), item.rend(), not_space).base(), item.end());
		if (!item.empty())
			out.push_back(std::move(item));

		if (comma == text.size())
			break;
		pos = comma + 1;
	}
	return out;
}

std::string joinList(const std::vector<std::string> &items)
{
	std::string out;
	for (size_t i = 0; i < items.size(); i++) {
		if (i != 0)
			out += ',';
		out += items[i];
	}
	return out;
}

/* Keeps the null case out of the callers. */
std::string getString(obs_data_t *data, const char *key)
{
	const char *value = data ? obs_data_get_string(data, key) : nullptr;
	return value ? value : "";
}

bool ieq(std::string_view a, std::string_view b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); i++) {
		if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
			return false;
	}
	return true;
}

/* The bitrate of one video track, from the encoder settings block - the same key the output handler
	 * reads ("bitrate", see AdvancedOutput.cpp). */
long long trackBitrate(obs_data_t *track)
{
	if (!track)
		return 0;

	OBSDataAutoRelease settings = obs_data_get_obj(track, "settings");
	if (!settings)
		return 0;

	const long long value = obs_data_get_int(settings, "bitrate");
	return value > 0 ? value : 0;
}

/* The endpoint described by one service object, whichever file or staged edit it came from: the type
 * plus the three settings fields the Output page edits. Everything else a service type carries
 * (protocol, auth, bearer token, ...) stays inside the object - the page and the duplicate check only
 * need to know where the stream goes, and createService() hands the whole object to libobs. */
void endpointFromServiceData(obs_data_t *data, StreamingDestinations::ServiceEndpoint &out)
{
	if (!data)
		return;

	/* Same key and default as OBSBasic::LoadService() uses for the profile's own service file. */
	obs_data_set_default_string(data, "type", "rtmp_common");
	out.type = getString(data, "type");

	OBSDataAutoRelease settings = obs_data_get_obj(data, "settings");
	if (settings) {
		out.provider = getString(settings, "service");
		out.server = getString(settings, "server");
		out.key = getString(settings, "key");
	}

	out.configured = !out.type.empty();
}

} // namespace

std::string StreamingDestination::serviceFileName() const
{
	return "service_" + id + ".json";
}

std::string StreamingDestination::tracksFileName() const
{
	return "stream_" + id + ".json";
}

std::string StreamingDestination::iniSection() const
{
	return "Stream-" + id;
}

void StreamingDestinations::Load(config_t *profile_config, const std::filesystem::path &profile_dir)
{
	config_ = profile_config;
	dir_ = profile_dir;
	destinations_.clear();
	retired_.clear();
	pending_removals_.clear();
	refs_.clear();
	/* Cleared beside refs_, for the same reason: both are keyed by a destination id, and a profile switch
	 * that reuses one (two profiles both carrying a card named `twitch`) would otherwise read the ladder
	 * the PREVIOUS profile's provider answered - and ladderVideoTrackCount() consults the preview before
	 * anything else, so the new profile's card prices and arms itself on another profile's answer. */
	ladder_previews_.clear();
	/* A fresh read of the profile starts with no staged keys and no staging. Whoever wants the staged
	 * behaviour (the settings dialog) arms it **after** Load returns, so a migration running inside this
	 * function still writes its sweep straight through: a migration whose key is held in an object nobody
	 * saves is not idempotent, and §9.5's marker rule depends on that write reaching the file. */
	staging_profile_keys_ = false;
	staged_profile_keys_.clear();

	if (!config_)
		return;

	retired_ = splitList(config_get_string(config_, list_section, retired_key));

	for (const auto &id : splitList(config_get_string(config_, list_section, list_key))) {
		if (!validId(id)) {
			blog(LOG_WARNING,
			     "Streaming destination id '%s' ignored: ids are 1-32 characters from a-z, 0-9, '_' or '-',",
			     id.c_str());
			blog(LOG_WARNING, "starting with a letter or a digit");
			continue;
		}

		StreamingDestination dest;
		dest.id = id;
		const std::string section = dest.iniSection();

		const char *name = config_get_string(config_, section.c_str(), name_key);
		dest.name = (name && *name) ? name : id;
		dest.enabled = config_has_user_value(config_, section.c_str(), enabled_key)
				       ? config_get_bool(config_, section.c_str(), enabled_key)
				       : true;
		dest.inherits_legacy_section = config_has_user_value(config_, section.c_str(), inherits_key);
		/* Which file describes this destination's endpoint. Both keys default to false, so a
		 * destination added through the page and never given a server of its own has neither and
		 * simply is not configured yet. */
		dest.owns_service = config_get_bool(config_, section.c_str(), own_service_key);
		dest.follows_profile_service = config_get_bool(config_, section.c_str(), follows_profile_key);

		destinations_.push_back(std::move(dest));
	}

	/* The encoder definition pool and what each destination references. A pool that cannot be read is
	 * unusable, not empty: a destination whose def cannot be resolved refuses to start naming the id,
	 * while a profile without the file runs the legacy paths unchanged. */
	pool_.load(dir_);
	refs_.clear();
	for (const auto &dest : destinations_)
		refs_[dest.id] = EncoderPool::loadRefs(dir_, dest.encoderRefsFileName());

	if (pool_.usable()) {
		migrateVideoBitrateOverrides();
		migrateProfileAliasRefs();
		migrateSharedCardsToOwnDefs();
		migrateProfileRecorderToOwnDef();
	}

	/* The retired list is a belt, not a ledger: an entry stays only while something can still reach the
	 * name, and it goes the moment nothing can. Runs after the pool and the reference files are in,
	 * because both are questions it asks - a pass that decided before them would free a name that a
	 * definition still claims. */
	releaseRetiredIds();
}

bool StreamingDestinations::Save()
{
	if (!config_)
		return false;

	/* Apply/OK is the moment the card's keys become the profile's: everything the page staged while the
	 * dialog was open is written through before the ini keys this function owns, so a section's stored
	 * state and its files agree from one write on (§9.1's one owner). A Cancel never arrives here. */
	flushStagedProfileKeys();

	/* A destroyed card leaves no trace, or it keeps its name - one of the two, decided here.
	 *
	 * This is the half of the delete libobs never had a primitive for. Everything the app wrote for the
	 * card goes: its files (all four families with their .bak/.tmp shadows - the provider document was
	 * never removed at all, and only the burn list stopped a later card under the same name from adopting
	 * it), its [Stream-<id>] section, the three homes this class keys by the id rather than holding in the
	 * card (the staged reference list, the ladder preview, the staged profile keys - eraseCardSideState()),
	 * every claim a definition still makes about it, and the definition the app fabricated for it alone
	 * when nothing names it any more. What survives that sweep is what the id stays retired for, and the
	 * log names it; a name nothing can reach is free again, and makeId() will hand out the lowest suffix.
	 *
	 * The order matters twice: before pool_.save(), because the definition sweep is a pool edit, and
	 * before the [Streaming] keys below, so the list that lands in the profile is the one this pass decided.
	 */
	if (!pending_removals_.empty()) {
		const std::vector<std::string> live = ids();
		std::vector<std::string> held;
		for (const PendingRemoval &removal : pending_removals_) {
			/* A card created again under the removed id before this Apply wins outright. Nothing of
			 * that name may be erased here - the files are its files, the section is its section, the
			 * side state is what it staged, and a definition its row names is its encoder - and the
			 * tombstone destroy() recorded for it is a lie the retired-list walk below drops. The page
			 * refuses this shape today (createWithId() refuses an id that is still retired in this
			 * dialog), which is exactly why the check belongs here rather than in the caller: the erase
			 * deletes a user's files on the strength of a name, so it may not trust a caller to have
			 * kept the two apart (AGENTS 9.13's rule that a guard sits at the writer, not at the UI). */
			if (find(removal.id)) {
				blog(LOG_INFO,
				     "streaming destination '%s': the removal this page staged was superseded by a "
				     "destination created again under that id - nothing was erased, and the id is "
				     "no longer retired",
				     removal.id.c_str());
				continue;
			}

			removeDestinationFiles(removal.id);
			config_remove_section(config_, ("Stream-" + removal.id).c_str());
			/* The three homes keyed by the id rather than by the card, so the next card under this
			 * name starts from the profile and not from its predecessor's provider answer. */
			eraseCardSideState(removal.id);

			const size_t defs_changed = pool_.usable() ? pool_.eraseCardReferences(removal.id, live) : 0;
			/* And the definition the app fabricated for this card alone: rewriting the claims left it
			 * in the pool named after a card that no longer exists, where the next card under the name
			 * was handed it as its own encoder (measured 2026-12-19: `"twitch 2 video"` with
			 * `"origin": "seeded"` still in encoders.json beside `[Streaming] Destinations=twitch`). */
			const size_t defs_gone = eraseCardFabricatedDefs(removal);

			const IdState state = idState(removal.id);
			if (state.empty()) {
				blog(LOG_INFO,
				     "streaming destination '%s': deleted - its files, its section, its staged "
				     "ladder and %zu definition record(s) are cleared, %zu definition(s) the app "
				     "made for it removed, so the id can be used again",
				     removal.id.c_str(), defs_changed, defs_gone);
				continue;
			}

			const std::vector<std::string> holders = state.describe();
			QStringList joined;
			for (const std::string &holder : holders)
				joined << QString::fromStdString(holder);
			blog(LOG_WARNING,
			     "streaming destination '%s': deleted, but the id stays retired - still named by %s",
			     removal.id.c_str(), qUtf8Printable(joined.join(QStringLiteral(", "))));
			held.push_back(removal.id);
		}

		/* Release the ones that came out clean. An id that was never in the list (destroyed and
		 * re-created inside this dialog) simply matches nothing here. */
		for (const PendingRemoval &removal : pending_removals_) {
			if (std::find(held.begin(), held.end(), removal.id) != held.end())
				continue;
			retired_.erase(std::remove(retired_.begin(), retired_.end(), removal.id), retired_.end());
		}
		pending_removals_.clear();
	}

	config_set_string(config_, list_section, list_key, joinList(ids()).c_str());
	setRetiredListKey();

	for (const auto &dest : destinations_) {
		const std::string section = dest.iniSection();
		config_set_string(config_, section.c_str(), name_key, dest.name.c_str());
		config_set_bool(config_, section.c_str(), enabled_key, dest.enabled);
		if (dest.inherits_legacy_section)
			config_set_string(config_, section.c_str(), inherits_key, legacy_stream_section);
		else
			config_remove_value(config_, section.c_str(), inherits_key);

		/* The endpoint state is the presence of a key: no OwnService key means the destination does
		 * not keep a service file of its own, no FollowsProfileService key means it does not follow
		 * the profile's default service. Writing the absence rather than "false" keeps a hand-edited
		 * basic.ini readable, and keeps the two states from ever being both true. */
		if (dest.owns_service)
			config_set_bool(config_, section.c_str(), own_service_key, true);
		else
			config_remove_value(config_, section.c_str(), own_service_key);

		if (dest.follows_profile_service)
			config_set_bool(config_, section.c_str(), follows_profile_key, true);
		else
			config_remove_value(config_, section.c_str(), follows_profile_key);
	}

	for (const auto &dest : destinations_)
		writeTracksFile(dest);

	/* The encoder pool and the reference files. Defs outlive the cards that reference them, so the pool
	 * is written even when nothing references a def, and a destination's file carries ids only - the
	 * settings live in exactly one place. A destination whose staged refs are empty gets its file
	 * removed: leaving it would keep the engine reading a reference the page just dropped. */
	if (pool_.usable()) {
		pool_.save(dir_);

		/* Keep the legacy location in step with what this profile really streams. The runtime reads
		 * streamEncoder.json + [AdvOut] Encoder for the encoder a connection falls back to (its
		 * `videoStreaming`, the recorder's "same as stream", a ladder that cannot be fetched), and a
		 * downgrade to stock OBS expects them. Nothing edits that pair any more - the definitions pane
		 * stopped showing it as a definition on 2026-12-04 - so it is written from the one thing that
		 * decides it now: the first enabled card's first video definition. A profile whose cards all
		 * name nothing keeps the file exactly as it stands, because for that profile the file still IS
		 * the stream encoder, and inventing a different one here would be a rewrite behind the user's
		 * back (AGENTS 9.11). */
		if (const EncoderDef *profileDef = profileStreamingDef()) {
			config_set_string(config_, "AdvOut", "Encoder", profileDef->type.c_str());

			nlohmann::ordered_json settings = profileDef->settings;
			std::ofstream out(pathOf(legacy_encoder_file));
			if (out)
				out << (settings.is_object() ? settings : nlohmann::ordered_json::object()).dump(2)
				    << '\n';
		}

		for (const auto &dest : destinations_) {
			const auto it = refs_.find(dest.id);
			if (it == refs_.end())
				continue;
			if (!it->second.video.empty() || !it->second.audio.empty() || !it->second.renditions.empty())
				EncoderPool::saveRefs(dir_, dest.encoderRefsFileName(), it->second);
			else
				EncoderPool::removeRefsFile(dir_, dest.encoderRefsFileName());
		}
	}

	/* The service edits the page staged. Written after the ini keys so the two always agree: the file
	 * a destination owns exists at the moment OwnService is in the profile, and it is gone again when
	 * the key is not. Reading a service file that the flags do not point at would put an old endpoint
	 * back into use, which is why the removal is done here and not at edit time. */
	for (auto &dest : destinations_) {
		switch (dest.pending_service) {
		case StreamingDestination::PendingService::Write:
			writeServiceFile(dest);
			break;
		case StreamingDestination::PendingService::Remove:
			removeServiceFile(dest);
			break;
		case StreamingDestination::PendingService::None:
			break;
		}
		dest.pending_service = StreamingDestination::PendingService::None;
		dest.service_type.clear();
		dest.service_settings.clear();
	}

	/* The removals of destroyed cards already ran, above the writes: a card's files, its section and its
	 * definition claims must be gone before the pool and the [Streaming] keys are written, or the profile
	 * ends up holding the trace the id is retired for. */

	return true;
}
StreamingDestination *StreamingDestinations::find(std::string_view id)
{
	auto it = std::find_if(destinations_.begin(), destinations_.end(),
			       [&](const StreamingDestination &d) { return d.id == id; });
	return it == destinations_.end() ? nullptr : &*it;
}

const StreamingDestination *StreamingDestinations::find(std::string_view id) const
{
	auto it = std::find_if(destinations_.begin(), destinations_.end(),
			       [&](const StreamingDestination &d) { return d.id == id; });
	return it == destinations_.end() ? nullptr : &*it;
}

bool StreamingDestinations::validId(std::string_view id)
{
	if (id.empty() || id.size() > 32)
		return false;
	if (std::isalnum(static_cast<unsigned char>(id.front())) == 0)
		return false;
	return std::all_of(id.begin(), id.end(), [](char c) { return idCharOk(c); });
}

std::string StreamingDestinations::makeId(std::string_view base) const
{
	std::string id;
	for (char c : base) {
		char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (idCharOk(lower))
			id += lower;
		else if (std::isspace(static_cast<unsigned char>(c)))
			id += '_';
		/* Anything else is dropped: the id ends up in a file name and an ini section name. */
	}

	const size_t first_alnum = id.find_first_of("abcdefghijklmnopqrstuvwxyz0123456789");
	if (first_alnum == std::string::npos)
		id.clear();
	else if (first_alnum > 0)
		id.erase(0, first_alnum);
	if (id.empty())
		id = "dest";
	if (id.size() > 32)
		id.resize(32);

	std::string candidate = id;
	for (int suffix = 2;; suffix++) {
		/* The whole reservation, not just the list: a name that still owns a file, a section, a
		 * definition or a live connection is not free to suggest, and the dialog would refuse it a
		 * keystroke later (the suggestion and the check ask one function for the same answer). */
		if (validId(candidate) && !idReserved(candidate))
			break;
		const std::string tail = "_" + std::to_string(suffix);
		candidate = id.substr(0, std::min<size_t>(id.size(), 32 - tail.size())) + tail;
	}

	return candidate;
}

StreamingDestination *StreamingDestinations::create(std::string_view base, const std::string &display_name,
						    QString *error)
{
	StreamingDestination dest;
	dest.id = makeId(base);
	dest.name = display_name.empty() ? dest.id : display_name;
	dest.enabled = true;

	destinations_.push_back(dest);

	if (error)
		error->clear();
	return find(dest.id);
}

bool StreamingDestinations::idTaken(std::string_view id) const
{
	return find(id) != nullptr;
}

StreamingDestination *StreamingDestinations::createWithId(std::string_view requested_id,
							  const std::string &display_name, QString *error)
{
	/* Three reasons a typed id is refused, and each gets its own words: the format, another card holding
	 * the name, and a name something can still reach. The last one names what reaches it, so the user can
	 * remove that or choose another name (AGENTS 9.14: a refusal of a user-visible setting is spoken).
	 * "Retired with nothing holding it" has one cause left: a card destroyed in this dialog whose delete has
	 * not been applied, so the name is still the address of a card the profile has not lost. */
	const QString typed = QString::fromStdString(std::string(requested_id));
	if (!validId(requested_id)) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Id.Invalid").arg(typed);
		return nullptr;
	}
	if (idTaken(requested_id)) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Id.InUse").arg(typed);
		return nullptr;
	}

	std::vector<std::string> holders = idHolders(requested_id);
	if (holders.empty() && idRetired(requested_id))
		holders.push_back("the destination you removed in this dialog, until the page is applied");
	if (!holders.empty()) {
		QStringList joined;
		for (const std::string &holder : holders)
			joined << QString::fromStdString(holder);
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Id.Reserved")
					 .arg(typed)
					 .arg(joined.join(QStringLiteral(", ")));
		return nullptr;
	}

	StreamingDestination dest;
	dest.id = std::string(requested_id);
	dest.name = display_name.empty() ? dest.id : display_name;
	dest.enabled = true;

	destinations_.push_back(dest);

	if (error)
		error->clear();
	return find(dest.id);
}

bool StreamingDestinations::reorder(const std::vector<std::string> &ids)
{
	list_type reordered;
	reordered.reserve(destinations_.size());

	for (const auto &id : ids) {
		StreamingDestination *dest = find(id);
		if (dest)
			reordered.push_back(*dest);
	}

	/* Anything the caller did not mention keeps its place at the end, so a partial list can never drop
	 * a destination. */
	for (const auto &dest : destinations_) {
		auto it = std::find_if(reordered.begin(), reordered.end(),
				       [&](const StreamingDestination &d) { return d.id == dest.id; });
		if (it == reordered.end())
			reordered.push_back(dest);
	}

	if (reordered.size() != destinations_.size())
		return false;

	destinations_.swap(reordered);
	return true;
}

StreamingDestinations::BitrateBreakdown StreamingDestinations::bitrateFor(std::string_view id) const
{
	BitrateBreakdown info;
	const StreamingDestination *dest = find(id);
	if (!dest)
		return info;

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(dest->tracksFileName()).u8string().c_str(), "bak");
	if (data) {
		OBSDataArrayAutoRelease tracks = obs_data_get_array(data, video_tracks_key);
		if (tracks) {
			for (size_t i = 0; i < obs_data_array_count(tracks); i++) {
				OBSDataAutoRelease track = obs_data_array_item(tracks, i);
				const long long bitrate = trackBitrate(track);
				if (bitrate > 0)
					info.videoKbps += bitrate;
			}
		}
	}

	/* The defs this card references ARE its encodes: a video slot names one real definition and the pool
	 * creates one encoder per slot (the user's call of 2026-11-30 that took the profile's stream encoder
	 * out of the picker), so what this destination uploads is the sum of those encodes - each at the rate
	 * it can peak at, which is the number the uplink has to carry. A slot the pool cannot name
	 * contributes nothing here and is said out loud by the card's own picker, not by a silent number.
	 *
	 * This is the source that was missing: a card with two 720p renditions and a VBR def capped above its
	 * target printed one number taken from the profile's shared encoder below, which is the plan the
	 * connection does not run (the report of 2026-12-01: "the bitrate calculation is still wrong"). */
	if (info.videoKbps == 0 && pool_.usable()) {
		const EncoderRefs refs = encoderRefs(id);
		for (const std::string &defId : refs.video) {
			const EncoderDef *def = pool_.find(defId);
			if (!def)
				continue;
			const long long kbps = EncoderUploadBitrateKbps(def->type, def->settings);
			if (kbps > 0)
				info.videoKbps += kbps;
		}
		if (info.videoKbps > 0)
			info.owns_encodes = true;
	}

	/* No readable definition named a bitrate - the state the load pass repairs
	 * (migrateSharedCardsToOwnDefs), reached only when nothing could be seeded or a reference file could not
	 * be read. Report the profile's number, because [AdvOut]/Encoder plus streamEncoder.json is what the
	 * seed is made from and AdvancedOutput still creates that object - but do not mark it as shared: no
	 * connection of a session is fed by the profile's stream encoder (AGENTS 9.13), and the page must not
	 * present somebody else's encode as this card's. */
	if (info.videoKbps == 0) {
		const auto policy = videoBitratePolicy(id);
		if (policy.overridden && policy.kbps > 0) {
			info.videoKbps = policy.kbps;
			info.own_encoder = true;
			/* The card's number is the target; the ceiling of the encoder that will run it
			 * raises it when its rate control honours one, so the line states the rate the
			 * connection can reach and not only the rate it aims at. */
			const auto profile = profileStreamEncoder();
			if (profile && !profile->type.empty()) {
				nlohmann::ordered_json settings = profile->settings.is_object()
									  ? profile->settings
									  : nlohmann::ordered_json::object();
				settings["bitrate"] = policy.kbps;
				const long long peak = EncoderUploadBitrateKbps(profile->type, settings);
				if (peak > info.videoKbps)
					info.videoKbps = peak;
			}
		} else {
			OBSDataAutoRelease legacy = obs_data_create_from_json_file_safe(
				pathOf(legacy_encoder_file).u8string().c_str(), "bak");
			if (legacy) {
				/* The shared stream encoder, read as the encoder is opened: the plugin id the
				 * profile's [AdvOut] Encoder names, so the ceiling is the one that control
				 * honours - a VBR shared encoder costs its `max_bitrate`, not its target. */
				std::string type;
				if (config_) {
					const char *encoder = config_get_string(config_, "AdvOut", "Encoder");
					if (encoder)
						type = encoder;
				}
				const long long bitrate = EncoderUploadBitrateKbps(type, legacy);
				if (bitrate > 0) {
					info.videoKbps = bitrate;
					info.shared_video = true;
				}
			}
		}
	}

	/* The audio this connection uploads is its selected mixes, never a definition. No route builds an
	 * audio encoder from EncoderRefs::audio for a streaming destination - AttachStreamEncoders wires the
	 * mixes this card ticked (audioTrackMask / streamTrack[i] / EnsureDestinationAudioEncoder) and the
	 * multitrack session wires the provider document's audio_configurations - so summing the def list here
	 * priced encodes the wire does not carry and set owns_encodes for objects that are never created. The
	 * list is swept on load together with the Add button that used to write it (AGENTS 9.5: a retired
	 * thing sweeps its keys, and a reader of a retired setting is how it outlives its widget). The
	 * per-destination audio bitrate override is retired too (2026-12-15): every connection uploads the
	 * profile's number for the mixes it carries, which is what streamingAudioKbps() answers. */
	if (info.audioKbps == 0)
		info.audioKbps = streamingAudioKbps(id);
	return info;
}

/* The mixes this card uploads, in the order the wire numbers them - the one list the cost line, the track
 * count beside it and the definitions pane's auto-population read (see the declaration). The mask is the
 * card's own [Stream-<id>] AudioTracks with the profile's [AdvOut] StreamMultiTrackAudioMixes behind it, so a
 * card that never touched its row answers with what it streamed before (AGENTS 9.1), and the ascending order
 * is the slot order the fan-out builds its encoder objects in (AGENTS 9.13). */
std::vector<int> StreamingDestinations::audioTrackMixes(std::string_view id) const
{
	std::vector<int> mixes;
	if (!config_)
		return mixes;

	const unsigned mask = audioTrackMask(id);
	for (int mix = 1; mix <= 6; mix++) {
		if ((mask & (1u << (mix - 1))) != 0)
			mixes.push_back(mix);
	}

	if (mixes.empty()) {
		/* The single-mix state: no mask, so the one mix of [AdvOut] TrackIndex. audioTrackMixerIdx
		 * already guarantees 1..6; the guard is restated because this is the list the pane builds
		 * definitions from, and a mix of 0 there would become a track that taps nothing. */
		int one = audioTrackMixerIdx(id);
		if (one < 1 || one > 6)
			one = 1;
		mixes.push_back(one);
	}

	return mixes;
}

/* The [AdvOut] Track<N>Bitrate the profile declares for one mix, unclamped - the number the card's cost line
 * sums. What the encoder is actually fed is the codec-clamped ProfileTrackAudioBitrate (audio-encoders.hpp),
 * and that is the number the definitions pane names on the row mirroring the track. */
long long StreamingDestinations::audioMixBitrate(int mix) const
{
	static const char *names[] = {"Track1Bitrate", "Track2Bitrate", "Track3Bitrate",
				      "Track4Bitrate", "Track5Bitrate", "Track6Bitrate"};
	if (!config_ || mix < 1 || mix > 6)
		return 0;
	return (long long)config_get_int(config_, "AdvOut", names[mix - 1]);
}

long long StreamingDestinations::streamingAudioKbps(std::string_view id) const
{
	if (!config_)
		return 0;

	/* Mirrors how the streaming output is wired up in AdvancedOutput::SetupStreaming()
	 * (AdvancedOutput.cpp:334,347-356,733-743): the mixes marked in the [AdvOut] StreamMultiTrackAudioMixes
	 * bitmask. A service that cannot take multitrack audio gets a single mix instead, which is why this number
	 * is what a multitrack-capable destination uploads - said out loud in the page's tooltip. */
	/* Resolved for this destination: the card's own [Stream-<id>] keys first, the profile's [AdvOut]
	 * values behind them (audioTrackSelection). The card's cost line and the wire are the same read, so
	 * a number on the card that the connection does not upload cannot survive here - and it is the same
	 * read as the track count below and the definitions pane's auto-population, which is why both ask
	 * audioTrackMixes() instead of walking the mask a second time (AGENTS 9.14). */
	long long total = 0;
	for (int mix : audioTrackMixes(id))
		total += audioMixBitrate(mix);

	/* A VOD track is a second copy of one mix on the same connection, and only the services that support
	 * it get one - and only when this card's copy is of a mix that is not already going up
	 * (vodTrackMixerIdx answers 0 for "no copy"). */
	if (usesVodTrack(id))
		total += audioMixBitrate(vodTrackMixerIdx(id));

	return total;
}

/* The count beside the kbps number above, from the same two reads: the [AdvOut]
 * StreamMultiTrackAudioMixes bitmask, or the single mix of [AdvOut] TrackIndex when the profile names no
 * bitmask, plus the VOD track copy for a service that takes one. The card's multi-track info line asks how
 * many tracks the connection carries, and a number that disagrees with the bitrate line would be a second
 * rule for one list. */
int StreamingDestinations::streamingAudioTrackCount(std::string_view id) const
{
	if (!config_)
		return 0;

	/* The same list the bitrate above sums - a count that walked the mask on its own was a second rule for
	 * one list, and the definitions pane now builds one row per entry of that list, so all three numbers
	 * have to come from one read (AGENTS 9.14). */
	int count = static_cast<int>(audioTrackMixes(id).size());

	if (usesVodTrack(id))
		count++;

	return count;
}

size_t StreamingDestinations::ladderVideoTrackCount(std::string_view id, bool developer_mode) const
{
	/* One predicate, one owner: hasMultitrackLadder() is the test AdvancedOutput::SetupStreaming runs to
	 * put this destination into multitrackIds, the test the Output page runs to grey the provider controls,
	 * and the test the card's ladder note reads. Counting the ladder without it would state a ladder on a
	 * connection the session runs plain - the number on the card has to be the number on the wire
	 * (AGENTS 9.14), and defs outlive a switch the user turned off. */
	if (!hasMultitrackLadder(id, developer_mode))
		return 0;

	/* The answer this card's own request brought back is the first home: it is the provider's reply to
	 * the claim this card carries right now, and it is counted as **renditions** - the entries a prepare
	 * attaches one encoder to each - and not as the defs this fetch happened to create. A rendition that
	 * another card's fetch created first carries that card's origin tag, so counting origins under-states
	 * a ladder whose renditions are shared, and the card would print its own creation count under a connection
	 * that uploads the whole ladder (AGENTS 9.16: sharing is per rendition, across cards). */
	if (const size_t from_preview = ladderPreviewRenditionCount(id))
		return from_preview;

	/* The renditions of the answer this card received, in the pool the page applies: B2 tagged each one
	 * "provider:<id>" when the fetch staged it, which is the state a card shows after a completed
	 * auto-fetch and before the user applies it. */
	const EncoderPool &pool = encoderPool();
	if (pool.usable()) {
		const std::string origin = "provider:" + std::string(id);
		size_t staged = 0;
		for (const EncoderDef &def : pool.defs()) {
			if (def.kind == "video" && def.origin == origin)
				staged++;
		}
		if (staged)
			return staged;
	}

	/* The ladder's other two homes, in the precedence a prepare resolves them (BasicOutputHandler feeds
	 * the stored document as custom_config, and reads a developer-mode file only when nothing else
	 * answered). The fetch never stages defs for either, so a count that stopped above left a card armed
	 * by a five-rendition document printing "1 video" under a session that attaches five encoders - and the
	 * document is how the twitch_test profile streams at all (AGENTS 9.11). */
	if (const size_t from_document = ladderDocumentRenditionCount(id))
		return from_document;

	if (developer_mode)
		return ladderFileRenditionCount(id);

	return 0;
}

/* Does this card's connection run on a provider ladder, judged from what is ON DISK?
 *
 * This is the loader-safe twin of ladderVideoTrackCount(), and the reason it has to exist separate from it
 * is measured, not theoretical: ladderVideoTrackCount() opens with `if (!hasMultitrackLadder(...)) return 0;`
 * - correct for the card, whose number must be the number the session uploads - and hasMultitrackLadder()
 * asks multitrackLadderSourcePresent(), which resolves the multitrack_video_configuration_url a BUILT-IN
 * service ships through the service registry. The profile's model is loaded before obs_load_all_modules2()
 * registers rtmp-services, so in the loader that answer is empty for a Twitch card and every ladder count
 * collapses to 0: the first builds of this round logged `streaming destination 'a': service type
 * 'rtmp_common' is not available` and "the ladder on disk holds 0 rendition(s)" next to six
 * origin:"provider:a" definitions in encoders.json, and the sweep decided nothing. It is AGENTS 9.5's
 * loader-before-plugins rule arriving through the service registry instead of the encoder one - the rule
 * generalises: a helper that LOOKS file-based may ask a registry for you, and a pass that runs in the
 * loader has to read the files itself.
 *
 * The three on-disk homes are the ones a prepare resolves, in the same precedence, minus the address
 * question: the renditions a fetch staged for this card (origin "provider:<id>"), the profile's own ladder
 * document, and the developer-mode ladder file. A card whose provider has never answered has none of the
 * three, is judged plain, and keeps a definition of its own - which is right, because until a ladder exists
 * on disk the plain route is the only one it can take.
 *
 * Both readers use this one: StreamingDestinations::migrateSharedCardsToOwnDefs() decides which definitions
 * the card keeps, and OBSBasicSettings_Destinations.cpp decides whether the card offers the controls that
 * edit them - the file and the widgets must not be decided by two rules (AGENTS 9.13's row-and-count-move-
 * together, AGENTS 9.1's one owner). */
bool StreamingDestinations::providerLadderArmsVideoOnDisk(std::string_view id, bool developer_mode) const
{
	if (!config_)
		return false;
	/* The card's own "Enable Go-Live API" tick: switched off, the connection runs plain whatever the
	 * document says, and the controls belong to the card again. Absent means on. */
	if (!multitrackEnabled(id))
		return false;

	const std::string origin = "provider:" + std::string(id);
	for (const EncoderDef &def : pool_.defs()) {
		if (def.kind == "video" && def.origin == origin)
			return true;
	}
	/* The rendition list this card's own ladder left behind at Apply. It is the ONLY proof that survives a
	 * reopen for a rendition the fetch matched onto a definition another card had created first: such a def
	 * keeps the other card's origin, so the loop above cannot see it and the card would be judged plain
	 * while its provider in fact feeds it (EncoderRefs::renditions, measured 2026-12-19 on the review
	 * profile where card b reuses five of card a's renditions). */
	const auto stored = refs_.find(std::string(id));
	if (stored != refs_.end() && !stored->second.renditions.empty())
		return true;
	if (ladderDocumentRenditionCount(id) > 0)
		return true;
	if (developer_mode && ladderFileRenditionCount(id) > 0)
		return true;
	return false;
}

bool StreamingDestinations::providerLadderArmsVideoInDialog(std::string_view id, bool developer_mode) const
{
	if (providerLadderArmsVideoOnDisk(id, developer_mode))
		return true;

	/* The answer a fetch brought back and the user has not Applied. It lives in the dialog and dies with
	 * it (setLadderPreview), so reading it here moves widgets and nothing else - which is exactly the
	 * half a recommendation is allowed to move. The tick gates it the same way the disk half gates: a
	 * card whose Go-Live switch is off runs plain whatever the provider said, and then the Add and
	 * Remove controls belong to the card (AGENTS 9.2). */
	return multitrackEnabled(id) && ladderPreviewRenditionCount(id) > 0;
}

bool StreamingDestinations::providerLadderOwnsVideoRoute(std::string_view id, bool developer_mode) const
{
	/* The answer in hand is the strongest evidence, and it is the same read the widgets used before this
	 * existed - so nothing that moved the card before can stop moving it now. */
	if (providerLadderArmsVideoInDialog(id, developer_mode))
		return true;

	/* The decision, on its own. The tick says this connection uploads a provider's ladder; the source read
	 * says there is a ladder to ask for (an address the service ships or the card wrote, a developer-mode
	 * file, a usable profile document). Both are staged reads, so the card follows the dialog and not the
	 * profile on disk: untick it and the plain authoring returns, tick it and the Go-Live authoring arrives
	 * with the request - which is what the person at the window asked for by ticking (AGENTS 9.1: one
	 * derived state, restated on every change of the values it derives from). */
	return multitrackEnabled(id) && multitrackLadderSourcePresent(id, developer_mode);
}

size_t StreamingDestinations::dropSeededVideoRefsForLadderCard(std::string_view id, bool developer_mode)
{
	/* One classifier with the load pass, so the card and the reference file can never disagree about
	 * which track is the app's fabrication (AGENTS 9.1's one owner, 9.13's row-and-count-move-together).
	 * Gated on the dialog's view of the ladder: while the user holds an answer the card runs the ladder,
	 * so the phantom goes; if they Cancel, the staged model is discarded and nothing happened. */
	if (!providerLadderArmsVideoInDialog(id, developer_mode))
		return 0;

	const auto dest = std::find_if(destinations_.begin(), destinations_.end(),
				       [id](const StreamingDestination &d) { return d.id == id; });
	if (dest == destinations_.end())
		return 0;

	const auto it = refs_.find(std::string(id));
	if (it == refs_.end() || it->second.video.empty())
		return 0;

	std::vector<std::string> kept;
	size_t dropped = 0;
	for (const std::string &defId : it->second.video) {
		const EncoderDef *def = pool_.find(defId);
		if (!def || (def->origin != seeded_def_origin && !isAppSeededVideoDef(*def, dest->name))) {
			kept.push_back(defId);
			continue;
		}
		/* Named, in the log, with the id and the encoder - the same witness the load pass prints, so
		 * "the card lost my track" is answerable from the session either way. The definition itself
		 * stays in the pool and in encoders.json: this removes the reference, never the def. */
		blog(LOG_INFO,
		     "streaming destination '%s': the video track naming def '%s' (id %s, %s) is dropped now the"
		     " card holds a ladder - it was seeded from the profile's stream encoder, not authored, and a"
		     " Go-Live connection uploads its provider's renditions",
		     dest->name.c_str(), def->label.c_str(), defId.c_str(), def->type.c_str());
		dropped++;
	}

	if (dropped)
		it->second.video = std::move(kept);
	return dropped;
}

size_t StreamingDestinations::videoTrackCount(std::string_view id, bool developer_mode) const
{
	const size_t from_file = trackCount(id);
	const size_t from_refs = encoderRefs(id).video.size();
	const size_t from_ladder = ladderVideoTrackCount(id, developer_mode);
	/* The greatest of the three, not the sum: the ladder and the slot list describe one wire, and the
	 * session obeys the ladder where both exist (the precedence DESIGN-REVIEW 3.1 names), so the widest
	 * source is the one the connection carries. Floored at 1 for the card that has none of the three. */
	size_t wider = from_file > from_refs ? from_file : from_refs;
	if (from_ladder > wider)
		wider = from_ladder;
	return wider > 0 ? wider : 1;
}

StreamingDestinations::ServiceLookup StreamingDestinations::serviceLookup(const StreamingDestination &dest) const
{
	ServiceLookup out;

	if (dest.pending_service == StreamingDestination::PendingService::Write) {
		out.source = ServiceSource::Staged;
		return out;
	}

	/* A staged removal means the destination no longer uploads where its own file says even though
	 * Save() has not deleted that file yet, so the own file is not an option from here on - only the
	 * profile's default service is. */
	if (dest.pending_service != StreamingDestination::PendingService::Remove && dest.owns_service) {
		out.source = ServiceSource::OwnFile;
		out.file = pathOf(dest.serviceFileName());
		return out;
	}

	if (dest.follows_profile_service || dest.inherits_legacy_section) {
		std::error_code ec;
		const std::filesystem::path profile_service = pathOf(legacy_service_file);
		if (std::filesystem::exists(profile_service, ec)) {
			out.source = ServiceSource::ProfileFile;
			out.file = profile_service;
			return out;
		}
	}

	/* Nothing describes it - a destination the page added and never gave an endpoint. The flags decide
	 * this rather than whether a service_<id>.json happens to sit in the profile: a file no key points
	 * at must not silently put an old stream key back into use. */
	return out;
}

StreamingDestinations::ServiceEndpoint
StreamingDestinations::fileServiceEndpoint(const StreamingDestination &dest) const
{
	ServiceEndpoint out;
	const ServiceLookup lookup = serviceLookup(dest);

	if (lookup.source == ServiceSource::Staged) {
		out.type = dest.service_type;
		OBSDataAutoRelease settings = obs_data_create_from_json(dest.service_settings.c_str());
		if (settings) {
			out.provider = getString(settings, "service");
			out.server = getString(settings, "server");
			out.key = getString(settings, "key");
		}
		out.configured = !out.type.empty();
		return out;
	}

	if (lookup.source == ServiceSource::None)
		return out;

	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(lookup.file.u8string().c_str(), "bak");
	endpointFromServiceData(data, out);
	return out;
}

StreamingDestinations::ServiceEndpoint StreamingDestinations::serviceEndpoint(std::string_view id) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return ServiceEndpoint();

	return fileServiceEndpoint(*dest);
}

bool StreamingDestinations::ownsService(std::string_view id) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return false;
	if (dest->pending_service == StreamingDestination::PendingService::Write)
		return true;
	if (dest->pending_service == StreamingDestination::PendingService::Remove)
		return false;

	return dest->owns_service;
}

bool StreamingDestinations::followsProfileService(std::string_view id) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return false;
	if (dest->pending_service == StreamingDestination::PendingService::Write)
		return false;

	/* The destination imported from the single-service layout *is* the profile's one service, so it
	 * follows service.json without a key of its own. */
	return dest->follows_profile_service || dest->inherits_legacy_section;
}

bool StreamingDestinations::profileServiceAvailable() const
{
	std::error_code ec;
	return std::filesystem::exists(pathOf(legacy_service_file), ec);
}

StreamingDestinations::ServiceEndpoint StreamingDestinations::profileServiceEndpoint() const
{
	ServiceEndpoint out;
	std::error_code ec;
	const std::filesystem::path file = pathOf(legacy_service_file);
	if (!std::filesystem::exists(file, ec))
		return out;

	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(file.u8string().c_str(), "bak");
	endpointFromServiceData(data, out);
	return out;
}

std::string StreamingDestinations::serviceType(std::string_view id) const
{
	return serviceEndpoint(id).type;
}

/* The protocol the endpoint answers with, per destination: the staged edit, the destination's own service
 * file, the profile's service for a destination that follows it - the same three sources createService()
 * resolves, because the card's widgets and the session have to agree on one answer (AGENTS 9.1). */
std::string StreamingDestinations::serviceProtocol(std::string_view id) const
{
	OBSService service = createService(id);
	if (!service)
		return std::string();
	const char *protocol = obs_service_get_protocol(service.Get());
	return protocol ? std::string(protocol) : std::string();
}

/* Case-insensitive by design: the protocol string comes from the service's own registration, and the two
 * spellings seen in the tree (a plugin's `id` and a URL's scheme) differ in case. */
static bool protocol_named(const char *protocol, const char *name)
{
	if (!protocol || !name)
		return false;
	const std::string_view p(protocol), n(name);
	return p.size() == n.size() && std::equal(p.begin(), p.end(), n.begin(), [](char a, char b) {
		       return std::tolower(static_cast<unsigned char>(a)) ==
			      std::tolower(static_cast<unsigned char>(b));
	       });
}

bool StreamingDestinations::protocolAllowsMultiTrackAudio(const char *protocol)
{
	if (!protocol)
		return false;
	/* The declaration says why each answer is what it is. RTMP is a yes because this fork's own muxer
	 * writes the enhanced-RTMP multitrack audio packets and the multitrack-video session publishes
	 * several tracks over one RTMP connection today - the wire is not the limit, the ingest's
	 * understanding is, and that is the user's call. WHIP is a no because the output reads audio
	 * encoder index 0 and negotiates one audio section: a second mix has nowhere to go. */
	return protocol_named(protocol, "srt") || protocol_named(protocol, "rist") ||
	       protocol_named(protocol, "rtmp") || protocol_named(protocol, "rtmps");
}

bool StreamingDestinations::allowsMultiTrackAudio(std::string_view id) const
{
	const std::string protocol = serviceProtocol(id);
	return protocolAllowsMultiTrackAudio(protocol.empty() ? nullptr : protocol.c_str());
}

OBSService StreamingDestinations::createService(std::string_view id) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return OBSService();

	/* Whatever describes the endpoint: the page's staged edit first, then the destination's own file,
	 * then the profile's default service for a destination that follows it. A destination with none of
	 * those cannot be started, and says so. */
	const ServiceLookup lookup = serviceLookup(*dest);
	OBSDataAutoRelease data = nullptr;
	const char *type = nullptr;

	if (lookup.source == ServiceSource::Staged) {
		data = obs_data_create();
		obs_data_set_string(data, "type", dest->service_type.c_str());
		OBSDataAutoRelease staged = obs_data_create_from_json(dest->service_settings.c_str());
		if (staged)
			obs_data_set_obj(data, "settings", staged);
		type = dest->service_type.c_str();
	} else if (lookup.source == ServiceSource::None) {
		blog(LOG_WARNING,
		     "streaming destination '%.*s' has no endpoint: no service of its own, and it follows no default",
		     static_cast<int>(id.size()), id.data());
		return OBSService();
	} else {
		data = obs_data_create_from_json_file_safe(lookup.file.u8string().c_str(), "bak");
		if (!data) {
			blog(LOG_WARNING, "streaming destination '%.*s' has no readable service file",
			     static_cast<int>(id.size()), id.data());
			return OBSService();
		}

		obs_data_set_default_string(data, "type", "rtmp_common");
		type = obs_data_get_string(data, "type");
	}

	OBSDataAutoRelease settings = obs_data_get_obj(data, "settings");
	OBSDataAutoRelease hotkeys = obs_data_get_obj(data, "hotkeys");

	OBSService service(obs_service_create(type, "stream_destination", settings, hotkeys));
	if (!service)
		blog(LOG_WARNING, "streaming destination '%.*s': service type '%s' is not available",
		     static_cast<int>(id.size()), id.data(), type ? type : "");
	/* The create reference belongs to nobody: OBSService's constructor took a reference of its own, so
	 * keeping the create one means the service outlives every owner and is still registered when
	 * obs_shutdown() has unloaded the plugins. */
	obs_service_release(service);
	return service;
}

bool StreamingDestinations::setService(std::string_view id, const std::string &type, const std::string &settings_json,
				       std::string *conflicting_id, QString *error)
{
	StreamingDestination *dest = find(id);
	if (!dest) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Gone");
		return false;
	}

	if (type.empty() || settings_json.empty()) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Incomplete");
		return false;
	}

	OBSDataAutoRelease settings = obs_data_create_from_json(settings_json.c_str());
	if (!settings) {
		blog(LOG_WARNING, "streaming destination '%.*s': the service settings could not be read",
		     static_cast<int>(id.size()), id.data());
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Incomplete");
		return false;
	}

	/* Q31 first: an endpoint is only usable when no other destination is already uploading there with
	 * this key. Checked against what the others actually use, staged edits included, because two
	 * destinations edited one after the other must not end up as one stream twice. */
	ServiceEndpoint candidate;
	candidate.type = type;
	candidate.provider = getString(settings, "service");
	candidate.server = getString(settings, "server");
	candidate.key = getString(settings, "key");
	candidate.configured = true;

	if (sameServiceAndKey(candidate, dest->id, conflicting_id))
		return false;

	dest->owns_service = true;
	dest->follows_profile_service = false;
	dest->pending_service = StreamingDestination::PendingService::Write;
	dest->service_type = type;
	dest->service_settings = settings_json;

	if (error)
		error->clear();
	return true;
}

bool StreamingDestinations::clearService(std::string_view id, bool follow_profile_service, std::string *conflicting_id,
					 QString *error)
{
	StreamingDestination *dest = find(id);
	if (!dest) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Gone");
		return false;
	}

	if (follow_profile_service) {
		if (!profileServiceAvailable()) {
			if (error)
				*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.NoProfileService");
			return false;
		}

		/* Same rule as setService(): a destination put back onto the profile's default service must
		 * not become the second connection to a stream another destination already makes. */
		if (sameServiceAndKey(profileServiceEndpoint(), dest->id, conflicting_id)) {
			if (error && (conflicting_id == nullptr || conflicting_id->empty()))
				*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Duplicate");
			return false;
		}
	}

	dest->owns_service = false;
	dest->follows_profile_service = follow_profile_service;
	dest->pending_service = StreamingDestination::PendingService::Remove;
	dest->service_type.clear();
	dest->service_settings.clear();

	if (error)
		error->clear();
	return true;
}

std::string StreamingDestinations::serviceSetting(std::string_view id, const char *key) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return std::string();

	/* The staged edit first: the page is reading back what it is in the middle of writing, before any
	 * file exists for it. */
	if (!dest->service_settings.empty()) {
		OBSDataAutoRelease staged = obs_data_create_from_json(dest->service_settings.c_str());
		if (staged) {
			const std::string value = getString(staged, key);
			if (!value.empty())
				return value;
		}
	}

	/* Then what the endpoint resolves to: the destination's own service_<id>.json, or the profile's
	 * default service for a destination that follows it. Reading only the staged buffer made a
	 * destination that carries its address in its file look unset - the card showed an empty field and
	 * hid the rows that talk about the ladder it was going to ask for. */
	OBSService service = createService(id);
	if (!service)
		return std::string();

	OBSDataAutoRelease settings = obs_service_get_settings(service);
	return getString(settings, key);
}
std::string StreamingDestinations::ownServiceSetting(std::string_view id, const char *key) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return std::string();

	/* The staged edit first, and it answers as it stands: the page reads back what it is in the
	 * middle of writing, and a write that removed the key must answer empty before any file exists. */
	if (!dest->service_settings.empty()) {
		OBSDataAutoRelease staged = obs_data_create_from_json(dest->service_settings.c_str());
		return getString(staged, key);
	}

	/* Only the destination's own file. The profile's default service is not this destination's value,
	 * and the service object is not a source of its own: creating one runs the provider's copy of
	 * services.json's fields into its settings (t47 names rtmp-common.c's copy_info_to_settings()), so a
	 * read that reaches the object calls the provider's address the card's. A pending removal lands in
	 * the branch below, because serviceLookup() stops offering the file it is about to delete. */
	const ServiceLookup lookup = serviceLookup(*dest);
	if (lookup.source != ServiceSource::OwnFile)
		return std::string();

	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(lookup.file.u8string().c_str(), "bak");
	if (!data)
		return std::string();

	OBSDataAutoRelease settings = obs_data_get_obj(data, "settings");
	return getString(settings, key);
}

bool StreamingDestinations::setServiceSetting(std::string_view id, const char *key, const std::string &value,
					      std::string *conflicting_id, QString *error)
{
	StreamingDestination *dest = find(id);
	if (!dest) {
		if (error)
			*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Gone");
		return false;
	}

	std::string type = dest->service_type;
	std::string settings_json = dest->service_settings;

	/* A destination that follows the profile's service has no settings of its own, so the key has
	 * nowhere to live. Staging the service it resolves to - the type and the settings as they stand -
	 * is what makes the address this destination's own, and it is the same shape the endpoint editor
	 * writes, so the file says on its own where the stream goes. */
	if (!dest->owns_service || settings_json.empty()) {
		OBSService resolved = createService(id);
		if (!resolved) {
			if (error)
				*error = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Incomplete");
			return false;
		}
		type = obs_service_get_id(resolved);
		OBSDataAutoRelease resolved_settings = obs_service_get_settings(resolved);
		const char *as_json = obs_data_get_json(resolved_settings);
		settings_json = as_json ? as_json : "{}";
	}

	OBSDataAutoRelease settings = obs_data_create_from_json(settings_json.c_str());
	if (!settings)
		settings = obs_data_create();

	/* Empty removes the key rather than writing an empty address: the destination then asks the
	 * address its service ships, which is the state a destination that never set one is in. */
	if (value.empty())
		obs_data_unset_user_value(settings, key);
	else
		obs_data_set_string(settings, key, value.c_str());

	const char *updated = obs_data_get_json(settings);
	return setService(id, type, updated ? updated : "{}", conflicting_id, error);
}

std::string StreamingDestinations::multitrackLadderAddressFrom(const std::string &own, const std::string &shipped)
{
	/* A destination that carries an address asks there; "ask here instead" outranks the shipped one, and an
	 * empty field means "ask what my service ships" - which for a built-in provider is the address in
	 * services.json, and for an endpoint the user typed by hand is nothing. */
	if (!own.empty())
		return own;
	return shipped;
}

std::string StreamingDestinations::multitrackLadderAddress(std::string_view id) const
{
	/* The destination's own value first: it is what the card edits, a staged edit counts before Apply, and
	 * a typed address outranks what the service ships - that is what "ask here instead" means. */
	const std::string own = serviceSetting(id, "multitrack_video_configuration_url");
	if (!own.empty())
		return own;

	/* Then the address the service ships. A built-in service carries a ladder address of its own:
	 * services.json gives Twitch/IVS "https://ingest.twitch.tv/api/v3/GetClientConfiguration" (and
	 * Millicast one), and rtmp-common.c copies that field into the settings object of the service it
	 * creates - which is the same object MultitrackVideoAutoConfigURL() dials at stream start. A read that
	 * stopped at the destination's own key called every built-in service address-less, and the address is
	 * the switch (AGENTS 9.1): the card disabled its fetch and told the user the destination "carries no
	 * provider address to ask", and the prepare path listed no multitrack session for the destination, so
	 * the services that ship a ladder were the one kind that never got one.
	 *
	 * createService() resolves the destination's service - a staged edit included - so this is the address
	 * the stream will use, and the card previews it as the field's placeholder: an empty field visibly
	 * means "ask there". */
	OBSService service = createService(id);
	if (!service)
		return std::string();

	OBSDataAutoRelease settings = obs_service_get_settings(service.Get());
	const std::string shipped =
		QString::fromUtf8(obs_data_get_string(settings, "multitrack_video_configuration_url")).toStdString();
	return multitrackLadderAddressFrom(own, shipped);
}

namespace {
/* The profile's stored ladder document, in the provider's shape. The Stream tab's retired expert box wrote
 * its text wrapped - {"text":"<the document>"} - because its writer stored an obs_data of one member and its
 * reader was DeserializeConfigText (obs_data_get_string(data, "text")); a profile written by hand carries the
 * document itself. Nothing in the provider's schema names a top-level "text" string, so the unwrap is
 * unambiguous. nullopt for "not a document at all" (empty key, unparseable, not an object). */
std::optional<nlohmann::ordered_json> ladderDocumentOf(const char *raw)
{
	if (!raw || !*raw)
		return std::nullopt;

	nlohmann::ordered_json parsed = nlohmann::ordered_json::parse(raw, nullptr, false);
	if (parsed.is_discarded() || !parsed.is_object())
		return std::nullopt;

	if (parsed.contains("text") && parsed["text"].is_string()) {
		parsed = nlohmann::ordered_json::parse(parsed["text"].get<std::string>(), nullptr, false);
		if (parsed.is_discarded() || !parsed.is_object())
			return std::nullopt;
	}
	return parsed;
}
} // namespace

StreamingDestinations::LadderDocumentState
StreamingDestinations::multitrackLadderDocumentState(std::string_view id) const
{
	/* Read as a pointer and handed to the text form, never into a std::string at the call: a null from the
	 * config layer into a string is the fault class the ladder-file read names. The verdict itself belongs
	 * to ladderDocumentStateOf() - the function the import control asks the same question with - so a file
	 * the card accepted can never be a document the session refuses (AGENTS 9.14). */
	const char *raw = configString(id, "MultitrackVideoConfigOverride", "");
	return ladderDocumentStateOf(raw ? raw : "");
}

std::string StreamingDestinations::multitrackLadderDocument(std::string_view id) const
{
	const std::optional<nlohmann::ordered_json> doc =
		ladderDocumentOf(configString(id, "MultitrackVideoConfigOverride", ""));
	if (!doc)
		return {};

	const auto it = doc->find("encoder_configurations");
	if (it == doc->end() || !it->is_array() || it->empty())
		return {};

	return doc->dump();
}

/* The renditions a provider document carries: the size of encoder_configurations, which is the number of
 * video encoders a prepare attaches for that document (create_video_encoders). Empty, unparseable, not an
 * object, no such array - every one answers 0: the provider's document is input, and a card's read must
 * not fault on a shape it did not expect. The developer-mode file's bytes and a fetch's preview are both
 * the provider's own document, so they count through this one function; the profile's stored document
 * goes through ladderDocumentOf(), which unwraps the form the retired Stream-tab box wrote. */
static size_t countDocumentRenditions(const std::string &text)
{
	if (text.empty())
		return 0;

	nlohmann::ordered_json parsed = nlohmann::ordered_json::parse(text, nullptr, false);
	if (parsed.is_discarded() || !parsed.is_object())
		return 0;

	const auto it = parsed.find("encoder_configurations");
	if (it == parsed.end() || !it->is_array())
		return 0;

	return it->size();
}

StreamingDestinations::LadderDocumentState StreamingDestinations::ladderDocumentStateOf(const std::string &document)
{
	const std::optional<nlohmann::ordered_json> doc = ladderDocumentOf(document.c_str());
	if (!doc)
		return LadderDocumentState::None;

	/* encoder_configurations is what makes a document a ladder: create_video_encoders() refuses a document
	 * without it ("MultitrackVideoOutput: Missing video encoder configurations"), so arming from one leaves
	 * the destination unprepared and the session streaming plainly - with the profile's encoder and the
	 * profile's key - which is the 2026-11-22 session. Refusing it here is what makes the log name the
	 * reason (AGENTS 9.11) instead of hiding a fallback, and it is what lets the import control refuse a
	 * file the moment the person points at it: the answer they get on the card and the answer the prepare
	 * acts on are computed by this one function. */
	const auto it = doc->find("encoder_configurations");
	if (it == doc->end() || !it->is_array() || it->empty())
		return LadderDocumentState::NotALadder;

	return LadderDocumentState::Usable;
}

size_t StreamingDestinations::ladderDocumentRenditionCountOf(const std::string &document)
{
	return countDocumentRenditions(document);
}

void StreamingDestinations::setMultitrackLadderDocument(std::string_view id, const std::string &document,
							const std::string &source_path)
{
	/* Stored **compact**, never as the file was written. The value lives in an INI, which has no multi-line
	 * form: the provider's own answer saved from a browser is pretty-printed, and storing those newlines
	 * would write a key whose value ends at the first line break - the reader would then answer None for a
	 * document the card had just accepted, which is the 2026-11-22 half-read again (AGENTS 9.11). The
	 * parse-and-dump is the one this file's own reader does (ladderDocumentOf, wrapper included), so the
	 * bytes stored are the bytes a prepare forwards as custom_config (AGENTS 9.14: one mechanism). What
	 * cannot be parsed is stored untouched: this function is not the validator - the caller classified with
	 * ladderDocumentStateOf() before reaching here, and a defensive pass-through must not be a silent drop. */
	const std::optional<nlohmann::ordered_json> parsed = ladderDocumentOf(document.c_str());
	setConfigString(id, "MultitrackVideoConfigOverride", parsed ? parsed->dump().c_str() : document.c_str());
	setConfigString(id, "MultitrackVideoConfigOverrideSource", source_path.c_str());
}

void StreamingDestinations::clearMultitrackLadderDocument(std::string_view id)
{
	/* Both keys, or the card goes on naming a file whose ladder is gone (AGENTS 9.5: a cleared thing sweeps
	 * what described it). The empty string is the only erasure this config API has, and it is a real one
	 * here: ladderDocumentOf() answers nullopt for it, so the state reaches None and the destination stops
	 * being a ladder card for the card, the cost line, the pool and the session alike. */
	setConfigString(id, "MultitrackVideoConfigOverride", "");
	setConfigString(id, "MultitrackVideoConfigOverrideSource", "");
}

std::string StreamingDestinations::multitrackLadderDocumentSource(std::string_view id) const
{
	/* Read as a pointer: the null-from-the-config-layer into a std::string is the fault this file's
	 * ladder-file read names, and this key is read by a widget on every restatement. */
	const char *source = configString(id, "MultitrackVideoConfigOverrideSource", "");
	return source ? source : "";
}

bool StreamingDestinations::isCustomEndpoint(std::string_view id) const
{
	/* The resolved endpoint, which is the staged edit while the dialog holds one (serviceLookup's order:
	 * staged, own file, profile file) - so a card the person has just switched to "a provider OBS knows"
	 * stops offering the import on the keystroke that did it, and the row is not decided by the endpoint
	 * that happened to be there when the page opened (AGENTS 9.1, AGENTS 9.2). */
	const ServiceEndpoint endpoint = serviceEndpoint(id);
	return endpoint.type.empty() || endpoint.type == "rtmp_custom";
}

size_t StreamingDestinations::ladderDocumentRenditionCount(std::string_view id) const
{
	/* The same read as the state above, on the same wrapper-aware parser: a document the state calls Usable
	 * carries at least one entry, so the count is the array's size and never a re-judgement of validity.
	 * Not a ladder answers 0, which is the wire's answer - create_video_encoders refuses it too. */
	const char *raw = configString(id, "MultitrackVideoConfigOverride", "");
	return ladderDocumentRenditionCountOf(raw ? raw : "");
}

size_t StreamingDestinations::ladderFileRenditionCount(std::string_view id) const
{
	/* Read as a pointer, as the file key's other readers do: a null from the config layer into a
	 * std::string took the fault inside the CRT. The developer-mode file is a ladder the session reads as
	 * written, so its rendition count is the card's number too - and a path that does not exist, a file that is
	 * not JSON, and a document with no encoder_configurations all answer 0 rather than faulting: the file
	 * names a machine, and a card must survive a machine that is not this one. */
	const char *file = configString(id, "MultitrackVideoConfigFile", "");
	if (!file || !*file)
		return 0;

	std::ifstream in(QString::fromUtf8(file).toStdString().c_str(), std::ios::binary);
	if (!in)
		return 0;

	/* Sized read, not an iterator range: istreambuf_iterator lives in <iterator>, and Apple's libc++ does
	 * not hand it out through <fstream> - the transitive-include class §3a names. A ladder document is a
	 * few kilobytes, so the two seeks cost nothing and the buffer is one allocation. */
	in.seekg(0, std::ios::end);
	const std::streamoff bytes = in.tellg();
	in.seekg(0, std::ios::beg);
	if (bytes <= 0)
		return 0;

	std::string text(static_cast<size_t>(bytes), '\0');
	if (!in.read(text.data(), bytes))
		return 0;

	return countDocumentRenditions(text);
}

void StreamingDestinations::setLadderPreview(std::string_view id, std::string document)
{
	ladder_previews_[std::string(id)] = std::move(document);
}

void StreamingDestinations::clearLadderPreview(std::string_view id)
{
	ladder_previews_.erase(std::string(id));
}

std::string StreamingDestinations::ladderPreviewDocument(std::string_view id) const
{
	const auto entry = ladder_previews_.find(std::string(id));
	return entry == ladder_previews_.end() ? std::string() : entry->second;
}

size_t StreamingDestinations::ladderPreviewRenditionCount(std::string_view id) const
{
	return countDocumentRenditions(ladderPreviewDocument(id));
}

bool StreamingDestinations::multitrackEnabled(std::string_view id) const
{
	/* Absent means on; see the declaration. configBool() answers the fallback unless the destination's own
	 * section - or the inherited [Stream1] - carries the value, which is what keeps a profile that never
	 * saw the checkbox streaming with the ladder its card carries. */
	return configBool(id, "EnableMultitrackVideo", true);
}

bool StreamingDestinations::multitrackTickState(std::string_view id, bool developer_mode) const
{
	/* The default is the endpoint's own answer, not a constant - see the declaration. configBool() takes
	 * the fallback only when neither the destination's own section nor the inherited [Stream1] carries the
	 * key, so an explicit choice outranks the rule in both directions: a hand-typed endpoint whose user
	 * ticked the switch on stays on, a Twitch card whose user ticked it off stays off. */
	return configBool(id, "EnableMultitrackVideo", multitrackLadderSourcePresent(id, developer_mode));
}

bool StreamingDestinations::multitrackLadderSourcePresent(std::string_view id, bool developer_mode) const
{
	if (!multitrackLadderAddress(id).empty())
		return true;

	if (!developer_mode)
		return false;

	/* The developer-mode ladder file is a ladder the same way a provider address is: the session reads
	 * it as written and asks no one. The key is per destination with no [Stream1] fallback - a profile-wide
	 * ladder file would silently arm every card with one path, and the file names a machine, not a
	 * preference. Read as a pointer, not into a std::string: a null from the config layer took the fault
	 * inside the CRT the last time this key was read the other way. */
	const char *file = configString(id, "MultitrackVideoConfigFile", "");
	if (file && *file)
		return true;

	/* The profile's own ladder document arms it too - see the declaration: a destination with a custom
	 * service and no ladder file has nothing else, and the track table that was to replace the box has
	 * not landed. A document that carries no encoder configurations is not a ladder and arms nothing: the
	 * module refuses it, and a destination armed by one would end the session streaming plainly with the
	 * profile's encoder and key and no word about why (measured 2026-11-22). */
	return multitrackLadderDocumentState(id) == LadderDocumentState::Usable;
}

bool StreamingDestinations::hasMultitrackLadder(std::string_view id, bool developer_mode) const
{
	/* Two questions, and the tick is one of them: the destination's GoLive API must be on **and** it must
	 * have a ladder. The card's checkbox and the provider address are the two halves of one decision, and
	 * this is the rule both consumers read - the settings page's Apply gate (OBSBasicSettings.cpp) and the
	 * list of destinations a session is built for (AdvancedOutput.cpp) - so the card cannot offer a fetch
	 * for a destination the stream will not ask, and a ticked-off card cannot leave a ladder armed.
	 *
	 * One rule this does not change: with the tick at its default the answer is exactly the ladder, so the
	 * address stays the switch for every destination that never touched the checkbox (AGENTS 9.1). */
	return multitrackEnabled(id) && multitrackLadderSourcePresent(id, developer_mode);
}

/* Does this destination upload the extra VOD copy? One answer, from the card's keys with the profile's
 * behind them: vodTrackMixerIdx() applies the service test, the developer switch for a hand-typed endpoint,
 * the "not a copy of the mix that is already going up" rule, and the range guard.
 *
 * The provider is what the question is asked of, and reading it from serviceType() - which answers the
 * service TYPE, "rtmp_common" for a card picked out of the provider list - matched nothing: a real Twitch
 * card never had its VOD copy counted in the audio cost line or in the track count beside it, so the number
 * the card showed was one track short of the number its connection carried. The provider name is
 * serviceEndpoint(id).provider, the settings.service field the output handler tests. */
bool StreamingDestinations::usesVodTrack(std::string_view id) const
{
	return config_ && vodTrackMixerIdx(id) != 0;
}

bool StreamingDestinations::setDisplayName(std::string_view id, const std::string &display_name)
{
	StreamingDestination *dest = find(id);
	if (!dest || display_name.empty())
		return false;

	dest->name = display_name;
	return true;
}

bool StreamingDestinations::setEnabled(std::string_view id, bool enabled)
{
	StreamingDestination *dest = find(id);
	if (!dest)
		return false;

	dest->enabled = enabled;
	return true;
}
bool StreamingDestinations::destroy(std::string_view id, QString *error)
{
	StreamingDestination *dest = find(id);
	if (!dest)
		return false;

	for (const auto &other : destinations_) {
		if (other.id == dest->id)
			continue;
		if (references(other.id, dest->id)) {
			if (error)
				*error = QTStr("Basic.Settings.Stream.Destinations.Remove.Referenced")
						 .arg(QString::fromStdString(other.name))
						 .arg(QString::fromStdString(dest->name));
			return false;
		}
	}

	/* Q22: an id may not be handed to a second destination while something still resolves it - a stale
	 * reference would answer with an unrelated card. This records the claim; it does not decide it, and it
	 * is provisional in both directions. The dialog can still be cancelled, and Cancel drops this entry with
	 * every other staged edit (nothing reaches the profile until Apply). And Save() runs the erase - the
	 * card's files, its [Stream-<id>] section, the claims the encoder definitions make about it - and keeps
	 * the id in this list only when something survived that sweep and can still reach the name, naming it in
	 * the log. The section is therefore no longer "kept because deleting keys the user typed would lose
	 * data": the keys of a card the application itself removed are not data anybody can point at, and they
	 * were the reason a name stayed burned for ever. */
	retired_.push_back(dest->id);
	pending_removals_.push_back({dest->id, dest->name});

	/* The card's state that is keyed by its id and not held by it goes now, with the card: the staged
	 * reference list, the ladder preview its provider answered with, and the [Stream-<id>] keys this page
	 * staged. Leaving them is not a cosmetic miss - the id comes back now (this round's computed
	 * retirement), so the next card under this name reads them as its own, and flushStagedProfileKeys()
	 * would hand the new card the old card's Go-Live tick, override address and picture claims at the next
	 * Apply. Measured 2026-12-19 on the review profile: the re-added destination showed `no endpoint yet`
	 * beside `17160 kbps • 3 tracks`, and its picker listed its predecessor's three renditions.
	 *
	 * Cancel still restores everything, because this is the dialog's own staged copy: the running model and
	 * the profile keep the card until Apply reaches Save(). */
	eraseCardSideState(dest->id);
	destinations_.erase(std::find_if(destinations_.begin(), destinations_.end(),
					 [&](const StreamingDestination &d) { return d.id == dest->id; }));
	return true;
}

bool StreamingDestinations::sameServiceAndKey(const ServiceEndpoint &candidate, std::string_view except_id,
					      std::string *conflicting_id) const
{
	if (!candidate.configured || candidate.key.empty())
		return false; /* nothing configured yet, so nothing can collide */

	for (const auto &dest : destinations_) {
		if (dest.id == except_id)
			continue;

		/* Through fileServiceEndpoint(): a destination that follows the profile's default service is
		 * compared with that service, and one the page holds an edit for is compared with what it is
		 * about to become - otherwise two cards could each pass this check against a state the other
		 * one is about to leave. */
		const ServiceEndpoint other = fileServiceEndpoint(dest);
		if (other.key.empty() || other.key != candidate.key)
			continue;

		/* Same key at the same place. Two destinations may use one provider with different keys -
		 * that is what streaming to several places is for - and one key at two ingests is nobody's
		 * business, but one key twice at one ingest is a second connection the ingest refuses. For
		 * rtmp_common the provider names its own ingest, so the provider is the place. */
		bool same_target;
		if (candidate.type == "rtmp_common" && other.type == "rtmp_common")
			same_target = ieq(other.provider, candidate.provider);
		else
			same_target = other.type == candidate.type && ieq(other.server, candidate.server);

		if (same_target) {
			if (conflicting_id)
				*conflicting_id = dest.id;
			return true;
		}
	}

	return false;
}

/* The shape of a destination's own service file is the shape of the profile's service.json: a type plus a
 * settings object, so libobs reads both the same way. Written by Save() from the staged edit, which is what
 * keeps a Cancelled dialog from leaving an endpoint behind. Destination services carry no hotkeys of their
 * own - the profile service's hotkeys stay where they are. */
void StreamingDestinations::writeServiceFile(const StreamingDestination &dest) const
{
	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_string(data, "type", dest.service_type.c_str());

	OBSDataAutoRelease settings = obs_data_create_from_json(dest.service_settings.c_str());
	if (settings)
		obs_data_set_obj(data, "settings", settings);

	const std::filesystem::path path = pathOf(dest.serviceFileName());
	if (!obs_data_save_json_safe(data, path.u8string().c_str(), "tmp", "bak"))
		blog(LOG_WARNING, "Failed to write the service file of streaming destination '%s'", dest.id.c_str());
}

void StreamingDestinations::removeServiceFile(const StreamingDestination &dest) const
{
	std::error_code ec;
	const std::filesystem::path path = pathOf(dest.serviceFileName());
	std::filesystem::remove(path, ec);
	if (ec)
		blog(LOG_WARNING, "Failed to remove the service file of streaming destination '%s': %s",
		     dest.id.c_str(), ec.message().c_str());

	/* obs_data_save_json_safe() keeps a backup and may leave a temp file behind. */
	std::filesystem::remove(std::filesystem::path(path.u8string() + ".bak"), ec);
	std::filesystem::remove(std::filesystem::path(path.u8string() + ".tmp"), ec);
}

std::vector<std::string> StreamingDestinations::profileFileNames() const
{
	std::vector<std::string> out;
	out.reserve(destinations_.size() * 2);
	for (const auto &dest : destinations_) {
		/* Only the service files a destination actually owns: a profile that copies its files must not
		 * carry a service_<id>.json that its own ini says is unused - that file would then win again
		 * after an import, once the flags are read on the other side. */
		if (dest.owns_service)
			out.push_back(dest.serviceFileName());
		out.push_back(dest.tracksFileName());
	}
	return out;
}

std::string StreamingDestinations::serviceDescription(std::string_view id) const
{
	/* Through serviceEndpoint(): whatever describes this destination right now, so the summary line of a
	 * card says where the connection would actually go - its own endpoint, the profile's default, or a
	 * change the page has staged but not written yet. */
	const ServiceEndpoint endpoint = serviceEndpoint(id);
	if (!endpoint.configured)
		return {};

	std::string out = endpoint.type;
	if (!endpoint.provider.empty())
		out += " / " + endpoint.provider;
	else if (!endpoint.server.empty())
		out += " / " + endpoint.server;

	if (!endpoint.key.empty())
		out += " (*)"; /* (*) = a stream key is set */

	return out;
}

size_t StreamingDestinations::trackCount(std::string_view id) const
{
	const StreamingDestination *dest = find(id);
	if (!dest)
		return 0;

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(dest->tracksFileName()).u8string().c_str(), "bak");
	if (!data)
		return 0;

	OBSDataArrayAutoRelease tracks = obs_data_get_array(data, video_tracks_key);
	return tracks ? obs_data_array_count(tracks) : 0;
}

const char *StreamingDestinations::configString(std::string_view id, const char *key, const char *fallback) const
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return fallback;

	/* The page's uncommitted answer, before the profile's (setStagingProfileKeys()). A key staged as a
	 * different type cannot happen - one writer owns each key - and falling through instead of guessing a
	 * conversion keeps such a mistake visible as "no value" rather than as a wrong one. */
	if (const StagedProfileKey *staged = stagedProfileKey(id, key)) {
		if (staged->kind == StagedProfileKey::Kind::String)
			return staged->string.c_str();
	}

	const std::string section = dest->iniSection();
	if (config_has_user_value(config_, section.c_str(), key))
		return config_get_string(config_, section.c_str(), key);
	if (dest->inherits_legacy_section && config_has_user_value(config_, legacy_stream_section, key))
		return config_get_string(config_, legacy_stream_section, key);
	return fallback;
}

bool StreamingDestinations::configBool(std::string_view id, const char *key, bool fallback) const
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return fallback;

	/* The staged answer first: this is the read that keeps a card's tick, a fetch guard and the Apply gate
	 * telling one story about a widget the person has just clicked. */
	if (const StagedProfileKey *staged = stagedProfileKey(id, key)) {
		if (staged->kind == StagedProfileKey::Kind::Bool)
			return staged->boolean;
	}

	const std::string section = dest->iniSection();
	if (config_has_user_value(config_, section.c_str(), key))
		return config_get_bool(config_, section.c_str(), key);
	if (dest->inherits_legacy_section && config_has_user_value(config_, legacy_stream_section, key))
		return config_get_bool(config_, legacy_stream_section, key);
	return fallback;
}

long long StreamingDestinations::configInt(std::string_view id, const char *key, long long fallback) const
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return fallback;

	if (const StagedProfileKey *staged = stagedProfileKey(id, key)) {
		if (staged->kind == StagedProfileKey::Kind::Int)
			return staged->integer;
	}

	const std::string section = dest->iniSection();
	if (config_has_user_value(config_, section.c_str(), key))
		return config_get_int(config_, section.c_str(), key);
	if (dest->inherits_legacy_section && config_has_user_value(config_, legacy_stream_section, key))
		return config_get_int(config_, legacy_stream_section, key);
	return fallback;
}

void StreamingDestinations::setConfigString(std::string_view id, const char *key, const char *value)
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return;
	if (staging_profile_keys_) {
		StagedProfileKey staged;
		staged.kind = StagedProfileKey::Kind::String;
		staged.string = value ? value : "";
		stageProfileKey(id, key, std::move(staged));
		return;
	}
	const std::string section = dest->iniSection();
	config_set_string(config_, section.c_str(), key, value);
}

void StreamingDestinations::setConfigBool(std::string_view id, const char *key, bool value)
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return;
	if (staging_profile_keys_) {
		StagedProfileKey staged;
		staged.kind = StagedProfileKey::Kind::Bool;
		staged.boolean = value;
		stageProfileKey(id, key, std::move(staged));
		return;
	}
	const std::string section = dest->iniSection();
	config_set_bool(config_, section.c_str(), key, value);
}

void StreamingDestinations::setConfigInt(std::string_view id, const char *key, long long value)
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return;
	if (staging_profile_keys_) {
		StagedProfileKey staged;
		staged.kind = StagedProfileKey::Kind::Int;
		staged.integer = value;
		stageProfileKey(id, key, std::move(staged));
		return;
	}
	const std::string section = dest->iniSection();
	config_set_int(config_, section.c_str(), key, value);
}

void StreamingDestinations::setStagingProfileKeys(bool on)
{
	/* Turning it off is a discard, never a flush: the only caller that does so while keys are held is the
	 * publish site, and Save() has already written them through by then. */
	staging_profile_keys_ = on;
	if (!on)
		staged_profile_keys_.clear();
}

size_t StreamingDestinations::stagedProfileKeyCount() const
{
	size_t count = 0;
	for (const auto &section : staged_profile_keys_)
		count += section.second.size();
	return count;
}

const StreamingDestinations::StagedProfileKey *StreamingDestinations::stagedProfileKey(std::string_view id,
										       const char *key) const
{
	if (staged_profile_keys_.empty() || !key)
		return nullptr;
	const StreamingDestination *dest = find(id);
	if (!dest)
		return nullptr;
	const auto section = staged_profile_keys_.find(dest->iniSection());
	if (section == staged_profile_keys_.end())
		return nullptr;
	const auto value = section->second.find(key);
	return value == section->second.end() ? nullptr : &value->second;
}

void StreamingDestinations::stageProfileKey(std::string_view id, const char *key, StagedProfileKey value)
{
	if (!key)
		return;
	const StreamingDestination *dest = find(id);
	if (!dest)
		return;
	staged_profile_keys_[dest->iniSection()][key] = std::move(value);
}

void StreamingDestinations::flushStagedProfileKeys()
{
	if (staged_profile_keys_.empty() || !config_)
		return;

	size_t written = 0;
	for (const auto &section : staged_profile_keys_) {
		for (const auto &entry : section.second) {
			const char *key = entry.first.c_str();
			switch (entry.second.kind) {
			case StagedProfileKey::Kind::Bool:
				config_set_bool(config_, section.first.c_str(), key, entry.second.boolean);
				break;
			case StagedProfileKey::Kind::Int:
				config_set_int(config_, section.first.c_str(), key, entry.second.integer);
				break;
			case StagedProfileKey::Kind::String:
				config_set_string(config_, section.first.c_str(), key, entry.second.string.c_str());
				break;
			}
			++written;
		}
	}
	staged_profile_keys_.clear();

	/* Spoken, because the profile is the interface between this session and the next (§9.14): the line says
	 * Apply is what wrote the card's keys, and its absence beside a Cancel is the witness that nothing was. */
	if (written)
		blog(LOG_INFO,
		     "streaming destinations: %zu profile key(s) the page staged are now written to the profile",
		     written);
}

StreamingDestinations::ReconnectPolicy StreamingDestinations::reconnectPolicy(std::string_view id) const
{
	ReconnectPolicy policy = profileReconnectPolicy();

	policy.overridden = configBool(id, reconnect_override_key, false);
	if (policy.overridden) {
		policy.enabled = configBool(id, reconnect_key, policy.enabled);
		policy.retryDelaySec = configInt(id, retry_delay_key, policy.retryDelaySec);
		policy.maxRetries = configInt(id, max_retries_key, policy.maxRetries);
	}
	return policy;
}

StreamingDestinations::ReconnectPolicy StreamingDestinations::profileReconnectPolicy() const
{
	ReconnectPolicy policy;
	if (!config_)
		return policy;

	policy.enabled = config_get_bool(config_, profile_section, reconnect_key);
	policy.retryDelaySec = config_get_int(config_, profile_section, retry_delay_key);
	policy.maxRetries = config_get_int(config_, profile_section, max_retries_key);
	return policy;
}

void StreamingDestinations::setReconnectPolicy(std::string_view id, const ReconnectPolicy &policy)
{
	setConfigBool(id, reconnect_override_key, policy.overridden);
	if (!policy.overridden)
		return;

	setConfigBool(id, reconnect_key, policy.enabled);
	setConfigInt(id, retry_delay_key, policy.retryDelaySec);
	setConfigInt(id, max_retries_key, policy.maxRetries);
}

/* The five RTMP socket options of one connection, resolved the way the reconnect pair above is: the profile's
 * [Output] values are the base, and the destination's own keys replace the group only while its card carries the
 * override. The base is read from [Output] on every call, never remembered, because Settings > Advanced >
 * Network stays the editor of the profile-wide answer - a card with its switch off has to follow a value the
 * user changed there a second ago, and that is the whole reason the page remains.
 *
 * A card key that is missing falls back to the profile's value rather than to the struct default, so a profile
 * edited by hand (or by an older build that wrote half the group) keeps the answer it already had instead of
 * silently losing the Advanced page's setting for that one option. */
StreamingDestinations::NetworkPolicy StreamingDestinations::networkPolicy(std::string_view id) const
{
	NetworkPolicy policy = profileNetworkPolicy();

	policy.overridden = configBool(id, network_override_key, false);
	if (!policy.overridden)
		return policy;

	if (const char *value = configString(id, bind_ip_key, nullptr); value && *value)
		policy.bind_ip = value;
	if (const char *value = configString(id, ip_family_key, nullptr); value && *value)
		policy.ip_family = value;
	policy.dynamic_bitrate = configBool(id, dyn_bitrate_key, policy.dynamic_bitrate);
	policy.network_optimizations = configBool(id, socket_loop_key, policy.network_optimizations);
	policy.tcp_pacing = configBool(id, low_latency_key, policy.tcp_pacing);
	return policy;
}

/* What Settings > Advanced > Network edits. The defaults are the ones OBSBasic registers on every profile load
 * and the ones the RTMP plugin registers for its own output, so a profile that never opened that page streams
 * exactly as it did before this pair existed.
 *
 * An empty answer is treated as "not written" on purpose: config_get_string answers NULL for a profile with no
 * [Output] section at all, and handing that to a std::string is the access violation this file already documents
 * for configString; and to the plugin both spellings mean the same thing - an empty bind_ip and "default" take
 * the same branch, and an ip_family that is not four characters long carries no hint. */
StreamingDestinations::NetworkPolicy StreamingDestinations::profileNetworkPolicy() const
{
	NetworkPolicy policy;
	if (!config_)
		return policy;

	if (const char *value = config_get_string(config_, profile_section, bind_ip_key); value && *value)
		policy.bind_ip = value;
	if (const char *value = config_get_string(config_, profile_section, ip_family_key); value && *value)
		policy.ip_family = value;
	policy.dynamic_bitrate = config_get_bool(config_, profile_section, dyn_bitrate_key);
	policy.network_optimizations = config_get_bool(config_, profile_section, socket_loop_key);
	policy.tcp_pacing = config_get_bool(config_, profile_section, low_latency_key);
	return policy;
}

/* Staged like every other card value - Apply is what writes the profile. The switch is written always and the
 * five values only under it, so a card that never overrode anything leaves no network keys in the profile, and a
 * card that switched the override back off keeps what it had said (turning an override off is not a request to
 * forget the values, and switching it on again must not silently retype them). */
void StreamingDestinations::setNetworkPolicy(std::string_view id, const NetworkPolicy &policy)
{
	setConfigBool(id, network_override_key, policy.overridden);
	if (!policy.overridden)
		return;

	setConfigString(id, bind_ip_key, policy.bind_ip.c_str());
	setConfigString(id, ip_family_key, policy.ip_family.c_str());
	setConfigBool(id, dyn_bitrate_key, policy.dynamic_bitrate);
	setConfigBool(id, socket_loop_key, policy.network_optimizations);
	setConfigBool(id, low_latency_key, policy.tcp_pacing);
}

/* The legacy per-destination video bitrate override, READ-ONLY since the card's "encode video separately"
 * tick was retired (2026-12-15). Reading the number goes through the same [Stream1] fallback as every other
 * [Stream-<id>] key, and defaults to what the shared encoder uploads so that a half-edited file still means a
 * real bitrate. The reader survives because migrateVideoBitrateOverrides() consumes these keys on load - it
 * makes the private definition the switch describes - and the cost line reports the state a profile sits in
 * when nothing could be seeded. Nothing writes them, so there is no setter: a key with no writer and a reader
 * that only migrates it is a retired setting with a migration, not a setting (AGENTS 9.5). */
StreamingDestinations::VideoBitratePolicy StreamingDestinations::videoBitratePolicy(std::string_view id) const
{
	VideoBitratePolicy policy;

	policy.overridden = configBool(id, video_bitrate_override_key, false);
	if (policy.overridden)
		policy.kbps = configInt(id, video_bitrate_key, profileVideoBitrateKbps());

	return policy;
}

long long StreamingDestinations::profileVideoBitrateKbps() const
{
	if (dir_.empty())
		return 0;

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(legacy_encoder_file).u8string().c_str(), "bak");
	if (!data)
		return 0;

	return obs_data_get_int(data, "bitrate");
}

/* E5 is retired (2026-12-15): the per-destination audio bitrate override, its switch-plus-number accessors
 * and profileAudioBitrateKbps() are gone with the card's "Encode this destination's audio separately" tick.
 * Every connection of a session uploads the profile's shared stream audio encoders; what differs per card is
 * which mixes go up (AudioTrackSelection), not what they cost. The two [Stream-<id>] keys are swept on
 * profile load by the loader that owns the file and saves it (OBSBasic.cpp, AGENTS 9.5) - StreamingDestinations
 * has no write of its own at load time, and a sweep whose keys survive on disk is the ordering bug that
 * section names. */

/* The six mixes of the advanced audio page, in the two encodings this row writes: a 1-based index, and a
 * bitmask over them. An index out of range - the 0 that a key the profile never wrote answers, a 7 from a
 * hand-edited file - is not clamped into silence: it answers 0, which the VOD read takes as "no copy". The
 * mixer read keeps 1 as its floor, because a connection always uploads some mix. */
static constexpr unsigned AUDIO_MIX_MASK = 0x3FU;

static inline int audio_mix_index(int idx)
{
	return (idx >= 1 && idx <= MAX_AUDIO_MIXES) ? idx : 0;
}

/* The services that take the extra VOD copy of one mix. Kept in the storage layer in step with the output
 * handler's own list (ServiceSupportsVodTrack in BasicOutputHandler.hpp), duplicated on purpose as
 * usesVodTrack() already did: the model must not depend on the output handler. */
static const char *const vod_track_services[] = {"Twitch"};

static bool provider_is_vod_capable(const std::string &provider)
{
	for (const char *service : vod_track_services) {
		if (ieq(service, provider.c_str()))
			return true;
	}
	return false;
}

/* Does this destination carry a value of its own for 'key' - its [Stream-<id>] section, or the [Stream1]
 * of a destination imported from the single-service layout? The three readers above answer "the value, with
 * the fallback"; a row that states which source its number came from needs this. */
bool StreamingDestinations::hasConfigValue(std::string_view id, const char *key) const
{
	const StreamingDestination *dest = find(id);
	if (!config_ || !dest)
		return false;

	/* A key the page staged counts as a value the destination carries: it is the answer the widgets show,
	 * and it becomes the profile's user value at Apply - a row that states which source its number came
	 * from must not say "the profile's" about a number nobody has applied yet. */
	if (stagedProfileKey(id, key))
		return true;

	if (config_has_user_value(config_, dest->iniSection().c_str(), key))
		return true;
	return dest->inherits_legacy_section && config_has_user_value(config_, legacy_stream_section, key);
}

/* What the card says this destination uploads. Three states, and the card has to be able to say which one
 * it is in: a number the user edits is a promise the engine keeps, and a number the card never edited has
 * to keep promising what the profile said before this row existed (AGENTS 9.14).
 *
 *   nothing written - [AdvOut] StreamMultiTrackAudioMixes / TrackIndex / VodTrackEnabled / VodTrackIndex
 *     apply, so every profile that never touched a card's row streams exactly as it streamed;
 *   a mixer written - this connection uploads that ONE mix, so the mask resolves to 0: a card that picked
 *     a number in the radio row means one track, and the profile's mix list must not quietly outrank the
 *     choice the user just made (AGENTS 9.1: the card is the scope the UI exposes);
 *   a mask written - the ticked mixes go up, in tick order, because the audio reference list is positional
 *     and AttachStreamEncoders assigns the wire indices in that order (AGENTS 9.13).
 *
 * The shape (radios vs checkboxes) is the endpoint's question, not the provider API's (AGENTS 3e): a
 * hand-typed endpoint gets the checklist, because only its operator knows what its ingest understands; a
 * provider the list names gets the radios - and so does an endpoint that negotiates one audio section
 * (WHIP), where a checklist would offer tracks the output has nowhere to put.
 *
 * The VOD copy is one mix duplicated onto a second wire track, for the services that take one. A hand-typed
 * endpoint joins them only under the developer switch the advanced page already reads; the frontend reads
 * that out of global.ini and hands it in (setVodTrackForCustomServer), because the storage layer knows
 * nothing about App(). */
StreamingDestinations::AudioTrackSelection StreamingDestinations::audioTrackSelection(std::string_view id) const
{
	AudioTrackSelection sel;
	if (!config_)
		return sel;

	const int profile_mixer = audio_mix_index(static_cast<int>(config_get_int(config_, "AdvOut", "TrackIndex")));
	const unsigned profile_mask =
		static_cast<unsigned>(config_get_int(config_, "AdvOut", "StreamMultiTrackAudioMixes")) & AUDIO_MIX_MASK;

	sel.own_mixer = hasConfigValue(id, audio_track_index_key);
	sel.own_mask = hasConfigValue(id, audio_tracks_key);
	const int own_mixer = audio_mix_index(static_cast<int>(configInt(id, audio_track_index_key, 0)));
	sel.mixer_idx = own_mixer ? own_mixer : (profile_mixer ? profile_mixer : 1);
	sel.mask = static_cast<unsigned>(configInt(id, audio_tracks_key, static_cast<long long>(profile_mask))) &
		   AUDIO_MIX_MASK;

	/* The radio row answers "one mix, this one": the profile's mix list is the fallback of a card that
	 * wrote neither, never an answer that outranks the number the card now shows. */
	if (own_mixer)
		sel.mask = 0;

	sel.multi = (serviceType(id) == "rtmp_custom");

	sel.own_vod = hasConfigValue(id, vod_track_enabled_key);
	const bool vod_enabled =
		configBool(id, vod_track_enabled_key, config_get_bool(config_, "AdvOut", "VodTrackEnabled"));
	sel.vod_available = provider_is_vod_capable(serviceEndpoint(id).provider) ||
			    (sel.multi && vod_for_custom_server_);
	sel.vod_enabled = sel.vod_available && vod_enabled;
	sel.vod_idx = audio_mix_index(static_cast<int>(
		configInt(id, vod_track_index_key, config_get_int(config_, "AdvOut", "VodTrackIndex"))));

	/* Name the reason for "no copy", in the order the questions are asked. The mask test is the last,
	 * because a copy of a mix the card uploads beside it is only a duplicate once the card DOES upload
	 * a list (mask 0 is the one-mix state, where the mixer comparison above is the whole rule). */
	sel.vod_refusal.clear();
	if (!sel.vod_available)
		sel.vod_refusal = "the service of this endpoint takes no VOD copy";
	else if (!vod_enabled)
		sel.vod_refusal = "the copy is switched off";
	else if (sel.vod_idx == 0)
		sel.vod_refusal = "no mix number was named for the copy";
	else if (sel.vod_idx == sel.mixer_idx)
		sel.vod_refusal = "the copy names the mix that is already going up";
	else if ((sel.mask & (1u << (sel.vod_idx - 1))) != 0)
		sel.vod_refusal = "the copy names a mix this card already uploads";

	return sel;
}

int StreamingDestinations::audioTrackMixerIdx(std::string_view id) const
{
	return audioTrackSelection(id).mixer_idx;
}

unsigned StreamingDestinations::audioTrackMask(std::string_view id) const
{
	return audioTrackSelection(id).mask;
}

/* The VOD copy's mixer, in the unit a connection is wired with: 1..6, and 0 for "no copy" - a service that
 * takes none, a card that switched it off, a copy of the mix that is already going up, or an index the
 * profile never wrote (the 0 config_get_int answers). The advanced page's own comparison let that last one
 * through as `vod_track_index - 1` of an unsigned - a mixer of SIZE_MAX - and the model is where the guard
 * belongs, so "the mixer is only ever a track that exists" becomes true of every caller (the comment in
 * GoLiveAPI_PostData.cpp that asserts it). */
int StreamingDestinations::vodTrackMixerIdx(std::string_view id) const
{
	const AudioTrackSelection sel = audioTrackSelection(id);
	if (!sel.vod_available || !sel.vod_enabled)
		return 0;

	const int vod = sel.vod_idx;
	if (vod == 0 || vod == sel.mixer_idx)
		return 0;
	/* A multi-mix connection already carries this mix as its own track; attaching it again would put
	 * one encoder on two wire slots. */
	if (sel.mask != 0 && (sel.mask & (1u << (vod - 1))) != 0)
		return 0;
	return vod;
}

std::string StreamingDestinations::vodTrackRefusal(std::string_view id) const
{
	const AudioTrackSelection sel = audioTrackSelection(id);
	/* A card that never touched the row asked for no copy, so its connection needs no explanation of
	 * the absence; the words are for the card that named one and did not get it. */
	if (!sel.own_vod)
		return std::string();
	return sel.vod_refusal;
}

void StreamingDestinations::setAudioTrackMixer(std::string_view id, int idx)
{
	const int mix = audio_mix_index(idx);
	if (mix == 0)
		return; // no radio row, no write: a radio row always answers 1..6

	setConfigInt(id, audio_track_index_key, mix);
	/* The card's own mix list would answer a different question, and a card key outranks the profile's:
	 * a value the UI no longer shows is the stale key AGENTS 9.5 forbids. */
	const StreamingDestination *dest = find(id);
	if (config_ && dest)
		config_remove_value(config_, dest->iniSection().c_str(), audio_tracks_key);
}

void StreamingDestinations::setAudioTrackMask(std::string_view id, unsigned mask)
{
	setConfigInt(id, audio_tracks_key, static_cast<long long>(mask & AUDIO_MIX_MASK));
}

void StreamingDestinations::setVodTrackPolicy(std::string_view id, bool enabled, int idx)
{
	setConfigBool(id, vod_track_enabled_key, enabled);
	if (!enabled) {
		/* Switching off removes the number as well: a leftover index is read again the moment the box
		 * goes back on, and the row fills itself from the profile's number instead. */
		const StreamingDestination *dest = find(id);
		if (config_ && dest)
			config_remove_value(config_, dest->iniSection().c_str(), vod_track_index_key);
		return;
	}

	const int mix = audio_mix_index(idx);
	if (mix != 0)
		setConfigInt(id, vod_track_index_key, mix);
}

/* The developer switch, read once and the same way by every caller: global.ini's
 * EnableCustomServerVodTrack, and a profile's [General] carrying the same key.
 *
 * The profile is the file a person and a harness write and read back with certainty - every [AdvOut] value in
 * it resolves - while the same key hand-written into a portable global.ini read as (null) in a real session on
 * 2026-11-29: the file carried it at line 2 under [General], the app's own save emitted it back, and the read
 * through App()->GetUserConfig() returned nothing for it. A switch whose only home is a file the app's reader
 * does not resolve is a switch that silently does nothing, and it gates the VOD row of a hand-typed endpoint
 * (the advanced Output page has read it this way for years, and reads the same nothing).
 *
 * A true answer from either file is enough: global.ini stays the documented developer home, the profile's
 * [General] is the per-profile form, and the three callers ask one question (AGENTS 9.14: one mechanism per
 * computation). */
bool StreamingDestinations::vodTrackSwitchEnabled(config_t *profile_config)
{
	if (profile_config && config_get_bool(profile_config, "General", "EnableCustomServerVodTrack"))
		return true;

	return config_get_bool(App()->GetUserConfig(), "General", "EnableCustomServerVodTrack");
}

/* The switch's answer, handed in by the frontend: the storage layer is not given the app's config, so the
 * read above runs at the call sites (OBSBasic::LoadStreamingDestinations, the destinations page's staged
 * model, the advanced Output page) and the value arrives as a flag. */
void StreamingDestinations::setVodTrackForCustomServer(bool enabled, config_t *profile_config)
{
	vod_for_custom_server_ = enabled;
	/* Spoken only when the switch is something a person or a harness put there (the key exists in one of the
	 * two files) or when it is on: off is the config's own default, and announcing the default on every load
	 * was noise in a session that changed nothing (the user's call of 2026-12-20). Nothing in the app writes
	 * the key back, so presence is the change and §9.5's trap does not apply here. The value still decides
	 * whether a hand-typed endpoint's card offers the VOD row and whether a session attaches the copy, and
	 * both the running model and the dialog's staged copy are handed it by a caller (AGENTS 9.11: a session
	 * is readable from its log) - so the announcement names the answer whenever there is one to give. */
	const bool written =
		config_has_user_value(App()->GetUserConfig(), "General", "EnableCustomServerVodTrack") ||
		(profile_config && config_has_user_value(profile_config, "General", "EnableCustomServerVodTrack"));
	if (!enabled && !written)
		return;
	blog(LOG_INFO,
	     "streaming destinations: developer switch EnableCustomServerVodTrack=%s (a hand-typed "
	     "endpoint may state a VOD copy of a mix)",
	     enabled ? "on" : "off");
}

EncoderRefs StreamingDestinations::encoderRefs(std::string_view id) const
{
	const auto it = refs_.find(std::string{id});
	return it != refs_.end() ? it->second : EncoderRefs{};
}

void StreamingDestinations::setEncoderVideoRefs(std::string_view id, std::vector<std::string> ids)
{
	EncoderRefs &refs = refs_[std::string{id}];
	refs.present = true;
	refs.error.clear();
	refs.video = std::move(ids);
}

void StreamingDestinations::setEncoderAudioRefs(std::string_view id, std::vector<std::string> ids)
{
	EncoderRefs &refs = refs_[std::string{id}];
	refs.present = true;
	refs.error.clear();
	refs.audio = std::move(ids);
}

void StreamingDestinations::setLadderRenditionRefs(std::string_view id, std::vector<std::string> ids)
{
	/* Staged, not saved: like the two slot lists this writes only the in-memory model, and write() is
	 * what puts it on disk when the dialog's Apply runs. A fetch therefore records the rendition list for the
	 * session and for Apply, and a Cancel leaves no trace. */
	EncoderRefs &refs = refs_[std::string{id}];
	refs.present = true;
	refs.error.clear();
	/* The answer is recorded even when it is empty: `saveRefs` writes the key for a staged list, which is
	 * what lets a provider that stops sending renditions clear the card's stale one instead of leaving the
	 * previous ladder behind as the proof the card is ladder-armed (EncoderRefs::renditionsStaged). */
	refs.renditionsStaged = true;
	refs.renditions = std::move(ids);
}

StreamingDestinations::EncoderUse StreamingDestinations::encoderUse(std::string_view def_id) const
{
	EncoderUse use;
	for (const auto &dest : destinations_) {
		const auto it = refs_.find(dest.id);
		if (it == refs_.end())
			continue;
		/* A slot the card's row names is a track of that card, ladder or no ladder, so it is counted
		 * here - the row is on screen (the table builds at least one video row for every card since the
		 * user's call of 2026-12-14), and a definition that a visible row names must not stay deletable
		 * under it: the plain route - the Go-Live tick off, no provider address, a refused ladder - would
		 * then start with a reference that resolves to nothing, and ResolveDestinationEncoder refuses the
		 * connection for it (AGENTS 9.13). The 2026-12-13 rule hid this list for a ladder card, and it
		 * had to, because it hid the row with it: a definition counted as a track that no card showed,
		 * could not be opened, edited or removed. Row and count now move together - one rule, and both
		 * readers of it (here and defUsage below) agree with the widget (AGENTS 9.14). The audio list was
		 * always counted: a ladder's audio comes out of these same refs (AGENTS 9.16). */
		long long ownSlots = 0;
		for (const std::string &slotId : it->second.video)
			ownSlots += (slotId == def_id);
		for (const std::string &slotId : it->second.audio)
			ownSlots += (slotId == def_id);
		if (ownSlots > 0) {
			use.slotCount += ownSlots;
			use.cardCount += 1;
		}
	}
	return use;
}

/* encoderOwnership() was deleted with the card's video tick (2026-12-15): its answer came from the reference
 * list or from the retired VideoBitrateOverride key, nothing called it, and a reader of a retired switch is
 * how a dead setting outlives its widget (AGENTS 9.5). The reference list is the truth about who encodes. */

std::vector<StreamingDestinations::DefUsage> StreamingDestinations::defUsage(std::string_view defId) const
{
	std::vector<DefUsage> out;
	for (const auto &dest : destinations_) {
		const auto it = refs_.find(dest.id);
		if (it == refs_.end())
			continue;
		/* The same rule as encoderUse() above - one rule, both readers, so the badge, the Delete button
		 * and the cleanup sheet cannot disagree with the row the card shows (AGENTS 9.14). */
		for (size_t i = 0; i < it->second.video.size(); i++) {
			if (it->second.video[i] == defId)
				out.push_back(DefUsage{dest.id, true, static_cast<int>(i)});
		}
		for (size_t i = 0; i < it->second.audio.size(); i++) {
			if (it->second.audio[i] == defId)
				out.push_back(DefUsage{dest.id, false, static_cast<int>(i)});
		}
	}
	return out;
}

/* A definition that leaves the pool has to leave every list that named it. A video entry pointing at a
 * definition that no longer exists is not a hole in the wire - AGENTS 9.13 forbids null entries in a
 * positional list - it is a slot the plain branch would refuse and a card row that opens nothing. Both
 * removal paths call this right after removeDef(): the pane's Delete and the cleanup sheet. What it
 * erases in practice is the vestigial seed entry of a ladder-backed card, because any entry the wire
 * really reads keeps the definition deletable=false and never reaches here. */
void StreamingDestinations::purgeDefFromVideoRefs(std::string_view def_id)
{
	const std::string id(def_id);
	for (const auto &dest : destinations_) {
		const auto it = refs_.find(dest.id);
		if (it == refs_.end())
			continue;
		std::vector<std::string> next;
		next.reserve(it->second.video.size());
		bool dropped = false;
		for (const std::string &slotId : it->second.video) {
			if (slotId == id) {
				dropped = true;
				continue;
			}
			next.push_back(slotId);
		}
		if (dropped)
			setEncoderVideoRefs(dest.id, next);
	}
}

bool StreamingDestinations::importLegacyLayout()
{
	if (!config_ || dir_.empty() || !destinations_.empty())
		return false;

	std::error_code ec;
	const std::filesystem::path legacy = pathOf(legacy_service_file);
	if (!std::filesystem::exists(legacy, ec))
		return false;

	std::string base = "stream";
	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(legacy.u8string().c_str(), "bak");
	if (data) {
		OBSDataAutoRelease settings = obs_data_get_obj(data, "settings");
		if (settings) {
			const std::string provider = getString(settings, "service");
			const std::string server = getString(settings, "server");
			if (!provider.empty())
				base = provider;
			else if (!server.empty())
				base = server;
		}
	}

	StreamingDestination dest;
	dest.id = makeId(base);
	dest.name = dest.id;
	dest.enabled = true;
	dest.inherits_legacy_section = true;
	/* The destination this import creates *is* the profile's single service, so it says so through the
	 * endpoint state instead of through a copy of the file: what it uploads to stays whatever the Stream
	 * settings page writes into service.json until the Output page gives it an endpoint of its own.
	 * A service_<id>.json left over in a profile by an earlier build of this fork is deliberately
	 * ignored - no OwnService key points at it, and a file the flags do not name must not silently put
	 * an old stream key back into use. */
	dest.follows_profile_service = true;
	destinations_.push_back(dest);

	/* Seed before the save, not after: a destination this import creates is a destination, and every
	 * destination encodes on a definition of its own (AGENTS 9.13). The pass that enforces that runs in
	 * Load(), which is BEFORE this function - a profile in the single-service shape therefore arrived with
	 * one card that named nothing, and with the profile's stream encoder no longer behind a card that card
	 * would have been refused at start. This is the third writer of a destination list (Load, AddDestination,
	 * here), and each one now leaves the list in the shape the engine requires. */
	migrateSharedCardsToOwnDefs();

	Save();
	blog(LOG_INFO, "Imported the single-service configuration as streaming destination '%s'", dest.id.c_str());
	return true;
}

std::vector<std::string> StreamingDestinations::ids() const
{
	std::vector<std::string> out;
	out.reserve(destinations_.size());
	for (const auto &dest : destinations_)
		out.push_back(dest.id);
	return out;
}

bool StreamingDestinations::idRetired(std::string_view id) const
{
	return std::find(retired_.begin(), retired_.end(), id) != retired_.end();
}

bool StreamingDestinations::idReserved(std::string_view id) const
{
	return idTaken(id) || idRetired(id) || !idHolders(id).empty();
}

std::vector<std::string> StreamingDestinations::idHolders(std::string_view id) const
{
	return idState(id).describe();
}

/* Every file that carries this id. The names come from the destination's own accessors - one home for the
 * shapes, shared with the writer, the copy list and the delete - and the answer comes from the disk: a card
 * that is about to have its name reused must not adopt a file nobody remembers writing (AGENTS 9.21). */
std::vector<std::string> StreamingDestinations::idFiles(std::string_view id) const
{
	StreamingDestination probe;
	probe.id = std::string(id);

	const std::vector<std::string> bases = {probe.serviceFileName(), probe.tracksFileName(),
						probe.encoderRefsFileName(), probe.providerFileName()};

	std::vector<std::string> out;
	std::error_code ec;
	for (const std::string &base : bases) {
		/* obs_data_save_json_safe() keeps a backup and may leave a temp file behind; both still carry
		 * the id's bytes, so both still hold the name. */
		for (const char *suffix : {"", ".bak", ".tmp"}) {
			const std::string file = base + suffix;
			if (std::filesystem::exists(pathOf(file), ec))
				out.push_back(file);
		}
	}
	return out;
}

void StreamingDestinations::removeDestinationFiles(std::string_view id) const
{
	std::error_code ec;
	for (const std::string &file : idFiles(id)) {
		ec.clear();
		std::filesystem::remove(pathOf(file), ec);
		/* Spoken, because a file that outlives the delete outlives it as a **holder**: the id stays
		 * retired and says so, rather than the next card under that name quietly adopting it. */
		if (ec)
			blog(LOG_WARNING, "Failed to remove the file '%s' of a removed destination: %s", file.c_str(),
			     ec.message().c_str());
	}
}

/* The delete's third sweep, beside removeDestinationFiles() above and the section removal in Save(): the
 * state this class keys by the **id** rather than holding in the card. Three homes, one writer, so the card's
 * counts, the delete's refusal and the probe's witness describe the same card.
 *
 * The reason all three have to go with the card is the id reuse: while the id was burned for ever (the shape
 * this repository had before Round 11) a leftover here was merely unreachable, and now it is inherited. The
 * ladder preview is the loudest of the three, because ladderVideoTrackCount() reads it FIRST - above the
 * origin sweep and above the stored document - so a preview of a card that no longer exists arms the next
 * card under that name with a ladder its own connection never asked for: it prices itself at the
 * predecessor's renditions, its picker lists them, and the Tracks note describes a provider answer it never
 * received (AGENTS 9.14's number the engine does not keep, reached here by a ghost rather than by a bug). */
void StreamingDestinations::eraseCardSideState(std::string_view id)
{
	const std::string text(id);
	refs_.erase(text);
	ladder_previews_.erase(text);
	staged_profile_keys_.erase("Stream-" + text);
}

/* The read of the same three homes, per id and NOT per card: a lookup that resolved the destination first
 * could not answer the only question this exists for, which is what a card the page has already removed left
 * behind. The dialog's probe reads it; the model's own readers keep using encoderRefs()/ladderPreview*(),
 * which are the card-scoped views of the same maps. */
StreamingDestinations::CardSideState StreamingDestinations::cardSideState(std::string_view id) const
{
	CardSideState state;
	const std::string text(id);

	const auto refs = refs_.find(text);
	if (refs != refs_.end()) {
		state.refs_present = refs->second.present;
		state.refs_staged = refs->second.renditionsStaged;
		state.refs_video = refs->second.video.size();
		state.refs_audio = refs->second.audio.size();
		state.refs_renditions = refs->second.renditions.size();
	}

	const auto preview = ladder_previews_.find(text);
	if (preview != ladder_previews_.end() && !preview->second.empty()) {
		state.preview = true;
		state.preview_renditions = countDocumentRenditions(preview->second);
	}

	const auto keys = staged_profile_keys_.find("Stream-" + text);
	if (keys != staged_profile_keys_.end()) {
		for (const auto &entry : keys->second)
			state.staged_keys.push_back(entry.first);
	}

	return state;
}

/* Is this definition named by any card that **lives** - as a wire slot, an audio slot, or a rendition its ladder
 * uploads? EncoderPool::removeDef() states the contract in its own comment: the pool does not know who points
 * at what, so the caller checks the reference graph. That check is this. The rendition list counts beside the slot
 * lists because the session builds those renditions out of the def (EncoderRefs::renditions), and it is read
 * through destinations_ rather than over refs_ so a card the page removed cannot keep a definition alive with
 * an entry destroy() has already let go of. */
bool StreamingDestinations::defNamedByAnyCard(std::string_view def_id) const
{
	if (!defUsage(def_id).empty())
		return true;

	const std::string id(def_id);
	for (const auto &dest : destinations_) {
		const auto refs = refs_.find(dest.id);
		if (refs == refs_.end())
			continue;
		if (std::find(refs->second.renditions.begin(), refs->second.renditions.end(), id) !=
		    refs->second.renditions.end())
			return true;
	}
	return false;
}

/* Every definition the pool still carries that the app fabricated for a card nobody names any more: the
 * census beside the delete, for the probe and for the cleanup sheet. The entry the review profile carried
 * after its card was deleted was `"label": "twitch 2 video", "origin": "seeded"` - the seed AddDestination
 * gives a card, left behind because eraseCardReferences() rewrites a definition's **claims** about a card and
 * never removes an entry. Named by nothing is the half that makes it safe to report; the half that makes it
 * safe to DELETE is the label, and that is why the delete below asks the strict form. */
std::vector<std::string> StreamingDestinations::unownedFabricatedDefs() const
{
	std::vector<std::string> out;
	if (!pool_.usable())
		return out;

	for (const EncoderDef &def : pool_.defs()) {
		if (!isAppSeededVideoDefGhost(def))
			continue;
		if (defNamedByAnyCard(def.id))
			continue;
		out.push_back(def.id);
	}
	return out;
}

/* Take the seed of one card out of the pool with the card.
 *
 * The strict form, and every part of it is load-bearing (AGENTS 9.11: the app may delete what the app
 * fabricated, never what the user wrote):
 *   - origin "seeded" carrying this card's label, or the older fingerprint isAppSeededVideoDef() recognises -
 *     which itself demands no provider row, no override mode, no shape claim and this card's label, so a
 *     definition somebody renamed, sized or set an override on is describing a decision and stays;
 *   - named by no live card, in any of the three lists (defNamedByAnyCard) - which is also what protects the
 *     entry the profile's stream encoder mirrors, since that mirror IS the first enabled card's first slot;
 *   - and the card's own name: two cards may share a display name, and the survivor's seed is named by its
 *     own reference file, so it fails the second test above rather than this one. */
size_t StreamingDestinations::eraseCardFabricatedDefs(const PendingRemoval &removal)
{
	if (!pool_.usable())
		return 0;

	const std::string wanted_label = removal.name + " video";
	std::vector<std::string> doomed;
	for (const EncoderDef &def : pool_.defs()) {
		const bool seeded = def.kind == "video" && def.origin == seeded_def_origin && def.label == wanted_label;
		if (!seeded && !isAppSeededVideoDef(def, removal.name))
			continue;
		if (defNamedByAnyCard(def.id))
			continue;
		doomed.push_back(def.id);
	}

	size_t removed = 0;
	for (const std::string &def_id : doomed) {
		/* Spoken beside the card it was made for: a delete that found nothing and a delete that
		 * removed a definition have to be tellable apart from the log alone, because this is the line
		 * that answers "why does the new card encode on my old card's settings" a round later. */
		if (const EncoderDef *def = pool_.find(def_id))
			blog(LOG_INFO,
			     "streaming destination '%s': the definition '%s' (%s) the app made for it goes with "
			     "it - no card names it",
			     removal.id.c_str(), def->label.c_str(), def_id.c_str());
		if (pool_.removeDef(def_id))
			++removed;
	}
	return removed;
}

/* libobs enumerates sections but has no lookup for one, so the existence of [Stream-<id>] is a walk. Cheap
 * enough to run per candidate id: a profile carries a handful of sections. */
bool StreamingDestinations::sectionExists(const std::string &section) const
{
	if (!config_)
		return false;

	const size_t count = config_num_sections(config_);
	for (size_t i = 0; i < count; i++) {
		const char *name = config_get_section(config_, i);
		if (name && section == name)
			return true;
	}
	return false;
}

std::vector<std::string> StreamingDestinations::IdState::describe() const
{
	std::vector<std::string> out;
	if (section)
		out.push_back("its section in the profile file");
	for (const std::string &file : files)
		out.push_back("its file " + file);
	for (const std::string &def : definitions)
		out.push_back(def);
	for (const std::string &card : track_refs)
		out.push_back("a track of destination '" + card + "' that was shared from it");
	for (const std::string &word : external)
		out.push_back(word);
	if (unknown)
		out.push_back("an encoder definition pool that could not be read, so nothing in it was checked");
	return out;
}

/* The one walk that answers "what still names this id". Four questions, each asked where its truth lives -
 * the profile config, the profile directory, the pool's own entries, the other cards' track files - plus the
 * frontend's answer for what is running. None of them is a veto the caller may skip: a name is freed only
 * when all of them are silent, and a question that could not be asked (the unreadable pool) counts as an
 * answer. That is the asymmetry Q22 asks for - burning a name by mistake costs the user a suffix, freeing
 * one by mistake streams one card's settings onto another. */
StreamingDestinations::IdState StreamingDestinations::idState(std::string_view id) const
{
	IdState state;
	if (id.empty())
		return state;

	const std::string text(id);
	state.section = sectionExists("Stream-" + text);
	state.files = idFiles(text);

	if (!pool_.usable())
		state.unknown = true;
	else
		state.definitions = pool_.cardReferenceHolders(text);

	for (const auto &other : destinations_) {
		if (other.id == text)
			continue;
		if (references(other.id, text))
			state.track_refs.push_back(other.id);
	}

	if (id_holder_probe_)
		id_holder_probe_(id, state.external);

	return state;
}

/* The belt, checked against the state. An entry of [Streaming] Retired= earns its keep by still holding
 * something; when it holds nothing the name comes back, which is what a profile written by the old code
 * needs - it carries tombstones whose only remaining trace is a section nothing reads any more, the half of
 * the delete libobs had no primitive for (measured 2026-12-19: `Retired=twitch_2` sitting beside four lines
 * of `[Stream-twitch_2]` and no card to read them, so the Add dialog offered `twitch_3` for good). */
void StreamingDestinations::releaseRetiredIds()
{
	if (retired_.empty() || !config_)
		return;

	std::vector<std::string> kept;
	for (const std::string &id : retired_) {
		/* Listed after all: the profile says the card exists, so this entry is history that became a
		 * lie. Keep it - find() holds the id either way, and dropping the entry would make a later
		 * delete of that card look like it had never been retired. */
		if (find(id)) {
			kept.push_back(id);
			continue;
		}

		IdState state = idState(id);
		if (state.sectionOnly()) {
			/* The section of a card **this class** deleted: the id is in the list precisely because
			 * a destroy() ran for it, and no file, definition, reference or connection is left. That is
			 * the leftover of an unfinished delete, and the sweep is safe in a way a general section
			 * delete is not: a section a person typed by hand for a card that never existed carries
			 * no tombstone, so it is never touched here. */
			const std::string section = "Stream-" + id;
			if (config_remove_section(config_, section.c_str())) {
				blog(LOG_INFO,
				     "streaming destinations: swept the section of the removed destination '%s'"
				     " ([%s]) - nothing reads it, and it was the last thing holding the id",
				     id.c_str(), section.c_str());
				swept_retired_state_ = true;
				continue;
			}
		}

		if (state.empty()) {
			blog(LOG_INFO,
			     "streaming destinations: released the retired id '%s' - nothing in the profile, the pool"
			     " or the session names it any more",
			     id.c_str());
			continue;
		}

		const std::vector<std::string> holders = state.describe();
		QStringList joined;
		for (const std::string &holder : holders)
			joined << QString::fromStdString(holder);
		blog(LOG_INFO, "streaming destinations: the id '%s' stays retired - still named by %s", id.c_str(),
		     qUtf8Printable(joined.join(QStringLiteral(", "))));
		kept.push_back(id);
	}

	if (kept.size() != retired_.size()) {
		/* The list shrank, and [Streaming] Retired= in the profile still names what was released until
		 * the file is written - so this is the caller's cue: the gate for a sweep is the file on disk,
		 * never the in-memory config (§9.5). */
		retired_.swap(kept);
		swept_retired_state_ = true;
	}
}

void StreamingDestinations::setRetiredListKey()
{
	if (!config_)
		return;

	/* Empty means the key has no job left: remove it rather than write `Retired=` with nothing after it
	 * (§9.5). A list that is not empty is written verbatim, the same expression on both paths. */
	if (retired_.empty())
		config_remove_value(config_, list_section, retired_key);
	else
		config_set_string(config_, list_section, retired_key, joinList(retired_).c_str());
}

/* The pruned list, into its own key. releaseRetiredIds() deliberately does not write it: the settings dialog
 * loads a copy of this class, and a prune that happened while the user was still looking at the page would
 * have rewritten the profile they might yet cancel (§9.12 - a field's signal writes memory, the dialog's
 * Apply writes the profile). The dialog's Apply reaches Save(), which calls setRetiredListKey() itself, so
 * both owners write it through one expression, and only the object that persists the profile - OBSBasic,
 * beside its SaveSafe - calls this one. */
void StreamingDestinations::writeRetiredListToProfile()
{
	if (!config_ || staging_profile_keys_)
		return;

	setRetiredListKey();
}

bool StreamingDestinations::references(std::string_view from, std::string_view target) const
{
	const StreamingDestination *owner = find(from);
	if (!owner)
		return false;

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(owner->tracksFileName()).u8string().c_str(), "bak");
	if (!data)
		return false;

	OBSDataArrayAutoRelease tracks = obs_data_get_array(data, video_tracks_key);
	if (!tracks)
		return false;

	for (size_t i = 0; i < obs_data_array_count(tracks); i++) {
		OBSDataAutoRelease track = obs_data_array_item(tracks, i);
		if (!track)
			continue;
		for (const char *ref_key : {"shared_from", "copied_from"}) {
			OBSDataAutoRelease ref = obs_data_get_obj(track, ref_key);
			if (ref && getString(ref, "destination") == target)
				return true;
		}
	}

	return false;
}

void StreamingDestinations::writeTracksFile(const StreamingDestination &dest) const
{
	const std::filesystem::path path = pathOf(dest.tracksFileName());

	std::error_code ec;
	if (std::filesystem::exists(path, ec))
		return;

	OBSDataAutoRelease data = obs_data_create();
	OBSDataArrayAutoRelease tracks = obs_data_array_create();
	obs_data_set_string(data, schema_version_key, "1");
	obs_data_set_array(data, video_tracks_key, tracks);

	if (!obs_data_save_json_safe(data, path.u8string().c_str(), "tmp", "bak"))
		blog(LOG_WARNING, "Failed to create the video-track file of streaming destination '%s'",
		     dest.id.c_str());
}

std::filesystem::path StreamingDestinations::pathOf(const std::string &file_name) const
{
	/* Ids are restricted to ASCII, so no encoding conversion is required here (and
	 * std::filesystem::u8path() is deprecated in C++20). */
	return dir_ / file_name;
}

namespace {

/* The settings object of one encoder file as the pool stores it: nlohmann in, nlohmann out. obs_data
 * is only the transport that gets the bytes here - the pool never round-trips through it, because an
 * array of scalars cannot survive that and verbatim survival is the whole point. */
nlohmann::ordered_json jsonFromOBSData(obs_data_t *data)
{
	if (!data)
		return nlohmann::ordered_json::object();

	const char *text = obs_data_get_json(data);
	if (!text || !*text)
		return nlohmann::ordered_json::object();
	try {
		nlohmann::ordered_json parsed = nlohmann::ordered_json::parse(text);
		return parsed.is_object() ? parsed : nlohmann::ordered_json::object();
	} catch (const std::exception &) {
		return nlohmann::ordered_json::object();
	}
}

} /* namespace */

/* The profile's own streaming encoder, read from the two places it actually lives: the plugin id
 * [AdvOut]/Encoder names, and the settings object streamEncoder.json carries. This is what AdvancedOutput
 * creates as `videoStreaming` (AdvancedOutput.cpp:286), so it answers "what does a connection that names no
 * definition of its own encode with" for the cards, the recorder's "same as stream", and every seed this
 * dialog makes. An empty [AdvOut]/Encoder names x264 - the codec the retired pool entry synthesised and the
 * one a profile that never chose an encoder gets - rather than leaving a card to a codec nobody picked.
 * A file with no bitrate is completed from [AdvOut]/VideoBitrate, because a def seeded without one shows
 * "0 kb/s" on its card and encodes at a default nobody chose (AGENTS 9.14); nullopt only when there is no
 * profile to read. */
std::optional<StreamingDestinations::ProfileStreamEncoder> StreamingDestinations::profileStreamEncoder() const
{
	if (!config_ || dir_.empty())
		return std::nullopt;

	ProfileStreamEncoder seed;
	const char *encoder_id = config_get_string(config_, "AdvOut", "Encoder");
	seed.type = (encoder_id && *encoder_id) ? encoder_id : "obs_x264";

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(legacy_encoder_file).u8string().c_str(), "bak");
	seed.settings = jsonFromOBSData(data);

	if (!seed.settings.contains("bitrate")) {
		const long long profileKbps = config_get_int(config_, "AdvOut", "VideoBitrate");
		if (profileKbps > 0)
			seed.settings["bitrate"] = profileKbps;
	}
	return seed;
}

/* The one seeding mechanism behind the invariant that every destination encodes on a definition of its own
 * (AGENTS 9.13). Both of its callers need exactly this and must not disagree: the load pass below, and the
 * card's "use an encoder of its own" button. The settings go in verbatim and the shape keys are left out on
 * purpose - a definition seeded from the profile streams the picture the session already streamed, which is
 * what lets the repair happen without changing a byte on the wire (AGENTS 9.14). */
std::optional<std::string> StreamingDestinations::seedVideoDefFromProfile(const std::string &label, long long kbps)
{
	const auto seed = profileStreamEncoder();
	if (!seed || seed->type.empty())
		return std::nullopt; /* a definition with no codec behind it would be a lie */

	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = label;
	def.kind = "video";
	def.type = seed->type;
	/* The authorship is the whole point of this line. A definition made here is not a definition a
	 * person created: it is the profile's stream encoder wearing a card's name, carrying no shape claim
	 * so the card draws it at the session canvas ("NVENC AV1 2160p60" on a Twitch card whose provider
	 * never mentioned AV1 or 4K), and on a Go-Live card it names a track the session never attaches -
	 * create_video_encoders keys the wire off the provider's renditions, not off EncoderRefs::video. It has
	 * to be recognisable as the app's own fabrication so migrateSharedCardsToOwnDefs() below can remove
	 * it and nothing else can: "user" is what a card's click produces, and those survive. */
	def.origin = seeded_def_origin;
	def.settings = seed->settings;
	if (kbps > 0)
		def.settings["bitrate"] = kbps;

	pool_.addDef(def);
	return def.id;
}

/* The definition the profile's stream encoder mirrors - the first video definition of the first enabled
 * card, which is the encode that card's connection runs on (migrateSharedCardsToOwnDefs guarantees one
 * exists). The [AdvOut] keys and streamEncoder.json are the legacy home, kept written so a downgrade to stock
 * OBS streams what this fork streams. nullptr only when nothing could be seeded - no enabled card, or no codec
 * to seed from - and then write() must leave streamEncoder.json exactly as it found it (AGENTS 9.11: nothing
 * invents a value behind the user's back). */
const EncoderDef *StreamingDestinations::profileStreamingDef() const
{
	if (!pool_.usable())
		return nullptr;

	for (const auto &dest : destinations_) {
		if (!dest.enabled)
			continue;
		const auto it = refs_.find(dest.id);
		if (it == refs_.end() || it->second.video.empty())
			continue;
		const EncoderDef *def = pool_.find(it->second.video.front());
		if (def && !def->type.empty())
			return def;
	}
	return nullptr;
}

/* The one-time format upgrade of the VideoBitrateOverride key (D11): a destination that asks for its
 * own bitrate gets a private def seeded from streamEncoder.json plus that number, and a reference file
 * pointing at it - so the card finally says what it does, and the engine reads one shape. A
 * destination that already references defs is left alone: the file is the truth. One log line per
 * migrated destination is the only trace of where its def came from. */
void StreamingDestinations::migrateVideoBitrateOverrides()
{
	std::vector<std::string> migrated;

	for (const auto &dest : destinations_) {
		const auto policy = videoBitratePolicy(dest.id);
		if (!policy.overridden || policy.kbps <= 0)
			continue;

		const auto it = refs_.find(dest.id);
		if (it != refs_.end() && !it->second.video.empty())
			continue;

		const auto seed = profileStreamEncoder();
		if (!seed || seed->type.empty())
			continue; /* no stream encoder to seed from: the legacy path keeps saying why */

		nlohmann::ordered_json settings = seed->settings;
		if (settings.empty())
			continue;

		settings["bitrate"] = policy.kbps;

		EncoderDef def;
		def.id = EncoderPool::newId();
		def.label = dest.name + " video";
		def.kind = "video";
		def.type = seed->type;
		def.origin = "user";
		def.settings = std::move(settings);
		pool_.addDef(def);

		EncoderRefs &refs = refs_[dest.id];
		refs.present = true;
		refs.error.clear();
		refs.video.push_back(def.id);
		migrated.push_back(dest.id);

		blog(LOG_INFO,
		     "migrated streaming destination '%s' video bitrate override (%lld kb/s) into encoder def '%s' (id %s)",
		     dest.name.c_str(), policy.kbps, def.label.c_str(), def.id.c_str());
	}

	if (migrated.empty())
		return;

	pool_.save(dir_);
	for (const std::string &id : migrated) {
		const auto it = refs_.find(id);
		const StreamingDestination *dest = find(id);
		if (it != refs_.end() && dest)
			EncoderPool::saveRefs(dir_, dest->encoderRefsFileName(), it->second);
	}
}

/* The profile's own stream encoder is no longer a track a destination card can pick (the user's call of
 * 2026-12-01, decision A, made looking at three cards that all own their encoders: *"it is still very
 * unclear to me why those two entries exist even though they are not used by any destination"*). A
 * reference an older build stored is migrated to a definition of its own, seeded from the alias: the
 * same codec, the same settings out of streamEncoder.json, and no shape claim - which is exactly the
 * encoder the card used, the profile's, running at the session's canvas. The list's positions are kept
 * (AGENTS 9.13: the array index is the wire slot), so no track moves. One log line per destination is
 * the trace of where the def came from (AGENTS 9.11: a session is readable from its log), and the
 * profile's encoder keeps its own home in the definitions pane and in the recorder's "same as stream".
 */
void StreamingDestinations::migrateProfileAliasRefs()
{
	/* The seed prefers the entry this profile was built with - its bytes are what the card encoded with -
	 * and falls back to [AdvOut]/Encoder + streamEncoder.json when the pool never carried it. */
	const EncoderDef *alias = pool_.find(retired_profile_def_id);
	const auto profile = profileStreamEncoder();
	if (!alias && (!profile || profile->type.empty()))
		return; /* no stream encoder to seed from: the legacy path keeps saying why */

	std::vector<std::string> migrated;

	for (const auto &dest : destinations_) {
		const auto it = refs_.find(dest.id);
		if (it == refs_.end())
			continue;

		bool changed = false;
		for (std::string &slot : it->second.video) {
			if (slot != retired_profile_def_id)
				continue;

			EncoderDef def;
			def.id = EncoderPool::newId();
			def.label = dest.name + " video";
			def.kind = "video";
			def.type = alias ? alias->type : profile->type;
			def.origin = "user";
			def.settings = alias ? alias->settings : profile->settings;
			pool_.addDef(def);

			slot = def.id;
			changed = true;
			blog(LOG_INFO,
			     "streaming destination '%s': the video track that named the profile's shared encoder now names a def of its own, '%s' (id %s) - the same codec and settings, so the same stream",
			     dest.name.c_str(), def.label.c_str(), def.id.c_str());
		}
		if (changed)
			migrated.push_back(dest.id);
	}

	if (migrated.empty())
		return;

	pool_.save(dir_);
	for (const std::string &id : migrated) {
		const auto it = refs_.find(id);
		const StreamingDestination *dest = find(id);
		if (it != refs_.end() && dest)
			EncoderPool::saveRefs(dir_, dest->encoderRefsFileName(), it->second);
	}
}

/* Which definitions a streaming card owns, decided on every load from the route its connection takes.
 *
 * The profile's stream encoder is the seed a definition is made from and the mirror write() keeps for a
 * downgrade; it is never a connection a card runs on (decision A, the user's call of 2026-12-04, completed
 * 2026-12-13). A **plain** connection - the endpoint is an RTMP/SRT/RIST server of the user's own, or the
 * card's Go-Live API is switched off - encodes on a definition of its own, and this pass gives a card that
 * names none the definition seeded from the profile's encoder. AttachStreamEncoders is the consumer: it
 * attaches slot 0 and every further slot at its own wire index, so the definition is the stream.
 *
 * A **Go-Live** connection is not authored this way and the pass now says so by removing what it used to
 * fabricate. create_video_encoders loops the provider document's encoder_configurations and the rendition index
 * IS the wire index; the card's definitions reach it only through EncoderPool::ladderOverrides(), which
 * replaces a rendition's codec, size, scaler, colour and settings and never appends a track. So a definition the
 * profile seeded onto a ladder card named an encode no route attaches - the AGENTS 9.14 shape (the profile
 * stores it, the card displays it, the stream ignores it), and the row was un-removable because the ladder
 * owned the wire. Such a card therefore keeps no seeded definition; the seeded ones are recognised by
 * seeded_def_origin, which only seedVideoDefFromProfile writes, so a definition a person made by clicking
 * Add survives the same pass.
 *
 * Both repairs run on every load and are idempotent by their own output: the seed because a card that names
 * a definition is not touched, the drop because a card with no seeded reference has nothing left to drop.
 * A one-time migration could not hold either invariant - it stops working for every profile state created
 * after it ran, which is the mistake this function has now corrected twice.
 *
 * The pass also sweeps EncoderRefs::audio for streaming destinations: no route ever built an encoder from
 * it (the plain path takes its tracks from the card's mixer bitmask, the session's from the provider
 * document), so the retired control's key goes with it (AGENTS 9.5) - and with it the hazard that
 * EncoderPool::resolve() could refuse a connection over an audio id the stream would never have carried.
 * Recording reference files are untouched: PrepareExtraRecording really does encode one track per def.
 *
 * A card whose reference file cannot be read is left alone: an unreadable file is refused at start naming
 * the id, and rewriting it here would overwrite the thing the user needs to see. One log line per card and
 * one for the swept entry, so the change is readable from a session log afterwards (AGENTS 9.11). */
void StreamingDestinations::migrateSharedCardsToOwnDefs()
{
	/* The entry that used to stand in for the profile's encoder goes first and unconditionally: it is not a
	 * definition anyone created, and a retired thing sweeps its keys (AGENTS 9.5). It is removed whether or
	 * not a card needed seeding, because leaving it would leave the row the user asked to have removed. */
	const bool swept = pool_.removeDef(retired_profile_def_id);
	if (swept)
		blog(LOG_INFO,
		     "encoder pool: the entry '%s' is retired - it was synthesised from [AdvOut] Encoder and"
		     " streamEncoder.json on every load, was not a definition anyone created, and could not be deleted;"
		     " the profile's encoder is still read from those two places, as the seed and the mirror",
		     retired_profile_def_id);

	std::vector<std::string> migrated;
	/* The walk counts are captured before the pass moves anything: the walk line now stands after the loop
	 * and behind the "something moved" predicate (the user's call of 2026-12-20 - see its site below), and
	 * the numbers it quotes must be the ones the pass started from, not the ones it ended with. */
	const size_t walked_cards = destinations_.size();
	const size_t walked_refs = refs_.size();
	const size_t walked_pool = pool_.defs().size();
	const bool walked_usable = pool_.usable();
	for (const auto &dest : destinations_) {
		const auto it = refs_.find(dest.id);
		if (it != refs_.end() && !it->second.error.empty()) {
			/* The file exists and this OBS cannot read it. Its list is unknown, and unknown is not
			 * empty: overwriting it could destroy refs the user made by hand, so the file is left
			 * exactly as it is - and that has to be said out loud, because the connection this card
			 * asks for will be refused at start naming the id. */
			blog(LOG_WARNING,
			     "streaming destination '%s': its encoder reference file says '%s', so its track list is"
			     " left untouched and its connection will be refused at start rather than encoded on a"
			     " definition this pass guessed",
			     dest.name.c_str(), it->second.error.c_str());
			continue;
		}
		bool changed = false;

		/* The retired control sweeps its key (AGENTS 9.5). A streaming card's audio reference list has
		 * no consumer on either route: the plain connection's tracks come from the card's mixer bitmask
		 * through AttachStreamEncoders (audioTrackMask / audioTrackMixerIdx / streamTrack[i]), and the
		 * multitrack session's come from the provider document (create_audio_encoders over
		 * collect_audio_configurations). Nothing ever created an obs_encoder from EncoderRefs::audio on a
		 * streaming destination - and EncoderPool::resolve() still validated the list, so a dangling id
		 * could REFUSE a connection over a track the stream would never have carried. The recording files
		 * are a different list and a different answer: PrepareExtraRecording really does build one audio
		 * encoder per def it names, so those refs are left exactly as they are. */
		if (it != refs_.end() && !it->second.audio.empty()) {
			const size_t dropped = it->second.audio.size();
			it->second.audio.clear();
			changed = true;
			blog(LOG_INFO,
			     "streaming destination '%s': dropped its %zu audio definition reference(s) - a streaming"
			     " connection takes its audio tracks from the card's selected mixes, never from an encoder"
			     " definition, so those entries named nothing the wire carried",
			     dest.name.c_str(), dropped);
		}

		/* Which route this card's connection takes, from the predicate the card's own Tracks section
		 * reads (OBSBasicSettings_Destinations.cpp, ladder_arms_video) so the file and the widgets cannot
		 * disagree (AGENTS 9.13's row-and-count-move-together rule).
		 *
		 * Deliberately NOT hasMultitrackLadder(): that asks multitrackLadderSourcePresent(), which
		 * resolves the address a built-in service ships - and this pass runs while the profile's model is
		 * being loaded, BEFORE obs_load_all_modules2() registers rtmp-services. Measured on the first
		 * build of this round: the log carries `streaming destination 'a': service type 'rtmp_common' is
		 * not available` for every card and the sweep decided nothing, so a Twitch card with a five-rendition
		 * ladder in encoders.json was left holding the definition the profile had seeded it, which is
		 * the exact thing this pass exists to remove. It is the AGENTS 9.5 loader-before-plugins trap
		 * arriving through the service registry rather than the encoder one - the rule generalises: a
		 * pass whose decision reads a registry cannot run in the loader. What is safe here is what reads
		 * only files: the tick ([Stream-<id>] EnableMultitrackVideo, default on) and the ladder's three
		 * on-disk homes via ladderVideoTrackCount(). A card whose provider has never answered has no
		 * renditions on disk and is treated as plain - it keeps a definition, because until a ladder exists
		 * the plain route is the only one it can take; the first fetch that stages renditions makes the
		 * next load sweep it. */
		const bool ladder_route = providerLadderArmsVideoOnDisk(dest.id, true);

		if (ladder_route) {
			/* A Go-Live connection uploads one encoder per provider rendition: create_video_encoders loops
			 * go_live_config.encoder_configurations and the rendition index IS the wire index
			 * (obs_output_set_video_encoder2(output, set->encoders[0], i)). The card's definitions reach
			 * that loop only as EncoderPool::ladderOverrides(), which replaces a rendition's codec, size,
			 * scaler, colour and settings and never appends a track. An owned video definition on this
			 * card is therefore a reference the session never reads - AGENTS 9.14's shape: the profile
			 * stores it, the card displays it, the stream ignores it.
			 *
			 * Only the app's own fabrication goes. A definition a person authored (origin "user") keeps
			 * its reference: it is the plan for the connection this card runs the moment its endpoint is
			 * an RTMP server of the user's own or the Go-Live API is switched off, and the plain route
			 * really does attach it (AttachStreamEncoders, slot + 1). */
			std::vector<std::string> kept;
			size_t dropped = 0;
			/* The card may have no reference file at all (it == refs_.end()), which is a different
			 * state from an empty list and must not be dereferenced. */
			if (it != refs_.end()) {
				for (const std::string &defId : it->second.video) {
					const EncoderDef *def = pool_.find(defId);
					const bool fabricated = def && (def->origin == seeded_def_origin ||
									isAppSeededVideoDef(*def, dest.name));
					if (def && fabricated) {
						/* Name what went and what it was, so a wrong call is
						 * diagnosable from the session log and the def itself is still in
						 * encoders.json to be put back by hand. */
						blog(LOG_INFO,
						     "streaming destination '%s': the video track naming def '%s'"
						     " (id %s, %s) is dropped - it was seeded from the profile's"
						     " stream encoder, not authored, and a Go-Live connection"
						     " uploads its provider's renditions",
						     dest.name.c_str(), def->label.c_str(), defId.c_str(),
						     def->type.c_str());
						dropped++;
						continue;
					}
					kept.push_back(defId);
				}
				if (dropped) {
					it->second.video = std::move(kept);
					changed = true;
				}
			}
			/* Spoken only when this card's list actually moved (the user's call of 2026-12-20): a
			 * steady ladder card names the same answer on every load, and the line repeating it was noise;
			 * the drop above already names the one decision worth printing. */
			if (changed) {
				blog(LOG_INFO,
				     "streaming destination '%s': its provider ladder is %s on disk, so this connection"
				     " uploads the provider's renditions and keeps %zu own video definition(s)%s",
				     dest.name.c_str(),
				     providerLadderArmsVideoOnDisk(dest.id, true) ? "armed" : "NOT armed",
				     it != refs_.end() ? it->second.video.size() : size_t(0),
				     dropped ? " - the definition seeded from the profile's stream encoder was dropped,"
					       " it named an encode no route attaches"
					     : "");
			}

			if (changed)
				migrated.push_back(dest.id);
			continue;
		}

		if (it != refs_.end() && !it->second.video.empty()) {
			/* A plain connection already names what it encodes with. Said out loud, because this
			 * branch used to be silent and a silent branch is how a card keeps a definition nobody can
			 * explain: the every-load pass printed its walk line and then nothing per card, which left
			 * "why did the sweep not fire" unanswerable from the log (AGENTS 9.14 - a decision the code
			 * made is a decision the session can read, and 9.11 - a session is readable from its log,
			 * not from its source). The two numbers are the predicate's own halves, so a card that was
			 * treated as plain says WHY it was treated as plain. */
			blog(LOG_INFO,
			     "streaming destination '%s': treated as a plain connection, so it keeps its %zu own"
			     " video definition(s) - the Go-Live tick reads %s and the ladder on disk holds %zu"
			     " rendition(s)",
			     dest.name.c_str(), it->second.video.size(), multitrackEnabled(dest.id) ? "on" : "off",
			     ladderVideoTrackCount(dest.id, true));
			/* A plain connection must name a definition; the audio sweep above is the only
			 * thing that may have moved. */
			if (changed)
				migrated.push_back(dest.id);
			continue; /* already names a definition of its own: nothing to seed */
		}

		const std::string label = dest.name + " video";
		const auto defId = seedVideoDefFromProfile(label);
		if (!defId) {
			/* Nothing honest to write: [AdvOut] Encoder names no codec, and a definition with no
			 * encoder behind it is a lie. The card keeps its empty list and the engine refuses the
			 * connection at start naming the id - the spoken refusal AGENTS 9.14 asks for, where the
			 * old shape ran a whole connection on a plugin default nobody chose. */
			blog(LOG_WARNING,
			     "streaming destination '%s': names no video definition and the profile names no stream"
			     " encoder ([AdvOut] Encoder) to seed one from, so its connection will be refused at"
			     " start rather than encoded on something nobody chose",
			     dest.name.c_str());
			continue;
		}

		setEncoderVideoRefs(dest.id, {*defId});
		migrated.push_back(dest.id);

		const EncoderDef *made = pool_.find(*defId);
		blog(LOG_INFO,
		     "streaming destination '%s': a plain connection encodes on a definition of its own, so this card"
		     " names '%s' (id %s, %s) - seeded from the profile's stream encoder, the same codec and the same"
		     " settings, so the same picture encodes as before",
		     dest.name.c_str(), label.c_str(), defId->c_str(), made ? made->type.c_str() : "unknown");
	}

	if (migrated.empty() && !swept)
		return; /* nothing moved: loading a profile must not churn its files */

	/* The walk line stands here, behind the same predicate as the early return above, on the user's call of
	 * 2026-12-20: print what the pass decided only when the pass decided something. A steady load walks the
	 * same cards to the same answers and says nothing; a load that moved files (a seeded card, a dropped
	 * seeded def, a swept retired entry) names the walk, which is the line a session log needs afterwards
	 * (AGENTS 9.14: a decision the code made is a decision the session can read). */
	blog(LOG_INFO,
	     "streaming destinations: the every-load pass walks %zu card(s) with %zu reference file(s), over a"
	     " pool of %zu definition(s) (usable=%d) - a plain card naming no video definition gains one seeded"
	     " from the profile's stream encoder, a Go-Live card drops the definition the profile seeded it"
	     " because its provider ladder is what it uploads",
	     walked_cards, walked_refs, walked_pool, walked_usable ? 1 : 0);

	pool_.save(dir_);
	for (const std::string &id : migrated) {
		const auto it = refs_.find(id);
		const StreamingDestination *dest = find(id);
		if (it == refs_.end() || !dest)
			continue;
		/* All three lists empty means the reference is gone, not that it names nothing: the file is removed
		 * rather than rewritten with two empty arrays, exactly as write() does for the same state - a
		 * file left on disk would be loaded back as a reference list that exists. */
		if (it->second.video.empty() && it->second.audio.empty() && it->second.renditions.empty())
			EncoderPool::removeRefsFile(dir_, dest->encoderRefsFileName());
		else
			EncoderPool::saveRefs(dir_, dest->encoderRefsFileName(), it->second);
	}
}

/* The second home of the profile's encoder pair: [AdvOut]/RecEncoder names the plugin id and recordEncoder.json the
 * settings, exactly the two reads AdvancedOutput makes when it creates `videoRecording`. The literal "none" is not a
 * codec - it is OBS's "record with the streaming encoder" (AdvancedOutput.cpp:133) and the profile's own default
 * (OBSBasic.cpp:868 sets it), so both an absent key and that word answer nullopt: there is no encoder of the
 * recording's own to seed from, and the recorder shares the stream's. Nothing here invents a codec for that state
 * (§9.11), and nothing writes the key any more: the hidden Recording-tab combo stopped being saved in this round, so
 * the pair is read-only for this fork and lives on only in a profile that still carries it - hand-edited, or not yet
 * migrated. */
std::optional<StreamingDestinations::ProfileRecordingEncoder> StreamingDestinations::profileRecordingEncoder() const
{
	if (!config_ || dir_.empty())
		return std::nullopt;

	const char *encoder_id = config_get_string(config_, "AdvOut", "RecEncoder");
	if (!encoder_id || !*encoder_id || astrcmpi(encoder_id, "none") == 0)
		return std::nullopt;

	ProfileRecordingEncoder seed;
	seed.type = encoder_id;

	OBSDataAutoRelease data =
		obs_data_create_from_json_file_safe(pathOf(legacy_recorder_encoder_file).u8string().c_str(), "bak");
	seed.settings = jsonFromOBSData(data);
	return seed;
}

/* The engine's own condition for "this recording encodes on something only it uses", read where the two halves
 * live: the primary card's reference file (which is what AdvancedOutput asks before it attaches a definition), and
 * the legacy pair that profileRecordingEncoder() above still answers for a profile the migration has not run on.
 * A file that cannot be read is not "no definition": the start refuses it by name, so the safe answer there is the
 * one that keeps the user's Pause button - and a recording that turns out to share the stream's encoder simply
 * refuses the pause in the engine, which is OBS's own behaviour, rather than the frontend deciding it blind. */
bool StreamingDestinations::profileRecorderHasOwnEncoder() const
{
	if (!dir_.empty()) {
		const EncoderRefs refs = EncoderPool::loadRefs(dir_, primary_recording_refs_file);
		if (refs.error.empty() && refs.present && !refs.video.empty())
			return true;
	}

	return profileRecordingEncoder().has_value();
}

/* One-time upgrade of the recorder's orphaned encoder (the user's question of 2026-12-04: *"Why does it run x265?
 * that is nowhere configured"* - and the profile said so: `RecEncoder=obs_x265` against a `recordEncoder.json` last
 * written on 2026-10-11, while the session log printed `[x265 encoder: 'advanced_video_recording'] opening x265
 * encoder: 1920x1080 ... bitDepth=10`). The card the Record button starts named no definition, so the recorder took
 * the legacy branch; the row that edited that branch is hidden since round 148 and its write() line was still saving
 * it - §9.11's retired widget that retired the value its replacement does not produce.
 *
 * The card gains a definition seeded from the pair: the same codec, the same settings, and no shape claim, so what
 * comes out of the next Record press is the file that came out of the last one. The key is then removed, which is
 * what makes the pass run once without a marker key of its own (§9.5: a retired thing sweeps its keys) - and what
 * leaves a recorder the user later empties on the profile's own default, "same as stream", rather than on a codec
 * nobody can reach any more.
 *
 * Only the primary is migrated. An extra recording that names no video track shares this recorder's encoder by
 * design ("no encoder reference of its own - recording the profile's encoder, one encode shared by several files",
 * AdvancedOutput.cpp:3007), and handing it a definition of its own would buy an extra encode for a promise nobody
 * made (§9.16). A reference file that already names video defs is left alone, and so is one that cannot be read: the
 * file is the truth, and a broken one has to stay visible for the start to refuse it by name. */
bool StreamingDestinations::migrateProfileRecorderToOwnDef()
{
	if (!config_ || dir_.empty() || !pool_.usable())
		return false;

	const auto seed = profileRecordingEncoder();
	if (!seed || seed->type.empty())
		return false; /* same as stream, or no profile to read: nothing to migrate, nothing to sweep */

	if (obs_get_encoder_type(seed->type.c_str()) != OBS_ENCODER_VIDEO) {
		/* The key names something this build does not register as a video encoder - a codec carried in
		 * from another platform's profile is the common shape - and the legacy path still tries it and
		 * fails in its own words. The key stays where it is: a pass that cannot honour a value has no
		 * right to erase it. */
		blog(LOG_INFO,
		     "recording encoder: [AdvOut] RecEncoder names '%s', which this build does not register as a"
		     " video encoder - the recorder keeps the legacy path and no definition was made for it",
		     seed->type.c_str());
		return false;
	}

	const EncoderRefs existing = EncoderPool::loadRefs(dir_, primary_recording_refs_file);
	if (!existing.error.empty()) {
		blog(LOG_WARNING,
		     "recording encoder: %s cannot be read (%s), so the profile's recording encoder '%s' was left"
		     " alone - repair or remove that file to give the recorder a definition of its own",
		     primary_recording_refs_file, existing.error.c_str(), seed->type.c_str());
		return false;
	}
	if (!existing.video.empty())
		return false; /* the card already names what it encodes with: the file is the truth */

	const char *configured = config_get_string(config_, primary_recording_section, "Name");
	const std::string name = (configured && *configured) ? configured : "Recording 1";

	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = name + " video";
	def.kind = "video";
	def.type = seed->type;
	def.origin = "user";
	def.settings = seed->settings;

	EncoderRefs refs = existing;
	refs.present = true;
	refs.error.clear();
	refs.video.push_back(def.id);
	if (!EncoderPool::saveRefs(dir_, primary_recording_refs_file, refs)) {
		blog(LOG_WARNING,
		     "recording encoder: %s could not be written, so no definition was made - the recorder stays on"
		     " [AdvOut] RecEncoder (%s) and says so on its card",
		     primary_recording_refs_file, seed->type.c_str());
		return false;
	}

	pool_.addDef(def);
	pool_.save(dir_);

	/* The key goes with the definition that replaced it. recordEncoder.json stays on disk: the legacy path
	 * still reads it for a profile that names the key by hand, and a downgrade expects to find it. What is
	 * removed is the thing that named a codec no surface showed. The caller persists this: the model holds the
	 * config pointer, and only OBSBasic owns the file (§9.5's sweep rule - a retired key is not swept until it
	 * is gone from the profile on disk). */
	config_remove_value(config_, "AdvOut", "RecEncoder");

	blog(LOG_INFO,
	     "recording encoder: the profile recorder named no definition and encoded on [AdvOut] RecEncoder (%s)"
	     " with the settings recordEncoder.json carries, which nothing in this build edits - it names a definition"
	     " of its own now, '%s' (id %s), seeded from that pair, so the same codec and the same settings record as"
	     " before; the key is retired with it, and a recorder emptied later shares the stream's encoder",
	     seed->type.c_str(), def.label.c_str(), def.id.c_str());
	return true;
}
