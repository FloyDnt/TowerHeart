#pragma once

// Sound files and sound records built by hand: RIFF/WAVE files, silent
// MPEG audio frames, the record layout of the packs and a pack of them.

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>

#include <array>
#include <string_view>
#include <vector>

namespace th::test::sounds {

/// Class flag of a sound record in the main asset list of a pack.
inline constexpr std::array<u8, 4> kSoundFlag{0, 0, 161, 0};

/// Fields of a sound record. 20 and 21 (chunk and name) are shared with every
/// other record class, 100/101/104 belong to the sound class alone, 19 and 1
/// close every record.
inline constexpr u32 kChunk = 20;
inline constexpr u32 kName = 21;
inline constexpr u32 kSourceName = 100;
inline constexpr u32 kFormat = 101;
inline constexpr u32 kExtra = 104;
inline constexpr u32 kMarker = 19;
inline constexpr u32 kPayload = 1;

/// Fields of the payload list: the size of the audio file and the file itself.
inline constexpr u32 kPayloadSize = 30;
inline constexpr u32 kPayloadData = 31;

/// The audio file starts this far into the payload field: one type byte plus
/// two (id, offset) pairs of the payload list, then the four size bytes.
inline constexpr u64 kDataAtPayloadOffset = 9;

/// The bytes of values as they lie in memory, for samples and junk.
inline ByteSpan memoryBytes(const void* data, size_t count)
{
    return ByteSpan(static_cast<const u8*>(data), count);
}

/// One RIFF chunk: four byte id, size, payload, pad to an even size.
inline void putChunk(ByteWriter& w, std::string_view id, ByteSpan payload)
{
    w.fixedString(id, 4);
    w.u32v(static_cast<u32>(payload.size()));
    w.bytes(payload);
    if (payload.size() % 2 != 0) {
        w.u8v(0);
    }
}

/// RIFF/WAVE wrapper around chunks already built.
inline Bytes riffWave(ByteSpan chunks)
{
    ByteWriter w;
    w.fixedString("RIFF", 4);
    w.u32v(static_cast<u32>(4 + chunks.size()));
    w.fixedString("WAVE", 4);
    w.bytes(chunks);
    return w.take();
}

inline Bytes pcmFormat(u16 channels, u32 rate)
{
    ByteWriter w;
    w.u16v(1); // PCM
    w.u16v(channels);
    w.u32v(rate);
    w.u32v(rate * channels * 2);
    w.u16v(static_cast<u16>(channels * 2));
    w.u16v(16);
    return w.take();
}

/// "fmt " of an IMA ADPCM stream, with the two extra bytes that format adds.
inline Bytes imaFormat(u16 channels, u32 rate, u16 blockAlign, u16 framesPerBlock)
{
    ByteWriter w;
    w.u16v(17); // IMA ADPCM
    w.u16v(channels);
    w.u32v(rate);
    w.u32v(rate * blockAlign / framesPerBlock);
    w.u16v(blockAlign);
    w.u16v(4);
    w.u16v(2); // two more bytes of format follow
    w.u16v(framesPerBlock);
    return w.take();
}

/// "smpl" with one forward loop, the shape the game files carry.
inline Bytes samplerChunk(u32 start, u32 end)
{
    ByteWriter w;
    for (int i = 0; i < 7; ++i) {
        w.u32v(0); // manufacturer, product, period, note, pitch, smpte format and offset
    }
    w.u32v(1); // one loop
    w.u32v(0); // no sampler specific bytes
    w.u32v(0); // cue point id
    w.u32v(0); // forward loop
    w.u32v(start);
    w.u32v(end);
    w.u32v(0); // fraction
    w.u32v(0); // play for ever
    return w.take();
}

/// MPEG-1 layer III frames at 128 kbit/s, 44 100 Hz, stereo, with side info
/// and main data zeroed: a stream that decodes to silence. Two frames are the
/// least a frame sync accepts.
inline Bytes silentMp3(size_t frames)
{
    constexpr size_t kFrameBytes = 417; // 144 * 128000 / 44100
    ByteWriter w;
    for (size_t i = 0; i < frames; ++i) {
        w.u8v(0xFF);
        w.u8v(0xFB); // MPEG-1 layer III, no CRC
        w.u8v(0x90); // 128 kbit/s, 44 100 Hz, no padding
        w.u8v(0x00); // stereo
        for (size_t b = 4; b < kFrameBytes; ++b) {
            w.u8v(0);
        }
    }
    return w.take();
}

/// A record laid out the way the packs store a sound: the class flag, the
/// chunk, the name, the source file name, the end marker, then the payload
/// list { 30 size, 31 file }. `declaredSize` is written into field 30 so that
/// a test can make it disagree with the file.
inline Bytes soundRecord(std::string_view chunk, std::string_view name, std::string_view source, ByteSpan file,
                         i32 declaredSize, std::array<u8, 4> flag = kSoundFlag)
{
    ByteWriter size;
    size.i32v(declaredSize);
    ByteWriter marker;
    marker.i32v(-1);

    ListBuilder payload;
    payload.add(kPayloadSize, size.buffer()).add(kPayloadData, file);

    ListBuilder fields;
    fields.add(kChunk, chunk).add(kName, name).add(kSourceName, source).add(kMarker, marker.buffer());
    fields.addList(kPayload, payload);

    ByteWriter w;
    w.bytes(flag.data(), flag.size());
    w.bytes(fields.build());
    return w.take();
}

/// 176 byte header + top list { 26 -> { 1 -> records } }, as in a real pack.
inline Bytes packOf(const std::vector<Bytes>& records)
{
    ListBuilder list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), records[i]);
    }
    ListBuilder item;
    item.addList(1, list);
    ListBuilder top;
    top.addList(container::packItem::kRecords, item);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);  // version
    w.u16v(70); // tag
    w.u32v(1);  // pack id
    w.u32v(0);  // payload size, unused here
    w.fixedString("Sound Pack", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

/// The wave file the record tests wrap: four frames of 8 kHz mono PCM.
inline Bytes tinyWave()
{
    static constexpr std::array<i16, 4> kSamples{5, -5, 10, -10};
    ByteWriter chunks;
    putChunk(chunks, "fmt ", pcmFormat(1, 8000));
    putChunk(chunks, "data", memoryBytes(kSamples.data(), sizeof(kSamples)));
    return riffWave(chunks.buffer());
}

} // namespace th::test::sounds
