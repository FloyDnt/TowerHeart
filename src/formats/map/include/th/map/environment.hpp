#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <string>
#include <vector>

namespace th::map {

/// Slots of the horizon colour ring (field 3050, 160 bytes): one colour per
/// 9 degree segment of the sky horizon mesh, which is a ring of exactly forty
/// quads. That the ring is what consumes the table is a hypothesis; the count
/// and the colour layout are read from the bytes.
inline constexpr size_t kEnvironmentHorizonSlots = 40;

/// An environment preset: a record (131,0,0,4) of a namespace branch of a
/// pack ("Default Day" in the system pack, "Blue cave_07" in an environment
/// pack), or the same field list bare in a stray .env file beside a map.
///
/// Field ids follow the property table of the game executable, which lists
/// the environment set members in this order: Range Start, Range End,
/// Fog Color, Fog Start, Fog End, Light Ambient, Light 0 Color, Light 0
/// DX/DY/DZ, Light 1 Color, Light 1 DX/DY/DZ - one id per property from 3020
/// to 3033, and the field types (float, packed colour, vector component)
/// match that order exactly. Packed colours store the bytes R, G, B upward
/// from the low address; the presets named after their fog colour ("Hell's
/// Kitchen Red Fog", "Dwarf_Indoor_HH_Blue") read correctly this way and
/// mirrored the other. A field a record does not carry keeps the default of
/// zero: the serialiser drops default-valued properties (a preset with the
/// sun straight down stores DY = -1 and no DX/DZ).
struct EnvironmentPreset
{
    std::string chunk;
    std::string name; // display name of the record
    u32 id = 0;       // global id, field 22

    Vec3 fogColour;     // 3022, 0..1 per channel
    f32 fogStart = 0;   // 3023, world units from the eye
    f32 fogEnd = 0;     // 3024; no fog when the band is empty
    Vec3 ambient;       // 3025 "Light Ambient"
    Vec3 light0Colour;  // 3026
    Vec3 light0Dir;     // 3027..3029, unit vector, points down on every preset
    Vec3 light1Colour;  // 3030
    Vec3 light1Dir;     // 3031..3033, unit vector
    Vec3 waterColour;   // 3057 (water surface tint)
    f32 waterAlpha = 0; // 3058, 0..1
    bool hasWater = false;
    std::array<Vec3, kEnvironmentHorizonSlots> horizon{}; // 3050

    [[nodiscard]] bool hasFog() const { return fogEnd > fogStart; }
};

/// Reads the preset with global id `id` out of the namespace branches of
/// `pack`. The pack is the one the top ten bits of the id name (id >> 22),
/// the same routing every other global id uses.
[[nodiscard]] Result<EnvironmentPreset> findEnvironmentPreset(const container::Pack& pack, u32 id);

/// Parses a bare .env file: the same fields without the record wrapper.
[[nodiscard]] Result<EnvironmentPreset> parseEnvironmentFile(ByteSpan data);

/// An Environment Influencer template, class (3,33,70,0): a zone entity of
/// this template blends the environment over to another preset when the
/// avatar enters it, which is how one map shows several lighting variants.
/// Field 19 of the record is the global id of that preset; stripped copies
/// of a template in cut-down packs store -1 there, read back as zero.
struct EnvironmentInfluencer
{
    u32 templateId = 0;    // field 22, the id map entities reference
    u32 environmentId = 0; // field 19; zero when the record names none
    std::string name;      // "Env Halfling Harvest"
};

/// Every influencer template of `pack`, in record order.
[[nodiscard]] std::vector<EnvironmentInfluencer> environmentInfluencers(const container::Pack& pack);

} // namespace th::map
