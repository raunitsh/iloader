#pragma once

#include "rt/bytes.h"
#include "rt/result.h"

namespace fmt
{

// Decodes a raw DEFLATE stream (RFC 1951, no zlib/gzip header). expected_size is a hint used to
// size the output and, when non-zero, as an upper bound that rejects oversized output.
rt::Result<rt::Bytes> Inflate (const u8 * data, usize size, usize expected_size);

// Encodes data as a raw DEFLATE stream using fixed Huffman codes and LZ77 matching.
rt::Bytes Deflate (const u8 * data, usize size);

u32 Crc32 (const u8 * data, usize size);
u32 Crc32Update (u32 crc, const u8 * data, usize size);

}        // namespace fmt
