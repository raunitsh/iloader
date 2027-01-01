#include "fmt/plist.h"
#include "rt/encoding.h"

#include <string.h>

namespace fmt
{

static const i32 MaxBinaryDepth = 256;

struct BinaryReader
{
    const u8 * bytes;
    usize      size;
    u8         offset_size;
    u8         ref_size;
    u64        object_count;
    u64        offset_table;
};

static rt::Error
BinaryError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

static u64
ReadSized (const u8 * p, usize width)
{
    u64   value;
    usize i;

    value = 0;
    for (i = 0; i < width; i++)
    {
        value = (value << 8) | p[i];
    }
    return value;
}

static bool
ObjectOffset (const BinaryReader * reader, u64 index, u64 * offset)
{
    u64 entry;

    if (index >= reader->object_count)
    {
        return false;
    }
    entry = reader->offset_table + index * reader->offset_size;
    if (entry + reader->offset_size > reader->size)
    {
        return false;
    }
    *offset = ReadSized (reader->bytes + entry, reader->offset_size);
    return *offset < reader->size - 32;
}

// Reads the element count that follows a marker; 0xF in the low nibble means an integer object follows.
static bool
ReadLength (const BinaryReader * reader, u64 * cursor, u8 low, u64 * length)
{
    u8    marker;
    usize width;

    if (low != 0xF)
    {
        *length = low;
        return true;
    }
    if (*cursor >= reader->size)
    {
        return false;
    }
    marker = reader->bytes[*cursor];
    if ((marker >> 4) != 0x1)
    {
        return false;
    }
    width = (usize) 1 << (marker & 0xF);
    if (width > 8 || *cursor + 1 + width > reader->size)
    {
        return false;
    }
    *length = ReadSized (reader->bytes + *cursor + 1, width);
    *cursor += 1 + width;
    return true;
}

static f64
ReadDouble (const u8 * p, usize width)
{
    u64 bits;
    u32 bits32;
    f64 value;
    f32 value32;

    if (width == 4)
    {
        bits32 = (u32) ReadSized (p, 4);
        memcpy (&value32, &bits32, 4);
        return (f64) value32;
    }
    bits = ReadSized (p, 8);
    memcpy (&value, &bits, 8);
    return value;
}

static rt::Result<Plist> ParseObject (const BinaryReader * reader, u64 index, i32 depth);

static rt::Result<Plist>
ParseContainer (const BinaryReader * reader, u8 high, u64 cursor, u64 count, i32 depth)
{
    Plist             out;
    u64               refs_end;
    u64               i;
    u64               ref;
    rt::Result<Plist> key;
    rt::Result<Plist> value;

    refs_end = cursor + count * reader->ref_size * (high == 0xD ? 2 : 1);
    if (count > reader->object_count || refs_end > reader->size)
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: container out of bounds"));
    }
    if (high == 0xD)
    {
        out = Plist::MakeDict ();
        for (i = 0; i < count; i++)
        {
            ref = ReadSized (reader->bytes + cursor + i * reader->ref_size, reader->ref_size);
            key = ParseObject (reader, ref, depth + 1);
            if (key.Failed ())
            {
                return key;
            }
            if (key.value.type != PlistType::String)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: dict key is not a string"));
            }
            ref   = ReadSized (reader->bytes + cursor + (count + i) * reader->ref_size, reader->ref_size);
            value = ParseObject (reader, ref, depth + 1);
            if (value.Failed ())
            {
                return value;
            }
            out.keys.Push (rt::Move (key.value.text));
            out.items.Push (rt::Move (value.value));
        }
        return rt::Result<Plist>::Ok (rt::Move (out));
    }
    out = Plist::MakeArray ();
    for (i = 0; i < count; i++)
    {
        ref   = ReadSized (reader->bytes + cursor + i * reader->ref_size, reader->ref_size);
        value = ParseObject (reader, ref, depth + 1);
        if (value.Failed ())
        {
            return value;
        }
        out.items.Push (rt::Move (value.value));
    }
    return rt::Result<Plist>::Ok (rt::Move (out));
}

static rt::Result<Plist>
ParseObject (const BinaryReader * reader, u64 index, i32 depth)
{
    u64        offset;
    u64        cursor;
    u8         marker;
    u8         high;
    u8         low;
    u64        length;
    usize      width;
    u64        i;
    u32        unit;
    u32        next;
    Plist      out;
    rt::String text;

    if (depth > MaxBinaryDepth)
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: nested too deeply"));
    }
    if (!ObjectOffset (reader, index, &offset))
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: bad object reference"));
    }
    marker = reader->bytes[offset];
    high   = (u8) (marker >> 4);
    low    = (u8) (marker & 0xF);
    cursor = offset + 1;
    switch (high)
    {
        case 0x0:
            if (marker == 0x08 || marker == 0x09)
            {
                return rt::Result<Plist>::Ok (Plist::MakeBool (marker == 0x09));
            }
            return rt::Result<Plist>::Ok (Plist ());
        case 0x1:
            width = (usize) 1 << low;
            if (width > 16 || cursor + width > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad integer"));
            }
            // 16-byte integers only appear for values above INT64_MAX; keep the low 64 bits.
            return rt::Result<Plist>::Ok (Plist::MakeInteger ((i64) ReadSized (reader->bytes + cursor + (width == 16 ? 8 : 0), width == 16 ? 8 : width)));
        case 0x2:
            width = (usize) 1 << low;
            if ((width != 4 && width != 8) || cursor + width > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad real"));
            }
            return rt::Result<Plist>::Ok (Plist::MakeReal (ReadDouble (reader->bytes + cursor, width)));
        case 0x3:
            if (cursor + 8 > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad date"));
            }
            return rt::Result<Plist>::Ok (Plist::MakeDate (ReadDouble (reader->bytes + cursor, 8)));
        case 0x4:
            if (!ReadLength (reader, &cursor, low, &length) || cursor + length > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad data"));
            }
            return rt::Result<Plist>::Ok (Plist::MakeData (reader->bytes + cursor, (usize) length));
        case 0x5:
        case 0x7:
            if (!ReadLength (reader, &cursor, low, &length) || cursor + length > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad string"));
            }
            return rt::Result<Plist>::Ok (Plist::MakeString (rt::StrView ((const char *) reader->bytes + cursor, (usize) length)));
        case 0x6:
            if (!ReadLength (reader, &cursor, low, &length) || cursor + length * 2 > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad utf-16 string"));
            }
            for (i = 0; i < length; i++)
            {
                unit = rt::ReadU16Be (reader->bytes + cursor + i * 2);
                if (unit >= 0xD800 && unit < 0xDC00 && i + 1 < length)
                {
                    next = rt::ReadU16Be (reader->bytes + cursor + (i + 1) * 2);
                    if (next >= 0xDC00 && next < 0xE000)
                    {
                        unit = 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
                        i++;
                    }
                }
                rt::AppendUtf8 (&text, unit);
            }
            out      = Plist::MakeString ("");
            out.text = rt::Move (text);
            return rt::Result<Plist>::Ok (rt::Move (out));
        case 0x8:
            width = (usize) low + 1;
            if (cursor + width > reader->size)
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad uid"));
            }
            return rt::Result<Plist>::Ok (Plist::MakeUid ((i64) ReadSized (reader->bytes + cursor, width)));
        case 0xA:
        case 0xC:
        case 0xD:
            if (!ReadLength (reader, &cursor, low, &length))
            {
                return rt::Result<Plist>::Fail (BinaryError ("bplist: bad container length"));
            }
            return ParseContainer (reader, high == 0xC ? (u8) 0xA : high, cursor, length, depth);
        default:
            return rt::Result<Plist>::Fail (BinaryError ("bplist: unknown object type"));
    }
}

rt::Result<Plist>
ParsePlistBinary (const u8 * bytes, usize size)
{
    BinaryReader reader;
    const u8 *   trailer;
    u64          top;

    if (size < 8 + 32 || memcmp (bytes, "bplist00", 8) != 0)
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: missing header"));
    }
    trailer             = bytes + size - 32;
    reader.bytes        = bytes;
    reader.size         = size;
    reader.offset_size  = trailer[6];
    reader.ref_size     = trailer[7];
    reader.object_count = rt::ReadU64Be (trailer + 8);
    top                 = rt::ReadU64Be (trailer + 16);
    reader.offset_table = rt::ReadU64Be (trailer + 24);
    if (reader.offset_size < 1 || reader.offset_size > 8 || reader.ref_size < 1 || reader.ref_size > 8 || reader.object_count == 0 || reader.object_count > size || reader.offset_table >= size - 32)
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: bad trailer"));
    }
    if (reader.offset_table + reader.object_count * reader.offset_size > size - 32)
    {
        return rt::Result<Plist>::Fail (BinaryError ("bplist: offset table out of bounds"));
    }
    return ParseObject (&reader, top, 0);
}

// --- Writer: objects are written depth-first without deduplication, references are 4 bytes wide.

struct BinaryWriter
{
    rt::Bytes    out;
    rt::Vec<u64> offsets;
};

static void
WriteMarkerWithLength (rt::Bytes * out, u8 high, u64 length)
{
    if (length < 15)
    {
        out->Push ((u8) (((u64) high << 4) | length));
        return;
    }
    out->Push ((u8) ((high << 4) | 0xF));
    if (length <= 0xFF)
    {
        out->Push (0x10);
        out->Push ((u8) length);
    }
    else if (length <= 0xFFFF)
    {
        out->Push (0x11);
        rt::PushU16Be (out, (u16) length);
    }
    else if (length <= 0xFFFFFFFFu)
    {
        out->Push (0x12);
        rt::PushU32Be (out, (u32) length);
    }
    else
    {
        out->Push (0x13);
        rt::PushU64Be (out, length);
    }
}

static bool
IsAscii (rt::StrView text)
{
    usize i;

    for (i = 0; i < text.size; i++)
    {
        if ((u8) text.data[i] >= 0x80)
        {
            return false;
        }
    }
    return true;
}

// Decodes UTF-8 into UTF-16 code units (invalid bytes become U+FFFD).
static void
Utf8ToUtf16 (rt::StrView text, rt::Vec<u16> * units)
{
    usize i;
    u32   cp;
    u8    c;
    usize extra;
    usize k;

    i = 0;
    while (i < text.size)
    {
        c = (u8) text.data[i];
        if (c < 0x80)
        {
            cp    = c;
            extra = 0;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            cp    = c & 0x1F;
            extra = 1;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            cp    = c & 0x0F;
            extra = 2;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            cp    = c & 0x07;
            extra = 3;
        }
        else
        {
            cp    = 0xFFFD;
            extra = 0;
        }
        if (extra > 0 && i + extra >= text.size)
        {
            units->Push (0xFFFD);
            return;
        }
        for (k = 1; k <= extra; k++)
        {
            cp = (cp << 6) | ((u8) text.data[i + k] & 0x3F);
        }
        i += 1 + extra;
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            units->Push ((u16) (0xD800 + (cp >> 10)));
            units->Push ((u16) (0xDC00 + (cp & 0x3FF)));
        }
        else
        {
            units->Push ((u16) cp);
        }
    }
}

static u32 WriteObject (BinaryWriter * writer, const Plist & value);

static u32
WriteObject (BinaryWriter * writer, const Plist & value)
{
    u32          index;
    rt::Vec<u32> refs;
    rt::Vec<u16> units;
    usize        i;
    u64          bits;

    index = (u32) writer->offsets.Size ();
    writer->offsets.Push (0);
    // Children first so their indices are known; this object's bytes are appended afterwards.
    if (value.type == PlistType::Dict)
    {
        for (i = 0; i < value.keys.Size (); i++)
        {
            refs.Push (WriteObject (writer, Plist::MakeString (value.keys[i].View ())));
        }
        for (i = 0; i < value.items.Size (); i++)
        {
            refs.Push (WriteObject (writer, value.items[i]));
        }
    }
    else if (value.type == PlistType::Array)
    {
        for (i = 0; i < value.items.Size (); i++)
        {
            refs.Push (WriteObject (writer, value.items[i]));
        }
    }
    writer->offsets[index] = writer->out.Size ();
    switch (value.type)
    {
        case PlistType::None:
            writer->out.Push (0x00);
            break;
        case PlistType::Bool:
            writer->out.Push (value.boolean ? 0x09 : 0x08);
            break;
        case PlistType::Integer:
            writer->out.Push (0x13);
            rt::PushU64Be (&writer->out, (u64) value.integer);
            break;
        case PlistType::Uid:
            writer->out.Push (0x87);
            rt::PushU64Be (&writer->out, (u64) value.integer);
            break;
        case PlistType::Real:
            memcpy (&bits, &value.real, 8);
            writer->out.Push (0x23);
            rt::PushU64Be (&writer->out, bits);
            break;
        case PlistType::Date:
            memcpy (&bits, &value.real, 8);
            writer->out.Push (0x33);
            rt::PushU64Be (&writer->out, bits);
            break;
        case PlistType::Data:
            WriteMarkerWithLength (&writer->out, 0x4, value.data.Size ());
            writer->out.Append (value.data.Data (), value.data.Size ());
            break;
        case PlistType::String:
            if (IsAscii (value.text.View ()))
            {
                WriteMarkerWithLength (&writer->out, 0x5, value.text.Size ());
                rt::BytesAppend (&writer->out, value.text.View ());
                break;
            }
            Utf8ToUtf16 (value.text.View (), &units);
            WriteMarkerWithLength (&writer->out, 0x6, units.Size ());
            for (i = 0; i < units.Size (); i++)
            {
                rt::PushU16Be (&writer->out, units[i]);
            }
            break;
        case PlistType::Array:
        case PlistType::Dict:
            WriteMarkerWithLength (&writer->out, value.type == PlistType::Dict ? 0xD : 0xA, value.items.Size ());
            for (i = 0; i < refs.Size (); i++)
            {
                rt::PushU32Be (&writer->out, refs[i]);
            }
            break;
    }
    return index;
}

rt::Bytes
WritePlistBinary (const Plist & root)
{
    BinaryWriter writer;
    u64          table_offset;
    usize        i;
    u8           trailer[32];

    rt::BytesAppend (&writer.out, "bplist00");
    WriteObject (&writer, root);
    table_offset = writer.out.Size ();
    for (i = 0; i < writer.offsets.Size (); i++)
    {
        rt::PushU64Be (&writer.out, writer.offsets[i]);
    }
    memset (trailer, 0, sizeof (trailer));
    trailer[6] = 8;
    trailer[7] = 4;
    rt::WriteU64Be (trailer + 8, writer.offsets.Size ());
    rt::WriteU64Be (trailer + 16, 0);
    rt::WriteU64Be (trailer + 24, table_offset);
    writer.out.Append (trailer, sizeof (trailer));
    return rt::Move (writer.out);
}

}        // namespace fmt
