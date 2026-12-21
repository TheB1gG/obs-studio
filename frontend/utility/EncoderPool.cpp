#include "EncoderPool.hpp"

#include <util/base.h>
#include <util/config-file.h>

#include <QSize> /* EncoderShapeResizeHeadroomFloor answers a size; the row that shows it builds words from it */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace {

/* The pool's JSON type: key order is part of the verbatim contract, so an ordered object - a save
 * writes back what was read in the same shape, and a hand-edited file is not re-sorted under the
 * user. */
using json = nlohmann::ordered_json;

std::string getString(const json &obj, const char *key)
{
	if (!obj.is_object() || !obj.contains(key) || !obj[key].is_string())
		return "";
	return obj[key].get<std::string>();
}

int getInt(const json &obj, const char *key, int fallback)
{
	if (!obj.is_object() || !obj.contains(key) || !obj[key].is_number_integer())
		return fallback;
	return obj[key].get<int>();
}

bool getBool(const json &obj, const char *key, bool fallback)
{
	if (!obj.is_object() || !obj.contains(key) || !obj[key].is_boolean())
		return fallback;
	return obj[key].get<bool>();
}

/* A string array, read leniently: a non-array writes nothing, and an entry that is not a string is
 * skipped rather than turning the def into a load error - the pool's contract is that a hand-edited
 * file is met with the same keys, not with a pool the session refuses to read. */
std::vector<std::string> getStringArray(const json &obj, const char *key)
{
	std::vector<std::string> out;
	if (!obj.is_object() || !obj.contains(key) || !obj[key].is_array())
		return out;
	for (const auto &item : obj[key]) {
		if (item.is_string())
			out.push_back(item.get<std::string>());
	}
	return out;
}

/* The one rule for a def that enters the pool: it carries a settings object. settingsData() answers null
 * for a json that is not an object, and the session refuses a slot whose def resolves to no settings - so
 * a def built in memory (the card's "Add video track" click, the pane's New definition) was unusable for
 * the rest of the session, and invisible while it was: rawFromDef() below normalizes the **file** form to
 * {}, so the encoders.json on disk reads fine and only the live object refuses. An empty object is not a
 * bug: it is the pool's own spelling for "the plugin's defaults", which is what the card's comment
 * promises for the def it makes. Only the missing key is the bug. */
void ensureSettings(EncoderDef &def)
{
	if (!def.settings.is_object())
		def.settings = json::object();
}

/* The one place a def entry becomes the struct: everything the schema names is read out, and the whole
 * entry is kept in raw so a save writes back what was read, unknown keys included. */
EncoderDef defFromEntry(const json &entry)
{
	EncoderDef def;
	def.raw = entry;
	def.id = getString(entry, "id");
	def.label = getString(entry, "label");
	def.kind = getString(entry, "kind");
	def.type = getString(entry, "type");
	def.origin = getString(entry, "origin");
	def.providerRow = getString(entry, "provider_row");
	def.ladderOverride = getString(entry, "ladder_override");
	def.overrideDestinations = getStringArray(entry, "override_destinations");
	/* Which cards' ladder renditions this definition is, recorded by the fetch that landed them on it. Read
	 * leniently like the rendition list of a reference file: a definition whose list is damaged describes its own
	 * card and nothing more, which is the state before this field existed - never a reason to refuse a
	 * connection. */
	def.ladderCards = getStringArray(entry, "ladder_cards");

	/* GoLive shape fields (video). An absent or non-positive value stays at the "not set" default. */
	const int w = getInt(entry, "width", 0);
	const int h = getInt(entry, "height", 0);
	def.width = w > 0 ? static_cast<uint32_t>(w) : 0;
	def.height = h > 0 ? static_cast<uint32_t>(h) : 0;
	if (entry.is_object() && entry.contains("framerate") && entry["framerate"].is_object()) {
		const json &fps = entry["framerate"];
		def.framerateNum = getInt(fps, "numerator", 0);
		def.framerateDen = getInt(fps, "denominator", 1);
	}
	def.gpuScaleType = getString(entry, "gpu_scale_type");
	def.colorspace = getString(entry, "colorspace");
	def.range = getString(entry, "range");
	def.format = getString(entry, "format");
	def.canvasIndex = getInt(entry, "canvas_index", 0);

	/* The live picture override - the second shape pair (see EncoderDef::liveShapeOverride). Read on the
	 * same "0 means not set" rule as the normal one, so a hand-written file that names only a height is a
	 * height override, not a broken one. */
	def.liveShapeOverride = getBool(entry, "live_shape_override", false);
	const int lsw = getInt(entry, "live_shape_width", 0);
	const int lsh = getInt(entry, "live_shape_height", 0);
	def.liveShapeWidth = lsw > 0 ? static_cast<uint32_t>(lsw) : 0;
	def.liveShapeHeight = lsh > 0 ? static_cast<uint32_t>(lsh) : 0;
	if (entry.is_object() && entry.contains("live_shape_framerate") && entry["live_shape_framerate"].is_object()) {
		const json &fps = entry["live_shape_framerate"];
		def.liveShapeFpsNum = getInt(fps, "numerator", 0);
		def.liveShapeFpsDen = getInt(fps, "denominator", 1);
	}
	def.liveShapeGpuScaleType = getString(entry, "live_shape_gpu_scale_type");

	/* GoLive audio shape fields. */
	def.trackId = getInt(entry, "track_id", -1);
	const int ch = getInt(entry, "channels", 0);
	def.channels = ch > 0 ? static_cast<uint32_t>(ch) : 0;
	def.vod = getBool(entry, "vod", false);

	if (entry.is_object() && entry.contains("settings") && entry["settings"].is_object())
		def.settings = entry["settings"];
	ensureSettings(def);
	return def;
}

/* The stored shape of one def: the schema keys in a fixed order - raw is what a save writes, so an
 * entry built in memory round-trips through it unchanged. */
json rawFromDef(const EncoderDef &def)
{
	json raw = json::object();
	raw["id"] = def.id;
	raw["label"] = def.label;
	raw["kind"] = def.kind;
	raw["type"] = def.type;
	raw["origin"] = def.origin;
	if (!def.providerRow.empty())
		raw["provider_row"] = def.providerRow;
	/* The override, emitted only when it exists: a def that never became one keeps the file it always
	 * had, and "none" is written as its absence so a hand-edited file reads the same both ways. */
	if (def.overrides())
		raw["ladder_override"] = def.ladderOverride;
	if (!def.overrideDestinations.empty())
		raw["override_destinations"] = def.overrideDestinations;
	/* The cards whose ladder runs this definition, emitted only when there are any - the rule above: an
	 * untouched def keeps the file it always had, so a profile written before this field existed is
	 * byte-identical after a save. */
	if (!def.ladderCards.empty())
		raw["ladder_cards"] = def.ladderCards;

	if (def.kind == "video") {
		/* The GoLive shape fields, emitted only when set - a def created in memory without them stays
		 * clean, and a dropped-in response's values round-trip through raw untouched. */
		if (def.width != 0)
			raw["width"] = def.width;
		if (def.height != 0)
			raw["height"] = def.height;
		if (def.framerateNum > 0) {
			json fps = json::object();
			fps["numerator"] = def.framerateNum;
			fps["denominator"] = def.framerateDen > 0 ? def.framerateDen : 1;
			raw["framerate"] = std::move(fps);
		}
		if (!def.gpuScaleType.empty())
			raw["gpu_scale_type"] = def.gpuScaleType;
		if (!def.colorspace.empty())
			raw["colorspace"] = def.colorspace;
		if (!def.range.empty())
			raw["range"] = def.range;
		if (!def.format.empty())
			raw["format"] = def.format;
		raw["canvas_index"] = def.canvasIndex;
		/* The live picture override, emitted only when it exists — the `ladder_override` rule above: an
		 * untouched def keeps the file it always had, and an off switch is its own absence, so a hand-edited
		 * file and a written one read the same. A field is emitted only when it claims something. */
		if (def.liveShapeOverride) {
			raw["live_shape_override"] = true;
			if (def.liveShapeWidth != 0)
				raw["live_shape_width"] = def.liveShapeWidth;
			if (def.liveShapeHeight != 0)
				raw["live_shape_height"] = def.liveShapeHeight;
			if (def.liveShapeFpsNum > 0) {
				json fps = json::object();
				fps["numerator"] = def.liveShapeFpsNum;
				fps["denominator"] = def.liveShapeFpsDen > 0 ? def.liveShapeFpsDen : 1;
				raw["live_shape_framerate"] = std::move(fps);
			}
			if (!def.liveShapeGpuScaleType.empty())
				raw["live_shape_gpu_scale_type"] = def.liveShapeGpuScaleType;
		}
	} else { /* audio */
		raw["track_id"] = def.trackId;
		if (def.channels != 0)
			raw["channels"] = def.channels;
		raw["vod"] = def.vod;
	}

	raw["settings"] = def.settings.is_object() ? def.settings : json::object();
	return raw;
}

} /* namespace */

/* The one question the qualification tests below share: is this definition the encoder of one of this card's
 * ladder renditions? Two answers make it true - the card's own fetch staged it (`origin` "provider:<cardId>"), or a
 * later fetch landed this card's rendition on it (`ladderCards`, written by StageLadderRenditions' reuse tiers).
 * Origin alone is not enough: a reused definition keeps the origin of the card that first created it, and the
 * reusing card then gets no rule from EncoderPool::ladderOverrides, which is how one definition of one rendition
 * became two encoder sessions on the adapter (measured 2026-12-19, the two 360p30 rows of the review profile). */
bool EncoderDef::namesLadderCard(std::string_view cardId) const
{
	static constexpr std::string_view provider_prefix = "provider:";
	if (origin.compare(0, provider_prefix.size(), provider_prefix.data()) == 0 &&
	    origin.size() > provider_prefix.size() && origin.substr(provider_prefix.size()) == cardId)
		return true;

	return std::find(ladderCards.begin(), ladderCards.end(), cardId) != ladderCards.end();
}

/* The one question the session asks per rendition and per destination: does this definition override
 * that card? An empty list is not "nobody" - it is the card whose ladder produced the def, read out of
 * its origin, which is the state the fetch leaves a def in and what ticking nothing on the pane keeps.
 * The match on codec, size and frame rate is the caller's (the same comparison the fetch's staging loop
 * already makes, and the ladder's flat row layout: width, height, framerate{numerator,denominator},
 * type - AGENTS 3e, 9.4). */
bool EncoderDef::overridesCard(std::string_view cardId) const
{
	if (!overrides())
		return false;
	/* A definition this card's ladder runs describes that card's rendition, so it overrides it whatever the
	 * person's card list holds: the list decides which *other* rows a definition outranks the provider for,
	 * and it cannot un-make the fetch's answer (which is also why the two lists stay separate - a re-fetch
	 * replaces this one wholesale and never touches that one). */
	if (namesLadderCard(cardId))
		return true;
	if (overrideDestinations.empty())
		return false;

	return std::find(overrideDestinations.begin(), overrideDestinations.end(), cardId) !=
	       overrideDestinations.end();
}

/* The one place the live picture override becomes a claim (see EncoderDef::liveShapeClaim). Every consumer
 * reads it through here - the compose step that moves a rendition's picture, the pool's rendition identity, the pane's
 * row and the probe's `shape:` verdict - so "is this def armed, and with what" cannot be three answers.
 *
 * Each field is claimed on its own: an override that names a width and a rate but no height leaves the row's
 * height in force, which is the state the row's combos show (a blank combo is "the row's", not "zero"). The
 * frame rate is claimed as a pair, because a numerator alone is a whole second's worth of a different rate. */
void ReduceFrameRatePair(int &num, int &den)
{
	if (num <= 0 || den <= 0)
		return;

	auto gcd = [](int a, int b) {
		while (b != 0) {
			const int t = a % b;
			a = b;
			b = t;
		}
		return a;
	};
	const int g = gcd(num, den);
	if (g > 1) {
		num /= g;
		den /= g;
	}
}

std::optional<LiveShapeClaim> EncoderDef::liveShapeClaim() const
{
	if (!liveShapeArmed())
		return std::nullopt;

	LiveShapeClaim claim;
	bool claims = false;
	/* The size is claimed as a PAIR, and the frame rate as a pair: `EncoderShapeRequest::namesSize()`
	 * demands both halves, the row's size box is one control holding both, and 1280x0 is not a picture -
	 * a half-named size would be a claim the encoder cannot be handed and a row that shows a size it does
	 * not run. A file that names only one half therefore claims no size, and `claims=` on the row's probe
	 * line says exactly that, so the dropped half is spoken instead of silent (AGENTS 9.14). */
	if (liveShapeWidth != 0 && liveShapeHeight != 0) {
		claim.width = liveShapeWidth;
		claim.height = liveShapeHeight;
		claims = true;
	}
	if (liveShapeFpsNum > 0 && liveShapeFpsDen > 0) {
		claim.fpsNum = liveShapeFpsNum;
		claim.fpsDen = liveShapeFpsDen;
		claims = true;
	}
	/* The filter rides along and claims nothing on its own: the scaler only exists as an operation once a
	 * size is named (ApplyEncoderShapeSize runs no scaling pass for an encoder that takes the pipeline's
	 * frame), so an armed override that names only a filter still runs the row's picture. */
	claim.scaleType = liveShapeGpuScaleType;
	if (!claims)
		return std::nullopt;
	return claim;
}

/* The definition this card's own ladder fetch staged, with no override mode chosen on it: the editable
 * form of one provider rendition (see the header). The row name is required: a provider def that names no
 * row is a def of a ladder that no longer asks for it, and a rule that matches nothing is noise on the
 * session's naming line.
 *
 * `namesLadderCard`, not the origin alone: the card whose rendition a later fetch landed on this definition is in
 * exactly the same state as the card that created it - the definition IS that rendition's encoder on that card - so
 * it gets the same rule, and two cards' identical rows stay one encode (AGENTS 9.16). */
bool EncoderDef::isLadderMirrorOf(std::string_view cardId) const
{
	if (overrides() || providerRow.empty())
		return false;

	return namesLadderCard(cardId);
}

/* The same fact without the card: a surface that shows one definition and not a destination cannot name the
 * card to ask with, and still has to know that the shape fields in front of the user are the ladder's match
 * guard rather than a picture choice (see EncoderDef::isProviderMirror in the header). */
bool EncoderDef::isProviderMirror() const
{
	if (overrides() || providerRow.empty())
		return false;

	static constexpr std::string_view provider_prefix = "provider:";
	return origin.compare(0, provider_prefix.size(), provider_prefix.data()) == 0 &&
	       origin.size() > provider_prefix.size();
}

std::string EncoderPool::providerRowKey(uint32_t height, int fpsNum, int fpsDen)
{
	const double fps = fpsDen > 0 ? (double)fpsNum / (double)fpsDen : 0.0;
	char buf[48];
	snprintf(buf, sizeof(buf), "%up%g", height, fps);
	return std::string(buf);
}

std::vector<LadderOverrideRule> EncoderPool::ladderOverrides(const std::string &cardId,
							     std::optional<bool> liveShapeChoice) const
{
	std::vector<LadderOverrideRule> out;
	for (const EncoderDef &def : defs_) {
		/* Video only: the ladder rows are the video renditions, and an audio def's row key is a track id, not
		 * a rendition. Two shapes qualify: a def whose `ladder_override` names a mode and that lists this
		 * card (`overridesCard`, which also answers for the card whose ladder produced it), and this
		 * card's **own staged definition** of one of its ladder rows - a provider def with no mode, the
		 * only place the row's rate control, bitrate and ceiling can be typed. The second is the
		 * mirror: its numbers build the encoder of that rendition on this card, and the card's cost
		 * line prices the row with them (AGENTS 9.14: an editable field reaches the consumer or the
		 * field must not exist). */
		const bool mirror = def.isLadderMirrorOf(cardId);
		if (def.kind != "video" || def.providerRow.empty() || !(mirror || def.overridesCard(cardId)))
			continue;

		LadderOverrideRule rule;
		rule.defId = def.id;
		rule.type = def.type;
		rule.providerRow = def.providerRow;
		rule.width = def.width;
		rule.height = def.height;
		rule.fpsNum = def.framerateNum;
		rule.fpsDen = def.framerateDen;
		/* The scaler the def imposes. Resolved here, at the def -> rule boundary, so the session's key
		 * step and the encoder it creates read one value: a `shared` def that names a scaler turns two
		 * cards' provider rows (which differ per row in the wild - measured: BICUBIC on one card's
		 * 720p60, BILINEAR on another's) into one rendition identity and one encode. A def that names none
		 * leaves the provider's per-row value in place, and the create/join line prints the scaler in
		 * force (AGENTS 9.16). */
		rule.scaleType = EncoderShapeScaleType(def.gpuScaleType);
		/* The colour claim the def imposes, resolved the same way and for the same reason: the provider
		 * sends `format`/`colorspace`/`range` per card, the rendition's identity carries them, and
		 * `create_video_encoder` hands them to the encoder as its preferred format/colour-space/range. A
		 * def staged from a provider row already stores that row's trio (the destination page writes
		 * `def.format/colorspace/range`), so a `shared` override carries the colour of the card it was
		 * made on to every card of the override - one encode - while a def naming none leaves each row
		 * its own value and the create count says so (AGENTS 9.16, 9.14). */
		rule.format = EncoderShapeVideoFormat(def.format);
		rule.colorspace = EncoderShapeColorSpace(def.colorspace);
		rule.range = EncoderShapeColorRange(def.range);
		/* The picture this card's track row claims for the rendition - the size, the rate and the
		 * filter of its **live override** family, which is the row the card paints under the tick
		 * (`destTrackDetail_<id>_v<n>LiveBox`) and the only size an override may claim without breaking
		 * the row binding above. Armed here, at the def -> rule boundary, through the one answer the
		 * plain path's resolver uses (`LiveShapeArmedForDef`, AdvancedOutput.cpp), so a definition
		 * armed for one path cannot be unarmed for the other and a tick with an empty row arms nothing
		 * (AGENTS 9.14). `liveShapeChoice` carries the session's flip for a destination restarted
		 * inside a live session. */
		if (LiveShapeArmedForDef(liveShapeChoice, def)) {
			const EncoderShapeRequest live = EncoderShapeRequest::fromLiveDef(def);
			rule.liveShape = true;
			rule.liveWidth = live.width;
			rule.liveHeight = live.height;
			rule.liveFpsNum = live.fpsNum;
			rule.liveFpsDen = live.fpsDen > 0 ? live.fpsDen : 1;
			rule.liveScaleType = EncoderShapeScaleType(live.scaleType);
		}
		rule.dedicated = def.overridesDedicated();
		/* The mirror carries no sharing tag (see `ladder_override_tag`): it is the row's own def, not a
		 * choice about sharing, and a per-card id in the rendition key would split every card's renditions. */
		rule.mirror = mirror;
		/* The pool's ordered_json to the session's json, through the text form: the bytes stay verbatim,
		 * which is the whole contract of a stored setting (AGENTS 9.4). */
		nlohmann::json settings = nlohmann::json::parse(def.settings.dump(), nullptr, false);
		if (settings.is_discarded() || !settings.is_object())
			settings = nlohmann::json::object();
		rule.settings = std::move(settings);
		out.push_back(std::move(rule));
	}
	return out;
}

/* Record the reuse a fetch's near/exact tier performs, so the card that landed its rendition on a definition another
 * card created gets that definition's rule from ladderOverrides() too - the codec, the settings, the scaler and
 * the colour the card's own line names, instead of the provider's per-card bytes. True when the list gained the
 * card, which is what the fetch's summary counts.
 *
 * Refused for a def that cannot be anybody's rendition: a definition that names no provider row has no row to be, and
 * an audio def's row name is a track id. The card that produced the def needs no entry - its `origin` already
 * says it, and writing it twice would be a second home for one fact. */
bool EncoderPool::stageLadderCard(const std::string &defId, const std::string &cardId)
{
	if (defId.empty() || cardId.empty())
		return false;

	for (EncoderDef &def : defs_) {
		if (def.id != defId)
			continue;
		if (def.kind != "video" || def.providerRow.empty())
			return false;
		if (def.namesLadderCard(cardId))
			return false;

		def.ladderCards.push_back(cardId);
		def.raw = rawFromDef(def); /* the vector is what a save writes: keep it in step */
		return true;
	}
	return false;
}

/* A fresh answer restages one card's renditions from nothing, so the definitions that described them stop describing
 * that card: the same wholesale rule EncoderRefs::renditions follows (AGENTS 9.5). A rendition the provider stopped
 * sending must not leave its definition applied to the card's next ladder - the match guard would usually spare
 * it, but "usually" is not a rule an encoder budget can rest on. */
size_t EncoderPool::clearLadderCards(const std::string &cardId)
{
	if (cardId.empty())
		return 0;

	size_t changed = 0;
	for (EncoderDef &def : defs_) {
		auto it = std::remove(def.ladderCards.begin(), def.ladderCards.end(), cardId);
		if (it == def.ladderCards.end())
			continue;
		def.ladderCards.erase(it, def.ladderCards.end());
		def.raw = rawFromDef(def);
		++changed;
	}
	return changed;
}

/* The delete's question, asked of the one object that can answer it. Two shapes make a definition name a
 * card: it says so on `origin` ("provider:<card>"), or the fetch recorded the reuse in `ladder_cards`;
 * `override_destinations` is the person's own list of cards the override outranks the provider for. Any of
 * the three outlives the card it was written for unless the delete clears it, and then a second destination
 * under the same id would inherit rules nobody made for it. */
std::vector<std::string> EncoderPool::cardReferenceHolders(const std::string &cardId) const
{
	std::vector<std::string> out;
	if (cardId.empty())
		return out;

	const std::string owner = "provider:" + cardId;
	for (const EncoderDef &def : defs_) {
		const std::string name = "the definition '" + def.label + "' (" + def.id + ")";
		if (def.origin == owner)
			out.push_back(name + " says it is a ladder row of this destination");
		else if (std::find(def.ladderCards.begin(), def.ladderCards.end(), cardId) != def.ladderCards.end())
			out.push_back(name + " is recorded as a rendition of the ladder of this destination");
		if (std::find(def.overrideDestinations.begin(), def.overrideDestinations.end(), cardId) !=
		    def.overrideDestinations.end())
			out.push_back(name + " lists this destination among the cards its ladder override applies to");
	}
	return out;
}

/* The delete's answer, run before the profile's files are written. Mirrors clearLadderCards' wholesale rule
 * (AGENTS 9.5): a card that no longer exists cannot be what a definition is for, and a leftover name is what
 * keeps an id from ever being usable again. The heir is chosen from the cards that live **now**, so a
 * definition another card's ladder runs keeps saying whose rendition it is instead of naming a ghost. */
size_t EncoderPool::eraseCardReferences(const std::string &cardId, const std::vector<std::string> &liveCardIds)
{
	if (cardId.empty())
		return 0;

	const std::string owner = "provider:" + cardId;
	auto drop = [&cardId](std::vector<std::string> &list) {
		const auto it = std::remove(list.begin(), list.end(), cardId);
		if (it == list.end())
			return false;
		list.erase(it, list.end());
		return true;
	};

	size_t changed = 0;
	for (EncoderDef &def : defs_) {
		bool touched = drop(def.ladderCards);
		touched = drop(def.overrideDestinations) || touched;

		if (def.origin == owner) {
			std::string heir;
			for (const std::string &card : def.ladderCards) {
				if (std::find(liveCardIds.begin(), liveCardIds.end(), card) != liveCardIds.end()) {
					heir = card;
					break;
				}
			}
			def.origin = heir.empty() ? "user" : ("provider:" + heir);
			/* provider_row stays: it is the def's own match guard against the ladder row, and
			 * clearing it would stop the definition overriding the heir's rendition - which is the
			 * silently-split encode AGENTS 9.16 names. */
			touched = true;
		}

		if (touched) {
			def.raw = rawFromDef(def); /* the vector is what a save writes: keep it in step */
			++changed;
		}
	}
	return changed;
}

std::string EncoderPool::newId()
{
	static std::mt19937_64 rng(std::random_device{}());

	std::ostringstream out;
	out << std::hex << std::setfill('0') << std::setw(16) << rng() << std::setw(16) << rng();
	return out.str();
}

void EncoderPool::load(const std::filesystem::path &profileDir)
{
	defs_.clear();
	loadError_.clear();
	usable_ = true;

	std::error_code ec;
	const std::filesystem::path file = profileDir / fileName;
	if (!std::filesystem::exists(file, ec) || ec)
		return; /* no pool: the legacy paths apply, nothing refuses */

	std::ifstream in(file);
	json doc;
	try {
		in >> doc;
	} catch (const std::exception &e) {
		usable_ = false;
		loadError_ = std::string(fileName) + " cannot be read: " + e.what();
		return;
	}

	if (!doc.is_object() || !doc.contains("version") || !doc["version"].is_number_integer()) {
		usable_ = false;
		loadError_ = std::string(fileName) + " has no integer version";
		return;
	}
	const int fileVersion = doc["version"].get<int>();
	if (fileVersion != version) {
		usable_ = false;
		loadError_ = std::string(fileName) + " carries version " + std::to_string(fileVersion) +
			     ", this OBS reads version " + std::to_string(version);
		return;
	}
	if (!doc.contains("defs") || !doc["defs"].is_array()) {
		usable_ = false;
		loadError_ = std::string(fileName) + " has no defs array";
		return;
	}

	for (const auto &entry : doc["defs"]) {
		EncoderDef def = defFromEntry(entry);
		if (def.id.empty()) {
			usable_ = false;
			loadError_ = std::string(fileName) + " carries a def without an id";
			return;
		}
		if (def.kind != "video" && def.kind != "audio") {
			usable_ = false;
			loadError_ = "encoder def '" + def.id + "' in " + std::string(fileName) + " has kind '" +
				     def.kind + "', expected video or audio";
			return;
		}
		defs_.push_back(std::move(def));
	}
}

const EncoderDef *EncoderPool::find(std::string_view id) const
{
	for (const auto &def : defs_)
		if (def.id == id)
			return &def;
	return nullptr;
}

void EncoderPool::addDef(EncoderDef def)
{
	for (const auto &existing : defs_) {
		if (existing.id == def.id)
			return; /* the id is taken: the new def does not replace it silently */
	}
	ensureSettings(def);
	def.raw = rawFromDef(def);
	defs_.push_back(std::move(def));
}

bool EncoderPool::updateDef(EncoderDef def)
{
	for (auto &existing : defs_) {
		if (existing.id != def.id)
			continue;
		existing = std::move(def);
		ensureSettings(existing);
		existing.raw = rawFromDef(existing);
		return true;
	}
	return false;
}

bool EncoderPool::replaceDefRaw(std::string_view id, nlohmann::ordered_json raw)
{
	for (auto &def : defs_) {
		if (def.id != id)
			continue;
		if (!raw.is_object() || getString(raw, "id") != id)
			return false;
		def = defFromEntry(raw);
		return true;
	}
	return false;
}

bool EncoderPool::cloneDef(std::string_view id, std::string *newId)
{
	const EncoderDef *source = find(id);
	if (!source)
		return false;

	json raw = source->raw.is_object() ? source->raw : json::object();
	const std::string copyId = EncoderPool::newId();
	raw["id"] = copyId;
	raw["origin"] = "user";
	raw["cloned_from"] = source->id;
	/* A copy describes nobody's rendition yet. `ladder_cards` is the record of which cards' ladders run the
	 * source; carried over, the copy would claim those renditions too, and two definitions of one card's row
	 * is the coin-toss the staging loop exists to prevent (AGENTS 9.16). The next fetch that lands a rendition
	 * on the copy writes the list again. */
	raw.erase("ladder_cards");
	if (getString(raw, "label").empty())
		raw["label"] = source->type;
	else
		raw["label"] = getString(raw, "label") + " (copy)";

	addDef(defFromEntry(raw));
	if (newId)
		*newId = copyId;
	return true;
}

bool EncoderPool::removeDef(std::string_view id)
{
	for (size_t i = 0; i < defs_.size(); i++) {
		if (defs_[i].id != id)
			continue;
		defs_.erase(defs_.begin() + static_cast<long>(i));
		return true;
	}
	return false;
}

bool EncoderPool::save(const std::filesystem::path &profileDir) const
{
	json doc;
	doc["version"] = version;
	json arr = json::array();
	for (const auto &def : defs_)
		arr.push_back(def.raw);
	doc["defs"] = std::move(arr);

	std::error_code ec;
	std::filesystem::create_directories(profileDir, ec);
	std::ofstream out(profileDir / fileName);
	if (!out)
		return false;
	out << doc.dump(2) << '\n';
	return static_cast<bool>(out);
}

EncoderRefs EncoderPool::loadRefs(const std::filesystem::path &profileDir, const std::string &fileName)
{
	EncoderRefs refs;

	std::error_code ec;
	const std::filesystem::path file = profileDir / fileName;
	if (!std::filesystem::exists(file, ec) || ec)
		return refs;

	std::ifstream in(file);
	json doc;
	try {
		in >> doc;
	} catch (const std::exception &e) {
		refs.error = fileName + " cannot be read: " + e.what();
		return refs;
	}

	if (!doc.is_object() || !doc.contains("version") || !doc["version"].is_number_integer()) {
		refs.error = fileName + " has no integer version";
		return refs;
	}
	if (doc["version"].get<int>() != version) {
		refs.error = fileName + " carries version " + std::to_string(doc["version"].get<int>()) +
			     ", this OBS reads version " + std::to_string(version);
		return refs;
	}

	auto readList = [&doc](const char *key, std::vector<std::string> &out) {
		if (!doc.contains(key))
			return true;
		if (!doc[key].is_array())
			return false;
		for (const auto &item : doc[key]) {
			if (!item.is_string() || item.get<std::string>().empty())
				return false;
			out.push_back(item.get<std::string>());
		}
		return true;
	};

	if (!readList("video", refs.video) || !readList("audio", refs.audio)) {
		refs.error = fileName + " carries a slot list that is not a list of def ids";
		refs.video.clear();
		refs.audio.clear();
		return refs;
	}

	/* Read LENIENTLY, unlike the two slot lists. `video` and `audio` are wire positions, so a malformed
	 * one has to refuse the connection rather than encode something else; `renditions` is the record of
	 * which defs a ladder uploads, and a damaged one costs the card its shared-by annotation and its
	 * ladder-armed reading - it must never stop a stream that is otherwise well described. */
	if (doc.contains("renditions")) {
		refs.renditionsStaged = true;
		if (!doc["renditions"].is_array()) {
			refs.renditions.clear();
		} else {
			for (const auto &item : doc["renditions"]) {
				if (!item.is_string() || item.get<std::string>().empty()) {
					refs.renditions.clear();
					break;
				}
				refs.renditions.push_back(item.get<std::string>());
			}
		}
	}

	refs.present = true;
	return refs;
}

bool EncoderPool::saveRefs(const std::filesystem::path &profileDir, const std::string &fileName,
			   const EncoderRefs &refs)
{
	json doc;
	doc["version"] = version;
	auto writeList = [](const std::vector<std::string> &ids) {
		json arr = json::array();
		for (const auto &id : ids)
			arr.push_back(id);
		return arr;
	};
	doc["video"] = writeList(refs.video);
	doc["audio"] = writeList(refs.audio);
	/* Written whenever a fetch has answered the list - including with nothing in it, which is how a
	 * provider that stopped sending renditions clears the card's stale one (EncoderRefs::renditionsStaged,
	 * AGENTS 9.5). A plain card that was never fetched still gets no key, so a reader that predates it
	 * sees the shape it has always had. */
	if (!refs.renditions.empty() || refs.renditionsStaged)
		doc["renditions"] = writeList(refs.renditions);

	std::error_code ec;
	std::filesystem::create_directories(profileDir, ec);
	std::ofstream out(profileDir / fileName);
	if (!out)
		return false;
	out << doc.dump(2) << '\n';
	return static_cast<bool>(out);
}

void EncoderPool::removeRefsFile(const std::filesystem::path &profileDir, const std::string &fileName)
{
	std::error_code ec;
	std::filesystem::remove(profileDir / fileName, ec);
}

bool EncoderPool::resolve(const EncoderPool &pool, const EncoderRefs &refs, std::vector<const EncoderDef *> *video,
			  std::vector<const EncoderDef *> *audio, std::string *error, EncoderRefFault *fault)
{
	auto resolveList = [&pool, fault](const char *listName, const std::vector<std::string> &ids,
					  std::vector<const EncoderDef *> &out, std::string &err) {
		for (size_t i = 0; i < ids.size(); i++) {
			const std::string &id = ids[i];
			const EncoderDef *def = pool.find(id);
			if (!def) {
				err = "encoder def '" + id + "' is referenced but not in " + EncoderPool::fileName;
				/* The caller has to say *which* track is broken, and only this loop knows:
				 * the list the id sits in is the track, and its position is the wire slot
				 * (AGENTS 9.13). Handing the id out alone produced a message a person could
				 * not read - "some encoder def is referenced and then a ID but as used I have
				 * no idea what that ID is telling me" (2026-12-05). */
				if (fault) {
					fault->list = listName;
					fault->index = i;
					fault->id = id;
				}
				return false;
			}
			out.push_back(def);
		}
		return true;
	};

	std::string err;
	if (!resolveList("video", refs.video, *video, err) || !resolveList("audio", refs.audio, *audio, err)) {
		if (error)
			*error = std::move(err);
		return false;
	}
	return true;
}

OBSDataAutoRelease EncoderPool::settingsData(const EncoderDef &def)
{
	if (!def.settings.is_object())
		return nullptr;

	/* The one funnel: every encoder the session creates and every property form the dialog builds takes
	 * its settings through here, so pruning the retired keys at this single point is what makes the
	 * control and the value disappear together - the header names why they may not be removed apart. */
	obs_data_t *data = obs_data_create_from_json(def.settings.dump().c_str());
	pruneRetiredAudioSettings(def.type.c_str(), data);
	return data;
}

/* The keys of an audio codec's own property list that this app never offers. The name is looked up rather
 * than assumed, so a codec without such a property is untouched by the rule; a codec that gains one under
 * another name is not covered by it, and gains the row instead of losing it silently. */
static const char *const retired_audio_properties[] = {
	"samplerate",
	"sample_rate",
};

static bool encoderIsAudio(const char *encoderId)
{
	return encoderId && *encoderId && obs_get_encoder_type(encoderId) == OBS_ENCODER_AUDIO;
}

/* One line per (encoder, key) for the life of the process: the form is rebuilt on every def selection and
 * the encoder is created per session, and a paragraph each time is the noise the log's rules reject
 * (AGENTS 9.16). The line is at info because "the card shows no rate field" and "the session encodes at the
 * mix's rate" are one sentence for five states, and 9.1's rule binds a removal as much as a switch: the
 * answer has to be spoken where it is handed over. */
static void logRetiredAudioKey(const char *encoderId, const char *key, const char *where)
{
	static std::mutex seenMutex;
	static std::set<std::string> seen;

	const std::string entry = std::string(encoderId ? encoderId : "") + '/' + key + '/' + where;
	std::lock_guard<std::mutex> lock(seenMutex);
	if (!seen.insert(entry).second)
		return;

	blog(LOG_INFO,
	     "encoder settings: '%s' offers no %s control in this app (%s) - the key is not offered "
	     "and not kept",
	     encoderId ? encoderId : "(unknown)", key, where);
}

void EncoderPool::pruneRetiredAudioProperties(obs_properties_t *props, const char *encoderId)
{
	if (!props || !encoderIsAudio(encoderId))
		return;

	for (const char *key : retired_audio_properties) {
		if (!obs_properties_get(props, key))
			continue;
		obs_properties_remove_by_name(props, key);
		logRetiredAudioKey(encoderId, key,
				   "the audio mode owns the sample rate, and a codec asked to "
				   "write another would resample a mix that needs no resampling");
	}
}

void EncoderPool::pruneRetiredAudioSettings(const char *encoderId, obs_data_t *settings)
{
	if (!settings || !encoderIsAudio(encoderId))
		return;

	for (const char *key : retired_audio_properties) {
		if (!obs_data_has_user_value(settings, key))
			continue;
		obs_data_unset_user_value(settings, key);
		logRetiredAudioKey(encoderId, key,
				   "the value a retired control once wrote is dropped on the way "
				   "to the encoder");
	}
}

/* NVENC's resize headroom, in the one shape this app offers it: a size, not two numbers. The keys
 * are the plugin's own and stay the plugin's own - `initialize_params` reads the pair out of the
 * encoder's settings at init and sizes its buffers from both halves at once, which is why a
 * half-set pair reserves nothing and why clearing the row erases the pair instead of writing zeros.
 * The values never move: they remain inside the definition's `settings` object, which is the one
 * place the create path and the plugin both read. */
static const char *const headroom_width_key = "max_encode_width";
static const char *const headroom_height_key = "max_encode_height";

bool EncoderPool::encoderReservesHeadroom(const char *encoderId)
{
	if (!encoderId || !*encoderId || obs_get_encoder_type(encoderId) != OBS_ENCODER_VIDEO)
		return false;

	/* Asked of the codec rather than read off a table here, the way audioEncoderHasBitrate does it:
	 * the removal of the plugin's two rows and the row that replaces them are then one answer, and a
	 * build whose NVENC does not offer the pair keeps its own fields untouched. Cached for the life
	 * of the process, because this is called while a form is being built. */
	static std::mutex cacheMutex;
	static std::unordered_map<std::string, bool> cache;
	{
		std::lock_guard<std::mutex> lock(cacheMutex);
		const auto it = cache.find(encoderId);
		if (it != cache.end())
			return it->second;
	}

	obs_properties_t *props = obs_get_encoder_properties(encoderId);
	const bool both = props && obs_properties_get(props, headroom_width_key) &&
			  obs_properties_get(props, headroom_height_key);
	if (props)
		obs_properties_destroy(props);

	std::lock_guard<std::mutex> lock(cacheMutex);
	cache.emplace(encoderId, both);
	return both;
}

/* Once per (encoder, key) for the life of the process: the fetch runs on every form rebuild, and the
 * line exists so a reader - or a gate - can tell "the codec never offered it" from "this app took it
 * out". 9.1's rule that an answer be spoken where it is handed over binds a removal as much as a
 * switch; the level is debug because every settings open rebuilds a form and asks again - a diagnosis
 * is not an event, and --verbose is how a reader asks for it. */
static void logHeadroomPrune(const char *encoderId, const char *key)
{
	static std::mutex seenMutex;
	static std::set<std::string> seen;

	const std::string entry = std::string(encoderId ? encoderId : "") + '/' + key;
	std::lock_guard<std::mutex> lock(seenMutex);
	if (!seen.insert(entry).second)
		return;

	blog(LOG_DEBUG,
	     "encoder settings: '%s' offers %s as a free-typed number - the resize headroom is edited here as "
	     "one resolution box that is picked or typed, and the pair keeps its place inside the definition settings",
	     encoderId ? encoderId : "(unknown)", key);
}

void EncoderPool::pruneHeadroomProperties(obs_properties_t *props, const char *encoderId)
{
	if (!props || !encoderId || !*encoderId)
		return;
	if (obs_get_encoder_type(encoderId) != OBS_ENCODER_VIDEO)
		return;

	/* The cheap structural test rather than the cached probe above: this runs inside the property
	 * fetch that OBSPropertiesView calls on every reload, and a removal that had to ask the plugin
	 * what it offers would build a property list in order to look at another one. A codec under the
	 * prefix that stopped shipping the pair is untouched by the loop below, and a codec outside it
	 * never reaches the loop - so the two names cannot be removed from anyone else's form. */
	if (std::string_view(encoderId).compare(0, 9, "obs_nvenc") != 0)
		return;

	for (const char *key : {headroom_width_key, headroom_height_key}) {
		if (!obs_properties_get(props, key))
			continue;
		obs_properties_remove_by_name(props, key);
		logHeadroomPrune(encoderId, key);
	}
}

void EncoderPool::readHeadroom(obs_data_t *settings, uint32_t &width, uint32_t &height)
{
	width = 0;
	height = 0;
	if (!settings)
		return;

	const long long w = obs_data_get_int(settings, headroom_width_key);
	const long long h = obs_data_get_int(settings, headroom_height_key);

	/* One half is not a reservation. The codec sizes a buffer from both, so a file carrying only a
	 * width reads as nothing chosen - not as a buffer of undefined height, which is what two
	 * independent number boxes made reachable before this row existed. */
	if (w <= 0 || h <= 0)
		return;

	width = static_cast<uint32_t>(w);
	height = static_cast<uint32_t>(h);
}

void EncoderPool::writeHeadroom(obs_data_t *settings, uint32_t width, uint32_t height)
{
	if (!settings)
		return;

	if (width == 0 || height == 0) {
		/* Erase rather than store zeros: absent is the plugin's own minimum-VRAM default, so a
		 * definition that never asked for headroom keeps the bytes it had, and picking the head
		 * entry again undoes a pick cleanly (AGENTS 9.5, applied to a value still in use). */
		obs_data_unset_user_value(settings, headroom_width_key);
		obs_data_unset_user_value(settings, headroom_height_key);
		return;
	}

	obs_data_set_int(settings, headroom_width_key, static_cast<long long>(width));
	obs_data_set_int(settings, headroom_height_key, static_cast<long long>(height));
}

bool EncoderPool::audioEncoderHasBitrate(const char *encoderId)
{
	if (!encoderIsAudio(encoderId))
		return true;

	static std::mutex cacheMutex;
	static std::unordered_map<std::string, bool> cache;

	{
		std::lock_guard<std::mutex> lock(cacheMutex);
		const auto it = cache.find(encoderId);
		if (it != cache.end())
			return it->second;
	}

	/* Asked of the plugin, cached for the process: a codec's capability does not change while OBS runs,
	 * and this is called while painting rows, so it must not rebuild a property list per row. */
	obs_properties_t *props = obs_get_encoder_properties(encoderId);
	const bool has = props ? (obs_properties_get(props, "bitrate") != nullptr) : true;
	if (props)
		obs_properties_destroy(props);

	if (!has)
		blog(LOG_INFO,
		     "encoder settings: '%s' has no bitrate control - it encodes losslessly, and no row "
		     "or seeded number will pretend otherwise",
		     encoderId);

	std::lock_guard<std::mutex> lock(cacheMutex);
	cache.emplace(encoderId, has);
	return has;
}

/* B1: the shape a def names, applied the one way (the header names the reason the two paths share it). */

namespace {

struct NamedEnum {
	int value;
	const char *name;
};

/* The spellings the provider's document and encoders.json use - the same names multitrack-video.hpp's
 * serializers map, kept here as plain tables because this file is neither Qt nor JSON-schema code. */
const NamedEnum scale_types[] = {
	{OBS_SCALE_DISABLE, "OBS_SCALE_DISABLE"},
	{OBS_SCALE_POINT, "OBS_SCALE_POINT"},
	{OBS_SCALE_BICUBIC, "OBS_SCALE_BICUBIC"},
	{OBS_SCALE_BILINEAR, "OBS_SCALE_BILINEAR"},
	{OBS_SCALE_LANCZOS, "OBS_SCALE_LANCZOS"},
	{OBS_SCALE_AREA, "OBS_SCALE_AREA"},
	{OBS_SCALE_BLERP, "OBS_SCALE_BLERP"},
	{OBS_SCALE_BILINEAR_LOWRES, "OBS_SCALE_BILINEAR_LOWRES"},
	{OBS_SCALE_INTEGER_AREA, "OBS_SCALE_INTEGER_AREA"},
};

/* The spellings a definition's top-level "format" may name. It has to stay a superset of what libobs'
 * color_format_name_to_enum() can parse back, because ApplyEncoderShapeSize writes the short form of
 * whatever it finds here into the encoder's "color_format" setting - and the RGB family was missing
 * from BOTH sides, so a definition asking for the identity-RGB encode (GBRA, the layout
 * acquire_encoder_only_mix remaps an RGB preference to and the one nvenc_identity_rgb_active(),
 * obs-qsv11.c and the container writers all key on) matched nothing here, was dropped, and the encode
 * came out 4:2:0 tagged bt.709 with no refusal anywhere. An unmatched name now speaks. */
const NamedEnum video_formats[] = {
	{VIDEO_FORMAT_NONE, "VIDEO_FORMAT_NONE"},
	{VIDEO_FORMAT_I420, "VIDEO_FORMAT_I420"},
	{VIDEO_FORMAT_NV12, "VIDEO_FORMAT_NV12"},
	{VIDEO_FORMAT_BGRA, "VIDEO_FORMAT_BGRA"},
	{VIDEO_FORMAT_I444, "VIDEO_FORMAT_I444"},
	{VIDEO_FORMAT_I010, "VIDEO_FORMAT_I010"},
	{VIDEO_FORMAT_P010, "VIDEO_FORMAT_P010"},
	{VIDEO_FORMAT_Y410, "VIDEO_FORMAT_Y410"},
	{VIDEO_FORMAT_P216, "VIDEO_FORMAT_P216"},
	{VIDEO_FORMAT_P416, "VIDEO_FORMAT_P416"},
	{VIDEO_FORMAT_R10L, "VIDEO_FORMAT_R10L"},
	/* The identity-RGB family: 8-bit texture layout and planar, 10-bit texture and planar, 12-bit
	 * planar, plus the packed carriers a raw-RGB repack can land on. */
	{VIDEO_FORMAT_GBRA, "VIDEO_FORMAT_GBRA"},
	{VIDEO_FORMAT_GBRP, "VIDEO_FORMAT_GBRP"},
	{VIDEO_FORMAT_GBR10, "VIDEO_FORMAT_GBR10"},
	{VIDEO_FORMAT_GBRP12, "VIDEO_FORMAT_GBRP12"},
	{VIDEO_FORMAT_R10P, "VIDEO_FORMAT_R10P"},
	{VIDEO_FORMAT_AYUV, "VIDEO_FORMAT_AYUV"},
	{VIDEO_FORMAT_I412, "VIDEO_FORMAT_I412"},
	{VIDEO_FORMAT_YUV444P10, "VIDEO_FORMAT_YUV444P10"},
};

const NamedEnum color_spaces[] = {
	{VIDEO_CS_DEFAULT, "VIDEO_CS_DEFAULT"}, {VIDEO_CS_601, "VIDEO_CS_601"},
	{VIDEO_CS_709, "VIDEO_CS_709"},         {VIDEO_CS_SRGB, "VIDEO_CS_SRGB"},
	{VIDEO_CS_2100_PQ, "VIDEO_CS_2100_PQ"}, {VIDEO_CS_2100_HLG, "VIDEO_CS_2100_HLG"},
};

const NamedEnum color_ranges[] = {
	{VIDEO_RANGE_DEFAULT, "VIDEO_RANGE_DEFAULT"},
	{VIDEO_RANGE_PARTIAL, "VIDEO_RANGE_PARTIAL"},
	{VIDEO_RANGE_FULL, "VIDEO_RANGE_FULL"},
};

const NamedEnum *named(const NamedEnum *table, size_t count, const std::string &name)
{
	for (size_t i = 0; i < count; i++) {
		if (name == table[i].name)
			return &table[i];
	}
	return nullptr;
}

const char *named_to_string(const NamedEnum *table, size_t count, int value)
{
	for (size_t i = 0; i < count; i++) {
		if (table[i].value == value)
			return table[i].name;
	}
	return "the profile's scaler";
}

} // namespace

std::optional<obs_scale_type> EncoderShapeScaleType(const std::string &name)
{
	if (name.empty())
		return std::nullopt;
	const NamedEnum *e = named(scale_types, sizeof(scale_types) / sizeof(scale_types[0]), name);
	if (!e)
		return std::nullopt;
	return static_cast<obs_scale_type>(e->value);
}

std::optional<video_format> EncoderShapeVideoFormat(const std::string &name)
{
	if (name.empty())
		return std::nullopt;
	const NamedEnum *e = named(video_formats, sizeof(video_formats) / sizeof(video_formats[0]), name);
	if (!e)
		return std::nullopt;
	return static_cast<video_format>(e->value);
}

std::optional<video_colorspace> EncoderShapeColorSpace(const std::string &name)
{
	if (name.empty())
		return std::nullopt;
	const NamedEnum *e = named(color_spaces, sizeof(color_spaces) / sizeof(color_spaces[0]), name);
	if (!e)
		return std::nullopt;
	return static_cast<video_colorspace>(e->value);
}

std::optional<video_range_type> EncoderShapeColorRange(const std::string &name)
{
	if (name.empty())
		return std::nullopt;
	const NamedEnum *e = named(color_ranges, sizeof(color_ranges) / sizeof(color_ranges[0]), name);
	if (!e)
		return std::nullopt;
	return static_cast<video_range_type>(e->value);
}

EncoderShapeRequest EncoderShapeRequest::fromDef(const EncoderDef &def)
{
	EncoderShapeRequest shape;
	shape.width = def.width;
	shape.height = def.height;
	shape.scaleType = def.gpuScaleType;
	shape.format = def.format;
	shape.colorspace = def.colorspace;
	shape.range = def.range;
	shape.fpsNum = def.framerateNum;
	shape.fpsDen = def.framerateDen;
	return shape;
}

/* The card's second rescale row reads this. The colour trio is the definition's own and is not duplicated
 * with the picture - the override is a claim on size, rate and filter, and a second copy of the colour fields
 * would be a second owner of one value (AGENTS 9.1), which the plugin's form below already is. */
EncoderShapeRequest EncoderShapeRequest::fromLiveDef(const EncoderDef &def)
{
	EncoderShapeRequest shape;
	shape.width = def.liveShapeWidth;
	shape.height = def.liveShapeHeight;
	shape.scaleType = def.liveShapeGpuScaleType.empty() ? def.gpuScaleType : def.liveShapeGpuScaleType;
	shape.format = def.format;
	shape.colorspace = def.colorspace;
	shape.range = def.range;
	shape.fpsNum = def.liveShapeFpsNum;
	shape.fpsDen = def.liveShapeFpsDen;
	return shape;
}

bool LiveShapeArmedForDef(const std::optional<bool> &sessionChoice, const EncoderDef &def)
{
	/* A definition joins the override only with a real claim behind it, and liveShapeClaim() is the one answer
	 * for that (it also carries the tick). A tick with an empty row therefore arms nothing: on the plain path an
	 * empty claim would reach the encoder as 0x0 - "unscaled" - and run the canvas, which is a picture nobody
	 * authored and the AGENTS 9.14 silent-substitution this rule exists to refuse. */
	if (!def.liveShapeClaim().has_value())
		return false;
	if (sessionChoice.has_value())
		return *sessionChoice;
	return true;
}

int StreamingKeyframeIntervalSec(config_t *config)
{
	if (!config)
		return 0;
	const int64_t sec = config_get_int(config, "Stream", "KeyframeIntervalSec");
	/* A value outside the page's range is not an interval: a profile edited by hand lands on "each
	 * encoder keeps its own" rather than on a 0 s GOP or an hour-long one. */
	return (sec > 0 && sec <= 600) ? static_cast<int>(sec) : 0;
}

void ApplyStreamingKeyframeInterval(obs_data_t *settings, int seconds)
{
	if (!settings || seconds <= 0)
		return;
	obs_data_set_int(settings, "keyint_sec", seconds);
}

uint32_t EncoderShapeFrameRateDivisor(const struct obs_video_info &ovi, const EncoderShapeRequest &shape)
{
	if (!shape.namesFps())
		return 1;
	/* A session whose info carries no frame rate cannot be divided: no divisor beats inventing a rate the
	 * encoder was not asked for. */
	if (ovi.fps_num == 0 || ovi.fps_den == 0)
		return 1;

	const uint64_t target = (uint64_t)shape.fpsNum * (uint64_t)ovi.fps_den;
	const uint64_t source = (uint64_t)ovi.fps_num * (uint64_t)shape.fpsDen;
	if (target == 0)
		return 1;
	const uint64_t divisor = source / target;
	return divisor < 1 ? 1 : (uint32_t)divisor;
}

EncoderShapeResolved resolveEncoderShape(const EncoderShapeRequest &shape, const struct obs_video_info &ovi)
{
	EncoderShapeResolved r;

	if (shape.namesSize()) {
		r.cx = shape.width;
		r.cy = shape.height;
		r.sizeSource = EncoderShapeSource::Def;
	} else {
		/* Nothing asked for a resize, so the encoder is handed the mix's output frame - the size
		 * that reaches the muxer, which is the number worth showing (the canvas base differs from
		 * it the moment the Video tab's output resolution is in use). */
		r.cx = ovi.output_width;
		r.cy = ovi.output_height;
		r.sizeSource = EncoderShapeSource::Canvas;
	}

	r.divisor = EncoderShapeFrameRateDivisor(ovi, shape);
	if (shape.namesFps()) {
		r.fpsNum = shape.fpsNum;
		r.fpsDen = shape.fpsDen > 0 ? shape.fpsDen : 1;
		r.rateSource = EncoderShapeSource::Def;
	} else if (ovi.fps_num && ovi.fps_den) {
		/* The session's rate, kept as a pair: 60000/1001 is 59.94, and a division to a double first
		 * would print 60. Nothing divides it here - only a definition that names a frame rate does. */
		r.fpsNum = ovi.fps_num;
		r.fpsDen = ovi.fps_den;
		r.rateSource = EncoderShapeSource::Canvas;
	}
	return r;
}

EncoderShapeHeadroomPair EncoderShapeResizeHeadroomPair(const EncoderDef *def, bool armed)
{
	EncoderShapeHeadroomPair pair;

	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return pair; /* no mix yet: nothing composites, so there is no picture to reserve for */

	/* The two pictures this encoder may run, resolved by the one arithmetic that decides every other shape
	 * question: the picture the encoder is created on, and the one its resolution override can switch it to.
	 *
	 * Only the first of those may fall back to the frame the pipeline produces. The override half is a picture
	 * only when ITS OWN row names one: LiveShapeArmedForDef refuses a tick that claims nothing, so an override
	 * that names no size is not a state this track can ever run - and resolving it anyway asked
	 * resolveEncoderShape for its "nothing named" answer, which is the SESSION's output resolution. That is the
	 * defect the user reported on 2026-12-13: "it is different for each video track. A 1080p track without an
	 * enabled resolution override would default to a maximum encode buffer of 1920x1080, a 720p track would
	 * have 1280x720 and so on" - every track without an override was being sized against the canvas instead of
	 * against itself, and the row displayed the wrong number to match.
	 *
	 * So: no size claim, no second picture, and the maximum is the track's own resolution - which is also what
	 * NVENC does with nothing reserved (plugins/obs-nvenc/nvenc.c: initialize_params sets maxEncodeWidth/Height
	 * to the encode size when the pair is absent). The plain path attaches such an encoder to the main video
	 * (AdvancedOutput). With no definition there is one half rather than two, and the answer is the frame the
	 * profile's encoder is created on: nothing can switch it to a bigger picture. */
	const EncoderShapeRequest normal = def ? EncoderShapeRequest::fromDef(*def) : EncoderShapeRequest{};
	const EncoderShapeRequest live = def ? EncoderShapeRequest::fromLiveDef(*def) : EncoderShapeRequest{};
	/* "Does this track have an override picture" is the same question the buttons, the card row and the create
	 * path ask, read from the same two answers: the tick (liveShapeArmed) and a size named as a PAIR - a
	 * half-named size claims nothing (EncoderDef::liveShapeClaim says why), and a frame-rate-only override
	 * switches the rate, not the picture. */
	const bool overrideIsAPicture = def && def->liveShapeArmed() && live.namesSize();
	const EncoderShapeResolved now = resolveEncoderShape((armed && overrideIsAPicture) ? live : normal, ovi);

	pair.startW = now.cx;
	pair.startH = now.cy;
	if (armed) {
		/* Running the override: the picture it can be switched back to is the normal half, which exists
		 * whether or not it names a size of its own (that one is the create picture). */
		const EncoderShapeResolved other = resolveEncoderShape(normal, ovi);
		pair.otherW = other.cx;
		pair.otherH = other.cy;
	} else if (overrideIsAPicture) {
		const EncoderShapeResolved other = resolveEncoderShape(live, ovi);
		pair.otherW = other.cx;
		pair.otherH = other.cy;
	} else {
		/* One picture for the whole session, so the "other half" of the pair is that picture and the maximum
		 * below is the track's own resolution. */
		pair.otherW = now.cx;
		pair.otherH = now.cy;
	}
	pair.width = now.cx > pair.otherW ? now.cx : pair.otherW;
	pair.height = now.cy > pair.otherH ? now.cy : pair.otherH;
	return pair;
}

QSize EncoderShapeResizeHeadroomFloor(const EncoderDef *def)
{
	/* The track's own maximum: the larger of its configured resolution and its resolution override, which is
	 * what the create path reserves and what the plugin defaults to when nothing is reserved. Which half a
	 * session happens to run cannot move it, and a settings page is not the session: the box shows the same
	 * pair whichever way the live switch sits. This calls the writer's arithmetic rather than restating it -
	 * AGENTS 9.14, and the reason the number on the row is the number the create path reserves rather than a
	 * second opinion about the canvas. */
	const EncoderShapeHeadroomPair pair = EncoderShapeResizeHeadroomPair(def, false);
	return QSize(static_cast<int>(pair.width), static_cast<int>(pair.height));
}

void EncoderShapeWriteResizeHeadroom(obs_data_t *settings, const EncoderDef &def, bool armed)
{
	if (!settings)
		return;
	/* The keys belong to one plugin: obs-nvenc sizes its session at init and reads exactly these two names
	 * (nvenc-properties.c). Any other encoder would only carry values it never looks at. */
	if (def.type.rfind("obs_nvenc", 0) != 0)
		return;
	/* No claim, no switch, no reason to reserve: a definition that ticks the row and fills nothing is
	 * refused by LiveShapeArmedForDef, so its encoder runs one picture for the whole session. */
	if (!def.liveShapeClaim().has_value())
		return;
	/* A definition may have authored its own headroom - the plugin exposes the two fields for exactly that.
	 * Presence in the settings object is NOT authorship: obs_data_has_user_value answers "the item exists",
	 * and a properties view over a def can land a registered default in there (AGENTS 9.5's read of the same
	 * trap in the profile loader), so only a NON-ZERO value is the def's word; 0 is "OBS decides". */
	const long long authoredW = obs_data_get_int(settings, "max_encode_width");
	const long long authoredH = obs_data_get_int(settings, "max_encode_height");

	/* The pair to reserve, from the one arithmetic the headroom box reads as well (its comment in the header
	 * names why the display and the write may never be two computations). */
	const EncoderShapeHeadroomPair pair = EncoderShapeResizeHeadroomPair(&def, armed);
	uint32_t wider = pair.width;
	uint32_t taller = pair.height;
	/* Growing is the only case that needs buffers: a switch that only shrinks runs inside the session the
	 * encoder already has, and reserving for it would spend VRAM for nothing. A def that authored its own
	 * headroom keeps it untouched in that case too - it is already in the settings the create call takes. */
	if (wider <= pair.startW && taller <= pair.startH)
		return;
	/* And neither word may sit below what the pair needs: a number too small IS the crash this prevents, so
	 * the two sources are maxed, never one chosen over the other. The bound is the plugin's own UI range. */
	if (authoredW > (long long)wider && authoredW <= 16384LL)
		wider = (uint32_t)authoredW;
	if (authoredH > (long long)taller && authoredH <= 16384LL)
		taller = (uint32_t)authoredH;
	if ((long long)wider == authoredW && (long long)taller == authoredH)
		return; /* the def already carries exactly what the pair needs: nothing to add, nothing to say */

	obs_data_set_int(settings, "max_encode_width", wider);
	obs_data_set_int(settings, "max_encode_height", taller);
	/* One line per encoder that asks for headroom: the plugin prints its own "resize headroom:" sentence at
	 * init, and this names the definition and the pair that made the number necessary. */
	blog(LOG_INFO,
	     "encoder def '%s' reserves NVENC resize headroom %ux%u: it starts on %ux%u and the live picture pair "
	     "can switch it to %ux%u - without the headroom the driver has no buffers for the bigger half",
	     def.id.c_str(), wider, taller, pair.startW, pair.startH, pair.otherW, pair.otherH);
}

EncoderShapeApplied ApplyEncoderShapeSize(obs_encoder_t *encoder, const EncoderShapeRequest &shape,
					  const struct obs_video_info &ovi)
{
	/* One arithmetic with the surface that shows these numbers (resolveEncoderShape). An encoder that
	 * ends at the pipeline's own frame is still given 0/0: naming that size by hand would put a GPU
	 * scaling pass in front of an encode that never asked for one. */
	const EncoderShapeResolved resolved = resolveEncoderShape(shape, ovi);
	EncoderShapeApplied applied;
	applied.cx = resolved.scaled() ? resolved.cx : 0;
	applied.cy = resolved.scaled() ? resolved.cy : 0;

	/* The scaler only matters when a size was named: an encoder that takes the pipeline's frame runs no
	 * scaling pass at all, so a definition's silence stays silence and libobs' own default is left in
	 * place rather than pinned to whichever filter a hidden combo once held. */
	obs_scale_type scale = OBS_SCALE_BICUBIC;
	bool scaleNamed = false;
	if (shape.scaleType.size()) {
		if (const NamedEnum *e =
			    named(scale_types, sizeof(scale_types) / sizeof(scale_types[0]), shape.scaleType)) {
			scale = (obs_scale_type)e->value;
			scaleNamed = true;
		}
	}

	if (applied.cx && applied.cy && (applied.cx > ovi.base_width || applied.cy > ovi.base_height))
		blog(LOG_WARNING,
		     "encoder '%s' names %ux%u, above the canvas %ux%u - OBS encodes from the canvas and keeps the size as named",
		     obs_encoder_get_name(encoder), applied.cx, applied.cy, ovi.base_width, ovi.base_height);

	obs_encoder_set_scaled_size(encoder, applied.cx, applied.cy);
	if (scaleNamed)
		obs_encoder_set_gpu_scale_type(encoder, scale);

	/* The plugin writes its VUI from its OWN settings, not from the preferred_* values this block sets:
	 * obs-x264.c, obs-x265 and obs-nvenc all read color_format/color_space/color_range, and libobs'
	 * apply_encoder_color_settings re-publishes preferred_* from those same keys when the encoder's context
	 * is created - which happens when the recording starts, AFTER this function, so a preference written only
	 * here is overwritten by the plugin's own default. Measured 2026-12-05: a definition naming
	 * VIDEO_RANGE_FULL over a [Video] ColorRange=Partial canvas produced color_range=tv in BOTH the SPS VUI
	 * and the container - the shape reached nothing, and nothing said so (AGENTS 9.14: a number the user
	 * edits is a promise, and a silent clamp teaches the user the number is decorative). So the shape is
	 * written as settings too; the preferred_* calls stay, because they are what the mix-acquire decision and
	 * this fork's container writers read. */
	obs_data_t *shape_settings = obs_data_create();
	if (shape.format.size()) {
		/* Accept the shape's VIDEO_FORMAT_* spelling and the bare one ("GBRA"): a provider
		 * document, a hand-written encoders.json and the card can each carry either, and a name
		 * that matched nothing here used to be dropped without a word - which is how a definition
		 * that asked for the identity-RGB encode produced a bt.709 4:2:0 stream that read as a
		 * tagging bug. Only a name the table matched is ever written downstream. */
		const NamedEnum *e =
			named(video_formats, sizeof(video_formats) / sizeof(video_formats[0]), shape.format);
		if (!e && shape.format.rfind("VIDEO_FORMAT_", 0) != 0) {
			const std::string prefixed = "VIDEO_FORMAT_" + shape.format;
			e = named(video_formats, sizeof(video_formats) / sizeof(video_formats[0]), prefixed);
		}
		if (e) {
			obs_encoder_set_preferred_video_format(encoder, (video_format)e->value);
			/* The settings key wants the short spelling the encoder's own property list offers
			 * ("P010", not "VIDEO_FORMAT_P010") - libobs' color_format_entries. Written only on a
			 * match, so an unmatched name cannot also silence the warning libobs raises for it. */
			const char *short_name = strrchr(e->name, '_');
			obs_data_set_string(shape_settings, "color_format", short_name ? short_name + 1 : e->name);
		} else {
			blog(LOG_WARNING,
			     "encoder '%s': the definition names format '%s', which is no format this build knows - "
			     "keeping the delivery format the encoder chose",
			     obs_encoder_get_name(encoder), shape.format.c_str());
		}
	}
	if (shape.colorspace.size()) {
		/* Both the preference and the setting are written only on a MATCH. Writing
		 * value_or(DEFAULT) on a miss recorded "the user chose Default" as an explicit
		 * user value, and plugins that read the key raw (obs-x265's read_color_settings feeds
		 * color_space straight into its VUI) then took 0 over their own default - a typo in a
		 * hand-written encoders.json moved the encode instead of being refused. And it was
		 * SILENT: the format branch above has spoken an unmatched name since 2026-12-05, the
		 * two colour siblings never did, so a definition naming range "Full" (a spelling no
		 * table here holds - the vocabulary is VIDEO_RANGE_FULL, as t76 writes) produced the
		 * video mode's range and no line anywhere said the request had been dropped.
		 * Measured 2026-12-06 by this fork's own tint harness. AGENTS 9.14: a request that
		 * cannot be honoured is spoken, on the surface that could not honour it - and the
		 * sentence names the spellings that would have worked. */
		const NamedEnum *e =
			named(color_spaces, sizeof(color_spaces) / sizeof(color_spaces[0]), shape.colorspace);
		if (e) {
			obs_encoder_set_preferred_color_space(encoder, (video_colorspace)e->value);
			obs_data_set_int(shape_settings, "color_space", (long long)e->value);
		} else {
			blog(LOG_WARNING,
			     "encoder '%s': the definition names colorspace '%s', which is no colour space this build "
			     "knows - keeping the video mode's matrix (the spellings are VIDEO_CS_DEFAULT, VIDEO_CS_601, "
			     "VIDEO_CS_709, VIDEO_CS_SRGB, VIDEO_CS_2100_PQ, VIDEO_CS_2100_HLG)",
			     obs_encoder_get_name(encoder), shape.colorspace.c_str());
		}
	}
	if (shape.range.size()) {
		const NamedEnum *e = named(color_ranges, sizeof(color_ranges) / sizeof(color_ranges[0]), shape.range);
		if (e) {
			obs_encoder_set_preferred_range(encoder, (video_range_type)e->value);
			obs_data_set_int(shape_settings, "color_range", (long long)e->value);
		} else {
			blog(LOG_WARNING,
			     "encoder '%s': the definition names range '%s', which is no colour range this build knows - "
			     "keeping the video mode's range (the spellings are VIDEO_RANGE_DEFAULT, VIDEO_RANGE_PARTIAL, "
			     "VIDEO_RANGE_FULL)",
			     obs_encoder_get_name(encoder), shape.range.c_str());
		}
	}

	/* The phrase for the log: the size and the scaler the encoder will produce. A run's shape is read
	 * from its log after the fact, so the card's number and the wire's number have to be comparable
	 * without opening the code that made them. */
	/* One update with everything the shape named. Done here rather than per key so an encoder sees its
	 * colour as one change (a plugin that re-configures on a colour change costs one re-open, not three), and
	 * before the log sentence below so what the log prints is what the encoder was actually given. */
	obs_encoder_update(encoder, shape_settings);
	obs_data_release(shape_settings);

	const char *scale_name = named_to_string(scale_types, sizeof(scale_types) / sizeof(scale_types[0]), (int)scale);
	char line[256];
	if (shape.namesSize() && shape.namesFps())
		snprintf(line, sizeof(line), "%ux%u at %g fps, %s", applied.cx, applied.cy,
			 (double)shape.fpsNum / (double)shape.fpsDen, scale_name);
	else if (shape.namesSize())
		snprintf(line, sizeof(line), "%ux%u, %s", applied.cx, applied.cy, scale_name);
	else if (applied.cx && applied.cy)
		snprintf(line, sizeof(line), "%ux%u, %s (resized from the session's frame)", applied.cx, applied.cy,
			 scale_name);
	else
		snprintf(line, sizeof(line), "the canvas %ux%u unscaled", ovi.base_width, ovi.base_height);
	applied.description = line;

	return applied;
}

/* How one encode runs: the rate control, the number that control reads, and the codec in the word the user
 * reads. Every surface that names an encode prints these three, so a rendition cannot be two sentences
 * depending on which pane spells it (AGENTS 9.14's one mechanism per computation). See EncoderPool.hpp. */

namespace {

/* The settings keys a rate control reads its number from, in the order the plugins in this tree spell them.
 * Each name is a key a plugin reads at open, not a name this file invents:
 *   `cqp` - NVENC (`nvenc.c`: `obs_data_get_int(settings, "cqp")`), AMD (`texture-amf.cpp`, default 20),
 *           QSV (`obs-qsv11.c`, default 23; the same key serves CQP and ICQ)
 *   `qp`  - x264's constant-qp key, for a definition written by an older profile
 *   `crf` - x264's CRF (`obs-x264.c`: `obs_data_set_default_int(settings, "crf", 17)`)
 *   `iq`  - x264's IQ
 *   `quality` - Apple's VT quality control
 *   `targets` - SVT-AV1's QP list (an array: no number is printed for it, see the loop)
 *   `bitrate` - every bitrate-driven control of every encoder here (CBR, VBR, VBR_LAT, QVBR, HQVBR, HQCBR,
 *           CQVBR, ABR, the LA_* look-ahead controls)
 * A control that reads no number at all (NVENC's lossless) gets the empty list, so a row stops at the word
 * instead of printing a bitrate the encoder ignores. */
const char *const *rateControlValueKeys(const std::string &control)
{
	static const char *const cqp[] = {"cqp", "qp", "constqp", "bitrate", nullptr};
	static const char *const crf[] = {"crf", "bitrate", nullptr};
	static const char *const iq[] = {"iq", "bitrate", nullptr};
	static const char *const quality[] = {"quality", "bitrate", nullptr};
	static const char *const targets[] = {"targets", "bitrate", nullptr};
	static const char *const bitrate[] = {"bitrate", nullptr};
	static const char *const none[] = {nullptr};

	if (control == "CQP" || control == "CONSTQP" || control == "ICQ" || control == "LA_ICQ")
		return cqp;
	if (control == "CRF")
		return crf;
	if (control == "IQ" || control == "GLOBAL_QUALITY_VBR")
		return iq;
	if (control == "QUALITY" || control == "CONSTANT")
		return quality;
	if (control == "QP_LIST" || control == "AV1_QP")
		return targets;
	if (control == "LOSSLESS")
		return none;
	return bitrate;
}

/* The control in the word the plugin's own list shows it in. The stored string is the value, and three of
 * them are not words: obs-x264.c labels its "ABRCustom" value "ABR (Custom)", AMD's "ABR" stores
 * "ABR_GOV", and NVENC's lossless mode stores the lowercase "lossless". */
std::string rateControlWord(const std::string &token)
{
	if (token.empty())
		return std::string();
	if (token == "ABRCustom")
		return "ABR (Custom)";
	if (token == "ABR_GOV")
		return "ABR";
	if (token == "lossless")
		return "Lossless";
	return token;
}

std::string settingsString(const nlohmann::ordered_json &settings, const char *key)
{
	if (settings.is_object() && settings.contains(key) && settings[key].is_string())
		return settings[key].get<std::string>();
	return std::string();
}

bool settingsInt(const nlohmann::ordered_json &settings, const char *key, long long *out)
{
	if (settings.is_object() && settings.contains(key) && settings[key].is_number()) {
		*out = settings[key].get<long long>();
		return true;
	}
	return false;
}

} /* namespace */

/* What one encode can put on the wire, and what the row that names it prints. */

namespace {

/* The controls whose plugin reads a ceiling key, in the plugins' own spellings:
 *   VBR family - `VBR`, `VBR_LAT`, `LA_VBR`, `QVBR`, `CQVBR`, `MVBR`, `GLOBAL_QUALITY_VBR`. NVENC shows its
 *     `max_bitrate` field **only** under VBR (`obs-ffmpeg-nvenc.c: rate_control_modified`), and QSV drives
 *     `abr_ceiling_kbps = max(max_bitrate, target)` (obs-qsv11.c) - the same maximum this returns.
 *   ABR family - `ABR`, `ABRCustom` (obs-x264.c's governed VBV ceiling), `ABR_GOV` (texture-amf.cpp's
 *     governor ceiling, handed as `obs_data_get_int(settings, "max_bitrate")`).
 * Apple's VT gates its ceiling behind a bool the user ticks, so the `limit_bitrate` flag answers for it
 * (encoder.c passes `rc_max_bitrate` only when `limit_bitrate` is on).
 *
 * CBR ignores the key - the plugin drives the rate at the target - and a pure-quality control (CRF, CQP,
 * Quality, Lossless) has no rate to cap, so a ceiling field left over from an older rate control cannot
 * inflate the number under those. */
bool controlHonoursCeiling(const std::string &control, bool limit_bitrate_on)
{
	if (limit_bitrate_on)
		return true;
	return control.find("VBR") != std::string::npos || control.find("ABR") != std::string::npos;
}

/* The pair the bandwidth arithmetic and the rate text share: the bitrate the encoder is handed, and the peak
 * its control honours (0 when the control ignores a ceiling). The cost line takes the maximum of the two -
 * that is the bandwidth the uplink must carry - and the row that names one encode prints both, because a
 * track whose row says "VBR 9 Mb/s" while the card's cost line counts 30 states two numbers for one encode
 * in the same dialog. */
struct UploadBitrates {
	long long target = 0;
	long long ceiling = 0;
};

/* The arithmetic, behind the two flavours this tree stores encoder settings in: the pool's nlohmann object
 * and a libobs `obs_data`. One rule, two readers (AGENTS 9.14's one mechanism per computation). */
UploadBitrates uploadBitratePair(const std::string &type, const std::function<long long(const char *)> &number,
				 const std::function<bool(const char *)> &flag,
				 const std::function<std::string(const char *)> &text)
{
	/* The plugin's own defaults answer a settings object that names nothing: the data the encoder is
	 * opened with is the only source that cannot drift from it, and it is what
	 * `EncoderRateControlPhraseFor` reads for the same reason. */
	OBSDataAutoRelease defaults = obs_encoder_defaults(type.c_str());

	std::string control = text("rate_control");
	if (control.empty() && defaults)
		control = obs_data_get_string(defaults, "rate_control");

	/* The target: the bitrate the encoder is handed. A quality control hides the field in some plugins
	 * and keeps the value as its VBV target (obs-ffmpeg-nvenc.c sets `rc_max_rate` from `bitrate` under
	 * CQP), so the key is read whatever the control is. `target_kbps` is the twin the AMD governor's
	 * settings use; an audio track's settings carry a plain `bitrate` and no control at all. */
	long long target = number("bitrate");
	if (target <= 0)
		target = number("target_kbps");
	if (target <= 0 && defaults)
		target = obs_data_get_int(defaults, "bitrate");
	if (target < 0)
		target = 0;

	long long ceiling = 0;
	if (controlHonoursCeiling(control, flag("limit_bitrate"))) {
		/* The two spellings of the peak in this tree's plugins: `max_bitrate` (NVENC, QSV,
		 * x264/x265's governed ABR, AMD, Apple's VT) and `maxrate` (obs-ffmpeg-vaapi.c). */
		for (const char *key : {"max_bitrate", "maxrate"}) {
			const long long value = number(key);
			if (value > ceiling)
				ceiling = value;
		}
	}

	return UploadBitrates{target, ceiling};
}

/* The pool's settings flavour of the pair. */
UploadBitrates pairFromSettings(const nlohmann::ordered_json &settings, const std::string &type)
{
	return uploadBitratePair(
		type,
		[&](const char *key) -> long long {
			long long value = 0;
			return settingsInt(settings, key, &value) && value > 0 ? value : 0;
		},
		[&](const char *key) -> bool {
			return settings.is_object() && settings.contains(key) && settings[key].is_boolean() &&
			       settings[key].get<bool>();
		},
		[&](const char *key) -> std::string { return settingsString(settings, key); });
}

/* A data rate split into its number and the unit `EncoderDataRateText` prints, so a pair of them can share
 * the unit: the words for a VBR rendition with a ceiling are "9/30 Mb/s", and joining two printed texts gives
 * "9 Mb/s/30 Mb/s". The number is never rounded, as in the single form. */
std::string rateNumberAndUnit(long long kbps, std::string &unit)
{
	if (kbps % 1000 == 0) {
		unit = " Mb/s";
		return std::to_string(kbps / 1000);
	}
	if (kbps >= 1000 && kbps % 100 == 0) {
		char buf[32];
		snprintf(buf, sizeof(buf), "%g", (double)kbps / 1000.0);
		unit = " Mb/s";
		return std::string(buf);
	}
	unit = " kb/s";
	return std::to_string(kbps);
}

/* The target and the ceiling in one phrase: one unit where both print in the same one, which is every case
 * of a ladder rendition with a ceiling; the two full texts where they do not (a 900 kb/s target under a
 * 1.2 Mb/s ceiling), so the reader never converts a number in their head. */
std::string ratePairText(long long target, long long ceiling)
{
	std::string targetUnit;
	std::string ceilingUnit;
	const std::string targetText = rateNumberAndUnit(target, targetUnit);
	const std::string ceilingText = rateNumberAndUnit(ceiling, ceilingUnit);
	if (targetUnit == ceilingUnit)
		return targetText + "/" + ceilingText + targetUnit;
	return EncoderDataRateText(target) + " / " + EncoderDataRateText(ceiling);
}

} /* namespace */

/* A data rate in the streaming tab's one style: 9000 kb/s is "9 Mb/s", 7500 is "7.5 Mb/s", 500 is
 * "500 kb/s". The number is never rounded, so what a row prints is the kb/s the encoder was handed. */
std::string EncoderDataRateText(long long kbps)
{
	if (kbps <= 0)
		return std::string();

	char buf[48];
	if (kbps % 1000 == 0)
		snprintf(buf, sizeof(buf), "%lld Mb/s", kbps / 1000);
	else if (kbps >= 1000 && kbps % 100 == 0)
		snprintf(buf, sizeof(buf), "%g Mb/s", (double)kbps / 1000.0);
	else
		snprintf(buf, sizeof(buf), "%lld kb/s", kbps);
	return std::string(buf);
}

EncoderRateControlPhrase EncoderRateControlPhraseFor(const std::string &type, const nlohmann::ordered_json &settings)
{
	EncoderRateControlPhrase phrase;

	/* The plugin's defaults answer both halves when the definition does not: a def that names no
	 * `rate_control` runs under the control the plugin sets as its default (x264: CRF, QSV: ICQ,
	 * NVENC/AMD: CBR), and a def that names the control and not its number gets the number the encoder is
	 * opened with. `obs_encoder_defaults` is the data the plugin itself is handed, which is the only
	 * source that cannot drift from it. */
	OBSDataAutoRelease defaults = obs_encoder_defaults(type.c_str());

	std::string token = settingsString(settings, "rate_control");
	if (token.empty() && defaults)
		token = obs_data_get_string(defaults, "rate_control");
	phrase.control = rateControlWord(token);
	if (phrase.control.empty())
		return phrase;

	for (const char *const *key = rateControlValueKeys(token); *key != nullptr; key++) {
		long long value = 0;
		if (!settingsInt(settings, *key, &value) && defaults)
			value = obs_data_get_int(defaults, *key);
		if (value <= 0)
			continue;
		if (strcmp(*key, "bitrate") == 0) {
			/* A data rate for the bitrate-driven controls, the bare number for a quality level:
			 * "9 Mb/s" and "20" are not the same kind of quantity and are not read the same way.
			 *
			 * And the rate a variable-bitrate encode can REACH, beside the one it aims at: a track
			 * row that printed "VBR 9 Mb/s" for an encode capped at 30 Mb/s stated the average while
			 * the card's cost line named the peak (the request of 2026-12-01, on the card whose
			 * definition sets max_bitrate 30000 - "I want VBR 9/30 Mb/s"), and one encode cannot
			 * carry two numbers in the same dialog. A control that ignores its ceiling key prints one
			 * number, because that is the rate it uploads at. */
			const UploadBitrates rates = pairFromSettings(settings, type);
			phrase.value = rates.ceiling > value ? ratePairText(value, rates.ceiling)
							     : EncoderDataRateText(value);
		} else {
			phrase.value = std::to_string(value);
		}
		break;
	}

	return phrase;
}

std::string EncoderCodecShortName(const std::string &type)
{
	const char *name = obs_encoder_get_display_name(type.c_str());
	std::string word = (name && *name) ? std::string(name) : type;

	/* The vendor prefix is the only part cut, and only NVIDIA spells its encoders with one: the request
	 * of 2026-11-30 is "drop the NVIDIA from the encoder because it is to long", and the row that carries
	 * a destination, a rendition, a codec, a control and a number has no room for a brand. AMD's and
	 * QuickSync's names have no brand word that can go without losing the codec ("AMD HW H.265 (HEVC)"
	 * without "AMD " is "HW H.265 (HEVC)"), so this is a prefix rule, not a vendor policy. The plugin id
	 * stays one tooltip and one log line away, as it is today.
	 *
	 * The same two cuts `EncoderShapeCodecWord` makes for a name the page derives (OBSBasicSettings_-
	 * EncoderPool.cpp): the brand, and the "(new)" marker that tells two plugins apart in a codec list and
	 * says nothing about a definition. */
	static constexpr std::string_view vendor = "NVIDIA ";
	if (word.size() > vendor.size() && word.compare(0, vendor.size(), vendor.data()) == 0)
		word.erase(0, vendor.size());
	static constexpr std::string_view newMark = " (new)";
	if (word.size() > newMark.size() &&
	    word.compare(word.size() - newMark.size(), newMark.size(), newMark.data()) == 0)
		word.erase(word.size() - newMark.size());

	return word;
}

/* The peak one encode can put on the wire, in the tree's two settings flavours. */

namespace {

/* The obs_data flavour of the pair, so the tree's two settings flavours share one arithmetic. */
UploadBitrates pairFromObsData(const std::string &type, obs_data_t *settings)
{
	return uploadBitratePair(
		type,
		[&](const char *key) -> long long {
			if (!settings)
				return 0;
			const long long value = obs_data_get_int(settings, key);
			return value > 0 ? value : 0;
		},
		[&](const char *key) -> bool { return settings && obs_data_get_bool(settings, key); },
		[&](const char *key) -> std::string {
			if (!settings)
				return std::string();
			const char *value = obs_data_get_string(settings, key);
			return value ? std::string(value) : std::string();
		});
}

} /* namespace */

long long EncoderUploadBitrateKbps(const std::string &type, const nlohmann::ordered_json &settings)
{
	const UploadBitrates rates = pairFromSettings(settings, type);
	return rates.target > rates.ceiling ? rates.target : rates.ceiling;
}

long long EncoderUploadBitrateKbps(const std::string &type, obs_data_t *settings)
{
	const UploadBitrates rates = pairFromObsData(type, settings);
	return rates.target > rates.ceiling ? rates.target : rates.ceiling;
}
