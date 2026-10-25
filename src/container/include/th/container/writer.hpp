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
    /// Entries of the list before and after the edit; they differ by one on
    /// the list an entry was put into or taken out of.
    size_t oldCount = 0;
    size_t newCount = 0;
    /// Entries took new ids: the list numbered its entries in order (0, 1,
    /// 2 ... or 1, 2, 3 ...) and an entry came or went in front of others,
    /// which moved their numbers. An entry put at the end or taken from it
    /// moves none.
    bool renumbered = false;
};

/// The bytes an edit produced and the lists of its chain, the top list first.
struct EntryReplacement
{
    Bytes bytes;
    std::vector<ListChange> lists;
};

/// What an edit does to the last list of its chain.
enum class EntryEditKind : u8
{
    Replace, // the entry the last step names takes new bytes
    Insert,  // a new entry goes in at the index of the last step, the size of the list to append
    Remove   // the entry the last step names goes out
};

struct EntryEdit
{
    EntryEditKind kind = EntryEditKind::Replace;
    u32 id = 0;     // Insert: the id of the new entry
    ByteSpan bytes; // Replace and Insert: the bytes of the entry
};

/// The top list of `chain` written with the edit applied to the last list.
/// A replaced entry changes size and the entries behind it shift (replaceEntry
/// below). An inserted or removed entry changes the count of the list, so that
/// list is always laid out again by the game's rule, whatever form it had; the
/// lists above are laid out again when their offsets move, as for a replaced
/// entry. The ids of the other entries of that list: a list that numbers its
/// entries in order from 0 or from 1 (every wrapped record list of the game's
/// files does, without a gap) counts them again, and the id of an inserted
/// entry has to be the number of its place; in any other list the ids stay
/// and an id the list already holds is refused. Refused as well: a chain whose
/// lists do not nest in `file`, an index past the entries, and a list that
/// would need more than 127 byte pairs.
[[nodiscard]] Result<EntryReplacement> editEntry(ByteSpan file, std::span<const ChainStep> chain,
                                                 const EntryEdit& edit);
[[nodiscard]] Result<EntryReplacement> editEntryInPack(ByteSpan pack, std::span<const ChainStep> chain,
                                                       const EntryEdit& edit);
[[nodiscard]] Result<EntryReplacement> editEntryInBareList(ByteSpan file, std::span<const ChainStep> chain,
                                                           const EntryEdit& edit);

/// A new entry with `id` and `bytes` at `index` of the last list of the chain
/// (the end of the list when `index` equals its size); the entry of the last
/// step is not read. See editEntry for the rules.
[[nodiscard]] Result<EntryReplacement> insertEntry(ByteSpan file, std::span<const ChainStep> chain, size_t index,
                                                   u32 id, ByteSpan bytes);
[[nodiscard]] Result<EntryReplacement> insertEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, size_t index,
                                                         u32 id, ByteSpan bytes);
[[nodiscard]] Result<EntryReplacement> insertEntryInBareList(ByteSpan file, std::span<const ChainStep> chain,
                                                             size_t index, u32 id, ByteSpan bytes);

/// The entry at `index` of the last list of the chain taken out; the entry of
/// the last step is not read.
[[nodiscard]] Result<EntryReplacement> removeEntry(ByteSpan file, std::span<const ChainStep> chain, size_t index);
[[nodiscard]] Result<EntryReplacement> removeEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, size_t index);
[[nodiscard]] Result<EntryReplacement> removeEntryInBareList(ByteSpan file, std::span<const ChainStep> chain,
                                                             size_t index);

/// One entry of a list built from scratch.
struct NewListEntry
{
    u32 id = 0;
    ByteSpan bytes;
};

/// A list built from scratch by the game's rule (fitsBytePair): the entries in
/// the order given, a byte pair for each one whose id is below 128 and whose
/// offset below 256, the big header exactly when one entry is wide. Refused
/// when more than 127 entries fit a byte pair or an offset does not fit an i32.
[[nodiscard]] Result<Bytes> buildList(std::span<const NewListEntry> entries);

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
