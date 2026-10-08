#pragma once

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <span>
#include <vector>

namespace th::container {

/// The identity writer: the lists and files the parsers hold, written back
/// byte for byte. Every header is re-emitted from the parsed entries, every
/// byte of data is copied from the file the list was read from, so the
/// bytes a parser does not understand come through untouched. A List
/// carries its header form (the type byte) and the section of every entry;
/// the writer never chooses a form for a list it was given.

/// Appends the header of `list` as the file stores it: the type byte, the
/// i32 count of a big list, the byte pairs, then the i32 pairs, each entry
/// in the section it carries and in the order of `entries`, with offsets
/// counted from the end of the header. Fails when the entries do not fit
/// the form the type byte names: a wide entry in a small list, an entry of
/// the byte section whose id or offset needs more than a byte, a number of
/// byte pairs other than the one the type byte counts.
[[nodiscard]] Status appendListHeader(ByteWriter& out, const List& list);

/// The header of `list` alone, as appendListHeader writes it.
[[nodiscard]] Result<Bytes> listHeaderBytes(const List& list);

/// The list with its data: the header from the entries, then every byte
/// from the end of the stored header to the end of the list's bounds copied
/// from `file`. The list must have been parsed from `file`.
[[nodiscard]] Result<Bytes> writeList(const List& list, ByteSpan file);

/// A pack: the 176 byte header with the payload size recomputed (the size
/// of the top list, which is the file size minus 192 on a file with a tail)
/// and every other byte copied, the top list, then the tail of the file when
/// it has one. A console pack is written as the unpacked image the Pack
/// holds; there is no compressor.
[[nodiscard]] Result<Bytes> writePack(const Pack& pack);

/// A file that is nothing but a list (.env, .spf): `list` must start at the
/// first byte of `file` and run to its end.
[[nodiscard]] Result<Bytes> writeBareList(const List& list, ByteSpan file);

/// The edit primitive: one entry of a file replaced by new bytes, and every
/// list above it laid out again. An entry is reached from a list at the top
/// of the file through a chain of lists, each stored in an entry of the one
/// before it, either directly or behind the four class bytes of a record.

/// One list of that chain, as parsed from the file, and the index into its
/// entries of the entry the chain goes on through (the replaced entry itself
/// on the last step).
struct ChainStep
{
    List list;
    size_t entry = 0;
};

/// What the edit did to one list of the chain.
struct ListChange
{
    u64 headerOffset = 0; // where the list starts in the file that was edited
    u64 oldSize = 0;      // header and data
    u64 newSize = 0;
    u8 oldType = 0;
    u8 newType = 0;
    size_t oldWide = 0; // entries in the i32 pairs
    size_t newWide = 0;
    /// The offsets of the entries behind the replaced one moved, so the header
    /// was laid out again by the game's rule (fitsBytePair). A list whose
    /// offsets stayed keeps the form it had, whatever rule built it.
    bool relaid = false;
    /// The type byte or the section of an entry differs from the stored one.
    bool formChanged = false;
};

/// The bytes an edit produced and the lists of its chain, the top list first.
struct EntryReplacement
{
    Bytes bytes;
    std::vector<ListChange> lists;
};

/// The top list of `chain` written with the entry its last step names
/// replaced by `entryBytes`. Entries behind a replaced one shift by the
/// difference in size; a list whose offsets moved takes the byte pairs for
/// every entry that fits one (id below 128, offset below 256) and the i32
/// pairs for the rest, and the big header exactly when one entry is wide.
/// Every other byte (the class bytes of a record, the data of the other
/// entries) is copied from `file`. Refused: a chain whose lists do not nest
/// in `file`, and a list that would need more than 127 byte pairs, which the
/// type byte cannot count and no file of the game shows a writer handling.
[[nodiscard]] Result<EntryReplacement> replaceEntry(ByteSpan file, std::span<const ChainStep> chain,
                                                    ByteSpan entryBytes);

/// A pack with one entry replaced: the chain starts at the top list of the
/// pack, the payload size is recomputed and the tail copied, as writePack()
/// does. `pack` is the plain pack; a console pack has no compressor.
[[nodiscard]] Result<EntryReplacement> replaceEntryInPack(ByteSpan pack, std::span<const ChainStep> chain,
                                                          ByteSpan entryBytes);

/// A file that is nothing but a list with one entry replaced: the chain starts
/// at the list that runs from the first byte of `file` to its last.
[[nodiscard]] Result<EntryReplacement> replaceEntryInBareList(ByteSpan file, std::span<const ChainStep> chain,
                                                              ByteSpan entryBytes);

} // namespace th::container
