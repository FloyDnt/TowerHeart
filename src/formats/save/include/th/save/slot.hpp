#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/stage.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// A save slot of a profile (slotN.osg.tzf): the length of the stored bytes as a
// little endian u32, then a zlib stream. Inside, a big endian u32 1, "OSG\0",
// and the record (0,70,0,55) whose list keeps the state of the game: its field
// 20, a list, keeps in its own field 20 the meta values the scripts read and
// write by name (GetMetaInt, SetMetaInt, GetMetaBool), the layers of the maps
// among them by "<map id>@<group>". The values inside the lists are stored big
// endian, the headers of the lists as every list of the game.
namespace th::save {

/// One value of the meta table, in the order of the table.
struct MetaValue
{
    std::string name;
    i32 value = 0;

    friend bool operator==(const MetaValue&, const MetaValue&) = default;
};

/// What a slot tells a stage: its meta table.
struct Slot
{
    std::vector<MetaValue> meta;

    /// The table by name, the value GetMetaInt reads for each.
    [[nodiscard]] std::map<std::string, i32> metaInts() const;
};

/// The slot of the bytes of a slot file. Refused: a stream that does not
/// inflate to the length the file states, another magic, a table whose names
/// and values do not pair up.
[[nodiscard]] Result<Slot> readSlot(ByteSpan file);

/// The same from a file on disk, which is read and never written.
[[nodiscard]] Result<Slot> readSlotFile(const std::filesystem::path& path);

/// The meta ints a stage is laid with: the table of the slot `slot` (none when
/// empty), then the pairs of `pairs` over them (map::parseMetaInts).
[[nodiscard]] Result<map::MetaInts> metaIntsOf(const std::filesystem::path& slot, std::string_view pairs);

} // namespace th::save
