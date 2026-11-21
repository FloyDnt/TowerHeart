#pragma once

// The parts of the stb package this module builds on: a PNG reader, the colour
// and alpha block encoders of DXT and a resizer. One translation unit holds
// their code (codec_stb.cpp), compiled quietly and with every function static,
// so nothing of it is seen outside this module.

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/encode.hpp>

namespace th::image::stb {

/// A PNG read into RGBA8, rows top first.
[[nodiscard]] Result<Rgba8Picture> readPng(ByteSpan data);

/// The eight bytes of a colour block (c0, c1, sixteen two bit indices) for
/// sixteen RGBA8 texels in rows of four; the alpha is not looked at, and c0 is
/// never below c1, so the block decodes in the four colour mode.
void colourBlock(u8* out, const u8* rgba16);

/// The sixteen bytes of a DXT5 block: the alpha ramp, then the colour block.
void dxt5Block(u8* out, const u8* rgba16);

/// `in` scaled into `out`, whose width and height say the size and whose
/// pixels are sized for it; four channels each on its own, the bytes taken as
/// linear values.
[[nodiscard]] bool resize(const Rgba8Picture& in, Rgba8Picture& out);

/// The `size` bytes a zlib stream inflates to, with the decoder of the PNG
/// reader; refused when the stream is broken or holds another count.
[[nodiscard]] Result<Bytes> inflate(ByteSpan stream, size_t size);

} // namespace th::image::stb
