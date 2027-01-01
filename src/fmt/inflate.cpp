// DEFLATE decoder modelled on zlib's puff.c (canonical Huffman decoding with count/symbol
// tables), plus a small fixed-Huffman encoder for writing archives.

#include "fmt/inflate.h"

#include <string.h>

namespace fmt
{

static const i32 MaxBits       = 15;
static const i32 MaxLitCodes   = 286;
static const i32 MaxDstCodes   = 30;
static const i32 FixedLitCodes = 288;

struct BitReader
{
    const u8 * data;
    usize      size;
    usize      position;
    u32        bit_buffer;
    i32        bit_count;
    bool       overrun;
};

struct Huffman
{
    i16 count[MaxBits + 1];        // Number of codes of each length.
    i16 symbol[FixedLitCodes];
};

static const u16 LengthBase[29]      = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const u16 LengthExtra[29]     = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const u16 DistBase[30]        = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const u16 DistExtra[30]       = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const u8  CodeLengthOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static rt::Error
InflateError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

static i32
ReadBits (BitReader * reader, i32 need)
{
    u32 value;

    value = reader->bit_buffer;
    while (reader->bit_count < need)
    {
        if (reader->position >= reader->size)
        {
            reader->overrun = true;
            return 0;
        }
        value |= (u32) reader->data[reader->position] << reader->bit_count;
        reader->position++;
        reader->bit_count += 8;
    }
    reader->bit_buffer = value >> need;
    reader->bit_count -= need;
    return (i32) (value & ((1u << need) - 1));
}

// Builds decoding tables from code lengths. Returns 0 for a complete code, >0 for an incomplete
// one (allowed only in limited cases), <0 for an over-subscribed (invalid) set.
static i32
BuildHuffman (Huffman * huffman, const i16 * lengths, i32 count)
{
    i32 symbol;
    i32 length;
    i32 left;
    i16 offsets[MaxBits + 1];

    for (length = 0; length <= MaxBits; length++)
    {
        huffman->count[length] = 0;
    }
    for (symbol = 0; symbol < count; symbol++)
    {
        huffman->count[lengths[symbol]]++;
    }
    if (huffman->count[0] == count)
    {
        return 0;
    }
    left = 1;
    for (length = 1; length <= MaxBits; length++)
    {
        left <<= 1;
        left -= huffman->count[length];
        if (left < 0)
        {
            return left;
        }
    }
    offsets[1] = 0;
    for (length = 1; length < MaxBits; length++)
    {
        offsets[length + 1] = (i16) (offsets[length] + huffman->count[length]);
    }
    for (symbol = 0; symbol < count; symbol++)
    {
        if (lengths[symbol] != 0)
        {
            huffman->symbol[offsets[lengths[symbol]]] = (i16) symbol;
            offsets[lengths[symbol]]++;
        }
    }
    return left;
}

static i32
Decode (BitReader * reader, const Huffman * huffman)
{
    i32 code;
    i32 first;
    i32 count;
    i32 index;
    i32 length;

    code  = 0;
    first = 0;
    index = 0;
    for (length = 1; length <= MaxBits; length++)
    {
        code |= ReadBits (reader, 1);
        count = huffman->count[length];
        if (code - count < first)
        {
            return huffman->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (reader->overrun)
        {
            return -1;
        }
    }
    return -1;
}

static rt::Status
InflateStored (BitReader * reader, rt::Bytes * out)
{
    u32 length;

    reader->bit_buffer = 0;
    reader->bit_count  = 0;
    if (reader->position + 4 > reader->size)
    {
        return rt::Status::Fail (InflateError ("inflate: truncated stored block"));
    }
    length = rt::ReadU16Le (reader->data + reader->position);
    if ((u16) ~length != rt::ReadU16Le (reader->data + reader->position + 2))
    {
        return rt::Status::Fail (InflateError ("inflate: stored block length mismatch"));
    }
    reader->position += 4;
    if (reader->position + length > reader->size)
    {
        return rt::Status::Fail (InflateError ("inflate: truncated stored block"));
    }
    out->Append (reader->data + reader->position, length);
    reader->position += length;
    return rt::Status::Ok ();
}

static rt::Status
InflateCodes (BitReader * reader, rt::Bytes * out, const Huffman * lengths, const Huffman * distances, usize limit)
{
    i32   symbol;
    i32   length;
    u32   distance;
    usize from;
    i32   i;

    while (true)
    {
        symbol = Decode (reader, lengths);
        if (symbol < 0 || reader->overrun)
        {
            return rt::Status::Fail (InflateError ("inflate: bad literal/length code"));
        }
        if (symbol < 256)
        {
            out->Push ((u8) symbol);
        }
        else if (symbol == 256)
        {
            return rt::Status::Ok ();
        }
        else
        {
            symbol -= 257;
            if (symbol >= 29)
            {
                return rt::Status::Fail (InflateError ("inflate: bad length symbol"));
            }
            length = LengthBase[symbol] + ReadBits (reader, LengthExtra[symbol]);
            symbol = Decode (reader, distances);
            if (symbol < 0 || symbol >= 30 || reader->overrun)
            {
                return rt::Status::Fail (InflateError ("inflate: bad distance code"));
            }
            distance = (u32) (DistBase[symbol] + ReadBits (reader, DistExtra[symbol]));
            if (distance > out->Size ())
            {
                return rt::Status::Fail (InflateError ("inflate: distance too far back"));
            }
            from = out->Size () - distance;
            // Copied byte by byte because the source may overlap what is being written.
            for (i = 0; i < length; i++)
            {
                out->Push ((*out)[from + (usize) i]);
            }
        }
        if (limit != 0 && out->Size () > limit)
        {
            return rt::Status::Fail (InflateError ("inflate: output larger than expected"));
        }
    }
}

static void
BuildFixedTables (Huffman * lengths, Huffman * distances)
{
    i16 code_lengths[FixedLitCodes];
    i32 symbol;

    for (symbol = 0; symbol < 144; symbol++)
    {
        code_lengths[symbol] = 8;
    }
    for (; symbol < 256; symbol++)
    {
        code_lengths[symbol] = 9;
    }
    for (; symbol < 280; symbol++)
    {
        code_lengths[symbol] = 7;
    }
    for (; symbol < FixedLitCodes; symbol++)
    {
        code_lengths[symbol] = 8;
    }
    BuildHuffman (lengths, code_lengths, FixedLitCodes);
    for (symbol = 0; symbol < MaxDstCodes; symbol++)
    {
        code_lengths[symbol] = 5;
    }
    BuildHuffman (distances, code_lengths, MaxDstCodes);
}

static rt::Status
ReadDynamicTables (BitReader * reader, Huffman * lengths, Huffman * distances)
{
    i32     literal_count;
    i32     distance_count;
    i32     code_count;
    i32     index;
    i32     symbol;
    i32     repeat;
    i16     length;
    i16     code_lengths[MaxLitCodes + MaxDstCodes];
    Huffman code_huffman;
    i32     error;

    literal_count  = ReadBits (reader, 5) + 257;
    distance_count = ReadBits (reader, 5) + 1;
    code_count     = ReadBits (reader, 4) + 4;
    if (literal_count > MaxLitCodes || distance_count > MaxDstCodes || reader->overrun)
    {
        return rt::Status::Fail (InflateError ("inflate: bad dynamic block counts"));
    }
    for (index = 0; index < 19; index++)
    {
        code_lengths[CodeLengthOrder[index]] = index < code_count ? (i16) ReadBits (reader, 3) : 0;
    }
    if (BuildHuffman (&code_huffman, code_lengths, 19) != 0)
    {
        return rt::Status::Fail (InflateError ("inflate: bad code length code"));
    }
    index = 0;
    while (index < literal_count + distance_count)
    {
        symbol = Decode (reader, &code_huffman);
        if (symbol < 0 || reader->overrun)
        {
            return rt::Status::Fail (InflateError ("inflate: bad code length symbol"));
        }
        if (symbol < 16)
        {
            code_lengths[index] = (i16) symbol;
            index++;
            continue;
        }
        length = 0;
        if (symbol == 16)
        {
            if (index == 0)
            {
                return rt::Status::Fail (InflateError ("inflate: repeat with no previous length"));
            }
            length = code_lengths[index - 1];
            repeat = 3 + ReadBits (reader, 2);
        }
        else if (symbol == 17)
        {
            repeat = 3 + ReadBits (reader, 3);
        }
        else
        {
            repeat = 11 + ReadBits (reader, 7);
        }
        if (index + repeat > literal_count + distance_count)
        {
            return rt::Status::Fail (InflateError ("inflate: too many code lengths"));
        }
        while (repeat > 0)
        {
            code_lengths[index] = length;
            index++;
            repeat--;
        }
    }
    if (code_lengths[256] == 0)
    {
        return rt::Status::Fail (InflateError ("inflate: no end-of-block code"));
    }
    error = BuildHuffman (lengths, code_lengths, literal_count);
    if (error < 0 || (error > 0 && literal_count - lengths->count[0] != 1))
    {
        return rt::Status::Fail (InflateError ("inflate: bad literal/length lengths"));
    }
    error = BuildHuffman (distances, code_lengths + literal_count, distance_count);
    if (error < 0 || (error > 0 && distance_count - distances->count[0] != 1))
    {
        return rt::Status::Fail (InflateError ("inflate: bad distance lengths"));
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Bytes>
Inflate (const u8 * data, usize size, usize expected_size)
{
    BitReader  reader;
    rt::Bytes  out;
    i32        last;
    i32        type;
    rt::Status status;
    Huffman    lengths;
    Huffman    distances;

    reader.data       = data;
    reader.size       = size;
    reader.position   = 0;
    reader.bit_buffer = 0;
    reader.bit_count  = 0;
    reader.overrun    = false;
    out.Reserve (expected_size);
    do
    {
        last = ReadBits (&reader, 1);
        type = ReadBits (&reader, 2);
        if (reader.overrun)
        {
            return rt::Result<rt::Bytes>::Fail (InflateError ("inflate: truncated stream"));
        }
        if (type == 0)
        {
            status = InflateStored (&reader, &out);
        }
        else if (type == 1)
        {
            BuildFixedTables (&lengths, &distances);
            status = InflateCodes (&reader, &out, &lengths, &distances, expected_size);
        }
        else if (type == 2)
        {
            status = ReadDynamicTables (&reader, &lengths, &distances);
            if (!status.Failed ())
            {
                status = InflateCodes (&reader, &out, &lengths, &distances, expected_size);
            }
        }
        else
        {
            status = rt::Status::Fail (InflateError ("inflate: invalid block type"));
        }
        if (status.Failed ())
        {
            return rt::Result<rt::Bytes>::Fail (status.error);
        }
    } while (last == 0);
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

// --- Encoder

struct BitWriter
{
    rt::Bytes * out;
    u32         bit_buffer;
    i32         bit_count;
};

static void
WriteBits (BitWriter * writer, u32 value, i32 count)
{
    writer->bit_buffer |= value << writer->bit_count;
    writer->bit_count += count;
    while (writer->bit_count >= 8)
    {
        writer->out->Push ((u8) writer->bit_buffer);
        writer->bit_buffer >>= 8;
        writer->bit_count -= 8;
    }
}

// Huffman codes are sent most significant bit first, unlike everything else in DEFLATE.
static void
WriteCode (BitWriter * writer, u32 code, i32 length)
{
    u32 reversed;
    i32 i;

    reversed = 0;
    for (i = 0; i < length; i++)
    {
        reversed = (reversed << 1) | ((code >> i) & 1);
    }
    WriteBits (writer, reversed, length);
}

static void
WriteLiteral (BitWriter * writer, i32 symbol)
{
    if (symbol < 144)
    {
        WriteCode (writer, (u32) (0x30 + symbol), 8);
    }
    else if (symbol < 256)
    {
        WriteCode (writer, (u32) (0x190 + symbol - 144), 9);
    }
    else if (symbol < 280)
    {
        WriteCode (writer, (u32) (symbol - 256), 7);
    }
    else
    {
        WriteCode (writer, (u32) (0xC0 + symbol - 280), 8);
    }
}

static void
WriteMatch (BitWriter * writer, i32 length, i32 distance)
{
    i32 code;

    code = 28;
    while (LengthBase[code] > length)
    {
        code--;
    }
    WriteLiteral (writer, 257 + code);
    WriteBits (writer, (u32) (length - LengthBase[code]), LengthExtra[code]);
    code = 29;
    while (DistBase[code] > distance)
    {
        code--;
    }
    WriteCode (writer, (u32) code, 5);
    WriteBits (writer, (u32) (distance - DistBase[code]), DistExtra[code]);
}

static const i32 HashBits   = 15;
static const i32 WindowSize = 32768;
static const i32 MaxChain   = 32;
static const i32 MinMatch   = 3;
static const i32 MaxMatch   = 258;

static u32
Hash3 (const u8 * p)
{
    return (((u32) p[0] << 16) | ((u32) p[1] << 8) | p[2]) * 2654435761u >> (32 - HashBits);
}

rt::Bytes
Deflate (const u8 * data, usize size)
{
    rt::Bytes    out;
    BitWriter    writer;
    rt::Vec<i32> head;
    rt::Vec<i32> previous;
    usize        position;
    u32          hash;
    i32          candidate;
    i32          chain;
    i32          best_length;
    i32          best_distance;
    i32          length;
    i32          limit;

    writer.out        = &out;
    writer.bit_buffer = 0;
    writer.bit_count  = 0;
    head.Resize ((usize) 1 << HashBits);
    memset (head.Data (), 0xFF, head.Size () * sizeof (i32));
    previous.Resize (size > 0 ? size : 1);
    // A single final block with fixed codes.
    WriteBits (&writer, 1, 1);
    WriteBits (&writer, 1, 2);
    position = 0;
    while (position < size)
    {
        best_length   = 0;
        best_distance = 0;
        if (position + MinMatch <= size)
        {
            hash      = Hash3 (data + position);
            candidate = head[hash];
            chain     = 0;
            limit     = (i32) (size - position < (usize) MaxMatch ? size - position : (usize) MaxMatch);
            while (candidate >= 0 && (i32) position - candidate <= WindowSize && chain < MaxChain)
            {
                length = 0;
                while (length < limit && data[(usize) candidate + (usize) length] == data[position + (usize) length])
                {
                    length++;
                }
                if (length > best_length)
                {
                    best_length   = length;
                    best_distance = (i32) position - candidate;
                    if (length == limit)
                    {
                        break;
                    }
                }
                candidate = previous[(usize) candidate];
                chain++;
            }
            previous[position] = head[hash];
            head[hash]         = (i32) position;
        }
        if (best_length >= MinMatch)
        {
            WriteMatch (&writer, best_length, best_distance);
            // Index the skipped positions so later matches can find them.
            for (length = 1; length < best_length; length++)
            {
                if (position + (usize) length + MinMatch <= size)
                {
                    hash                                = Hash3 (data + position + length);
                    previous[position + (usize) length] = head[hash];
                    head[hash]                          = (i32) (position + (usize) length);
                }
            }
            position += (usize) best_length;
        }
        else
        {
            WriteLiteral (&writer, data[position]);
            position++;
        }
    }
    WriteLiteral (&writer, 256);
    if (writer.bit_count > 0)
    {
        out.Push ((u8) writer.bit_buffer);
    }
    return out;
}

struct CrcTable
{
    u32 values[256];
};

static constexpr CrcTable
MakeCrcTable ()
{
    CrcTable table;
    u32      n;
    u32      c;
    i32      k;

    table = CrcTable ();
    for (n = 0; n < 256; n++)
    {
        c = n;
        for (k = 0; k < 8; k++)
        {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table.values[n] = c;
    }
    return table;
}

static constexpr CrcTable CrcValues = MakeCrcTable ();

u32
Crc32Update (u32 crc, const u8 * data, usize size)
{
    usize i;

    crc = ~crc;
    for (i = 0; i < size; i++)
    {
        crc = CrcValues.values[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

u32
Crc32 (const u8 * data, usize size)
{
    return Crc32Update (0, data, size);
}

}        // namespace fmt
