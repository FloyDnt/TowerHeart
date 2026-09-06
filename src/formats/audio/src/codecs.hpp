#pragma once

#include <th/audio/audio.hpp>

#include <string>

// Configuration of the two upstream single header decoders, shared by the
// translation units that hold their implementation (codec_wave.cpp,
// codec_mp3.cpp) and by the one that calls them. Neither needs file access:
// every blob is already in memory, inside a pack or read whole from disk.
#define DR_WAV_NO_STDIO
#define MINIMP3_NO_STDIO

namespace th::audio {

/// The two "fmt " tags the game ships; anything else is unknown here.
inline constexpr u16 kTagPcm = 1;
inline constexpr u16 kTagImaAdpcm = 17;

[[nodiscard]] inline Codec codecOfWave(u16 formatTag, u16 bitsPerSample)
{
    if (formatTag == kTagPcm && bitsPerSample == 16) {
        return Codec::Pcm16;
    }
    if (formatTag == kTagImaAdpcm && bitsPerSample == 4) {
        return Codec::ImaAdpcm4;
    }
    return Codec::Unknown;
}

/// Stands in for the name of a blob that has none, in error messages.
[[nodiscard]] inline std::string named(const std::string& name)
{
    return name.empty() ? std::string("<unnamed>") : name;
}

} // namespace th::audio
