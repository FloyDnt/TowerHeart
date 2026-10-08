#pragma once

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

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

} // namespace th::container
