// The parsers under mutated input. Every entry point a caller reaches with
// the bytes of a file runs over the synthetic files of the other tests and
// over a few files of the game, each cut short, with bytes overwritten, with
// lengths and counts replaced and with blocks exchanged. Nothing may escape
// as an exception, hang or allocate more than the size of the input allows;
// what the parser answers is its own business. [fuzz] is the plain run,
// [.fuzzlong] the same with many more mutations and seeds.

#include "audio_builders.hpp"
#include "effect_builders.hpp"
#include "fuzz.hpp"
#include "geometry_builders.hpp"
#include "image_builders.hpp"
#include "layout_builders.hpp"
#include "lzx_builders.hpp"
#include "map_builders.hpp"
#include "mini_pack.hpp"
#include "save_builders.hpp"
#include "shader_builders.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/audio/audio.hpp>
#include <th/container/file_kind.hpp>
#include <th/container/lzx.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/effect/effect.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/find.hpp>
#include <th/lab/hex.hpp>
#include <th/lab/report.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/values.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/texture_set.hpp>
#include <th/save/slot.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>
#include <th/shader/shader.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>
#include <th/text/spreadsheet.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr u64 kRngSeed = 0x5EED0125u;

/// The influencer template the zones of the synthetic map stand on.
constexpr u32 kZoneTemplate = 0x04400083u;

// --- the targets: an entry point and what its callers do with the answer ---

void touchPack(const container::Pack& pack)
{
    (void)pack.recordHistogram();
    for (const container::Entry& entry : pack.topList().entries) {
        for (const container::AssetRecord& record : pack.recordsOf(entry.id)) {
            (void)pack.recordBytes(record);
        }
    }
    for (const container::AssetRecord& record : pack.assetRecords()) {
        (void)pack.findRecord(record.chunk);
    }
}

Result<container::Pack> openPack(ByteSpan input)
{
    return container::Pack::fromMemory(Bytes(input.begin(), input.end()), "fuzz.prp");
}

/// A pack that parses is written back: the same bytes except the payload
/// size, which the writer recomputes rather than copies.
void writeBack(const container::Pack& pack)
{
    const Result<Bytes> written = container::writePack(pack);
    if (!written) {
        throw std::runtime_error("the writer refused a pack the parser accepted: " + written.error().message);
    }
    const ByteSpan original = pack.bytes();
    if (written->size() != original.size() || !std::equal(written->begin(), written->begin() + 12, original.begin()) ||
        !std::equal(written->begin() + 16, written->end(), original.begin() + 16)) {
        throw std::runtime_error("the writer changed the bytes of a pack the parser accepted");
    }
}

void runPack(ByteSpan input)
{
    if (Result<container::Pack> pack = openPack(input)) {
        touchPack(*pack);
        writeBack(*pack);
    }
}

/// The installation a recipe is replayed on: the mini pack at the one path
/// the seed names. A recipe reads below this folder and writes nothing.
const std::filesystem::path& recipeGame()
{
    static const std::filesystem::path root = [] {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "th_fuzz_recipe";
        std::filesystem::create_directories(dir / "Resources");
        removeAfterRun(dir); // every recipe target of the run reads it
        if (!file::writeAll(dir / "Resources" / "Fuzz.prp", miniPack())) {
            throw std::runtime_error("the installation of the recipe target cannot be written");
        }
        return dir;
    }();
    return root;
}

/// A recipe of a mod folder, which comes from elsewhere: the JSON text read,
/// then its edits replayed on the file it names.
/// A save slot of two meta ints.
Bytes slotSeed()
{
    return slotFile({{"Buy_Throne", 3}, {"TOWER@TO_CRANE", 1}});
}

/// A save slot: the inflater and the meta table on any bytes, a refusal or a
/// table whose values pair with its names.
void runSlot(ByteSpan input)
{
    if (const Result<save::Slot> slot = save::readSlot(input)) {
        (void)slot->metaInts();
    }
}

void runRecipe(ByteSpan input)
{
    if (const Result<json::Value> recipe = json::parse(asText(input))) {
        (void)lab::applyRecipe(*recipe, {recipeGame()});
    }
}

Bytes recipeSeed()
{
    Result<lab::EditSession> session = lab::EditSession::open(miniPack(), "Resources/Fuzz.prp");
    const lab::EditLocator mesh = lab::EditLocator::record("[TEST]MESH\\1");
    if (!session || !session->apply(lab::EditRequest{mesh, "21", {"Body, a longer name", false}}) ||
        !session->apply(lab::EditRequest{mesh, "name", {"B", false}})) {
        return {};
    }
    Result<json::Value> recipe = lab::recipeOf(*session);
    const std::string text = recipe ? json::stringify(*recipe) : std::string();
    return Bytes(text.begin(), text.end());
}

/// The edit primitive on a pack that parses: an entry reached from the top
/// list, as deep as the bytes allow, replaced by its own bytes gives what the
/// identity writer writes, and replaced by other bytes gives a pack that
/// opens again with the same top level items, or a refusal. The entry, the
/// depth and the new bytes are picked by a generator seeded from the input,
/// so a run repeats.
void runSet(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    u64 state = 0xCBF29CE484222325u;
    for (const u8 byte : input) {
        state = (state ^ byte) * 0x100000001B3u;
    }
    const auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    const ByteSpan bytes = pack->bytes();
    std::vector<container::ChainStep> chain;
    container::List list = pack->topList();
    while (!list.empty() && chain.size() < 12) {
        const size_t index = static_cast<size_t>(next() % list.size());
        const container::Entry entry = list.entries[index];
        chain.push_back({std::move(list), index});
        if (next() % 5 == 0) {
            break;
        }
        // a list stored in the entry, or behind the four class bytes of a record
        std::optional<container::List> inner;
        for (const u64 prefix : {u64{0}, u64{4}}) {
            if (entry.size() > prefix) {
                inner = container::parseList(bytes, Span{entry.offset() + prefix, entry.data.end});
            }
            if (inner && !inner->empty()) {
                break;
            }
            inner.reset();
        }
        if (!inner) {
            break;
        }
        list = std::move(*inner);
    }
    if (chain.empty()) {
        return;
    }
    const container::Entry& target = chain.back().list.entries[chain.back().entry];
    const Bytes own(bytes.begin() + static_cast<std::ptrdiff_t>(target.offset()),
                    bytes.begin() + static_cast<std::ptrdiff_t>(target.data.end));
    const Result<container::EntryReplacement> same = container::replaceEntryInPack(bytes, chain, own);
    const Result<Bytes> identity = container::writePack(*pack);
    if (!same || !identity || same->bytes != *identity) {
        throw std::logic_error("an entry replaced by its own bytes changed the pack");
    }
    static constexpr size_t kSizes[] = {0, 1, 4, 12, 64, 300};
    Bytes fresh(kSizes[next() % std::size(kSizes)]);
    for (u8& byte : fresh) {
        byte = static_cast<u8>(next());
    }
    const Result<container::EntryReplacement> replaced = container::replaceEntryInPack(bytes, chain, fresh);
    if (!replaced) {
        return;
    }
    const Result<container::Pack> again = openPack(replaced->bytes);
    if (!again) {
        throw std::logic_error("a pack with an entry replaced does not open again: " + again.error().message);
    }
    // compared as sets: entries of no size that share an offset may come back
    // in another order when they changed sections
    const auto ids = [](const container::List& top) {
        std::vector<u32> out;
        for (const container::Entry& e : top.entries) {
            out.push_back(e.id);
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    if (ids(pack->topList()) != ids(again->topList())) {
        throw std::logic_error("a pack with an entry replaced lost the items of its top list");
    }
}

/// The input is the size and the window a caller hands the decoder, two u32
/// words, then the stream.
void runLzx(ByteSpan input)
{
    if (input.size() < 8) {
        return;
    }
    const u32 size = static_cast<u32>(input[0]) | (static_cast<u32>(input[1]) << 8) |
                     (static_cast<u32>(input[2]) << 16) | (static_cast<u32>(input[3]) << 24);
    (void)container::lzxDecode(input.subspan(8), size, input[4]);
}

/// A console pack: the header, the blocks unpacked, and the pack inside
/// opened and walked the way every other pack is.
void runConsolePack(ByteSpan input)
{
    (void)container::detectFileKind(input.first(std::min<size_t>(input.size(), 512)), input.size());
    (void)container::readPackedPackHeader(input);
    (void)container::unpackPack(input);
    runPack(input);
}

/// What `thcli info` and `thcli dump` do with a file, and the views of the
/// Format Lab over the same bytes.
void runTree(ByteSpan input)
{
    const u64 size = input.size();
    const container::FileKind kind = container::detectFileKind(input.first(std::min<size_t>(input.size(), 512)), size);
    (void)container::fileKindName(kind);
    u64 offset = 0;
    if (kind == container::FileKind::ResourcePack) {
        offset = container::PackHeader::kSize;
    } else if (kind == container::FileKind::MapFile) {
        const Result<u64> main = map::mainListOffset(input);
        offset = main ? *main : 0x2B;
    }
    container::TreeLimits limits;
    limits.maxDepth = 6;
    limits.maxChildren = 48;
    for (const Span span : {Span{offset, size}, Span{0, size}, Span{size / 2, size + 64}, Span{size + 8, size + 16}}) {
        const container::Node root = container::buildTree(input, span, limits);
        (void)container::renderTree(root, input, limits.maxDepth);
        const lab::ClassSchema* schema = root.record ? lab::classSchema(root.record->flag) : nullptr;
        (void)lab::renderTree(root, schema, limits.maxDepth);
        if (root.list) {
            const std::vector<lab::FieldBound> bounds = lab::fieldBounds(input, *root.list, 3);
            lab::HexOptions options;
            options.count = 4096;
            options.schema = schema;
            (void)lab::renderHex(lab::hexDump(input, span, bounds, options));
        }
    }
    for (const u64 at : {u64{0}, size / 3, size - std::min<u64>(size, 3), size, size + 1}) {
        (void)lab::interpretAt(input, at);
    }
    lab::FindQuery query;
    query.mode = lab::FindQuery::Mode::Text;
    query.text = "MESH";
    query.fieldsOnly = true;
    query.maxHits = 32;
    (void)lab::findValues(input, Span{offset, size}, query);
    query.mode = lab::FindQuery::Mode::I32Equal;
    query.value = 70;
    (void)lab::findValues(input, Span{0, size + 4}, query);
}

void runGeometry(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    const geometry::GeometryLoader loader(*pack);
    for (const container::AssetRecord* record : loader.meshes()) {
        (void)loader.loadMesh(record->chunk);
    }
    for (const container::AssetRecord* record : loader.materials()) {
        if (Result<geometry::Material> material = loader.loadMaterial(record->chunk)) {
            (void)geometry::blendModeOf(*material);
            (void)geometry::specularOf(*material);
            (void)geometry::fillColorOf(*material);
            (void)geometry::normalMapOf(*material);
        }
    }
    std::vector<geometry::Animation> animations;
    for (const container::AssetRecord* record : loader.animations()) {
        if (Result<geometry::Animation> animation = loader.loadAnimation(record->chunk)) {
            animations.push_back(std::move(*animation));
        }
    }
    for (const container::AssetRecord* record : loader.models()) {
        (void)loader.loadSkeleton(record->chunk);
        Result<geometry::Model> model = loader.loadModel(record->chunk);
        if (!model || !model->skeleton) {
            continue;
        }
        const geometry::Skeleton& skeleton = *model->skeleton;
        std::vector<geometry::Animation> clips = animations;
        clips.emplace_back(); // the rest pose
        for (const geometry::Animation& clip : clips) {
            const std::vector<int> bones = geometry::bind(clip, skeleton);
            for (const u64 time : {u64{0}, clip.durationUs / 2, clip.durationUs + 1}) {
                const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, clip, bones, time);
                for (const geometry::ModelMesh& slot : model->meshes) {
                    if (slot.mesh) {
                        (void)geometry::skinVertices(*slot.mesh, skeleton, worlds);
                    }
                }
            }
        }
    }
}

void touchImage(const image::Image& picture)
{
    (void)image::alphaShapeOf(picture);
    for (u32 face = 0; face < picture.faces(); ++face) {
        for (u32 mip = 0; mip < picture.mipCount(); ++mip) {
            (void)image::toRgba8(picture, face, mip);
        }
    }
}

void runTextures(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    const image::TextureLoader loader(*pack);
    for (const container::AssetRecord* record : loader.textures()) {
        if (Result<image::Image> picture = loader.load(*record)) {
            touchImage(*picture);
        }
    }
}

void runDds(ByteSpan input)
{
    if (Result<image::Image> picture = image::decodeDds(input)) {
        touchImage(*picture);
    }
    if (Result<image::Image> picture = image::decodeTga(input)) {
        touchImage(*picture);
    }
}

void runMap(ByteSpan input)
{
    (void)map::mainListOffset(input);
    Result<map::Map> parsed = map::parseMap(input, "fuzz.omp");
    if (!parsed) {
        return;
    }
    (void)map::waterBasins(parsed->terrain);
    for (const map::MapState& state : parsed->states) {
        for (const map::MapStateLayer& layer : state.layers) {
            (void)layer.groupName();
        }
    }
    (void)parsed->zoneEntityCount();
    std::vector<map::EnvironmentInfluencer> influencers(1);
    influencers[0].templateId = kZoneTemplate;
    influencers[0].environmentId = 0x04400082u;
    (void)map::environmentZones(*parsed, influencers);
    const map::MapScriptIndex index = map::MapScriptIndex::build(*parsed);
    const map::MapScriptCalls calls = map::buildScriptCalls(*parsed, index);
    (void)map::callCensus(calls);
}

void touchChunk(const script::LuaChunk& chunk)
{
    (void)script::disassemble(chunk);
    (void)script::decompile(chunk);
    for (const script::CallSite& call : script::callSites(chunk)) {
        (void)script::callText(call);
    }
    (void)map::chunkNames(chunk);
}

void runLua(ByteSpan input)
{
    if (Result<script::LuaChunk> chunk = script::parseChunk(input)) {
        touchChunk(*chunk);
    }
    for (const Span span : script::findChunks(input)) {
        if (span.end <= input.size() && span.offset <= span.end) {
            if (Result<script::LuaChunk> chunk = script::parseChunk(input.subspan(span.offset, span.size()))) {
                touchChunk(*chunk);
            }
        }
    }
}

void runAudio(ByteSpan input)
{
    (void)audio::containerOf(input);
    (void)audio::probe(input, "fuzz");
    if (Result<audio::AudioClip> clip = audio::decode(input, "fuzz")) {
        (void)audio::encodeWav(*clip);
    }
    (void)audio::decodeWav(input, "fuzz");
}

void runSoundPack(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    (void)audio::listVoicePack(*pack);
    for (const container::AssetRecord& record : pack->assetRecords()) {
        if (Result<audio::SoundEffect> sound = audio::soundEffectData(*pack, record)) {
            (void)audio::probe(sound->data, sound->name);
        }
    }
}

void runBink(ByteSpan input)
{
    (void)video::probeBink(input);
}

void runShaderCode(ByteSpan input)
{
    (void)shader::parseByteCode(input);
    (void)shader::disassemble(input);
    (void)shader::parseConstantTable(input);
    (void)shader::parseIncludeText(asText(input));
}

void runShaderPack(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    const shader::ShaderLoader loader(*pack);
    for (const container::AssetRecord* record : loader.programs()) {
        (void)loader.loadProgram(*record);
    }
    for (const container::AssetRecord* record : loader.includes()) {
        (void)loader.loadInclude(*record);
    }
}

void runEffects(ByteSpan input)
{
    (void)effect::parseParticleMap(input);
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    const effect::EffectLoader effects(*pack);
    for (const container::AssetRecord& record : effects.effects()) {
        (void)effects.load(record);
    }
    const effect::ActionLoader actions(*pack);
    for (const container::AssetRecord& record : actions.actions()) {
        (void)actions.load(record);
    }
    (void)effect::loadTargetPriorities(*pack);
    (void)effect::loadActionSlots(*pack);
    (void)effect::loadParticleMap(*pack);
    for (const container::Entry& entry : pack->topList().entries) {
        for (const container::AssetRecord& record : pack->recordsOf(entry.id)) {
            (void)effect::priorityLinksOf(pack->bytes(), record);
            (void)effect::effectLinksOf(pack->bytes(), record);
        }
    }
}

void runLayouts(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    const ui::LayoutLoader loader(*pack);
    const ui::PictureIndex pictures(*pack);
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> layout = loader.load(record);
        if (!layout) {
            continue;
        }
        ui::forEachControl(*layout, [&pictures](const ui::Control& control, size_t) {
            for (const ui::Field& field : control.fields) {
                if (field.kind == ui::Field::Kind::Reference) {
                    (void)pictures.resolve(field.reference);
                }
            }
            (void)control.text();
            (void)control.font();
        });
    }
}

void runText(ByteSpan input)
{
    if (Result<Bytes> plain = text::decrypt8ld(input)) {
        (void)text::parseSheet(asText(*plain));
        (void)text::parseStringTable(asText(*plain));
    }
    (void)text::parseSheet(asText(input));
    (void)text::parseStringTable(asText(input));
    (void)quest::parseQuests(input);
}

/// The writer of one cell walks the tags the reader walks and splices by the
/// positions it took: a few cells of the first rows set and emptied, and a
/// string set by its key.
void runTextRewrite(ByteSpan input)
{
    std::string xml(asText(input));
    if (Result<Bytes> plain = text::decrypt8ld(input)) {
        xml.assign(asText(*plain));
    }
    for (size_t row = 0; row < 4; ++row) {
        (void)text::rewriteCell(xml, {row, row + 1}, "a & b\n--c");
        (void)text::rewriteCell(xml, {row, row}, "");
    }
    (void)text::setString(xml, "D1_MAIN@100@10", text::Language::French, "x");
}

/// The text of a string of a game file: whatever the bytes, the result is
/// UTF-8, a second pass keeps it, and the repair of a broken string is UTF-8.
void runUtf8(ByteSpan input)
{
    const std::string_view bytes = asText(input);
    const std::string text = str::utf8FromFileBytes(bytes);
    if (!str::isUtf8(text) || str::utf8FromFileBytes(text) != text) {
        throw std::logic_error("the text of the bytes is not stable UTF-8");
    }
    if (str::isUtf8(bytes) != (text == bytes)) {
        throw std::logic_error("valid UTF-8 changed, or invalid bytes passed unchanged");
    }
    if (!str::isUtf8(str::utf8Sanitized(bytes))) {
        throw std::logic_error("the repaired text is not UTF-8");
    }
}

void runTextPack(ByteSpan input)
{
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    for (const container::Entry& entry : pack->topList().entries) {
        if (const std::optional<text::StoredText> stored = text::storedTextBlock(*pack, entry.id)) {
            (void)text::parseStringTable(asText(stored->text));
        }
    }
}

void runEnvironment(ByteSpan input)
{
    (void)map::parseEnvironmentFile(input);
    Result<container::Pack> pack = openPack(input);
    if (!pack) {
        return;
    }
    for (const container::Entry& entry : pack->topList().entries) {
        for (const container::AssetRecord& record : pack->recordsOf(entry.id)) {
            if (const container::Entry* id = record.record.list.find(22)) {
                try {
                    (void)map::findEnvironmentPreset(*pack, container::readU32(pack->bytes(), *id));
                } catch (const ReadError&) {
                    // the id field is read the way a caller would, throwing on a short field
                }
            }
        }
    }
    (void)map::environmentInfluencers(*pack);
    (void)map::environmentPresets(*pack);
    if (Result<map::TerrainTextureSet> set = map::parseTerrainTextureSet(*pack)) {
        (void)map::resolveTextureChunk(*pack, set->atlasColour);
        (void)map::resolveTextureChunk(*pack, set->soil);
    }
}

// --- the seeds ---

fuzz::Seed seedOf(std::string name, Bytes bytes)
{
    return fuzz::Seed{std::move(name), std::move(bytes)};
}

Bytes headerAnd(std::string_view title, const ListBuilder& top)
{
    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(7);
    w.u32v(0);
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

/// Effects with particle types and events in item 23, and the particle map in
/// its own item, the way the system pack keeps it.
Bytes effectPack()
{
    const std::vector<Bytes> events{fx::eventRecord(1, "Spawn", 2, 0.25f, "Whoosh"),
                                    fx::eventRecord(2, "Die", -1, 1.0f, "")};
    const std::vector<Bytes> emitters{fx::emitterRecord(1, "Sparks", 3, 7, 0, 2, events, 3),
                                      fx::emitterRecord(2, "Smoke", 0, 0, 1, 1, {}, 0)};
    ListBuilder top;
    top.addList(23, fx::namespaceItem("15", {fx::effectRecord("[15]0\\0", "Fire", 61440, emitters, 3)}));
    ListBuilder particles;
    particles.add(10, i32Bytes(36));
    particles.add(11, fx::particleMapBytes("CPT_", {{0.0f, 1.0f, 0.5f, 0.5f}, {0.5f, 1.0f, 1.0f, 0.5f}}));
    top.addList(effect::kParticleMapItem, particles);
    return headerAnd("Effects", top);
}

Bytes picturePack()
{
    PictureOptions icon;
    icon.chunk = "[UI]IMG\\0";
    icon.name = "Icon.tif";
    return packOf({pictureRecord(icon)}, "Pictures");
}

Bytes soundPack()
{
    const Bytes wave = sounds::tinyWave();
    return sounds::packOf({sounds::soundRecord("[X]SFX\\0", "Beep", "beep.wav", wave, static_cast<i32>(wave.size())),
                           sounds::soundRecord("[X]SFX\\1", "Hum", "hum.mp3", sounds::silentMp3(3), 1251)});
}

Bytes imaWave()
{
    ByteWriter chunks;
    sounds::putChunk(chunks, "fmt ", sounds::imaFormat(1, 8000, 36, 65));
    sounds::putChunk(chunks, "data", Bytes(72, u8{0x37}));
    sounds::putChunk(chunks, "smpl", sounds::samplerChunk(4, 60));
    return sounds::riffWave(chunks.buffer());
}

Bytes syntheticMap()
{
    ListBuilder group;
    group.add(10, maps::u32Bytes(4001));
    group.add(11, maps::u32Bytes(0xFFFFFFFFu));
    group.add(12, std::string_view("A_SPWN_BACKUP"));
    group.add(21, maps::wrapped({maps::record(98, 0, ListBuilder().add(20, std::string_view("Halfling Sword")))}));
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 4001),
                                      maps::entityRecord(70, 12, Vec3{30.0f, 2.0f, 40.0f}, 13),
                                      maps::lightRecord(13, Vec3{5.0f, 1.0f, 5.0f}, 0x00FF8040u, 9.0f, true, 2)}}}));
    maps::addStartCamera(main);
    main.add(100, maps::wrapped({maps::record(100, 0, group)}));
    return maps::mapFileOf(main);
}

/// A map with two environment zones, one with radii of its own, the start
/// state of item 31 and two map states in item 35.
Bytes stateMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21,
             maps::groupsBlock({{"BASE",
                                 {maps::zoneRecord(7, kZoneTemplate, "ENV_RED", Vec3{14.0f, 1.0f, 11.0f}, 10.0f, 30.0f),
                                  maps::zoneRecord(8, kZoneTemplate, "", Vec3{1.0f, 2.0f, 3.0f})}},
                                {"CS1", {}}}));
    maps::addStartCamera(main);
    main.add(31, maps::startStateBlock("DEFAULT", "Tune.mp3"));
    main.add(35, maps::wrapped({maps::stateRecord("Default", {"T@CS1", "T@BASE"}, {0, -1}),
                                maps::stateRecord("cs", {"T@CS1"}, {1})}));
    return maps::mapFileOf(main);
}

Bytes luaChunk()
{
    const script::Compiled chunk = script::compile(R"(
local count = 0
function OnEnter(who, gate)
  count = count + 1
  if who == "Overlord" and count > 2 then
    OpenGate(gate, 0.5)
  else
    ShowMinionMasterText("SYSTEM_RPK@GATE@" .. count)
  end
  local list = {1, 2, x = 3, [4] = "four"}
  for i, v in ipairs(list) do
    SetFlag(v, i * 2)
  end
  return function(step) return count + step end
end
)");
    return chunk ? *chunk : Bytes{};
}

/// A chunk made only of the constructs the scripts of the game use, so the
/// decompiler gets past its opcode check and works on every mutation that
/// keeps the code intact.
Bytes gameShapedChunk()
{
    const script::Compiled chunk = script::compile(R"(
local count = 0
OnEnter = 1
if count > 2 and Flag == nil then
  OpenGate("Gate", 0.5)
elseif not Busy then
  ShowMinionMasterText("SYSTEM_RPK@GATE@OPEN")
else
  count = count + 1
end
for i = 1, 3 do
  SetFlag(i, i * 2)
end
while count < 10 do
  count = count + 2
end
local list = {1, 2, 3}
)");
    return chunk ? *chunk : Bytes{};
}

Bytes binkHeader()
{
    ByteWriter w;
    w.fixedString("BIKi", 4);
    for (const u32 value : {1000u, 120u, 4096u, 120u, 640u, 480u, 25u, 1u, 0u, 2u}) {
        w.u32v(value);
    }
    w.bytes(Bytes(32, u8{0x11}));
    return w.take();
}

Bytes ddsFile()
{
    const Bytes pack = miniPack();
    Result<container::Pack> opened = container::Pack::fromMemory(pack);
    if (!opened) {
        return {};
    }
    const Result<image::Image> picture = image::TextureLoader(*opened).load("[TEST]TX\\0");
    if (!picture) {
        return {};
    }
    const Result<Bytes> dds = image::encodeDds(*picture);
    return dds ? *dds : Bytes{};
}

Bytes tgaFile()
{
    Bytes rgba(4 * 3 * 4);
    for (size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = static_cast<u8>(i * 37);
    }
    const Result<Bytes> tga = image::encodeTga(4, 3, rgba);
    return tga ? *tga : Bytes{};
}

Bytes shaderTokens(bool vertex)
{
    const Bytes table = vertex ? shaders::TableBuilder().build(shaders::vertexConstants(), "vs_2_0", 0xFFFE0200u)
                               : shaders::TableBuilder().build(shaders::pixelConstants(), "ps_2_0", 0xFFFF0200u);
    return shaders::tokenStream(vertex, table);
}

Bytes textOf(std::string_view text)
{
    return Bytes(text.begin(), text.end());
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

/// The fields of an environment preset: fog, two lights, the sky grid, the
/// water, the zone radii, the sun and the avatar light, the way a bare .env
/// file holds them.
ListBuilder presetFields()
{
    ListBuilder fields;
    fields.add(3022, Bytes{40, 60, 80, 0});
    fields.add(3023, f32Bytes(10.0f));
    fields.add(3024, f32Bytes(200.0f));
    fields.add(3025, Bytes{20, 20, 30, 0});
    fields.add(3026, Bytes{255, 240, 200, 0});
    fields.add(3027, f32Bytes(0.0f));
    fields.add(3028, f32Bytes(-1.0f));
    fields.add(3029, f32Bytes(0.0f));
    fields.add(3050, Bytes(map::kSkyCells * 4, u8{90}));
    fields.add(3057, Bytes{10, 50, 90, 0});
    fields.add(3058, f32Bytes(0.5f));
    fields.add(3020, f32Bytes(40.0f));
    fields.add(3021, f32Bytes(60.0f));
    fields.add(3038, Bytes{255, 200, 120, 0});
    fields.add(3039, f32Bytes(2.0f));
    fields.add(3042, Bytes{90, 90, 255, 0});
    fields.add(4301, f32Bytes(10.0f));
    fields.add(3059, f32Bytes(2.0f));
    fields.add(3067, f32Bytes(2.0f));
    fields.add(3070, Bytes{245, 196, 118, 0});
    fields.add(3071, f32Bytes(48.0f));
    return fields;
}

/// A preset record and an influencer template naming it, in a namespace item.
Bytes environmentPack()
{
    ListBuilder preset = presetFields();
    preset.add(20, std::string_view("[25]0\\0"));
    preset.add(21, std::string_view("Dusk"));
    preset.add(22, i32Bytes(0x04400007));
    ListBuilder target;
    target.add(19, i32Bytes(0x04400007));
    ListBuilder influencer;
    influencer.add(20, std::string_view("[34]0\\0"));
    influencer.add(21, std::string_view("Env Dusk"));
    influencer.add(22, i32Bytes(0x04400008));
    influencer.addList(50, target);
    ListBuilder top;
    top.addList(25, fx::namespaceItem("25", {recordBytes({131, 0, 0, 4}, preset)}));
    top.addList(34, fx::namespaceItem("34", {recordBytes({3, 33, 70, 0}, influencer)}));
    return headerAnd("Env Dusk", top);
}

/// A string table kept in item 28 the way the packs store the editor sheet:
/// {10 source path, 11 size, 12 text}.
Bytes textPack()
{
    const std::string book = texts::workbook(texts::dictionaryRows());
    ByteWriter path;
    path.i32v(17);
    path.fixedString("D:\\Text\\Main.xml", 17);
    ListBuilder block;
    block.add(10, path.buffer());
    block.add(11, i32Bytes(static_cast<i32>(book.size() + 1)));
    Bytes text = textOf(book);
    text.push_back(0);
    block.add(12, text);
    ListBuilder top;
    top.addList(container::packItem::kEditorXml, block);
    return headerAnd("Main", top);
}

/// LZX streams with the size and window a caller passes in front of them.
Bytes lzxInput(u32 size, u32 windowBits, const Bytes& stream)
{
    Bytes out = lzx::le32(size);
    const Bytes window = lzx::le32(windowBits);
    out.insert(out.end(), window.begin(), window.end());
    out.insert(out.end(), stream.begin(), stream.end());
    return out;
}

/// A small pack with the console marker item, cut into blocks of `blockSize`.
Bytes consolePack(u32 blockSize)
{
    ListBuilder top;
    top.add(container::kConsoleMarkerItem, Bytes{1});
    top.addList(container::packItem::kEditorXml, ListBuilder().add(11, i32Bytes(4)).add(12, Bytes{'T', 'e', 'x', 0}));
    Bytes tail(16, 0);
    tail[0] = 0x7D;
    return lzx::packedPack(headerAnd("Console", top), blockSize, tail);
}

Bytes readFile(const std::filesystem::path& path)
{
    Result<Bytes> bytes = file::readAll(path);
    return bytes ? std::move(*bytes) : Bytes{};
}

Bytes readHead(const std::filesystem::path& path, u64 size)
{
    Result<Bytes> bytes = file::readHead(path, size);
    return bytes ? std::move(*bytes) : Bytes{};
}

using GameSeeds = std::function<std::vector<fuzz::Seed>(const std::filesystem::path&)>;

/// One parser with its seeds: the synthetic files every run has, files of
/// the game for the runs that have an installation, and larger files of the
/// game the long run adds.
struct Suite
{
    fuzz::Target target;
    std::function<std::vector<fuzz::Seed>()> synthetic;
    GameSeeds game;
    GameSeeds more = [](const std::filesystem::path&) { return std::vector<fuzz::Seed>{}; };
};

std::filesystem::path resource(const std::filesystem::path& root, std::string_view name)
{
    return root / "Resources" / std::filesystem::path(name);
}

/// The largest chunks of byte code a file of the game holds, each as a seed
/// of its own.
std::vector<fuzz::Seed> luaChunksOf(const std::filesystem::path& path, size_t count)
{
    std::vector<fuzz::Seed> out;
    const Bytes bytes = readFile(path);
    std::vector<Span> spans = script::findChunks(bytes);
    std::stable_sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.size() > b.size(); });
    for (const Span span : spans) {
        if (out.size() == count) {
            break;
        }
        if (span.end <= bytes.size()) {
            out.push_back(seedOf(path.filename().string() + " chunk at " + std::to_string(span.offset),
                                 Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(span.offset),
                                       bytes.begin() + static_cast<std::ptrdiff_t>(span.end))));
        }
    }
    return out;
}

std::vector<fuzz::Seed> filesOf(const std::filesystem::path& root, const std::vector<std::string>& relatives)
{
    std::vector<fuzz::Seed> out;
    for (const std::string& relative : relatives) {
        const std::filesystem::path path = root / file::fromUtf8(relative);
        out.push_back(seedOf(file::toUtf8(path.filename()), readFile(path)));
    }
    return out;
}

GameSeeds gameFiles(std::vector<std::string> relatives)
{
    return [relatives = std::move(relatives)](const std::filesystem::path& root) { return filesOf(root, relatives); };
}

/// The token streams of the first vertex and the first pixel program of the
/// system pack.
std::vector<fuzz::Seed> shaderCodeOf(const std::filesystem::path& root)
{
    std::vector<fuzz::Seed> out;
    Result<container::Pack> pack = container::Pack::open(resource(root, "System.psp"));
    if (!pack) {
        return out;
    }
    const shader::ShaderLoader loader(*pack);
    bool vertex = false;
    bool pixel = false;
    for (const container::AssetRecord* record : loader.programs()) {
        Result<shader::Program> program = loader.loadProgram(*record);
        if (!program) {
            continue;
        }
        bool& taken = program->stage == shader::Stage::Vertex ? vertex : pixel;
        if (!taken) {
            taken = true;
            out.push_back(seedOf(program->name, program->byteCode));
        }
    }
    return out;
}

/// The first `count` LZX frames of a console pack of the game, each with the
/// size and window unpackPack() would pass.
std::vector<fuzz::Seed> lzxFramesOf(const std::filesystem::path& path, size_t count)
{
    std::vector<fuzz::Seed> out;
    const Bytes bytes = readFile(path);
    Result<container::PackedPackHeader> header = container::readPackedPackHeader(bytes);
    if (!header) {
        return out;
    }
    u64 at = container::PackedPackHeader::kSize;
    while (out.size() < count && at + 6 <= bytes.size()) {
        const u32 frame = (static_cast<u32>(bytes[at + 4]) << 8) | bytes[at + 5];
        if (at + 6 + frame > bytes.size()) {
            break;
        }
        out.push_back(seedOf(path.filename().string() + " frame at " + std::to_string(at),
                             lzxInput(header->blockSize, 17,
                                      Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at + 6),
                                            bytes.begin() + static_cast<std::ptrdiff_t>(at + 6 + frame)))));
        at += 6 + frame;
    }
    return out;
}

/// The first sound file a pack of the game stores.
Bytes firstSoundOf(const std::filesystem::path& path)
{
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return {};
    }
    for (const container::AssetRecord& record : pack->assetRecords()) {
        if (Result<audio::SoundEffect> sound = audio::soundEffectData(*pack, record)) {
            return Bytes(sound->data.begin(), sound->data.end());
        }
    }
    return {};
}

const std::vector<Suite>& suites()
{
    static const std::vector<Suite> all = [] {
        const auto packs = [] {
            return std::vector<fuzz::Seed>{seedOf("mini pack", miniPack()),
                                           seedOf("sound pack", soundPack()),
                                           seedOf("system pack", fx::systemPack({fx::sendMinionVoice()})),
                                           seedOf("effect pack", effectPack()),
                                           seedOf("interface pack", layouts::interfacePack({layouts::testWindow()})),
                                           seedOf("picture pack", picturePack()),
                                           seedOf("environment pack", environmentPack()),
                                           seedOf("text pack", textPack())};
        };
        const auto only = [](std::vector<fuzz::Seed> seeds) { return [seeds] { return seeds; }; };
        const std::string rockGiant = "Expansion/SplitScreenPack/Resources/Exp - MP Rock Giant Boss.prp";
        const std::string walkPlane = "Resources/State Block Invisible WalkPlane.prp";
        const std::string plunder = "Maps/mpmaps/2P_Plunder.omp";
        const std::string slaveCamp = "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp";

        std::vector<Suite> out;
        out.push_back({{"pack", runPack},
                       packs,
                       gameFiles({rockGiant, walkPlane}),
                       gameFiles({"Resources/System.psp", "Resources/MinionVoiceData_ITALIAN.pvp"})});
        out.push_back({{"set", runSet},
                       packs,
                       gameFiles({walkPlane, "Resources/Interface Patch.prp"}),
                       gameFiles({"Resources/System.psp"})});
        const auto none = [](const std::filesystem::path&) { return std::vector<fuzz::Seed>{}; };
        out.push_back({{"recipe", runRecipe}, only({seedOf("recipe", recipeSeed())}), none});
        out.push_back({{"slot", runSlot}, only({seedOf("slot", slotSeed())}), none});
        out.push_back({{"tree", runTree},
                       [packs] {
                           std::vector<fuzz::Seed> seeds = packs();
                           seeds.push_back(seedOf("map", syntheticMap()));
                           seeds.push_back(seedOf("environment file", presetFields().build()));
                           return seeds;
                       },
                       gameFiles({walkPlane, "Resources/CS Gates.prp"}),
                       gameFiles({plunder, rockGiant})});
        out.push_back({{"geometry", runGeometry},
                       only({seedOf("mini pack", miniPack())}),
                       gameFiles({walkPlane}),
                       gameFiles({"Resources/Props RedLightInn.prp", "Resources/CS Citadel.prp"})});
        out.push_back({{"textures", runTextures},
                       only({seedOf("mini pack", miniPack()), seedOf("picture pack", picturePack())}),
                       gameFiles({"Resources/PC Pack.prp"}),
                       gameFiles({"Resources/Props RedLightInn.prp"})});
        out.push_back({{"dds", runDds},
                       only({seedOf("dds", ddsFile()), seedOf("tga", tgaFile())}),
                       gameFiles({"Overlord_Start.dds"}),
                       gameFiles({"Overlord_Loading_ENG.dds"})});
        out.push_back({{"map", runMap},
                       only({seedOf("map", syntheticMap()), seedOf("states and zones", stateMap())}),
                       gameFiles({plunder}),
                       gameFiles({slaveCamp, "Maps/PlayerMap.omp"})});
        out.push_back({{"lua", runLua},
                       only({seedOf("chunk", luaChunk()), seedOf("game shaped chunk", gameShapedChunk())}),
                       [plunder](const std::filesystem::path& root) { return luaChunksOf(root / plunder, 2); },
                       [slaveCamp](const std::filesystem::path& root) { return luaChunksOf(root / slaveCamp, 6); }});
        out.push_back(
            {{"audio", runAudio},
             only({seedOf("pcm wave", sounds::tinyWave()), seedOf("ima wave", imaWave()),
                   seedOf("mp3", sounds::silentMp3(3))}),
             [](const std::filesystem::path& root) {
                 std::vector<fuzz::Seed> seeds = filesOf(root, {"Language/ENGLISH/D3_MAIN/D3_MAIN@201@10.mp3"});
                 seeds.push_back(seedOf("wave of CS Citadel.prp", firstSoundOf(resource(root, "CS Citadel.prp"))));
                 return seeds;
             },
             gameFiles({"Language/ENGLISH/D5_MAIN/D5_MAIN@203@20.mp3"})});
        out.push_back({{"sound pack", runSoundPack},
                       only({seedOf("sound pack", soundPack())}),
                       gameFiles({"Resources/CS Citadel.prp"}),
                       gameFiles({"Resources/MinionVoiceData_ITALIAN.pvp"})});
        out.push_back(
            {{"bink", runBink}, only({seedOf("header", binkHeader())}), [](const std::filesystem::path& root) {
                 return std::vector<fuzz::Seed>{
                     seedOf("Title_Publisher.bik", readHead(root / "Video" / "Title_Publisher.bik", 512))};
             }});
        out.push_back({{"shader code", runShaderCode},
                       only({seedOf("vertex", shaderTokens(true)), seedOf("pixel", shaderTokens(false))}),
                       shaderCodeOf});
        out.push_back({{"shader pack", runShaderPack},
                       only({}),
                       [](const std::filesystem::path&) { return std::vector<fuzz::Seed>{}; },
                       gameFiles({"Resources/System.psp"})});
        out.push_back({{"effects", runEffects},
                       only({seedOf("effect pack", effectPack()),
                             seedOf("system pack", fx::systemPack({fx::sendMinionVoice()}))}),
                       gameFiles({rockGiant}),
                       gameFiles({"Resources/System.psp"})});
        out.push_back({{"layouts", runLayouts},
                       only({seedOf("interface pack", layouts::interfacePack({layouts::testWindow()}))}),
                       gameFiles({"Resources/Interface Patch.prp"})});
        out.push_back({{"text", runText},
                       [] {
                           const std::string book = texts::workbook(texts::dictionaryRows());
                           return std::vector<fuzz::Seed>{seedOf("workbook", textOf(book)),
                                                          seedOf("8ld", texts::encrypt8ld(book, 3)),
                                                          seedOf("quests", texts::questFile())};
                       },
                       gameFiles({"amBXData/Effects/LifeForcePickup_RED.8ld", "Resources/System_Quests.spf"})});
        out.push_back({{"text rewrite", runTextRewrite},
                       [] {
                           const std::string book = texts::workbook(texts::dictionaryRows());
                           return std::vector<fuzz::Seed>{seedOf("workbook", textOf(book)),
                                                          seedOf("8ld", texts::encrypt8ld(book, 3))};
                       },
                       gameFiles({"Language/Tower_Titles.8ld"})});
        out.push_back(
            {{"utf8", runUtf8},
             only({seedOf("labels", textOf("Elf 1: \"Oberon\x92s blade...\" \x93\x94 caf\xE9 \x81\x8D")),
                   seedOf("utf8", textOf("Oberon\xE2\x80\x99s caf\xC3\xA9 \xF0\x9F\x98\x80 \xF4\x8F\xBF\xBF")),
                   seedOf("cut and stray", textOf("\xE2\x80 \xC2 \xF0\x9F\x98 \x80\xBF \xC0\xAF \xED\xA0\x80"))}),
             [](const std::filesystem::path& root) {
                 std::vector<fuzz::Seed> seeds;
                 const Bytes packed = readFile(root / "Language" / "Tower_Titles.8ld");
                 if (Result<Bytes> plain = text::decrypt8ld(packed)) {
                     seeds.push_back(seedOf("Tower_Titles.8ld text", std::move(*plain)));
                 }
                 return seeds;
             }});
        out.push_back({{"text pack", runTextPack},
                       only({seedOf("text pack", textPack())}),
                       gameFiles({"Resources/TutorialMessages.prp"})});
        out.push_back(
            {{"environment", runEnvironment},
             only({seedOf("environment file", presetFields().build()), seedOf("environment pack", environmentPack())}),
             gameFiles({"Maps/domain_03/Sub 01 - Blue Cave/Env_Bluecave.env", "Resources/Env Paladin - Temple.prp"})});
        out.push_back(
            {{"lzx", runLzx},
             only({seedOf("uncompressed", lzxInput(5, 17, lzx::uncompressedStream({'R', 'P', 'K', 0, 6}, false, 0))),
                   seedOf("verbatim", lzxInput(5, 17, lzx::verbatimStream())),
                   seedOf("translated", lzxInput(28, 17, lzx::uncompressedStream(Bytes(28, 0xE8), true, 100)))}),
             [](const std::filesystem::path& root) { return lzxFramesOf(root / "lightset2.dta", 2); },
             [](const std::filesystem::path& root) { return lzxFramesOf(root / "lightset3.dta", 6); }});
        out.push_back({{"console pack", runConsolePack},
                       only({seedOf("one block", consolePack(4096)), seedOf("blocks of 64", consolePack(64))}),
                       gameFiles({"lightset1.dta", "lightset2.dta", "lightset3.dta", "lightset4.dta", "lightset5.dta",
                                  "lightset6.dta", "diffuse1.clr"})});
        return out;
    }();
    return all;
}

/// The plain run: a few inputs of each kind per seed. Files of the game are
/// a thousand times larger than the synthetic ones and get fewer.
constexpr fuzz::Plan kSyntheticPlan{64, 160, 160, 32};
constexpr fuzz::Plan kGamePlan{16, 40, 40, 8};
constexpr fuzz::Plan kLongPlan{512, 4096, 4096, 1024};
constexpr fuzz::Plan kLongGamePlan{128, 512, 512, 128};

size_t seedBytes(const std::vector<fuzz::Seed>& seeds)
{
    size_t total = 0;
    for (const fuzz::Seed& seed : seeds) {
        total += seed.bytes.size();
    }
    return total;
}

/// Runs one suite and reports every failure by its input; a summary line per
/// target goes to stdout when TH_FUZZ_SUMMARY is set.
void runSuite(const Suite& suite, const std::vector<fuzz::Seed>& seeds, const fuzz::Plan& plan)
{
    // TH_FUZZ_ONLY names the one target to run, for a slow build such as the sanitizer one
    if (const char* only = std::getenv("TH_FUZZ_ONLY"); only != nullptr && suite.target.name != only) {
        return;
    }
    for (const fuzz::Seed& seed : seeds) {
        INFO(suite.target.name << " / " << seed.name);
        REQUIRE_FALSE(seed.bytes.empty());
    }
    const fuzz::Report report = fuzz::run(suite.target, seeds, plan, kRngSeed);
    if (std::getenv("TH_FUZZ_SUMMARY") != nullptr) {
        std::printf("fuzz %-12s seeds %zu (%zu bytes)  inputs %zu  %.2f s  slowest %.3f s (%s)\n",
                    suite.target.name.c_str(), seeds.size(), seedBytes(seeds), report.inputs, report.seconds,
                    report.slowest, report.slowestInput.c_str());
    }
    for (size_t i = 0; i < report.failures.size() && i < 12; ++i) {
        const fuzz::Failure& failure = report.failures[i];
        UNSCOPED_INFO(failure.input << ": " << failure.what << " [" << failure.saved.string() << "]");
    }
    CHECK(report.failures.empty());
}

} // namespace

TEST_CASE("the mutator makes the same inputs from the same seed, as many as the plan asks for", "[fuzz]")
{
    const Bytes seed = miniPack();
    const fuzz::Plan plan{5, 6, 7, 3};
    std::vector<std::string> first;
    std::vector<Bytes> firstInputs;
    fuzz::forEachMutation(seed, plan, 42, [&](const Bytes& input, const std::string& what) {
        first.push_back(what);
        firstInputs.push_back(input);
    });
    CHECK(first.size() == plan.perSeed());

    size_t index = 0;
    fuzz::forEachMutation(seed, plan, 42, [&](const Bytes& input, const std::string& what) {
        REQUIRE(index < first.size());
        CHECK(what == first[index]);
        CHECK(input == firstInputs[index]);
        ++index;
    });
    CHECK(index == first.size());

    // the cuts are prefixes, the other mutations keep the size
    for (size_t i = 0; i < first.size(); ++i) {
        if (i < plan.truncations) {
            CHECK(firstInputs[i].size() < seed.size());
            CHECK(std::equal(firstInputs[i].begin(), firstInputs[i].end(), seed.begin()));
        } else {
            CHECK(firstInputs[i].size() == seed.size());
        }
    }
    CHECK(first[0] == "cut at 0");
}

TEST_CASE("the fuzz checks catch an escaped exception and an allocation the input cannot justify", "[fuzz]")
{
    const Bytes input(100, u8{7});
    const fuzz::Target quiet{"quiet", [](ByteSpan bytes) { (void)Bytes(bytes.begin(), bytes.end()); }};
    CHECK(fuzz::runOne(quiet, input).empty());

    const fuzz::Target throwing{"throwing", [](ByteSpan) { throw ReadError("read past the end"); }};
    CHECK(fuzz::runOne(throwing, input) == "exception: read past the end");

    // a count taken from the bytes, the way a parser trusting its input reserves
    const fuzz::Target greedy{"greedy", [](ByteSpan bytes) {
                                  std::vector<u64> values;
                                  values.reserve(size_t{1} << (20 + bytes[0]));
                              }};
    // the standard library may add a few bytes of its own to a large block
    const std::string refused = fuzz::runOne(greedy, input);
    CHECK(refused.find("allocation of 10737418") == 0);
    CHECK(refused.find("bytes for an input of 100 bytes") != std::string::npos);
    CHECK(fuzz::allocationLimit(input.size()) < (u64{1} << 30));

    // a parser swallowing the failed allocation is still caught
    const fuzz::Target swallowing{"swallowing", [](ByteSpan) {
                                      try {
                                          std::vector<u8> huge(size_t{1} << 31);
                                      } catch (const std::bad_alloc&) {
                                      }
                                  }};
    CHECK_FALSE(fuzz::runOne(swallowing, input).empty());
}

// --- the inputs the fuzz runs found, each cut down to what breaks ---

TEST_CASE("a big list whose count cannot fit is refused before anything is reserved", "[fuzz]")
{
    // type 128: no small entries, then an int32 count of 1.9 million entries
    // of eight bytes each over a buffer of 13 bytes
    ByteWriter w;
    w.u8v(128);
    w.i32v(1'900'000);
    w.i32v(20);
    w.i32v(0);
    const Bytes bytes = w.take();
    const fuzz::Target target{"list",
                              [](ByteSpan input) { CHECK_FALSE(container::parseList(input, Span{0, input.size()})); }};
    CHECK(fuzz::runOne(target, bytes).empty());
}

TEST_CASE("an array read with a count from broken data fails before it allocates", "[fuzz]")
{
    const Bytes bytes(16, u8{1});
    const fuzz::Target target{"array", [](ByteSpan input) {
                                  ByteReader r(input);
                                  CHECK_THROWS_AS(r.readArray<u32>(0x7FFFFFFFu), ReadError);
                                  CHECK(r.readArray<u32>(4).size() == 4);
                              }};
    CHECK(fuzz::runOne(target, bytes).empty());
}

TEST_CASE("a script whose line info points far past any source is not laid out line by line", "[fuzz]")
{
    Result<script::LuaChunk> chunk = script::parseChunk(gameShapedChunk());
    REQUIRE(chunk);
    const Result<std::string> plain = script::decompile(*chunk);
    INFO((plain ? std::string() : plain.error().message));
    REQUIRE(plain);
    REQUIRE_FALSE(chunk->main.lineInfo.empty());

    // a corrupted byte of the line info made line 12 million out of line 3
    chunk->main.lineInfo.front() = 12'386'312;
    const fuzz::Target target{"decompile", [&chunk](ByteSpan) {
                                  const Result<std::string> text = script::decompile(*chunk);
                                  REQUIRE_FALSE(text);
                                  CHECK(text.error().message.find("lies past line 100000") != std::string::npos);
                              }};
    CHECK(fuzz::runOne(target, Bytes(1)).empty());

    // the last line a script may use still comes out where it was
    chunk->main.lineInfo.front() = 100'000;
    const Result<std::string> far = script::decompile(*chunk);
    REQUIRE(far);
    CHECK(std::count(far->begin(), far->end(), '\n') >= 100'000);
}

TEST_CASE("byte code naming a register or a jump target that is not there is refused, not followed", "[fuzz]")
{
    Result<script::LuaChunk> chunk = script::parseChunk(gameShapedChunk());
    REQUIRE(chunk);
    REQUIRE(script::decompile(*chunk));
    std::vector<u32>& code = chunk->main.code;
    const auto first = [&code](script::OpCode op) {
        return std::find_if(code.begin(), code.end(),
                            [op](u32 word) { return script::decodeInstruction(word).op() == op; });
    };

    SECTION("a call whose results run past register 255")
    {
        // A = 255 and C = 20: nineteen results from register 255 upwards
        const auto call = first(script::OpCode::Call);
        REQUIRE(call != code.end());
        *call = (*call & ~((0xFFu << 24) | (0x1FFu << 6))) | (255u << 24) | (20u << 6);
    }
    SECTION("a jump far behind the end of the code")
    {
        const auto jump = first(script::OpCode::Jmp);
        REQUIRE(jump != code.end());
        *jump = (*jump & 0xFF00003Fu) | (0x3FFFFu << 6); // the largest forward sBx
    }
    // what the text says is open; it has to come back as a value
    const fuzz::Target target{"decompile", [&chunk](ByteSpan) { (void)script::decompile(*chunk); }};
    CHECK(fuzz::runOne(target, Bytes(1)).empty());
    CHECK_FALSE(script::decompile(*chunk));
}

TEST_CASE("a terrain whose cell count wraps the size check keeps no size", "[fuzz]")
{
    // 2^31 x 2^31 cells of four bytes is 2^64 bytes, which wraps to zero
    ListBuilder terrain;
    terrain.add(30, maps::u32Bytes(0x80000000u));
    terrain.add(31, maps::u32Bytes(0x80000000u));
    terrain.add(33, Bytes(256, u8{0})); // as large as a synthetic map needs to be found
    ListBuilder main;
    main.add(20, terrain.build());
    main.add(21, maps::groupsBlock({{"BASE", {}}}));
    maps::addStartCamera(main);
    const Bytes file = maps::mapFileOf(main);
    const fuzz::Target target{"map", [](ByteSpan input) {
                                  const Result<map::Map> parsed = map::parseMap(input);
                                  REQUIRE(parsed);
                                  CHECK(parsed->terrain.width == 0);
                                  CHECK(parsed->terrain.height == 0);
                                  CHECK(parsed->terrain.cells.empty());
                              }};
    CHECK(fuzz::runOne(target, file).empty());
}

TEST_CASE("a TGA header larger than its pixels is refused before the pixels are allocated", "[fuzz]")
{
    for (const u8 type : {u8{2}, u8{10}}) {
        ByteWriter w;
        w.u8v(0);    // no id
        w.u8v(0);    // no colour map
        w.u8v(type); // stored or run length coded true colour
        w.bytes(Bytes(9, u8{0}));
        w.u16v(65535);
        w.u16v(65535);
        w.u8v(32);
        w.u8v(0x20);
        w.bytes(Bytes(10, u8{0x81})); // five run packets of two pixels and a half
        const Bytes file = w.take();
        INFO("image type " << int{type});
        const fuzz::Target target{"tga", [](ByteSpan input) { CHECK_FALSE(image::decodeTga(input)); }};
        CHECK(fuzz::runOne(target, file).empty());
    }
}

TEST_CASE("a wave file cut inside its data chunk decodes what is there", "[fuzz]")
{
    // the data chunk of the IMA ADPCM file declares 72 bytes, the cut leaves 1
    const Bytes wave = imaWave();
    const Bytes cut(wave.begin(), wave.begin() + 49);
    const fuzz::Target target{"wave", [](ByteSpan input) { (void)audio::decodeWav(input, "cut"); }};
    CHECK(fuzz::runOne(target, cut).empty());
    CHECK(fuzz::runOne(target, wave).empty());
    const Result<audio::AudioClip> whole = audio::decodeWav(wave, "whole");
    REQUIRE(whole);
    CHECK(whole->frameCount() == 130);
}

TEST_CASE("a stored text block whose path runs past its field is no block", "[fuzz]")
{
    Bytes bytes = textPack();
    {
        Result<container::Pack> pack = container::Pack::fromMemory(bytes);
        REQUIRE(pack);
        REQUIRE(text::storedTextBlock(*pack, container::packItem::kEditorXml));
    }
    // the length of the path, 17, follows "D:\Text" nowhere else in the pack
    const Bytes path{17, 0, 0, 0, 'D', ':', '\\', 'T', 'e', 'x', 't'};
    const auto at = std::search(bytes.begin(), bytes.end(), path.begin(), path.end());
    REQUIRE(at != bytes.end());
    *at = 200;
    const fuzz::Target target{"stored text", [](ByteSpan input) {
                                  Result<container::Pack> pack = openPack(input);
                                  REQUIRE(pack);
                                  CHECK_FALSE(text::storedTextBlock(*pack, container::packItem::kEditorXml));
                              }};
    CHECK(fuzz::runOne(target, bytes).empty());
}

TEST_CASE("the seeds of the console packs, the LZX streams and the map states read as they are", "[fuzz]")
{
    for (const u32 blockSize : {4096u, 64u}) {
        Result<container::Pack> pack = openPack(consolePack(blockSize));
        REQUIRE(pack);
        CHECK(pack->header().title == "Console");
        CHECK(pack->topList().has(container::kConsoleMarkerItem));
    }
    const Result<Bytes> verbatim = container::lzxDecode(lzx::verbatimStream(), 5, 17);
    REQUIRE(verbatim);
    CHECK(std::string(verbatim->begin(), verbatim->end()) == "ABBBC");

    const Result<map::Map> m = map::parseMap(stateMap(), "states.omp");
    REQUIRE(m);
    CHECK(m->states.size() == 2);
    CHECK(m->startState.present);
    CHECK(m->zoneEntityCount() == 2);
    std::vector<map::EnvironmentInfluencer> influencers(1);
    influencers[0].templateId = kZoneTemplate;
    const std::vector<map::EnvironmentZone> zones = map::environmentZones(*m, influencers);
    REQUIRE(zones.size() == 2);
    CHECK(zones[0].ownRange);
    CHECK_FALSE(zones[1].ownRange);

    const Result<map::EnvironmentPreset> preset = map::parseEnvironmentFile(presetFields().build());
    REQUIRE(preset);
    CHECK(preset->rangeEnd == 60.0f);
    CHECK(preset->hasSun);
    CHECK(preset->waterSpecularPower == 48.0f);
}

TEST_CASE("an LZX output size the stream cannot fill is not reserved up front", "[fuzz]")
{
    // five bytes of an uncompressed block asked to unpack to 4 GB
    const fuzz::Target stream{"lzx", [](ByteSpan input) {
                                  CHECK_FALSE(container::lzxDecode(input, 0xFFFFFFFFu, 17).ok());
                                  CHECK(container::lzxDecode(input, 5, 17).ok());
                              }};
    CHECK(fuzz::runOne(stream, lzx::uncompressedStream({'R', 'P', 'K', 0, 6}, false, 0)).empty());

    // a console pack whose size word and compressor header agree on 4 GB
    Bytes packed = consolePack(64);
    const u32 huge = 0xFFFFFFF0u;
    for (u32 i = 0; i < 4; ++i) {
        packed[i] = static_cast<u8>(huge >> (8 * i));
        packed[32 + i] = static_cast<u8>(huge >> (24 - 8 * i));
    }
    const fuzz::Target pack{"console pack", [](ByteSpan input) {
                                REQUIRE(container::readPackedPackHeader(input));
                                CHECK_FALSE(container::unpackPack(input).ok());
                            }};
    CHECK(fuzz::runOne(pack, packed).empty());
}

TEST_CASE("every parser survives the mutations of the synthetic files", "[fuzz]")
{
    for (const Suite& suite : suites()) {
        runSuite(suite, suite.synthetic(), kSyntheticPlan);
    }
}

TEST_CASE("every parser survives the mutations of files of the game", "[fuzz][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    for (const Suite& suite : suites()) {
        runSuite(suite, suite.game(root), kGamePlan);
    }
}

TEST_CASE("every parser survives many more mutations", "[.fuzzlong]")
{
    for (const Suite& suite : suites()) {
        runSuite(suite, suite.synthetic(), kLongPlan);
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        return;
    }
    for (const Suite& suite : suites()) {
        std::vector<fuzz::Seed> seeds = suite.game(root);
        for (fuzz::Seed& seed : suite.more(root)) {
            seeds.push_back(std::move(seed));
        }
        runSuite(suite, seeds, kLongGamePlan);
    }
}

TEST_CASE("one saved input runs through one target", "[.fuzzone]")
{
    // TH_FUZZ_TARGET names the target, TH_FUZZ_INPUT the file a failed run saved
    const char* name = std::getenv("TH_FUZZ_TARGET");
    const char* input = std::getenv("TH_FUZZ_INPUT");
    if (name == nullptr || input == nullptr) {
        SKIP("TH_FUZZ_TARGET and TH_FUZZ_INPUT are not set");
    }
    const Bytes bytes = readFile(file::fromUtf8(input));
    REQUIRE_FALSE(bytes.empty());
    for (const Suite& suite : suites()) {
        if (suite.target.name == name) {
            const std::string what = fuzz::runOne(suite.target, bytes);
            INFO(what);
            CHECK(what.empty());
            return;
        }
    }
    FAIL("no target named " << name);
}
