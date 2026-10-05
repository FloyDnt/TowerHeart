#pragma once

#include <th/lab/schema.hpp>

#include <span>

// The light block of the point lights (11.9): field 3080 of an entity of
// class (4,33,70,0) and field 70 of its template (7,33,70,0) hold the same
// eight fields, so both tables take them from here. The effect numbers rest
// on the three test templates of the game ("No Effect", "Flicker", "Fade"
// store 0, 1, 2), the falloff flag on the templates named "(LIN)" and "(Q)",
// the speed and value pair on the Avatar Light properties of the environment
// set, which name the same pair. Field 3026, one byte of 1 to 236, stays
// unnamed.
#define TH_POINT_LIGHT_BLOCK(field)                                                                                    \
    {                                                                                                                  \
        field,                                                                                                         \
        "light",                                                                                                       \
        FieldType::List,                                                                                               \
        "The point light: effect, falloff, colour, offset and radius.",                                                \
        Confidence::Fact,                                                                                              \
        true},                                                                                                         \
        {field "/3020",                                                                                                \
         "lightEffect",                                                                                                \
         FieldType::Int32,                                                                                             \
         "0 none, 1 flicker, 2 fade: the test templates No Effect, Flicker and Fade store 0, 1 and 2.",                \
         Confidence::Fact,                                                                                             \
         true},                                                                                                        \
        {field "/3021", "lightEffectSpeed", FieldType::Float32,                                                        \
         "Speed of the effect, 1 on 2 965 of the 3 704 lights; the pair the Avatar Light of a preset calls Effect "    \
         "Speed and Effect Value. One light of the game leaves it out.",                                               \
         Confidence::Hypothesis},                                                                                      \
        {field "/3022",          "lightEffectValue",                                                                   \
         FieldType::Float32,     "Depth of the effect, 0.5 or 1 on most lights.",                                      \
         Confidence::Hypothesis, true},                                                                                \
        {field "/3023",                                                                                                \
         "lightQuadratic",                                                                                             \
         FieldType::Int32,                                                                                             \
         "1 quadratic falloff, 0 linear: the templates named (LIN) store 0 and the one named (Q) 1; 3 202 of the "     \
         "3 704 lights of the maps are quadratic.",                                                                    \
         Confidence::Fact,                                                                                             \
         true},                                                                                                        \
        {field "/3024",    "lightColor",                                                                               \
         FieldType::Color, "Colour of the light, red in the low byte; ff8000 on the lanterns.",                        \
         Confidence::Fact, true},                                                                                      \
        {field "/3025", "lightOffset", FieldType::Vec3,                                                                \
         "Where the light sits relative to the entity: straight up on every light, (0, 2, 0) on 1 872 of them; "       \
         "19 lights leave it out and sit on their entity.",                                                            \
         Confidence::Fact},                                                                                            \
    {                                                                                                                  \
        field "/3027", "lightRadius", FieldType::Float32, "Radius of the light, 1 to 31 units; 4 to 20 on SlaveCamp.", \
            Confidence::Fact, true                                                                                     \
    }

namespace th::lab::tables {

/// One table per format note. Every table is constexpr data: the schema costs
/// nothing at start up and reads no file.
[[nodiscard]] std::span<const ClassSchema> models();
[[nodiscard]] std::span<const ClassSchema> materials();
[[nodiscard]] std::span<const ClassSchema> audio();
[[nodiscard]] std::span<const ClassSchema> maps();
[[nodiscard]] std::span<const ClassSchema> text();
[[nodiscard]] std::span<const ClassSchema> templates();
[[nodiscard]] std::span<const ClassSchema> packs();
[[nodiscard]] std::span<const ClassSchema> interfaceLayouts();

} // namespace th::lab::tables
