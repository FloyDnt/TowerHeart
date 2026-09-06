// Stands in for decode.cpp in a build configured without the wave and MP3
// readers, so that the core libraries and the CLI build without them.

#include "codecs.hpp"

#include <string>

namespace th::audio {

namespace {

Error missing(const std::string& name)
{
    return Error("audio decoding is not built into this binary: " + named(name));
}

} // namespace

Result<AudioClip> decodeWav(ByteSpan, const std::string& name)
{
    return missing(name);
}

Result<AudioClip> decodeMp3(ByteSpan, const std::string& name)
{
    return missing(name);
}

} // namespace th::audio
