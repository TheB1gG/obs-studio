#pragma once

#include <util/config-file.h> /* config_t and config_get_uint: the profile is where a track bitrate lives */

#include <cstddef>
#include <map>
#include <string>
#include <vector>

const std::map<int, std::string> &GetSimpleAACEncoderBitrateMap();
const char *GetSimpleAACEncoderForBitrate(int bitrate);
int FindClosestAvailableSimpleAACBitrate(int bitrate);

const std::map<int, std::string> &GetSimpleOpusEncoderBitrateMap();
const char *GetSimpleOpusEncoderForBitrate(int bitrate);
int FindClosestAvailableSimpleOpusBitrate(int bitrate);

const std::vector<int> &GetAudioEncoderBitrates(const char *id);
int FindClosestAvailableAudioBitrate(const char *id, int bitrate);

/* The bitrate the profile declares for one audio mix - [AdvOut] Track<N>Bitrate, clamped to a rate the
 * codec can actually deliver. This is the number AdvancedOutput::GetAudioBitrate feeds to the encoder that
 * carries the mix, and the definitions pane names the same number on the row that mirrors that track: two
 * spellings of the read is how a row comes to show a bitrate the session does not encode (AGENTS 9.14), so
 * both ask here.
 *
 * `mix_index` is 0-based (mix 1 is index 0, the unit the six [AdvOut] keys are stored in), and an index
 * outside the six answers 0 - "the profile states nothing", which the caller reads rather than a clamp. */
int ProfileTrackAudioBitrate(config_t *config, size_t mix_index, const char *id);
