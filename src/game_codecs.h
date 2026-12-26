// The game's own sound decoders, for .sps codecs that sps_decode.h does not have (EALayer3, EA Speex). They live in
// EA::Audio::Core, which the native player otherwise leaves unused.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "sps_decode.h"

namespace game_codecs {

// True if the game has a decoder for this codec byte. Needs the game library loaded.
bool available(std::uint8_t codec);

// Decodes a whole .sps file like sps_decode::decode_float. Runs guest code: only on a thread that may call it.
bool decode_float(const std::uint8_t* data, std::size_t size, sps_decode::Header& header, std::vector<float>& pcm,
                  std::string* error = nullptr);

}  // namespace game_codecs
