// The sound records of the installation: the layout pinned down by task 8.1
// and the decoding of task 8.2. The records are taken apart inline for the
// layout tests on purpose, so that the survey stays independent of the
// production reader; the same pass then runs that reader and the decoders over
// every record and compares. The [game] cases are skipped unless TH_GAME_ROOT
// points at the game folder; the synthetic ones need no files at all.

#include <th/audio/audio.hpp>
#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace th;

namespace {

/// Class flag of a sound record in the main asset list of a pack.
constexpr std::array<u8, 4> kSoundFlag{0, 0, 161, 0};

/// Fields of a sound record. 20 and 21 (chunk and name) are shared with every
/// other record class, 100/101/104 belong to the sound class alone, 19 and 1
/// close every record.
constexpr u32 kChunk = 20;
constexpr u32 kName = 21;
constexpr u32 kSourceName = 100;
constexpr u32 kFormat = 101;
constexpr u32 kExtra = 104;
constexpr u32 kMarker = 19;
constexpr u32 kPayload = 1;

/// Fields of the payload list: the size of the audio file and the file itself.
constexpr u32 kPayloadSize = 30;
constexpr u32 kPayloadData = 31;

/// The audio file starts this far into the payload field: one type byte plus
/// two (id, offset) pairs of the payload list, then the four size bytes.
constexpr u64 kDataAtPayloadOffset = 9;

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::string lowered(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

/// Name of a one shot sound: a hit, a step, a death. Used to sanity check the
/// loop marker of the wave files against what the sounds are called.
bool namesOneShot(std::string_view name)
{
    static constexpr std::string_view kWords[] = {"hit",   "impact", "foot",   "step",  "punch", "swing",
                                                  "death", "die",    "attack", "break", "smash", "crash"};
    const std::string text = lowered(name);
    return std::any_of(std::begin(kWords), std::end(kWords),
                       [&](std::string_view word) { return text.find(word) != std::string::npos; });
}

/// "fmt " chunk of a wave file plus what the walk over its chunks found.
struct Wave
{
    u16 tag = 0;
    u16 channels = 0;
    u16 bits = 0;
    u16 blockAlign = 0;
    u32 rate = 0;
    bool sizeMatchesPayload = false; // RIFF size + 8 == size of the payload
    bool walkExact = false;          // the chunks fill the RIFF span exactly
    bool hasSampler = false;         // "smpl", the standard sampler loop chunk
    u32 samplerSize = 0;             // size of that chunk
    u32 samplerLoops = 0;            // loop count it declares
    u32 samplerExtra = 0;            // sampler specific bytes after the loops
};

struct Sound
{
    std::string pack;
    std::string chunk;
    std::string name;
    std::string source;
    bool expansion = false;
    bool voicePack = false;
    u8 listType = 0;
    std::vector<u32> fieldIds; // in the order the record stores them
    i32 marker = 0;
    std::optional<i32> format;
    std::optional<i32> extra;
    bool payloadIsSizeAndData = false;
    bool sizeMatchesData = false;
    u64 dataAtPayloadOffset = 0;
    u64 payloadOffset = 0; // absolute offset of the audio file inside the pack
    u64 payloadSize = 0;
    bool dataEndsRecord = false;
    std::array<u8, 4> magic{};
    std::optional<Wave> wave;

    // what audio::soundEffectData and the decoders made of the same record
    bool readerAgrees = false; // same blob, name, source name and container
    audio::Codec codec = audio::Codec::Unknown;
    u32 decodedRate = 0;
    u16 decodedChannels = 0;
    u64 frames = 0;
    double seconds = 0;
    std::optional<audio::AudioLoop> loop;
    std::string error; // empty when the record read and decoded
};

/// The loose dialogue files: Language/<LANG>/<scene>/<scene>@<line>@<take>.mp3.
struct Dialogue
{
    size_t files = 0;
    size_t decoded = 0;
    size_t withSamples = 0;
    std::map<u32, size_t> rates;
    std::map<u16, size_t> channels;
    u64 totalFrames = 0;
    double totalSeconds = 0;
    std::string error;
};

struct Survey
{
    std::vector<Sound> sounds;
    std::set<std::string> packsWithSound;
    std::map<std::string, size_t> soundsPerVoicePack;
    std::map<std::string, size_t> linesPerVoicePack; // audio::listVoicePack
    Dialogue dialogue;
};

u32 u32At(ByteSpan file, u64 offset)
{
    ByteReader r(file, offset);
    return r.u32v();
}

/// Walks the chunks of a wave file and reads its format.
Wave readWave(ByteSpan file, const container::Entry& data)
{
    Wave wave;
    const u64 riffSize = u32At(file, data.offset() + 4);
    wave.sizeMatchesPayload = riffSize + 8 == data.size();
    const u64 end = data.offset() + 8 + riffSize;
    u64 pos = data.offset() + 12;
    while (pos + 8 <= end) {
        const std::array<u8, 4> id{file[pos], file[pos + 1], file[pos + 2], file[pos + 3]};
        const u64 size = u32At(file, pos + 4);
        if (id == std::array<u8, 4>{'f', 'm', 't', ' '}) {
            ByteReader r(file, pos + 8);
            wave.tag = r.u16v();
            wave.channels = r.u16v();
            wave.rate = r.u32v();
            r.u32v(); // average bytes per second
            wave.blockAlign = r.u16v();
            wave.bits = r.u16v();
        }
        if (id == std::array<u8, 4>{'s', 'm', 'p', 'l'}) {
            wave.hasSampler = true;
            wave.samplerSize = static_cast<u32>(size);
            if (size >= 36) {
                wave.samplerLoops = u32At(file, pos + 8 + 28);
                wave.samplerExtra = u32At(file, pos + 8 + 32);
            }
        }
        pos += 8 + size + (size & 1);
    }
    wave.walkExact = pos == end;
    return wave;
}

Sound readSound(const container::Pack& pack, const container::AssetRecord& record, const ContentFile& file)
{
    const ByteSpan bytes = pack.bytes();
    Sound sound;
    sound.pack = file.path.filename().string();
    sound.chunk = record.chunk;
    sound.name = record.name;
    sound.expansion = file.expansion;
    sound.voicePack = lowered(file.path.extension().string()) == ".pvp";
    sound.listType = record.record.list.type;
    for (const container::Entry& entry : record.record.list.entries) {
        sound.fieldIds.push_back(entry.id);
    }
    if (const container::Entry* e = record.record.list.find(kSourceName)) {
        sound.source = container::readLengthString(bytes, *e);
    }
    if (const container::Entry* e = record.record.list.find(kMarker)) {
        sound.marker = container::readI32(bytes, *e);
    }
    if (const container::Entry* e = record.record.list.find(kFormat)) {
        sound.format = container::readI32(bytes, *e);
    }
    if (const container::Entry* e = record.record.list.find(kExtra)) {
        sound.extra = container::readI32(bytes, *e);
    }

    const container::Entry* payload = record.record.list.find(kPayload);
    if (!payload) {
        return sound;
    }
    const std::optional<container::List> inner = container::parseList(bytes, *payload);
    if (!inner || inner->size() != 2) {
        return sound;
    }
    const container::Entry* size = inner->find(kPayloadSize);
    const container::Entry* data = inner->find(kPayloadData);
    if (!size || !data) {
        return sound;
    }
    sound.payloadIsSizeAndData = true;
    sound.sizeMatchesData = static_cast<u64>(container::readI32(bytes, *size)) == data->size();
    sound.dataAtPayloadOffset = data->offset() - payload->offset();
    sound.dataEndsRecord = data->data.end == record.span.end;
    sound.payloadOffset = data->offset();
    sound.payloadSize = data->size();
    for (u64 i = 0; i < 4 && i < data->size(); ++i) {
        sound.magic[i] = bytes[data->offset() + i];
    }
    if (sound.magic == std::array<u8, 4>{'R', 'I', 'F', 'F'}) {
        sound.wave = readWave(bytes, *data);
    }
    return sound;
}

/// Runs the production reader and decoder over the same record and records
/// what they made of it. The survey above stays independent of them: it reads
/// the record inline, this only adds what task 8.2 has to reproduce.
void decodeInto(Sound& sound, const container::Pack& pack, const container::AssetRecord& record)
{
    Result<audio::SoundEffect> read = audio::soundEffectData(pack, record);
    if (!read) {
        sound.error = read.error().message;
        return;
    }
    const audio::Container expected =
        sound.magic == std::array<u8, 4>{'R', 'I', 'F', 'F'} ? audio::Container::Wave : audio::Container::Mp3;
    const ByteSpan blob = pack.bytes();
    sound.readerAgrees = read->name == sound.name && read->sourceName == sound.source && read->container == expected &&
                         read->data.size() == sound.payloadSize &&
                         read->data.data() == blob.data() + sound.payloadOffset;

    Result<audio::AudioClip> clip = audio::decode(read->data, read->name);
    if (!clip) {
        sound.error = clip.error().message;
        return;
    }
    sound.codec = clip->codec;
    sound.decodedRate = clip->sampleRate;
    sound.decodedChannels = clip->channels;
    sound.frames = clip->frameCount();
    sound.seconds = clip->durationSeconds();
    sound.loop = clip->loop;
}

/// Decodes every loose dialogue file of the installation.
Dialogue readDialogue(const std::vector<ContentFile>& files)
{
    Dialogue out;
    for (const ContentFile& file : files) {
        if (file.kind != ContentKind::Speech) {
            continue;
        }
        ++out.files;
        Result<Bytes> bytes = file::readAll(file.path);
        if (!bytes) {
            if (out.error.empty()) {
                out.error = bytes.error().message;
            }
            continue;
        }
        Result<audio::AudioClip> clip = audio::decodeMp3(*bytes, file::toUtf8(file.path.stem()));
        if (!clip) {
            if (out.error.empty()) {
                out.error = clip.error().message;
            }
            continue;
        }
        ++out.decoded;
        if (clip->frameCount() > 0 && clip->durationSeconds() > 0) {
            ++out.withSamples;
        }
        ++out.rates[clip->sampleRate];
        ++out.channels[clip->channels];
        out.totalFrames += clip->frameCount();
        out.totalSeconds += clip->durationSeconds();
    }
    return out;
}

/// Reads every pack of the installation once; the test cases below only read
/// the numbers off the result.
Survey gather(const std::filesystem::path& root)
{
    Survey survey;
    const ContentRoot content(root);
    const std::vector<ContentFile> files = content.scan();
    for (const ContentFile& file : files) {
        if (file.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(file.path);
        INFO(file.relative.generic_string());
        REQUIRE(pack);
        for (const container::AssetRecord& record : pack->assetRecords()) {
            if (record.record.flag != kSoundFlag) {
                continue;
            }
            Sound sound = readSound(*pack, record, file);
            decodeInto(sound, *pack, record);
            survey.packsWithSound.insert(sound.pack);
            if (sound.voicePack) {
                ++survey.soundsPerVoicePack[sound.pack];
            }
            survey.sounds.push_back(std::move(sound));
        }
        if (lowered(file.path.extension().string()) == ".pvp") {
            if (Result<std::vector<audio::SoundEffect>> lines = audio::listVoicePack(*pack)) {
                survey.linesPerVoicePack[file.path.filename().string()] = lines->size();
            }
        }
    }
    survey.dialogue = readDialogue(files);
    return survey;
}

const Survey& survey(const std::filesystem::path& root)
{
    static const Survey gathered = gather(root);
    return gathered;
}

template <typename Predicate>
size_t count(const std::vector<Sound>& sounds, Predicate predicate)
{
    return static_cast<size_t>(std::count_if(sounds.begin(), sounds.end(), predicate));
}

} // namespace

TEST_CASE("the installation holds one sound record per sound effect and voice line", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    CHECK(sounds.size() == 6515);
    CHECK(count(sounds, [](const Sound& s) { return !s.voicePack; }) == 5788);
    CHECK(count(sounds, [](const Sound& s) { return s.voicePack; }) == 727);
    CHECK(count(sounds, [](const Sound& s) { return s.expansion; }) == 132);
    CHECK(survey(root).packsWithSound.size() == 120);

    // the chunk of a sound record is "[namespace]SFX\index", like every other
    // asset chunk of the main list
    CHECK(count(sounds, [](const Sound& s) {
              const size_t kind = s.chunk.find("]SFX\\");
              if (s.chunk.empty() || s.chunk.front() != '[' || kind == std::string::npos) {
                  return false;
              }
              const std::string index = s.chunk.substr(kind + 5);
              return !index.empty() &&
                     std::all_of(index.begin(), index.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
          }) == 6515);
}

TEST_CASE("every sound record stores the same fields in the same order", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    // the list of a sound record never needs the i32 section: 5 or 6 fields,
    // all of them within a byte of the list base
    CHECK(count(sounds, [](const Sound& s) { return s.listType == 5; }) == 5202);
    CHECK(count(sounds, [](const Sound& s) { return s.listType == 6; }) == 1313);

    const std::vector<u32> plain{kChunk, kName, kSourceName, kMarker, kPayload};
    const std::vector<u32> withFormat{kChunk, kName, kSourceName, kFormat, kMarker, kPayload};
    const std::vector<u32> withExtra{kChunk, kName, kSourceName, kExtra, kMarker, kPayload};
    CHECK(count(sounds, [&](const Sound& s) { return s.fieldIds == plain; }) == 5202);
    CHECK(count(sounds, [&](const Sound& s) { return s.fieldIds == withFormat; }) == 1286);
    CHECK(count(sounds, [&](const Sound& s) { return s.fieldIds == withExtra; }) == 27);

    // so those three shapes cover every record: no sound record carries any
    // other field, which is where a loop, a volume or a distance would sit
    std::set<u32> ids;
    for (const Sound& s : sounds) {
        ids.insert(s.fieldIds.begin(), s.fieldIds.end());
    }
    CHECK(ids == std::set<u32>{kPayload, kMarker, kChunk, kName, kSourceName, kFormat, kExtra});

    // field 19 is the end of object marker every record class carries
    CHECK(count(sounds, [](const Sound& s) { return s.marker == -1; }) == 6515);

    // 101 and 104 never appear together; both are constant where they appear,
    // except for the two records whose payload is an MP3
    CHECK(count(sounds, [](const Sound& s) { return s.format == -1; }) == 1284);
    CHECK(count(sounds, [](const Sound& s) { return s.format == 1; }) == 2);
    CHECK(count(sounds, [](const Sound& s) { return s.extra == 0; }) == 27);
    CHECK(count(sounds, [](const Sound& s) { return s.format && s.extra; }) == 0);

    // field 100 is the file the sound was imported from; the display name is
    // that file without its extension, save for 15 records renamed afterwards
    CHECK(count(sounds, [](const Sound& s) {
              const size_t dot = s.source.rfind('.');
              return dot != std::string::npos && s.source.substr(0, dot) == s.name;
          }) == 6500);
}

TEST_CASE("the payload field of a sound record wraps the audio file whole", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    // field 1 = list { 30 i32 size, 31 the file }, and nothing follows it
    CHECK(count(sounds, [](const Sound& s) { return s.payloadIsSizeAndData; }) == 6515);
    CHECK(count(sounds, [](const Sound& s) { return s.sizeMatchesData; }) == 6515);
    CHECK(count(sounds, [](const Sound& s) { return s.dataAtPayloadOffset == kDataAtPayloadOffset; }) == 6515);
    CHECK(count(sounds, [](const Sound& s) { return s.dataEndsRecord; }) == 6515);

    // the file is a container the sound middleware reads as it is: a RIFF/WAVE
    // everywhere but in the two records holding an MP3
    const std::array<u8, 4> riff{'R', 'I', 'F', 'F'};
    const std::array<u8, 4> id3{'I', 'D', '3', 3};
    CHECK(count(sounds, [&](const Sound& s) { return s.magic == riff; }) == 6513);
    CHECK(count(sounds, [&](const Sound& s) { return s.magic == id3; }) == 2);
    CHECK(count(sounds, [&](const Sound& s) {
              return s.magic == id3 && s.format == 1 && endsWith(lowered(s.source), ".mp3");
          }) == 2);
    CHECK(count(sounds, [&](const Sound& s) { return s.magic == riff && endsWith(lowered(s.source), ".wav"); }) ==
          6513);
}

TEST_CASE("the wave files of the sound records are plain PCM or IMA ADPCM", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->sizeMatchesPayload; }) == 6513);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->walkExact; }) == 6513);

    // format tag 1 = PCM, 17 = IMA ADPCM, the two the middleware ships with
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->tag == 1; }) == 5513);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->tag == 17; }) == 1000);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->channels == 1; }) == 6480);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->channels == 2; }) == 33);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->tag == 1 && s.wave->bits == 16; }) == 5513);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->tag == 17 && s.wave->bits == 4; }) == 1000);

    std::map<u32, size_t> rates;
    for (const Sound& s : sounds) {
        if (s.wave) {
            ++rates[s.wave->rate];
        }
    }
    CHECK(rates == std::map<u32, size_t>{{22050, 4}, {24000, 2208}, {32000, 13}, {44100, 79}, {48000, 4209}});
}

TEST_CASE("looping is marked in the wave file, not in the sound record", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    // 81 waves carry "smpl", the standard sampler chunk with the loop points.
    // None of them is named like a one shot, while 1 189 records are, so the
    // chunk does mark the sounds meant to run in a loop.
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->hasSampler; }) == 81);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->hasSampler && namesOneShot(s.name); }) == 0);
    CHECK(count(sounds, [](const Sound& s) { return namesOneShot(s.name); }) == 1189);
}

TEST_CASE("the voice packs hold the same sound records as the resource packs", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    CHECK(survey(root).soundsPerVoicePack == std::map<std::string, size_t>{{"MinionVoiceData_ENGLISH.pvp", 163},
                                                                           {"MinionVoiceData_FRENCH.pvp", 141},
                                                                           {"MinionVoiceData_GERMAN.pvp", 141},
                                                                           {"MinionVoiceData_ITALIAN.pvp", 141},
                                                                           {"MinionVoiceData_SPANISH.pvp", 141}});

    // every voice line is 24 kHz mono PCM, carries neither 101 nor 104, and
    // the localised packs kept the namespace of the English one in the chunk
    CHECK(count(sounds, [](const Sound& s) {
              return s.voicePack && s.wave && s.wave->tag == 1 && s.wave->channels == 1 && s.wave->rate == 24000 &&
                     s.wave->bits == 16;
          }) == 727);
    CHECK(count(sounds, [](const Sound& s) { return s.voicePack && (s.format || s.extra); }) == 0);
    CHECK(count(sounds, [](const Sound& s) {
              return s.voicePack && s.chunk.rfind("[MINIONVOICE_BASIC_ENG]SFX\\", 0) == 0;
          }) == 727);
}

// ---------------------------------------------------------------------------
// Decoding, task 8.2. The [game] cases read the numbers off the same survey;
// the synthetic ones build every byte they decode, so they run anywhere.
// ---------------------------------------------------------------------------

namespace {

ByteSpan asBytes(const void* data, size_t count)
{
    return ByteSpan(static_cast<const u8*>(data), count);
}

/// One RIFF chunk: four byte id, size, payload, pad to an even size.
void putChunk(ByteWriter& w, std::string_view id, ByteSpan payload)
{
    w.fixedString(id, 4);
    w.u32v(static_cast<u32>(payload.size()));
    w.bytes(payload);
    if (payload.size() % 2 != 0) {
        w.u8v(0);
    }
}

/// RIFF/WAVE wrapper around chunks already built.
Bytes riffWave(ByteSpan chunks)
{
    ByteWriter w;
    w.fixedString("RIFF", 4);
    w.u32v(static_cast<u32>(4 + chunks.size()));
    w.fixedString("WAVE", 4);
    w.bytes(chunks);
    return w.take();
}

Bytes pcmFormat(u16 channels, u32 rate)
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
Bytes imaFormat(u16 channels, u32 rate, u16 blockAlign, u16 framesPerBlock)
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
Bytes samplerChunk(u32 start, u32 end)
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
Bytes silentMp3(size_t frames)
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
Bytes soundRecord(std::string_view chunk, std::string_view name, std::string_view source, ByteSpan file,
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
Bytes packOf(const std::vector<Bytes>& records)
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
Bytes tinyWave()
{
    static constexpr std::array<i16, 4> kSamples{5, -5, 10, -10};
    ByteWriter chunks;
    putChunk(chunks, "fmt ", pcmFormat(1, 8000));
    putChunk(chunks, "data", asBytes(kSamples.data(), sizeof(kSamples)));
    return riffWave(chunks.buffer());
}

} // namespace

TEST_CASE("decodeWav reads 16 bit PCM", "[audio]")
{
    static constexpr std::array<i16, 6> kSamples{0, 1000, -1000, 32767, -32768, 500};
    ByteWriter chunks;
    putChunk(chunks, "fmt ", pcmFormat(1, 8000));
    putChunk(chunks, "data", asBytes(kSamples.data(), sizeof(kSamples)));
    const Bytes wave = riffWave(chunks.buffer());

    Result<audio::AudioInfo> info = audio::probe(wave, "tiny");
    REQUIRE(info);
    CHECK(info->container == audio::Container::Wave);
    CHECK(info->codec == audio::Codec::Pcm16);
    CHECK(info->formatTag == 1);
    CHECK(info->sampleRate == 8000);
    CHECK(info->channels == 1);
    CHECK(info->bitsPerSample == 16);
    CHECK(info->blockAlign == 2);
    CHECK_FALSE(info->hasLoop);

    Result<audio::AudioClip> clip = audio::decodeWav(wave, "tiny");
    REQUIRE(clip);
    CHECK(clip->name == "tiny");
    CHECK(clip->codec == audio::Codec::Pcm16);
    CHECK(clip->sampleRate == 8000);
    CHECK(clip->channels == 1);
    CHECK(clip->frameCount() == 6);
    CHECK(clip->samples == std::vector<i16>{0, 1000, -1000, 32767, -32768, 500});
    CHECK(clip->durationSeconds() == 6.0 / 8000.0);
    CHECK_FALSE(clip->loop.has_value());

    // decode() picks the reader by the magic of the blob
    Result<audio::AudioClip> same = audio::decode(wave, "tiny");
    REQUIRE(same);
    CHECK(same->samples == clip->samples);
}

TEST_CASE("decodeWav keeps the channels interleaved and reads the sampler loop", "[audio]")
{
    static constexpr std::array<i16, 8> kSamples{1, -1, 2, -2, 3, -3, 4, -4};
    ByteWriter chunks;
    putChunk(chunks, "fmt ", pcmFormat(2, 44100));
    putChunk(chunks, "data", asBytes(kSamples.data(), sizeof(kSamples)));
    putChunk(chunks, "smpl", samplerChunk(1, 3));
    const Bytes wave = riffWave(chunks.buffer());

    Result<audio::AudioInfo> info = audio::probe(wave, "stereo");
    REQUIRE(info);
    CHECK(info->channels == 2);
    CHECK(info->hasLoop); // the chunk is seen without decoding anything

    Result<audio::AudioClip> clip = audio::decodeWav(wave, "stereo");
    REQUIRE(clip);
    CHECK(clip->sampleRate == 44100);
    CHECK(clip->channels == 2);
    CHECK(clip->frameCount() == 4);
    CHECK(clip->samples == std::vector<i16>{1, -1, 2, -2, 3, -3, 4, -4});
    REQUIRE(clip->loop.has_value());
    CHECK(clip->loop->start == 1);
    CHECK(clip->loop->end == 3);
}

TEST_CASE("decodeWav decodes 4 bit IMA ADPCM", "[audio]")
{
    // One block of twenty bytes: the predictor, the step index and two spare
    // bytes, then sixteen bytes of nibbles. The header is the first frame and
    // every nibble adds one more, so 1 + 32 frames come out.
    static constexpr std::array<u8, 16> kNibbles{0x74, 0xFC, 0x30, 0x88, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ByteWriter block;
    block.i16v(0); // predictor
    block.u8v(0);  // step index
    block.u8v(0);
    block.bytes(kNibbles.data(), kNibbles.size());

    ByteWriter chunks;
    putChunk(chunks, "fmt ", imaFormat(1, 8000, 20, 33));
    putChunk(chunks, "data", block.buffer());
    const Bytes wave = riffWave(chunks.buffer());

    Result<audio::AudioInfo> info = audio::probe(wave, "adpcm");
    REQUIRE(info);
    CHECK(info->codec == audio::Codec::ImaAdpcm4);
    CHECK(info->formatTag == 17);
    CHECK(info->bitsPerSample == 4);
    CHECK(info->blockAlign == 20);

    Result<audio::AudioClip> clip = audio::decodeWav(wave, "adpcm");
    REQUIRE(clip);
    CHECK(clip->codec == audio::Codec::ImaAdpcm4);
    CHECK(clip->sampleRate == 8000);
    CHECK(clip->channels == 1);
    CHECK(clip->frameCount() == 33);
    // the first nibbles walk the step index up, then the zeros settle
    REQUIRE(clip->samples.size() >= 10);
    CHECK(std::vector<i16>(clip->samples.begin(), clip->samples.begin() + 10) ==
          std::vector<i16>{0, 7, 23, 2, -39, -33, 5, 0, -4, 0});
    CHECK(clip->samples.back() == 26);
}

TEST_CASE("decodeMp3 decodes an MPEG audio stream", "[audio]")
{
    const Bytes stream = silentMp3(4);

    Result<audio::AudioInfo> info = audio::probe(stream, "silence");
    REQUIRE(info);
    CHECK(info->container == audio::Container::Mp3);
    CHECK(info->codec == audio::Codec::Mp3);

    Result<audio::AudioClip> clip = audio::decodeMp3(stream, "silence");
    REQUIRE(clip);
    CHECK(clip->codec == audio::Codec::Mp3);
    CHECK(clip->sampleRate == 44100);
    CHECK(clip->channels == 2);
    CHECK(clip->frameCount() == 4 * 1152);
    // side info and main data are zero, so every frame is silence
    CHECK(std::all_of(clip->samples.begin(), clip->samples.end(), [](i16 s) { return s == 0; }));
    CHECK(clip->durationSeconds() > 0.1);

    Result<audio::AudioClip> same = audio::decode(stream, "silence");
    REQUIRE(same);
    CHECK(same->frameCount() == clip->frameCount());
}

TEST_CASE("soundEffectData reads the audio file out of a record", "[audio]")
{
    const Bytes wave = tinyWave();
    Result<container::Pack> pack = container::Pack::fromMemory(
        packOf({soundRecord("[TEST]SFX\\0", "beep", "beep.wav", wave, static_cast<i32>(wave.size()))}));
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord("[TEST]SFX\\0");
    REQUIRE(record != nullptr);

    Result<audio::SoundEffect> sound = audio::soundEffectData(*pack, *record);
    REQUIRE(sound);
    CHECK(sound->chunk == "[TEST]SFX\\0");
    CHECK(sound->name == "beep");
    CHECK(sound->sourceName == "beep.wav");
    CHECK(sound->container == audio::Container::Wave);
    CHECK_FALSE(sound->format.has_value());
    CHECK_FALSE(sound->extra.has_value());
    REQUIRE(sound->data.size() == wave.size());
    CHECK(std::equal(sound->data.begin(), sound->data.end(), wave.begin()));

    Result<audio::AudioClip> clip = audio::decode(sound->data, sound->name);
    REQUIRE(clip);
    CHECK(clip->samples == std::vector<i16>{5, -5, 10, -10});
}

TEST_CASE("soundEffectData accepts nothing but the layout of the game", "[audio]")
{
    const Bytes wave = tinyWave();

    // field 30 disagreeing with the file is an error, not a guess
    Result<container::Pack> lying = container::Pack::fromMemory(
        packOf({soundRecord("[TEST]SFX\\0", "beep", "beep.wav", wave, static_cast<i32>(wave.size()) - 1)}));
    REQUIRE(lying);
    const container::AssetRecord* record = lying->findRecord("[TEST]SFX\\0");
    REQUIRE(record != nullptr);
    Result<audio::SoundEffect> mismatch = audio::soundEffectData(*lying, *record);
    REQUIRE_FALSE(mismatch);
    CHECK(mismatch.error().message.find("declares") != std::string::npos);

    // and a record of another class is not a sound at all
    Result<container::Pack> mesh = container::Pack::fromMemory(packOf({soundRecord(
        "[TEST]MESH\\0", "cliff", "cliff.wav", wave, static_cast<i32>(wave.size()), std::array<u8, 4>{53, 0, 65, 0})}));
    REQUIRE(mesh);
    const container::AssetRecord* other = mesh->findRecord("[TEST]MESH\\0");
    REQUIRE(other != nullptr);
    Result<audio::SoundEffect> wrongClass = audio::soundEffectData(*mesh, *other);
    REQUIRE_FALSE(wrongClass);
    CHECK(wrongClass.error().message.find("not a sound effect record") != std::string::npos);
}

TEST_CASE("listVoicePack reads the sound records of a pack", "[audio]")
{
    const Bytes wave = tinyWave();
    const i32 size = static_cast<i32>(wave.size());
    Result<container::Pack> pack = container::Pack::fromMemory(
        packOf({soundRecord("[MINIONVOICE_BASIC_ENG]SFX\\0", "Attack01", "Attack01.wav", wave, size),
                soundRecord("[MINIONVOICE_BASIC_ENG]SFX\\1", "Charge01", "Charge01.wav", wave, size),
                soundRecord("[TEST]MESH\\0", "cliff", "cliff.wav", wave, size, std::array<u8, 4>{53, 0, 65, 0})}));
    REQUIRE(pack);

    Result<std::vector<audio::SoundEffect>> lines = audio::listVoicePack(*pack);
    REQUIRE(lines);
    REQUIRE(lines->size() == 2);
    CHECK((*lines)[0].name == "Attack01");
    CHECK((*lines)[1].name == "Charge01");
    CHECK((*lines)[1].chunk == "[MINIONVOICE_BASIC_ENG]SFX\\1");

    // a pack without sound records is no voice pack
    Result<container::Pack> plain = container::Pack::fromMemory(
        packOf({soundRecord("[TEST]MESH\\0", "cliff", "cliff.wav", wave, size, std::array<u8, 4>{53, 0, 65, 0})}));
    REQUIRE(plain);
    CHECK_FALSE(audio::listVoicePack(*plain));
}

TEST_CASE("probe names the container of a blob it cannot decode", "[audio]")
{
    static constexpr std::array<u8, 8> kJunk{1, 2, 3, 4, 5, 6, 7, 8};
    Result<audio::AudioInfo> info = audio::probe(asBytes(kJunk.data(), kJunk.size()), "junk");
    REQUIRE(info);
    CHECK(info->container == audio::Container::Unknown);
    CHECK(info->codec == audio::Codec::Unknown);
    CHECK(info->byteSize == 8);
    CHECK_FALSE(audio::decode(asBytes(kJunk.data(), kJunk.size()), "junk"));
}

TEST_CASE("every sound record of the installation decodes whole", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    for (const Sound& s : sounds) {
        if (!s.error.empty()) {
            FAIL_CHECK(s.chunk + " of " + s.pack + ": " + s.error);
            break;
        }
    }
    CHECK(count(sounds, [](const Sound& s) { return s.error.empty(); }) == 6515);

    // the production reader hands out the same blob, name and source file name
    // the inline survey above read
    CHECK(count(sounds, [](const Sound& s) { return s.readerAgrees; }) == 6515);

    // one codec per record, and the totals are the frames actually decoded,
    // not the ones the headers promise
    CHECK(count(sounds, [](const Sound& s) { return s.codec == audio::Codec::Pcm16; }) == 5513);
    CHECK(count(sounds, [](const Sound& s) { return s.codec == audio::Codec::ImaAdpcm4; }) == 1000);
    CHECK(count(sounds, [](const Sound& s) { return s.codec == audio::Codec::Mp3; }) == 2);

    std::map<audio::Codec, u64> frames;
    for (const Sound& s : sounds) {
        frames[s.codec] += s.frames;
    }
    CHECK(frames[audio::Codec::Pcm16] == 371603127);
    CHECK(frames[audio::Codec::ImaAdpcm4] == 103955765);
    CHECK(frames[audio::Codec::Mp3] == 588672);

    std::set<std::string> mp3Names;
    for (const Sound& s : sounds) {
        if (s.codec == audio::Codec::Mp3) {
            mp3Names.insert(s.name);
        }
    }
    CHECK(mp3Names == std::set<std::string>{"mumbling", "mumblingBG"});

    // the clip agrees with the "fmt " chunk of the file it was read from
    CHECK(count(sounds, [](const Sound& s) {
              return !s.wave || (s.decodedRate == s.wave->rate && s.decodedChannels == s.wave->channels);
          }) == 6515);

    // every sound has a length, and the longest one is the cutscene track
    CHECK(count(sounds, [](const Sound& s) { return s.seconds > 0; }) == 6515);
    CHECK(count(sounds, [](const Sound& s) { return s.seconds < 190; }) == 6515);
    const Sound& longest = *std::max_element(sounds.begin(), sounds.end(),
                                             [](const Sound& a, const Sound& b) { return a.seconds < b.seconds; });
    CHECK(longest.name == "WizardAudioTrack");
    CHECK(longest.seconds > 189.0);
}

TEST_CASE("the loop points come from the sampler chunk", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    // 81 waves carry "smpl", but 13 of those chunks are empty: 36 bytes, no
    // loop at all. The other 68 declare exactly one loop, and those are the
    // ones the decoder hands out.
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->hasSampler; }) == 81);
    CHECK(count(sounds, [](const Sound& s) {
              return s.wave && s.wave->hasSampler && s.wave->samplerSize == 36 && s.wave->samplerLoops == 0;
          }) == 13);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->samplerLoops == 1; }) == 68);
    CHECK(count(sounds, [](const Sound& s) { return s.wave && s.wave->hasSampler && s.wave->samplerExtra == 0; }) ==
          81);
    CHECK(count(sounds, [](const Sound& s) { return s.loop.has_value(); }) == 68);

    // every loop points inside its own clip
    CHECK(count(sounds,
                [](const Sound& s) { return s.loop && s.loop->start < s.loop->end && s.loop->end <= s.frames; }) == 68);
}

TEST_CASE("the voice lines decode as 24 kHz mono PCM", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<Sound>& sounds = survey(root).sounds;

    CHECK(count(sounds, [](const Sound& s) {
              return s.voicePack && s.codec == audio::Codec::Pcm16 && s.decodedRate == 24000 && s.decodedChannels == 1;
          }) == 727);
    CHECK(count(sounds, [](const Sound& s) { return s.voicePack && s.loop; }) == 0);

    u64 frames = 0;
    for (const Sound& s : sounds) {
        if (s.voicePack) {
            frames += s.frames;
        }
    }
    CHECK(frames == 20505001);

    // listVoicePack finds exactly the sound records of every voice pack
    CHECK(survey(root).linesPerVoicePack == survey(root).soundsPerVoicePack);
}

TEST_CASE("the loose dialogue files decode", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Dialogue& speech = survey(root).dialogue;

    INFO(speech.error);
    CHECK(speech.error.empty());
    CHECK(speech.files == 1964); // only ENGLISH is installed
    CHECK(speech.decoded == 1964);
    CHECK(speech.withSamples == 1964);
    CHECK(speech.rates == std::map<u32, size_t>{{48000, 1964}});
    CHECK(speech.channels == std::map<u16, size_t>{{1, 1964}});
    CHECK(speech.totalFrames == 418078080);
    CHECK(speech.totalSeconds > 8700.0);
    CHECK(speech.totalSeconds < 8720.0);
}
