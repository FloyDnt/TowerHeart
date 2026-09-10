// The wave writer: what the decoded export of a sound comes out as. Standard
// RIFF/WAVE with a 16 bit PCM "fmt " chunk, and the sampler chunk in front of
// the samples when the clip loops - the loop points are the only metadata the
// records of the game carry, and an export that dropped them would lose them
// for good. Independent of the reader's library, which only reads.

#include "codecs.hpp"

#include <th/core/byte_writer.hpp>

#include <limits>
#include <string>

namespace th::audio {

namespace {

/// Sizes of the two fixed chunks and the sampler one, so the RIFF size is
/// written once and needs no patching.
inline constexpr u32 kFmtSize = 16;
inline constexpr u32 kSmplHeaderSize = 36; // up to and including the two size fields
inline constexpr u32 kSmplLoopSize = 24;

void chunkHeader(ByteWriter& out, const char (&tag)[5], u32 size)
{
    out.bytes(tag, 4);
    out.u32v(size);
}

} // namespace

Result<Bytes> encodeWav(const AudioClip& clip)
{
    if (clip.channels == 0 || clip.sampleRate == 0) {
        return Error("a wave file needs channels and a sample rate: " + named(clip.name));
    }
    if (clip.samples.size() % clip.channels != 0) {
        return Error("the clip holds " + std::to_string(clip.samples.size()) + " samples, which is not a whole " +
                     std::to_string(clip.channels) + " channel frame: " + named(clip.name));
    }
    const u64 dataSize = static_cast<u64>(clip.samples.size()) * sizeof(i16);
    const u64 loopSize = clip.loop ? kSmplHeaderSize + kSmplLoopSize + 8 : 0;
    // "RIFF" carries a 32 bit size, and so does every chunk in it
    if (dataSize + loopSize + 36 > std::numeric_limits<u32>::max()) {
        return Error("the clip is too long for a wave file: " + named(clip.name));
    }
    if (clip.loop && (clip.loop->start > clip.loop->end || clip.loop->end >= clip.frameCount())) {
        return Error("the loop " + std::to_string(clip.loop->start) + ".." + std::to_string(clip.loop->end) +
                     " does not fit " + std::to_string(clip.frameCount()) + " frames: " + named(clip.name));
    }

    const u32 blockAlign = static_cast<u32>(clip.channels) * sizeof(i16);
    ByteWriter out;
    out.bytes("RIFF", 4);
    out.u32v(static_cast<u32>(4 + (8 + kFmtSize) + loopSize + (8 + dataSize)));
    out.bytes("WAVE", 4);

    chunkHeader(out, "fmt ", kFmtSize);
    out.u16v(kTagPcm);
    out.u16v(clip.channels);
    out.u32v(clip.sampleRate);
    out.u32v(clip.sampleRate * blockAlign); // bytes per second
    out.u16v(static_cast<u16>(blockAlign));
    out.u16v(16);

    // The sampler chunk goes before the samples, so a reader that stops at
    // "data" has seen it. The fields around the loop are the neutral ones:
    // the period follows from the sample rate, and nothing in the game names
    // a root note or an SMPTE offset.
    if (clip.loop) {
        chunkHeader(out, "smpl", kSmplHeaderSize + kSmplLoopSize);
        out.u32v(0);                                  // manufacturer
        out.u32v(0);                                  // product
        out.u32v(1'000'000'000u / clip.sampleRate);   // sample period in nanoseconds
        out.u32v(60);                                 // MIDI unity note, middle C
        out.u32v(0);                                  // MIDI pitch fraction
        out.u32v(0);                                  // SMPTE format
        out.u32v(0);                                  // SMPTE offset
        out.u32v(1);                                  // loops
        out.u32v(0);                                  // sampler specific bytes
        out.u32v(0);                                  // cue point id
        out.u32v(0);                                  // forward loop
        out.u32v(static_cast<u32>(clip.loop->start)); //
        out.u32v(static_cast<u32>(clip.loop->end));   // the last frame that plays
        out.u32v(0);                                  // fraction
        out.u32v(0);                                  // play count, 0 = forever
    }

    chunkHeader(out, "data", static_cast<u32>(dataSize));
    out.bytes(clip.samples.data(), static_cast<size_t>(dataSize));
    return out.take();
}

} // namespace th::audio
