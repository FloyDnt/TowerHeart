// Layout of the sound records of the installation, pinned down by task 8.1.
// The records are taken apart inline here on purpose: the production parser
// belongs to task 8.2, these tests only fix what the survey of all of them
// found. Skipped unless TH_GAME_ROOT points at the game folder.

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/content_root.hpp>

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
    bool dataEndsRecord = false;
    std::array<u8, 4> magic{};
    std::optional<Wave> wave;
};

struct Survey
{
    std::vector<Sound> sounds;
    std::set<std::string> packsWithSound;
    std::map<std::string, size_t> soundsPerVoicePack;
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
    for (u64 i = 0; i < 4 && i < data->size(); ++i) {
        sound.magic[i] = bytes[data->offset() + i];
    }
    if (sound.magic == std::array<u8, 4>{'R', 'I', 'F', 'F'}) {
        sound.wave = readWave(bytes, *data);
    }
    return sound;
}

/// Reads every pack of the installation once; the test cases below only read
/// the numbers off the result.
Survey gather(const std::filesystem::path& root)
{
    Survey survey;
    const ContentRoot content(root);
    for (const ContentFile& file : content.scan()) {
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
            survey.packsWithSound.insert(sound.pack);
            if (sound.voicePack) {
                ++survey.soundsPerVoicePack[sound.pack];
            }
            survey.sounds.push_back(std::move(sound));
        }
    }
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
