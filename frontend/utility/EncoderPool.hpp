#pragma once

#include <obs.h>
#include <obs.hpp>

#include <util/config-file.h> /* config_t and config_get_int: read the interval from a profile's config */

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <QSize> /* the headroom floor a settings row displays is a size; the box builds its words from it */

/* The live picture override, in the shape the compose step and the pool's key read it: a picture claim and
 * nothing else. The codec, the colour trio and every quality knob stay the definition's own - the override
 * is what the row's shape does not get to decide (see EncoderDef::liveShapeOverride).
 *
 * Four fields, and they are the three controls the app already treats as one row: the advanced output's
 * Rescale Output row is the filter, the size and the rate, and the override duplicates **that** row, so it
 * carries the scaler too. The scaler is not decoration - a rendition's sharing identity reads it (AGENTS 9.16: a
 * def that supplies no scaler leaves two cards' identical renditions encoding twice, measured 2026-11-29),
 * so a row that could not name one could silently break the share it sits on. */
struct LiveShapeClaim {
	uint32_t width = 0;
	uint32_t height = 0;
	int fpsNum = 0;
	int fpsDen = 1;
	std::string scaleType; /* "OBS_SCALE_*"; empty = the definition's own filter stays in force */
};

/* Reduce a frame-rate pair to lowest terms, in place; a pair that names no rate is left alone.
 *
 * A rendition is a RATE, not a fraction, and the provider writes the same rate two ways. Measured 2026-12-19 on
 * the `twitch_TEB_test_account` profile: card `twitch`'s 360p30 row arrived as `{"numerator":60,
 * "denominator":2}` and card `twitch_2`'s as `{"numerator":30,"denominator":1}` - both display as `360p30`,
 * because the row's label reduces, while every comparison that keys a rendition read the raw pair. The second
 * fetch therefore matched neither tier and minted a twin definition (`1 new` in the staging line), which
 * costs two things at once: the card stops reporting the rendition as shared, and `rendition_identity` -
 * which also wrote the raw pair - gives the pool two keys for one bitstream, so the adapter burns a second
 * encoder session for the same picture (AGENTS 9.16's silently-unshared shape, reached through the rate).
 *
 * Every surface that compares or keys a frame rate reduces through here - the def match tiers, the share
 * key and the pool's rendition identity - so one rate cannot be two renditions depending on who wrote the
 * fraction (AGENTS 9.14: one mechanism per computation). */
void ReduceFrameRatePair(int &num, int &den);

/* One entry of the profile's encoder definition pool (encoders.json).
 *
 * An encode is defined exactly once, in one place: the def carries the encoder plugin id and the
 * settings object **verbatim** - the bytes are read and written with nlohmann and never normalised,
 * so a key no OBS code reads (`qvbr_quality`, `x264opts`, ...) survives a save. `raw` keeps the whole
 * entry as stored; that is what a save writes back, which is what makes unknown-key survival true
 * instead of aspirational. The pool never owns a live encoder object: it is data, and an obs_data is
 * built only at the instant an encoder is created. */
struct EncoderDef {
	std::string id;          /* 128-bit hex, generated once, never derived from the label, never renumbered */
	std::string label;       /* editable display name; renaming it touches no other file */
	std::string kind;        /* "video" | "audio": the wire has two slot lists, a def is never both */
	std::string type;        /* the encoder plugin id, first argument of obs_*_encoder_create() - GoLive's
			 * "type" (video) and "codec" (audio), kept as one name in the pool */
	std::string origin;      /* "user" | "profile" | "provider:<id>" | "recording": the editing rules and
			 * the archive that is its truth */
	std::string providerRow; /* the ladder row it came from, e.g. "720p30"; binds a provider def to its
			 * row inside provider_<id>.json */

	/* A ladder override: the settings chosen here for a provider rendition, matched on codec, size and
	 * frame rate, that outrank what the GoLive API answers for the same rendition on the cards picked.
	 *
	 * WHY A MODE AND NOT A TICK. Encoder sharing keys on the bitstream identity of a rendition and leaves
	 * preset, bitrate and the other quality knobs out of it on purpose (the user's call of 2026-11-24:
	 * 15 encodes over 11 identities down to 7 sessions), so an override that names quality knobs is a
	 * bitstream one shared encode cannot carry for every consumer. The two honest answers are
	 * per-destination fidelity and sharing, and the user asked to be asked, per definition:
	 *   "dedicated" - the override joins the rendition's sharing identity: every destination whose override
	 *               differs encodes a session of its own. The settings always reach the wire, and each
	 *               distinct override costs an adapter session - the card states it.
	 *   "shared"    - the override applies where the destination **creates** the encode; a destination
	 *               that joins a rendition an earlier connection made uploads on that encode's settings, and
	 *               the card says so out loud instead of pretending the number was honoured
	 *               (AGENTS 9.14: a request that cannot be honoured is spoken).
	 * Empty or "none" is not an override: the provider's settings encode, and the next fetch replaces
	 * the definition while no track slot names it (AGENTS 9.11). */
	std::string ladderOverride;
	/* The cards this override applies to. Empty means the card whose ladder produced it - read out of
	 * `origin` ("provider:<id>") - which is the state the fetch leaves a def in and what ticking
	 * nothing on the pane keeps. A destination that names no ladder row of its own can be listed: the
	 * match is by codec, size and frame rate, so a rendition that never arrives overrides nothing. */
	std::vector<std::string> overrideDestinations;

	/* The **other** cards whose provider ladder runs this definition.
	 *
	 * WHY THIS EXISTS AND `override_destinations` DOES NOT COVER IT. A fetch does not mint one definition per
	 * card: `StageLadderRenditions` lands a rendition on a definition that already exists whenever the picture
	 * agrees (its `exact` and `sameShape` tiers), and such a definition keeps the `origin` of the card that
	 * first created it. The card that reuses it therefore names a definition the model says belongs to someone
	 * else - and `ladderOverrides(cardId)` builds a card's rules from `isLadderMirrorOf` / `overridesCard`,
	 * both of which read `origin` and `override_destinations`. Neither list contains the reusing card, so it
	 * gets **no rule**, and `apply_ladder_override` leaves its rendition on the provider's bytes while the card's own
	 * line - built through `MultitrackVideoShareKeyForDef`, which reads the definition - promises the
	 * definition's codec, settings, scaler and colour. Measured 2026-12-19 on the review profile: two cards'
	 * identical 360p30 rows, one definition, **two** encoder sessions, because the provider sends
	 * `gpu_scale_type` per card (BICUBIC on one row, the definition's INTEGER_AREA on the other) and only the
	 * owning card was handed the definition's value.
	 *
	 * The field is the reuse made durable, and it is the answer to one question only: **which cards' renditions is
	 * this definition?** One definition, one bitstream, on every one of them (AGENTS 9.16).
	 *
	 * WHY NOT MERGE IT INTO `override_destinations`. That list is the person's choice, edited on the
	 * definitions pane, and it outranks the provider for rows the card never fetched; this list is a fact the
	 * fetch derives and replaces wholesale on every answer (§9.5's "a fetch answers the list" rule, the same
	 * one EncoderRefs::renditions follows). Two writers with opposite lifetimes in one vector is how a re-fetch
	 * eats a hand-picked card list. */
	std::vector<std::string> ladderCards;

	bool overrides() const { return !ladderOverride.empty() && ladderOverride != "none"; }
	bool overridesDedicated() const { return overrides() && ladderOverride == "dedicated"; }

	/* The live picture override is a video def's claim on the running encode: an audio def has no picture
	 * to claim, and a tick on one would be a field whose value reaches no consumer (AGENTS 9.14). */
	bool liveShapeArmed() const { return liveShapeOverride && kind == "video"; }
	/* The one place the override becomes a value the session and the pool's key read, so the "is it set?"
	 * test is asked once instead of at every consumer: nullopt when the def is not a video def, is not
	 * armed, or arms without claiming a single field (a tick with all three combos left blank runs the
	 * row's own picture, and the row says so rather than pretending a claim was made). */
	std::optional<LiveShapeClaim> liveShapeClaim() const;
	/* The one question the session asks per rendition per destination. */
	bool overridesCard(std::string_view cardId) const;
	/* The definition this card's own ladder fetch staged: origin "provider:<cardId>", a row name of its
	 * own, and no override mode chosen. That is not "the provider's numbers, untouchable" - it is the
	 * **editable form of one provider rendition**, and it is the only surface in the app where the rate
	 * control, the bitrate and the ceiling of a ladder row can be typed at all. A field whose widget
	 * exists and whose value reaches no consumer is the shape AGENTS 9.14 forbids, so this def is what
	 * that rendition's encoder is built with on this card: `EncoderPool::ladderOverrides` hands it to
	 * the session as a **mirror** rule, and `MultitrackVideoLadderUploadCost` prices the row with it, so
	 * the encode, the card's cost line and the page total read one value.
	 *
	 * A mirror carries no sharing tag (see `LadderOverrideRule::mirror`): an unedited mirror merges
	 * byte-identical settings into its row, so the rendition's identity - and the sharing across cards -
	 * stays exactly what it was before this rule existed. */
	bool isLadderMirrorOf(std::string_view cardId) const;
	/* Does this definition describe one of this card's ladder renditions - by the card that produced it (`origin`
	 * "provider:<cardId>") or by a later fetch that landed another card's rendition on it (`ladderCards`)? The one
	 * question the two qualification tests share, so a definition cannot be this card's row for the encode and
	 * somebody else's for the badge. Origin alone is not enough after a reuse, which is what `ladderCards`
	 * exists to carry. */
	bool namesLadderCard(std::string_view cardId) const;
	/* The same fact without the card: is this definition **some** rendition of a fetched ladder. A surface that
	 * shows one definition and not a destination (the encoder-definitions pane) cannot name the card to ask
	 * with, and it still has to know that the three shape fields in front of the user are a match guard and
	 * not a picture choice - the guard is what `ladder_override_for` reads, and a def that lost it stops
	 * overriding its row while looking untouched. */
	bool isProviderMirror() const;

	/* The GoLive shape fields - siblings of settings in the endpoint's VideoEncoderConfiguration. Zero /
	 * empty means "not set": an encoder built from such a def takes its shape from the session, exactly as
	 * a def without these keys does today. A response dropped into encoders.json carries them verbatim. */
	uint32_t width = 0;       /* target encode width (video) */
	uint32_t height = 0;      /* target encode height (video) */
	int framerateNum = 0;     /* target frame rate numerator (video); 0 = not set */
	int framerateDen = 1;     /* target frame rate denominator (video) */
	std::string gpuScaleType; /* "OBS_SCALE_*" (video); empty = not set */
	std::string colorspace;   /* "VIDEO_CS_*" (video); empty = not set */
	std::string range;        /* "VIDEO_RANGE_*" (video); empty = not set */
	std::string format;       /* "VIDEO_FORMAT_*" (video); empty = not set */
	int canvasIndex = 0;      /* index into the session's canvases (video) - GoLive's canvas_index */

	/* The live picture override - a SECOND shape pair, never the normal one edited.
	 *
	 * WHY A SECOND PAIR. The three fields above are the ladder row's **match guard**: `LadderOverrideRule`
	 * carries them, and a definition whose size or rate moved out from under the row it was staged from
	 * matches nothing and silently stops overriding (`ladder_override_for`). If the override of the picture
	 * were the same edit, turning it on would destroy the very rule that makes a shared def shared. So the
	 * Normal half of a row keeps the def's shape (and the match guard with it) and this half carries the
	 * picture the user wants to run - both visible side by side, which is the comparison the row exists for.
	 *
	 * WHY PER DEFINITION AND NOT PER CARD. The encode is the thing that runs a picture: one encoder object,
	 * one mix, one bitstream (AGENTS 9.16), and every quality knob in this app already lives here - the card
	 * picks a definition and the size follows it. A per-card picture would put the decision in the one place
	 * that cannot keep it: two cards naming one def could not want two pictures on one encode, so the split
	 * is asked for where the def is applied, not hidden behind a card that cannot deliver it.
	 *
	 * A field left at 0 is **not set**, and the row's own value stays in force for that one field: an armed
	 * override of 1080p/60 over a provider row of 720p/30 is legal, and each half of the claim is read on its
	 * own. An armed override is a claim on the running encode, so it changes the pool's rendition key - see
	 * `liveShapeClaim()` and the refusal rules in the plan's *Sharing* section. */
	bool liveShapeOverride = false;
	uint32_t liveShapeWidth = 0;
	uint32_t liveShapeHeight = 0;
	int liveShapeFpsNum = 0; /* 0 = not set; the denominator alone never claims a rate */
	int liveShapeFpsDen = 1;
	std::string liveShapeGpuScaleType; /* "OBS_SCALE_*"; empty = the definition's own filter stays */

	/* The GoLive audio shape fields (AudioEncoderConfiguration). */
	int trackId = -1;      /* audio only: the audio track id it taps - identity, not display */
	uint32_t channels = 0; /* audio only: channel count; 0 = not set */
	bool vod = false;      /* audio only: live vs VOD archive track (pool-specific, not in GoLive) */

	nlohmann::ordered_json settings; /* the object exactly as the plugin receives it - GoLive's "settings" */
	nlohmann::ordered_json raw;      /* the whole entry as stored; unknown keys survive a save through it */
};

/* The per-destination reference file (stream_encoder_<id>.json / recording_encoder_<id>.json):
 * ids only, nothing else. Array position is the wire slot, not a display order. */
struct EncoderRefs {
	bool present = false;
	/* Non-empty when the file exists but cannot be used: unreadable JSON or an unknown version. A
	 * destination with such a file must refuse to start naming the reason - falling back to the
	 * shared encoder would silently change what gets encoded. */
	std::string error;
	std::vector<std::string> video;
	std::vector<std::string> audio;
	/* The defs this card's ladder uploads, in the provider's order - the durable twin of the dialog's
	 * `destinationLadderRenditions`. It is NOT derivable from the defs themselves: a fetch matches a rendition
	 * onto a definition that already exists whenever the shape agrees (StageLadderRenditions' `exact` and
	 * `sameShape` tiers), and such a def keeps the origin of the card that first created it. Measured
	 * 2026-12-19 on the review profile: card b's ladder reuses five of card a's renditions
	 * (1080p60/720p60/480p30/360p30/160p30) and owns only its 1152p60, so an origin filter sees b as a
	 * one-rendition card and a's five shared renditions as unshared. Array position is the provider's rendition
	 * order, not a wire slot - these are never attached by index the way `video` is. */
	std::vector<std::string> renditions;
	/* True when a fetch has ANSWERED the rendition list this session, even with nothing in it. The key on disk
	 * is written whenever this is set, so a provider that stops sending renditions outright (a channel that
	 * moves to server-side transcoding: 6 renditions to 0) clears the list instead of leaving the previous six
	 * behind - and `providerLadderArmsVideoOnDisk`, which reads a non-empty list as proof the card uploads
	 * its ladder, cannot keep a card ladder-armed on a ladder the provider no longer gives (AGENTS 9.5: a
	 * retired thing sweeps its keys). Absent and unset is the plain card's state: no key, nothing new for a
	 * reader that predates it. */
	bool renditionsStaged = false;
};

/* Which reference of a file the pool could not honour, and where it sits - filled by resolve() on its
 * way out, and untouched when the failure was not a missing id (an unreadable pool file, say), which is
 * why `list` starts empty rather than claiming a track.
 *
 * The id alone is the pool's private key: it names no track, no recording and no control, so nobody can
 * act on it at the window. The two lists ARE the wire's positions (AGENTS 9.13), so the list and the
 * index say what the person has to fix, in the words the surfaces already use: "audio track 2". */
struct EncoderRefFault {
	const char *list = ""; /* "video" | "audio", empty when no id was found missing */
	size_t index = 0;      /* 0-based position within that list = the wire slot */
	std::string id;        /* the pool's key - belongs in a log line, never in a dialog */
};

/* One ladder override, in the shape the session consumes it in: the codec the user chose for one provider
 * row, and the settings keys that outrank the provider's for that row on the cards the def names.
 *
 * WHY A SNAPSHOT AND NOT THE POOL. A multitrack prepare runs on a pooled thread (BasicOutputHandler), and the
 * pool belongs to the profile the main thread is standing on - reading it there races a profile switch, which
 * is the same reason the central keyframe interval is captured before the prepare. The rule keeps exactly the
 * fields the session reads, so the pool is never touched off the main thread.
 *
 * `providerRow` is the match key ("1080p60", EncoderPool::providerRowKey), and the shape fields below it are
 * the guard: a definition whose size or rate moved out from under the row matches nothing, and a rendition that
 * is not the row's own must not be overridden by it.
 */
struct LadderOverrideRule {
	std::string defId;
	std::string type;        /* the encoder plugin id the user chose for the row */
	std::string providerRow; /* "1080p60" - the row it matched, and what the log names it by */
	uint32_t width = 0;      /* the def's own shape keys; 0 = not set, so no guard on that field */
	uint32_t height = 0;
	int fpsNum = 0;
	int fpsDen = 1;
	/* The scaler the def imposes, resolved from its "OBS_SCALE_*" text. This is a sharing field, not a
	 * quality knob: the scaler sits in the rendition's identity because one encoder has one mix and one scale
	 * operation, so a `shared` override - whose whole promise is ONE encode for every card that names it
	 * - shares only when the def settles the scaler. Two cards whose provider rows name different
	 * scalers and a def that names none is two encodes, and the create/join line names the scaler in
	 * force so that is readable from a log (AGENTS 9.16, 9.14). */
	std::optional<obs_scale_type> scaleType;
	/* The colour claim the def imposes, resolved from its "VIDEO_FORMAT_*" / "VIDEO_CS_*" /
	 * "VIDEO_RANGE_*" text - the same sharing rule, one step further. The three fields sit in the rendition's
	 * identity, and `create_video_encoder` feeds them to the encoder's preferred format/colour-space/range
	 * (with the NV12/709/Partial fallback), so they decide the bitstream, not its quality: the provider
	 * sends the colour claim per card - measured 2026-11-29, the same 720p row with NV12/709/Partial on one
	 * card and P010 on another - so a `shared` override that names colour turns those rows into ONE encode,
	 * and one that names none leaves two encodes and gives the user no lever at all. The colour trio was the
	 * only component of the key with no lever; this is it (AGENTS 9.16, 9.14). */
	std::optional<video_format> format;
	std::optional<video_colorspace> colorspace;
	std::optional<video_range_type> range;
	/* The picture the card's **live override row** names for this rendition: its size, its rate and its
	 * filter. The plain per-destination path reads the same pair of keys through
	 * `EncoderShapeRequest::fromLiveDef` (AdvancedOutput.cpp's resolver, `res.shapeFromLiveOverride`); this
	 * is the ladder's half of that one rule, and until now the ladder had no half: `apply_ladder_override`
	 * moved the codec, the scaler and the colour trio onto the rendition and left the size and the rate the
	 * provider's, while `ladder_override_for` **refused** a definition whose plain size had moved. Typing a
	 * size for a ladder rendition therefore changed nothing on the wire - and the box that offered it sat
	 * under the definition in the encoder-definitions pane, where the number is a guard (the report of
	 * 2026-12-13: "in the encoder definitions they are there but there I can't define the res override
	 * profile resolution"; AGENTS 9.14 forbids exactly this field).
	 *
	 * WHY THE SECOND KEY FAMILY AND NOT THE FIRST. The definition's plain `width`/`height`/`framerate` are
	 * the ladder row's **match guard** (see the block above this struct): they bind a definition to the rendition
	 * it was staged from, and an override that could move them could re-point a definition at a different
	 * rendition entirely. The live family carries the person's claim without breaking that binding, and it is
	 * armed only by a real claim - `LiveShapeArmedForDef` refuses a tick with an empty row, because a 0x0
	 * claim would reach the encoder as "unscaled" and run the canvas.
	 *
	 * Applied **before the rendition is keyed**, so the rendition identity, the encoder created from that rendition and the
	 * line printed about it all read one value (AGENTS 9.14's one mechanism per computation, 9.16's sharing
	 * identity): an overridden rendition that changes size is a different bitstream and the pool says so. */
	bool liveShape = false;
	uint32_t liveWidth = 0;
	uint32_t liveHeight = 0;
	int liveFpsNum = 0;
	int liveFpsDen = 1;
	std::optional<obs_scale_type> liveScaleType;
	nlohmann::json settings; /* the user's keys, merged over the provider's settings for the row */
	bool dedicated = false;  /* the override joins the sharing identity per destination: its own encode */
	/* The card's own staged definition of this row (EncoderDef::isLadderMirrorOf): the same merge, but
	 * not a choice the user made about sharing. It carries **no** sharing tag, because the tag is the
	 * definition's id and a per-card id in the key would split every rendition of every card into its own
	 * encode (measured: 15 encodes over 11 identities, the report of 2026-11-24). An unedited mirror
	 * merges the provider's own bytes back over its row, so the identity is byte-identical and the
	 * sharing across cards is untouched; an edit of bitrate, rate control or ceiling stays out of the
	 * key, as every quality knob is (§9.16), and an edit of a field that is in the key - the codec, the
	 * size, the rate, the scaler, the colour trio - moves the key by moving the merged row. */
	bool mirror = false;
};

/* The def's scaler name to the enum, through the one table (scale_types) the def card's combo, the plain
 * path's encoder shape and the ladder's rendition identity all read - so a scaler cannot be three things
 * depending on which of them resolved it. nullopt for a name the table does not know: a def that cannot be
 * read is "not set", never a silent default. */
std::optional<obs_scale_type> EncoderShapeScaleType(const std::string &name);

/* The def's colour names to the enums, through the same tables (video_formats, color_spaces, color_ranges)
 * that `ApplyEncoderShapeSize` applies on the plain path: one value per name, whichever path reads it
 * (AGENTS 9.14's one mechanism per computation). nullopt for an unset or unknown name - "not set", which
 * leaves the provider's row value in force, and the create/join line names what runs. */
std::optional<video_format> EncoderShapeVideoFormat(const std::string &name);
std::optional<video_colorspace> EncoderShapeColorSpace(const std::string &name);
std::optional<video_range_type> EncoderShapeColorRange(const std::string &name);

/* The profile's encoder definition pool and the reference files that point into it.
 *
 * Read and written with nlohmann, never through obs_data: obs_data_array_t is an array of objects, so
 * an array of scalar ids cannot survive that round-trip, and verbatim survival is the whole point. */
class EncoderPool {
public:
	static constexpr int version = 1;
	static constexpr const char *fileName = "encoders.json";

	/* 128-bit hex, generated once per def. */
	static std::string newId();

	/* Read encoders.json from the profile dir. A file that is absent leaves the pool empty and usable -
	 * a profile without a pool runs the legacy paths. A file that exists but cannot be parsed, or that
	 * carries an unknown version, makes the pool **unusable**: usable() is false and loadError() names
	 * why. The pool is never treated as empty in that case - a silent empty pool would silently
	 * re-share every destination. */
	void load(const std::filesystem::path &profileDir);
	bool usable() const { return usable_; }
	const std::string &loadError() const { return loadError_; }

	const std::vector<EncoderDef> &defs() const { return defs_; }
	const EncoderDef *find(std::string_view id) const;

	/* "1080p60": the row name a provider ladder gives a rendition, in the one spelling the pool stores in
	 * `provider_row`. The destination page writes it when it stages a ladder row, and the session matches a
	 * rendition against it (MultitrackVideoOutput), so the arithmetic lives here - a rendition must not be two
	 * rows depending on which code spelled its name (AGENTS 9.14: one mechanism per computation). */
	static std::string providerRowKey(uint32_t height, int fpsNum, int fpsDen);

	/* The ladder overrides that apply to one card, as the session consumes them: the video defs this card's
	 * ladder runs, whether the card produced them (`origin`) or a later fetch landed another card's rendition on
	 * them (`ladderCards`), plus the defs whose `ladder_override` names a mode and whose `overridesCard(cardId)`
	 * answers true. The card whose ladder produced a def is inside that answer (EncoderDef::overridesCard), so a
	 * def with no card list overrides its own card and nothing else. Empty is the normal state: no override,
	 * provider settings encode.
	 *
	 * A definition this card's rendition names MUST appear here. The card's own line prices and shares that rendition
	 * through `MultitrackVideoShareKeyForDef`, which reads the definition; if the definition is missing from
	 * this vector, `apply_ladder_override` leaves the rendition on the provider's bytes and the two halves disagree -
	 * the page promises one encode, the adapter gets two (AGENTS 9.14, 9.16).
	 *
	 * `liveShapeChoice` is the session's answer for this destination
	 * (`StreamDestinationRuntime::liveShapeArmed`): a control flipped it while the connection is up, and a
	 * destination started or restarted inside that session keeps the picture the person picked there rather
	 * than the one the definition was written with - the same precedence the plain path's resolver applies
	 * (`LiveShapeArmedForDef(liveShapeChoice, def)`), so one tick cannot mean two things on two paths
	 * (AGENTS 9.14). nullopt is "nobody made one", which leaves the definition's own authorship in force. */
	std::vector<LadderOverrideRule> ladderOverrides(const std::string &cardId,
							std::optional<bool> liveShapeChoice = std::nullopt) const;

	/* Record that one card's ladder runs this definition - the reuse the fetch's `exact` and `sameShape` tiers
	 * perform, made durable so the session hands that card the definition's fields too. True when the list
	 * gained the card; false for a def that is unknown, is not a video rendition def, or already names the card
	 * (including by `origin`, which says it on its own). Staged like everything else: Apply writes it. */
	bool stageLadderCard(const std::string &defId, const std::string &cardId);
	/* Drop one card from every definition's `ladderCards`, before a fresh answer restages its renditions - the
	 * same wholesale rule EncoderRefs::renditions follows, so a rendition the provider stopped sending cannot keep
	 * a definition applied to that card. Returns how many definitions lost the card. */
	size_t clearLadderCards(const std::string &cardId);

	/* Every definition that still names one destination, in the words a log line needs. This is the
	 * question a delete has to ask: a definition whose `origin`/`ladder_cards`/`override_destinations`
	 * carries a card id is a rule written for that card, and a **new** destination that took the same id
	 * would run it - the stale reference resolving to an unrelated destination that Q22 exists to prevent.
	 * The pool answers it because the pool is the only thing that knows its own entries; a card that was
	 * never deleted is never asked. */
	std::vector<std::string> cardReferenceHolders(const std::string &cardId) const;
	/* Remove the one card from every definition: out of `ladder_cards` and `override_destinations`, and
	 * off `origin` - where the ownership moves to a surviving card that runs the same rendition (the definition
	 * still IS that rendition's encoder on it, and `overridesCard()` reads an empty override list as "its own
	 * card", so the heir has to be named) or becomes "user" when nobody runs it any more. `liveCardIds` is
	 * the destination list as it now stands: an heir must be a card that exists, not another ghost a
	 * previous delete left behind. Returns how many definitions changed; the raw entry is rewritten the way
	 * the pool's own writers do, so a save emits the sweep. */
	size_t eraseCardReferences(const std::string &cardId, const std::vector<std::string> &liveCardIds);

	/* Staged in memory, written by save(). */
	void addDef(EncoderDef def);
	/* Refresh a def that already exists - the origin:"profile" alias of streamEncoder.json is rebuilt
	 * on every load, and that must not pile up duplicates. False when the id is unknown. */
	bool updateDef(EncoderDef def);
	/* Replace a def's stored entry (label edits, settings edits). The whole raw object is what a save
	 * writes back, so the caller hands over the complete replacement. */
	bool replaceDefRaw(std::string_view id, nlohmann::ordered_json raw);

	/* Stage a private copy of an existing def: a fresh id, origin "user", cloned_from naming the source,
	 * the label marked as a copy. The source is left untouched - a difference is a clone (§4 rule 3), and
	 * this is the only way a card gets a def of its own (U1's Copy action). False when the id is unknown. */
	bool cloneDef(std::string_view id, std::string *newId);

	/* Drop a def from the pool. The caller checks the reference graph first - the pool does not know who
	 * points at what, and deleting an entry a reference file still names would leave that consumer
	 * refusing to start by a name nobody can see in the UI. False when the id is unknown. */
	bool removeDef(std::string_view id);

	/* Write encoders.json: version plus every entry verbatim. */
	bool save(const std::filesystem::path &profileDir) const;

	/* The reference file of one destination. Absent file: present is false and nothing else. Present
	 * but unreadable or the wrong version: present stays false, error names why. */
	static EncoderRefs loadRefs(const std::filesystem::path &profileDir, const std::string &fileName);
	static bool saveRefs(const std::filesystem::path &profileDir, const std::string &fileName,
			     const EncoderRefs &refs);
	static void removeRefsFile(const std::filesystem::path &profileDir, const std::string &fileName);

	/* Resolve a reference list against the pool: every id must name a def, or the refusal names the
	 * first one that does not, and `fault` - when given - says which list it sat in and where, because the
	 * surface that explains the failure to a person needs the track, not the key. Out lists are filled in
	 * slot order - array position is the wire slot. */
	static bool resolve(const EncoderPool &pool, const EncoderRefs &refs, std::vector<const EncoderDef *> *video,
			    std::vector<const EncoderDef *> *audio, std::string *error,
			    EncoderRefFault *fault = nullptr);

	/* The controls this app does not offer on an audio encoder's own form, and the settings keys that
	 * go with them. Both are applied here rather than at one call site, because the two halves must
	 * read one answer: a control removed from a form whose value the encoder still receives would leave
	 * a live setting with no widget (AGENTS 9.11), and a row that states one rate while the file carries
	 * another is 9.14's disagreement in a new costume.
	 *
	 * The one entry today is the sample rate, and the reason is the user's rule of 2026-12-09: OBS
	 * produces every mix at the Settings > Audio > General rate, so a codec that is asked to write a
	 * different one resamples sound that needed no resampling. CoreAudio_AAC's "Output Sample Rate" is
	 * such a control; its plugin still honours the key for any file that carries it, which is exactly
	 * why the key has to go and not only the row. */
	static void pruneRetiredAudioProperties(obs_properties_t *props, const char *encoderId);
	static void pruneRetiredAudioSettings(const char *encoderId, obs_data_t *settings);

	/* NVENC's resize headroom, offered as **one** resolution instead of the codec's two typed numbers.
	 *
	 * `max_encode_width` / `max_encode_height` are the buffer area the codec allocates when the session
	 * is created so a live resize has somewhere to grow into (nvenc.c: `initialize_params`). They are not
	 * a picture claim - the picture is the shape row's business - and the two halves only ever mean
	 * anything together, because a width without a height reserves no buffer: a user typing one number
	 * gets neither. So the form offers one closed resolution list, and the pair stays exactly where the
	 * plugin reads it - inside the definition's own `settings` object.
	 *
	 * The VALUE is kept, unlike the audio prune above: this is the control changing, not the setting
	 * (AGENTS 9.11 - a retired widget may not retire a value its replacement does not produce). That is
	 * also why the removal hangs on the shared property fetch instead of one call site: every surface
	 * that edits an encoder's settings goes through `EncoderFormProperties`, so no page can be left
	 * showing the two boxes beside the list that owns the same two keys. */
	static bool encoderReservesHeadroom(const char *encoderId);
	static void pruneHeadroomProperties(obs_properties_t *props, const char *encoderId);

	/* The pair as one size. A half-set pair reads as no reservation at all (the codec would have
	 * nothing to size a buffer from), and a 0/0 write erases both keys rather than storing zeros, so
	 * a definition that never asked for headroom keeps its bytes in encoders.json unchanged. */
	static void readHeadroom(obs_data_t *settings, uint32_t &width, uint32_t &height);
	static void writeHeadroom(obs_data_t *settings, uint32_t width, uint32_t height);

	/* Whether this audio codec can be given a bitrate at all, answered by the encoder that would carry
	 * the number rather than by a table here: the plugin adds a bitrate property exactly when its create
	 * path reads one (a lossless codec is handed bit_rate = 0), so the form's row, the seeded settings
	 * and the row's label cannot disagree about whether a rate exists (AGENTS 9.14). True for a codec
	 * this question is not about - a video encoder, or a plugin that failed to answer. */
	static bool audioEncoderHasBitrate(const char *encoderId);

	/* The def's settings as an obs_data - only at the instant an encoder is created. Null when the
	 * def carries no settings object. */
	/* The adopting wrapper, and that choice is load-bearing (AGENTS 3b). settingsData() creates with
	 * obs_data_create_from_json - one reference - and OBSRef's T ctor ADDREFS (obs.hpp), so declaring the
	 * return the counting OBSData orphaned the create reference on every call: one obs_data object plus all
	 * its items survived for each property form built and each encoder created from a def. Measured with the
	 * allocator's site and reference trace: t84 156 live blocks / t98 83 / a Settings review 44, and 0 for a
	 * session that opens no form - the count followed the number of forms, never the session. */
	static OBSDataAutoRelease settingsData(const EncoderDef &def);

private:
	std::vector<EncoderDef> defs_;
	bool usable_ = true;
	std::string loadError_;
};

/* B1: the picture shape a def names for its encoder, applied the one way, in both paths.
 *
 * A def's GoLive fields (width, height, framerate, gpu_scale_type, format, colorspace, range) are the same
 * information a ladder row carries, and the multitrack session applies its row to the encoder it builds -
 * the scaled size, the scaler, the preferred format/space/range, the frame-rate divisor. The plain
 * per-destination path applied **the profile's** rescale instead (`AdvOut/RescaleRes`), so a def that named
 * 720p60 encoded at the profile's size and rate: a card's number the wire did not honour. These functions
 * own the arithmetic, so one rendition cannot become two encoders depending on which path built it.
 *
 * Every field is optional. A def that names none - every def written before the fields existed, and every def
 * the user made by hand - takes the session: the frame the pipeline hands an unscaled encoder, and the
 * session's frame rate. Nothing folds in from [AdvOut] any more (see EncoderShapeSource), so the empty shape is
 * simply "encode what the session produces", and the only way to name a smaller picture is to name it here. */
struct EncoderShapeRequest {
	uint32_t width = 0;     /* 0 = not set */
	uint32_t height = 0;    /* 0 = not set */
	std::string scaleType;  /* "OBS_SCALE_*"; empty = not set */
	std::string format;     /* "VIDEO_FORMAT_*"; empty = not set */
	std::string colorspace; /* "VIDEO_CS_*"; empty = not set */
	std::string range;      /* "VIDEO_RANGE_*"; empty = not set */
	int fpsNum = 0;         /* 0 = not set */
	int fpsDen = 1;

	bool namesSize() const { return width > 0 && height > 0; }
	bool namesFps() const { return fpsNum > 0 && fpsDen > 0; }
	static EncoderShapeRequest fromDef(const EncoderDef &def);
	/* The same request read from the definition's **override** half - what the card's second rescale row
	 * holds. The filter falls back to the definition's own when the override names none: the box then shows
	 * the filter the encode runs with, and the row's silence keeps its meaning of "leave that alone". */
	static EncoderShapeRequest fromLiveDef(const EncoderDef &def);
};

/* The NVENC resize headroom one definition's live picture pair needs.
 *
 * A live switch between the two halves hands the encoder frames bigger than the session it was initialised
 * with, and an NVENC session reserves its buffers at init: created without max_encode_width/max_encode_height
 * it cannot grow, so reconfiguring to the bigger half fails in the driver - the plugin's own live-resize path
 * says "restart required" and the encode stops (plugins/obs-nvenc/nvenc.c: apply_nvenc_resize,
 * initialize_params). So the encoder is created with room for the LARGER of the two pictures it may run, and
 * nothing is reserved when no switch is possible: the plugin's "minimum VRAM usage" default stays the default.
 *
 * Narrow on purpose: NVENC plugin ids only (the two keys are that plugin's), a definition that really has a
 * claim only (LiveShapeArmedForDef refuses an empty row), and the growing direction only - a switch that only
 * shrinks runs inside the buffers the session already has, so nothing is reserved for it and the plugin's
 * "minimum VRAM usage" default stays the default. A definition that names a non-zero headroom of its own is
 * never brought below it; the two sources are maxed, because a number too small is the crash this prevents.
 */
void EncoderShapeWriteResizeHeadroom(obs_data_t *settings, const EncoderDef &def, bool armed);

/* The two pictures one definition's encoder can be asked to run, and the larger of the two.
 *
 * This is the writer's own arithmetic, published. EncoderShapeWriteResizeHeadroom reserves through here, so the
 * headroom box can name the resolution OBS will actually have buffers for instead of re-deriving one from the
 * canvas - the two would drift the first time a definition named a size of its own, and the box would promise a
 * number the create path never reserved (AGENTS 9.14: one mechanism per computation, the rule that already put
 * EncoderShapeFrameRateDivisor in front of both the plain path and the multitrack one).
 *
 * PER VIDEO TRACK, which is what the figure means (the user's rule of 2026-12-13): the maximum encode buffer of
 * one track is the bigger of THAT track's configured resolution and THAT track's resolution override - a 1080p
 * track gets 1920x1080 and a 720p track gets 1280x720, whatever the session's own output resolution is. Only
 * the created half may fall back to the frame the pipeline produces (a track that names no size runs it); an
 * override that names no size of its own is not a second picture at all, and treating it as one sized every
 * track against the canvas.
 *
 * startW/startH is the picture the encoder is created on and otherW/otherH the one a live switch can move it to;
 * `armed` says which half the session runs and only changes which name lands where. width/height is the max of
 * the two and reads the same either way, which is why a settings page that outlives the session it describes can
 * still show it - and with no override it is the two halves equal, the track's own resolution.
 *
 * A null definition is the profile's own streaming/recording encoder: it is created on the frame the pipeline
 * produces and no live pair can move it, so all three fields are that one picture. */
struct EncoderShapeHeadroomPair {
	uint32_t startW = 0;
	uint32_t startH = 0;
	uint32_t otherW = 0;
	uint32_t otherH = 0;
	uint32_t width = 0; /* what the buffers are reserved for: the max of the two halves */
	uint32_t height = 0;
};
EncoderShapeHeadroomPair EncoderShapeResizeHeadroomPair(const EncoderDef *def, bool armed);

/* The one number a headroom row shows for that pair: the larger of this track's configured resolution and its
 * resolution override - what OBS reserves (or, with nothing reserved, what the plugin sizes the session at)
 * while the row sits on its head entry, and the size a smaller buffer is measured against. Null def = the
 * profile's own encoder, whose picture is the pipeline's frame. */
QSize EncoderShapeResizeHeadroomFloor(const EncoderDef *def);

/* Which of a definition's two picture halves the session runs.
 *
 * The session's own choice - what the main-controls pair wrote into the destination's runtime - outranks the
 * definition's stored tick; with no choice made this session, the tick is the author. It is asked as a **value**
 * and not of a runtime so the create path, the buttons, the card row and a later hotkey all read ONE rule
 * (AGENTS 9.14: one mechanism per computation), and so this layer never has to reach into the app.
 *
 * A definition whose override row claims nothing does not participate, whichever way the pair stands: the
 * row is the author of what may run (AGENTS 9.2), and a button that moved a picture nobody claimed would be a
 * second owner of the number - and, on the plain path, an empty claim means "unscaled", i.e. the canvas. */
bool LiveShapeArmedForDef(const std::optional<bool> &sessionChoice, const EncoderDef &def);

/* The streaming tab's central keyframe interval.
 *
 * WHY ONE VALUE FOR THE WHOLE TAB. Encoder sharing keys on the keyframe interval: `rendition_identity`
 * (MultitrackVideoOutput.cpp) puts `settings.keyint_sec` - else `keyint` frames, else the plugin's default -
 * into the rendition's identity, because a 2 s GOP and a 5 s GOP are different bitstreams. So two destinations whose
 * encoders differ in nothing else are two bitstreams and two hardware sessions, and a codec change that drops
 * the interval moves a definition off the rendition it shared. The provider states its own per-rendition interval, the
 * profile's shared encoder carries one in streamEncoder.json, and every definition can carry one: three
 * sources, and the arithmetic the user pays for is the number of distinct ones.
 *
 * The streaming tab therefore states the interval **once**, for every video encoder a streaming session
 * creates - the profile's shared encoder, a destination's own, a shared definition's group, and every rendition of a
 * provider ladder - and the sharing identity reads the same effective value, so the renditions collapse onto the
 * encodes they can share. 0 means "each encoder keeps its own", which is the state the app had before the
 * field existed and the state a profile with no key is in.
 *
 * The scope is the profile, because the scope the streaming tab exposes is the profile: [Stream]
 * KeyframeIntervalSec. A per-destination interval is not expressible here on purpose - it is the sharing rule
 * that needs one grid, and AGENTS 9.13's slot lists cannot state a hole in it.
 */
int StreamingKeyframeIntervalSec(config_t *config);

/* Write the central interval into an encoder's settings: a no-op when it is unset, so an encoder built by a
 * profile that never touched the field is byte-for-byte what it was. Call it on the settings object **before**
 * obs_*_encoder_create() and before obs_encoder_update(), the two moments the plugin reads the key. */
void ApplyStreamingKeyframeInterval(obs_data_t *settings, int seconds);

/* The divisor that brings an encoder from the session's frame rate to the shape's - the multitrack session's
 * own arithmetic (its `closest_divisor`), kept in one function. 1 means "no divisor": the session's rate. */
uint32_t EncoderShapeFrameRateDivisor(const struct obs_video_info &ovi, const EncoderShapeRequest &shape);
// No fallback divisor: the retired [AdvOut] StreamFpsDivisor / RecFpsDivisor fed nothing here.

/* Apply the shape's size, scaler and picture preferences to a live encoder and report what was applied:
 * `cx`/`cy` are the size the encoder will encode at (0 = the canvas, unscaled) and `description` is the
 * phrase for the log ("1280x720 at 60 fps, BICUBIC") - a session has to be readable from its log, not
 * re-derived from the code that made it. A name the tree does not know reads as not set: the provider's
 * document is input, and a word the app cannot map must not refuse a stream it can encode. */
struct EncoderShapeApplied {
	uint32_t cx = 0;
	uint32_t cy = 0;
	std::string description;
};
EncoderShapeApplied ApplyEncoderShapeSize(obs_encoder_t *encoder, const EncoderShapeRequest &shape,
					  const struct obs_video_info &ovi);
// No fallback size and no fallback scaler: the def names them, or the encoder keeps libobs' own default.

/* Where one number of a picture came from: the definition, or the session itself.
 *
 * The surface prints the number either way (AGENTS 9.14: what the user reads is what runs); the source is what
 * the tooltip and the log add, because a 1920x1080 a definition names and a 1920x1080 the session decided are
 * different things to change - the first is edited on the definition's shape row, the second on the Video page.
 * There is no third source: see the note under the enum for the retired [AdvOut] rescale family. */
enum class EncoderShapeSource : uint8_t {
	Def,    /* the definition named it */
	Canvas, /* the session decided it: the unscaled frame, the session rate */
};

/* The retired [AdvOut] rescale family, and why nothing reads it any more.
 *
 * RescaleRes / RescaleFilter / StreamFpsDivisor (and the Rec* twins) used to be the fallback a definition that
 * named no shape fell back to. They decided encodes from widgets this build hides: OBSBasicSettings.cpp hides
 * the whole legacy block, and the UI probe measures all nine HIDDEN - advOutUseRescale, advOutRescaleFilter,
 * advOutRescale, advOutStreamFps and the advOutRec* four with their container. Worse, PopulateResolutions
 * filled those combos with the Video page's then-current output size and SaveOutputSettings wrote it back on
 * every Apply, so a profile kept "1920x1080" from a Video setting the user changed months ago; no row on any
 * page named it, the checkbox that used to gate it read UseRescale=false, and the encoder honoured the frozen
 * value while the card said "the canvas".
 *
 * A number nobody can see, nobody can set and nobody can clear is not a fallback (AGENTS 9.1, 9.2, 9.14): the
 * size of an encode comes from the definition that names it, or from the session. The keys stay in the profile,
 * read by nothing and written by nothing here, so a downgrade to stock OBS still finds them; OBSBasic names the
 * ones a profile carries in the log once per session, because a silent behaviour change is a hard one to
 * diagnose. */

/* The picture an encoder ends up producing for a shape request - the same arithmetic ApplyEncoderShapeSize()
 * and EncoderShapeFrameRateDivisor() run on a live encoder, reached without one so a card cannot state a size
 * the session ignores (AGENTS 9.14).
 *
 * cx/cy is the size the encode carries: the definition's, else the frame the pipeline hands an unscaled
 * encoder (the mix's output size - which is what reaches the muxer, and differs from the canvas base as soon as
 * the Video tab's output resolution is in use). fpsNum/fpsDen is the rate it runs at: the definition's, else the
 * session's rate, kept as a pair so a 59.94 session reads 59.94 rather than a rounded 60. */
struct EncoderShapeResolved {
	uint32_t cx = 0;
	uint32_t cy = 0;
	EncoderShapeSource sizeSource = EncoderShapeSource::Canvas;
	uint32_t fpsNum = 0;
	uint32_t fpsDen = 1;
	EncoderShapeSource rateSource = EncoderShapeSource::Canvas;
	uint32_t divisor = 1;

	/* False = nothing asked for a resize: the encoder takes the pipeline's frame as it is. The state
	 * obs_encoder_set_scaled_size(0, 0) puts an encoder in, and the difference from naming the same
	 * numbers by hand is a GPU pass per frame. */
	bool scaled() const { return sizeSource != EncoderShapeSource::Canvas; }
};
EncoderShapeResolved resolveEncoderShape(const EncoderShapeRequest &shape, const struct obs_video_info &ovi);
// The def's request and the session are the whole input.

/* Which consumer an encode belongs to: the recorder or a stream.
 *
 * This names the **noun** of the sentence the page prints - "the recording is made at 3840x2160", "the stream is
 * made at 1920x1080" - because one definition can feed both and a person reading a card has to know which
 * session the number describes. It selects no keys: neither family reads the retired [AdvOut] rescale family
 * (see the note above EncoderShapeSource), so this is prose and nothing else. A page that names the wrong
 * consumer here is a wording bug, not a wrong number - which is the difference this enum is allowed to keep
 * (AGENTS 9.14). */
enum class EncoderShapeFamily : uint8_t {
	Recording,
	Streaming,
};

/* The rate control one encode runs under, in the words the user reads.
 *
 * WHY THE NUMBER IS NOT ALWAYS A BITRATE. A definition's settings carry `rate_control`, and the key that
 * control reads its number from is a different key per control and per plugin: NVENC, AMD and QSV spell the
 * constant-QP number `cqp`, x264 spells it `qp`, CRF reads `crf`, Apple's VT quality control reads
 * `quality`. Printing `bitrate` for a CQP encode states a number the encoder ignores - the trap AGENTS 9.14
 * names, and the session's own resolver warns about in the log ("its encoder uses rate control 'CQP', so its
 * N kb/s does not mean what a CBR/VBR/ABR encoder's does", AdvancedOutput.cpp). So the pair (control, value)
 * is computed here, once, and every surface that names an encode prints what this returns: a card's track
 * picker, a card's encoder line, the definitions pane's list.
 *
 * A key the definition does not carry is answered from the plugin's own defaults (`obs_encoder_defaults`,
 * the data the encoder is opened with), so a def that names no `rate_control` prints the control it will
 * really run under and the number it will really use - never a guess of this file's. */
struct EncoderRateControlPhrase {
	std::string control; /* the plugin's word: "CBR", "CQP", "CRF", "ABR (Custom)", "Lossless" */
	std::string value;   /* the number that control reads: "9 Mb/s", "20", "9/30 Mb/s" for a variable-rate
			    * encode under its ceiling (the rate it aims at and the rate it can reach -
			    * `EncoderUploadBitrateKbps` counts the second); empty = the control names none */
};
EncoderRateControlPhrase EncoderRateControlPhraseFor(const std::string &type, const nlohmann::ordered_json &settings);

/* The codec in the word the plugin's own display name gives it (`obs_encoder_get_display_name`), with the
 * vendor prefix cut: NVENC's name opens with "NVIDIA " and a track row that carries a destination, a
 * rendition, a codec, a control and a number has no room for it. The plugin id stays where it is today - the
 * definitions pane's header tooltip and the log. */
std::string EncoderCodecShortName(const std::string &type);

/* A data rate in the streaming tab's one style: 9000 kb/s is "9 Mb/s", 7500 is "7.5 Mb/s", 500 is
 * "500 kb/s". The number is never rounded, so what a row prints is the kb/s the encoder was handed. */
std::string EncoderDataRateText(long long kbps);

/* The rate one encode can put on the wire, in kb/s: the bitrate the encoder is handed, raised to the
 * ceiling the plugin honours for a variable-rate control.
 *
 * WHY THE CEILING AND NOT THE TARGET. Every cost the streaming tab states is a bandwidth budget - the
 * card's line, the page's combined upload, the aggregate ceiling a Go-Live request carries - and a
 * variable-bitrate encode uploads at its ceiling, not at its average: a VBR rendition capped at 11000 kb/s
 * costs 11000 of the uplink even while it averages 8000. Summing targets is the arithmetic that makes a
 * multi-track plan look cheaper than the wire it needs (the user's report of 2026-12-01: a card streaming
 * a three-rendition ladder cost a single number taken from the profile's plain encoder, 8448).
 *
 * The key names and the controls that honour them were read off the plugins of this tree, not guessed;
 * see the table in the definition. A settings object that names nothing is answered from
 * `obs_encoder_defaults(type)` - the data the plugin is opened with - so the number is what will really
 * run, which is the same belt `EncoderRateControlPhraseFor` uses.
 *
 * Both settings flavours of this tree are covered: the pool's nlohmann object and a libobs `obs_data`.
 * The two overloads share one arithmetic. */
long long EncoderUploadBitrateKbps(const std::string &type, const nlohmann::ordered_json &settings);
long long EncoderUploadBitrateKbps(const std::string &type, obs_data_t *settings);
