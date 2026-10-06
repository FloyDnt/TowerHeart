#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace th::map {

struct Map;
class TemplateIndex;

/// The sky colour grid of a preset (field 3050, 160 bytes = 40 packed
/// colours): five bands from the horizon up to the zenith by eight sectors of
/// 45 degrees of azimuth, stored row by row. The Skydome vertex program of
/// the game reads a ColorTable of 45 entries indexed 9 * row + column, nine
/// columns per row being the eight sectors plus the first again for the
/// wrap; row 0 equals the fog colour on 96 of the 173 presets that store one
/// (the horizon fades into the fog), row 4 is the zenith. The vertex colours
/// of the sky meshes in the packs are white: the game computes the cell of
/// every vertex itself, so where exactly the five bands sit between the
/// horizon and the zenith is not in the files.
inline constexpr size_t kSkyRows = 5;
inline constexpr size_t kSkyColumns = 8;
inline constexpr size_t kSkyCells = kSkyRows * kSkyColumns;

/// Width of one azimuth sector of the grid in degrees. Column c is centred on
/// c * 45 degrees of atan2(z, x): on 34 of the 36 presets whose grid has one
/// column brighter than the rest, that column lies at the azimuth of the xz
/// part of the direction of light 0.
inline constexpr f32 kSkySectorDegrees = 45.0f;

/// An environment preset: a record (131,0,0,4) of a namespace branch of a
/// pack ("Default Day" in the system pack, "Blue cave_07" in an environment
/// pack), or the same field list bare in a stray .env file beside a map.
///
/// Field ids follow the property table of the game executable, which lists
/// the environment set members in this order: Range Start, Range End,
/// Fog Color, Fog Start, Fog End, Light Ambient, Light 0 Color, Light 0
/// DX/DY/DZ, Light 1 Color, Light 1 DX/DY/DZ - one id per property from 3020
/// to 3033, and the field types (float, packed colour, vector component)
/// match that order exactly. The table goes on with Sun Additive Color,
/// Glare Additive Red/Green/Blue (0-20), Sun Size, Glare Size, Sun Height,
/// Avatar Light Radius, Avatar Light Color, Avatar Light Effect Speed and
/// Avatar Light Effect Value, but the ids stop matching the order there:
/// 3034 to 3037 are stored by no record, 3038 is the sun colour, 3039 the one
/// glare number, 3042 the only colour of the run (the avatar light) and 4301
/// the only radius-like number (1 to 30, 10 on 173 of 192). The water fields
/// are named by the water property cluster of the executable and by the
/// constants of the Water program. Packed colours store the bytes R, G, B
/// upward from the low address; the presets named after their fog colour
/// ("Hell's Kitchen Red Fog", "Dwarf_Indoor_HH_Blue") read correctly this
/// way and mirrored the other. A field a record does not carry keeps its
/// default: the serialiser drops default-valued properties (a preset with
/// the sun straight down stores DY = -1 and no DX/DZ).
struct EnvironmentPreset
{
    std::string chunk;
    std::string name; // display name of the record
    u32 id = 0;       // global id, field 22

    /// 3020 / 3021 "Range Start" / "Range End": the radii of the zone of an
    /// Environment Influencer that stores none of its own (see
    /// EnvironmentZone), 10..120 and 15..200 over the game.
    f32 rangeStart = 0;
    f32 rangeEnd = 0;
    Vec3 fogColour;            // 3022, 0..1 per channel
    f32 fogStart = 0;          // 3023, world units from the eye
    f32 fogEnd = 0;            // 3024; no fog when the band is empty
    Vec3 ambient;              // 3025 "Light Ambient"
    Vec3 light0Colour;         // 3026
    Vec3 light0Dir;            // 3027..3029, unit vector, points down on every preset
    Vec3 light1Colour;         // 3030
    Vec3 light1Dir;            // 3031..3033, unit vector
    Vec3 sunColour;            // 3038 "Sun Additive Color", the SunColor of the Sun program
    bool hasSun = false;       // 3038 is stored on 105 of the 210 records
    f32 glareAdditive = 0;     // 3039 "Glare Additive (0-20)", 0.1..20; 3040 and 3041 are stored by no record
    Vec3 avatarLightColour;    // 3042 "Avatar Light Color"
    f32 avatarLightRadius = 0; // 4301, read as "Avatar Light Radius" (one witness: the range)
    Vec3 waterColour;          // 3057 "Water Color", the GlobalColor of the Water program
    f32 waterAlpha = 0;        // 3058 "Water Alpha (0.0-1.0)"
    bool hasWater = false;
    /// 3070: the SpecColor of the Water program, the colour of the highlight
    /// raised to waterSpecularPower; golden on the sunset presets, pale blue
    /// grey at night and in the caves.
    Vec3 waterSpecularColour;
    f32 waterSpecularPower = 0; // 3071 "Specular Power (1.0-64.0)", the pow of the Water program
    /// 3059 and 3067, read as "Wave A Scale" / "Wave B Scale" (the WaveScales
    /// xy of the WaterNormalMap program): a hypothesis by the names and the
    /// two uv scales of the program. 3067 is stored only when 3059 is not 1
    /// and then always equals it, so a missing B is A.
    f32 waveScaleA = 1.0f;
    f32 waveScaleB = 1.0f;
    std::array<Vec3, kSkyCells> sky{}; // 3050, row major: see kSkyRows

    [[nodiscard]] bool hasFog() const { return fogEnd > fogStart; }
    [[nodiscard]] const Vec3& skyColour(size_t row, size_t column) const { return sky[row * kSkyColumns + column]; }
};

/// Reads the preset with global id `id` out of the namespace branches of
/// `pack`. The pack is the one the top ten bits of the id name (id >> 22),
/// the same routing every other global id uses.
[[nodiscard]] Result<EnvironmentPreset> findEnvironmentPreset(const container::Pack& pack, u32 id);

/// Every preset record of `pack`, in record order; 210 over the 35 packs of
/// the game that carry any.
[[nodiscard]] std::vector<EnvironmentPreset> environmentPresets(const container::Pack& pack);

/// Parses a bare .env file: the same fields without the record wrapper.
[[nodiscard]] Result<EnvironmentPreset> parseEnvironmentFile(ByteSpan data);

/// An Environment Influencer template, class (3,33,70,0): a zone entity of
/// this template blends the environment over to another preset when the
/// avatar enters it, which is how one map shows several lighting variants.
/// Field 50 of the record holds { 19 -> global id of that preset }; stripped
/// copies of a template in cut-down packs store -1 there, read back as zero.
struct EnvironmentInfluencer
{
    u32 templateId = 0;    // field 22, the id map entities reference
    u32 environmentId = 0; // field 50/19; zero when the record names none
    std::string name;      // "Env Halfling Harvest"
};

/// Every influencer template of `pack`, in record order.
[[nodiscard]] std::vector<EnvironmentInfluencer> environmentInfluencers(const container::Pack& pack);

/// A zone of a map: an entity of class (0,33,70,0) whose template is an
/// Environment Influencer. 128 on the 37 maps of the game, 16 on the Mellow
/// Hills. The scripts switch zones on and off by the script name of the
/// entity (Enable("ENV_CORRUPTED_1") on the tower). The radii come from the
/// entity when it stores fields 63 and 64 (93 of 128) and from the Range
/// Start / Range End of the preset otherwise - the executable lists a
/// "Use Resource Defaults" property beside the influencer; that the two
/// pairs are the same radii is a hypothesis the ranges support (the six
/// zones of the WARRIOR_PRESENT layer of the Mellow Hills store 50..80 against
/// a preset of 40..60, the tower zones 1000..1000 over the whole map).
struct EnvironmentZone
{
    u32 entityId = 0;
    u32 group = 0;         // index into Map::groups
    u32 entity = 0;        // index inside that group
    u32 templateId = 0;    // field 11 of the entity
    u32 environmentId = 0; // the preset the zone switches to
    std::string templateName;
    std::string scriptName; // field 12 of the entity, what Enable / Disable name
    Vec3 position;
    f32 rangeStart = 0; // fields 63 / 64 of the entity, or the preset's pair
    f32 rangeEnd = 0;
    bool ownRange = false; // the entity stored the pair itself
};

/// The zones of `map`: every entity whose template is one of `influencers`.
/// A zone without a pair of its own leaves rangeStart / rangeEnd at zero for
/// the caller to fill from the preset, which this function cannot reach.
[[nodiscard]] std::vector<EnvironmentZone> environmentZones(const Map& map,
                                                            const std::vector<EnvironmentInfluencer>& influencers);

/// A zone with its preset looked up: the name for the reports and, where the
/// entity stored no radii, the Range Start / Range End of the preset in the
/// zone.
struct ResolvedZone
{
    EnvironmentZone zone;
    std::string presetName; // empty when no pack of the installation carries the preset
    bool presetFound = false;
};

/// Opens a pack file for resolveEnvironmentZones(): the cache of the caller.
using PackSource = std::function<Result<std::shared_ptr<const container::Pack>>(const std::filesystem::path&)>;

/// The zones of `map` resolved: the influencer templates come from the packs
/// of the resource table of the map (a cut-down copy naming no preset does
/// not shadow a full one), the presets from the pack their id names and then
/// those packs again (packsForGlobalId). In the order of the entities.
[[nodiscard]] std::vector<ResolvedZone> resolveEnvironmentZones(const Map& map, const TemplateIndex& templates,
                                                                const PackSource& packs);

} // namespace th::map
