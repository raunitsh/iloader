#include "fmt/zip.h"
#include "fmt/inflate.h"

namespace fmt
{

static const u32   LocalHeaderSignature   = 0x04034b50;
static const u32   CentralHeaderSignature = 0x02014b50;
static const u32   EndSignature           = 0x06054b50;
static const u32   End64Signature         = 0x06064b50;
static const u32   End64LocatorSignature  = 0x07064b50;
static const u16   MethodStored           = 0;
static const u16   MethodDeflate          = 8;
static const u32   UnixTypeMask           = 0170000;
static const u32   UnixSymlink            = 0120000;
static const u32   UnixDirectory          = 0040000;
static const usize SampleSize             = 64 * 1024;
static const u16   MadeByUnix             = (3 << 8) | 45;        // Unix, spec version 4.5.

static rt::Error
ZipError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

static bool
FindEnd (const u8 * data, usize size, usize * end_offset)
{
    usize lowest;
    usize i;

    if (size < 22)
    {
        return false;
    }
    lowest = size > 22 + 65535 ? size - 22 - 65535 : 0;
    for (i = size - 22 + 1; i > lowest; i--)
    {
        if (rt::ReadU32Le (data + i - 1) == EndSignature)
        {
            *end_offset = i - 1;
            return true;
        }
    }
    return false;
}

// Replaces 0xFFFFFFFF fields with their ZIP64 extra-field values, which appear in a fixed order.
static bool
ApplyZip64Extra (const u8 * extra, usize extra_size, ZipEntry * entry, bool size_overflow, bool compressed_overflow, bool offset_overflow)
{
    usize position;
    u16   id;
    u16   length;
    usize field;

    position = 0;
    while (position + 4 <= extra_size)
    {
        id     = rt::ReadU16Le (extra + position);
        length = rt::ReadU16Le (extra + position + 2);
        if (position + 4 + length > extra_size)
        {
            return false;
        }
        if (id == 0x0001)
        {
            field = position + 4;
            if (size_overflow)
            {
                if (field + 8 > position + 4 + length)
                {
                    return false;
                }
                entry->size = rt::ReadU64Le (extra + field);
                field += 8;
            }
            if (compressed_overflow)
            {
                if (field + 8 > position + 4 + length)
                {
                    return false;
                }
                entry->compressed_size = rt::ReadU64Le (extra + field);
                field += 8;
            }
            if (offset_overflow)
            {
                if (field + 8 > position + 4 + length)
                {
                    return false;
                }
                entry->local_header_offset = rt::ReadU64Le (extra + field);
            }
            return true;
        }
        position += 4 + (usize) length;
    }
    return !size_overflow && !compressed_overflow && !offset_overflow;
}

rt::Status
ZipReader::Open (const u8 * bytes, usize length)
{
    usize       end;
    u64         count;
    u64         directory_offset;
    u64         directory_size;
    u64         position;
    u64         locator;
    u64         end64;
    u64         i;
    ZipEntry    entry;
    u16         name_length;
    u16         extra_length;
    u16         comment_length;
    u16         made_by;
    u32         external;
    rt::StrView name;

    data = bytes;
    size = length;
    entries.Clear ();
    if (!FindEnd (data, size, &end))
    {
        return rt::Status::Fail (ZipError ("not a zip archive"));
    }
    count            = rt::ReadU16Le (data + end + 10);
    directory_size   = rt::ReadU32Le (data + end + 12);
    directory_offset = rt::ReadU32Le (data + end + 16);
    if (end >= 20 && rt::ReadU32Le (data + end - 20) == End64LocatorSignature)
    {
        locator = end - 20;
        end64   = rt::ReadU64Le (data + locator + 8);
        if (end64 + 56 > size || rt::ReadU32Le (data + end64) != End64Signature)
        {
            return rt::Status::Fail (ZipError ("zip: bad ZIP64 end record"));
        }
        count            = rt::ReadU64Le (data + end64 + 32);
        directory_size   = rt::ReadU64Le (data + end64 + 40);
        directory_offset = rt::ReadU64Le (data + end64 + 48);
    }
    if (directory_offset + directory_size > size || count > directory_size / 46 + 1)
    {
        return rt::Status::Fail (ZipError ("zip: central directory out of bounds"));
    }
    position = directory_offset;
    for (i = 0; i < count; i++)
    {
        if (position + 46 > size || rt::ReadU32Le (data + position) != CentralHeaderSignature)
        {
            return rt::Status::Fail (ZipError ("zip: bad central directory entry"));
        }
        made_by                   = rt::ReadU16Le (data + position + 4);
        entry.method              = rt::ReadU16Le (data + position + 10);
        entry.crc                 = rt::ReadU32Le (data + position + 16);
        entry.compressed_size     = rt::ReadU32Le (data + position + 20);
        entry.size                = rt::ReadU32Le (data + position + 24);
        name_length               = rt::ReadU16Le (data + position + 28);
        extra_length              = rt::ReadU16Le (data + position + 30);
        comment_length            = rt::ReadU16Le (data + position + 32);
        external                  = rt::ReadU32Le (data + position + 38);
        entry.local_header_offset = rt::ReadU32Le (data + position + 42);
        if (position + 46 + name_length + extra_length + comment_length > size)
        {
            return rt::Status::Fail (ZipError ("zip: central directory entry out of bounds"));
        }
        if (!ApplyZip64Extra (data + position + 46 + name_length, extra_length, &entry, entry.size == 0xFFFFFFFFu, entry.compressed_size == 0xFFFFFFFFu, entry.local_header_offset == 0xFFFFFFFFu))
        {
            return rt::Status::Fail (ZipError ("zip: bad ZIP64 extra field"));
        }
        name               = rt::StrView ((const char *) data + position + 46, name_length);
        entry.mode         = (made_by >> 8) == 3 ? external >> 16 : 0;
        entry.is_directory = name.EndsWith ("/") || (entry.mode & UnixTypeMask) == UnixDirectory;
        entry.is_symlink   = (entry.mode & UnixTypeMask) == UnixSymlink;
        if (name.EndsWith ("/"))
        {
            name.size--;
        }
        entry.path = rt::String::From (name);
        entries.Push (rt::Move (entry));
        position += 46 + (u64) name_length + extra_length + comment_length;
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Bytes>
ZipReader::Extract (const ZipEntry & entry) const
{
    u64                   start;
    rt::Result<rt::Bytes> inflated;

    if (entry.local_header_offset + 30 > size || rt::ReadU32Le (data + entry.local_header_offset) != LocalHeaderSignature)
    {
        return rt::Result<rt::Bytes>::Fail (ZipError ("zip: bad local header"));
    }
    start = entry.local_header_offset + 30 + rt::ReadU16Le (data + entry.local_header_offset + 26) + rt::ReadU16Le (data + entry.local_header_offset + 28);
    if (start + entry.compressed_size > size)
    {
        return rt::Result<rt::Bytes>::Fail (ZipError ("zip: entry data out of bounds"));
    }
    if (entry.method == MethodStored)
    {
        inflated = rt::Result<rt::Bytes>::Ok (rt::BytesFrom (data + start, (usize) entry.compressed_size));
    }
    else if (entry.method == MethodDeflate)
    {
        inflated = Inflate (data + start, (usize) entry.compressed_size, (usize) entry.size);
        if (inflated.Failed ())
        {
            return inflated;
        }
    }
    else
    {
        return rt::Result<rt::Bytes>::Fail (ZipError ("zip: unsupported compression method"));
    }
    if (inflated.value.Size () != entry.size || Crc32 (inflated.value.Data (), inflated.value.Size ()) != entry.crc)
    {
        return rt::Result<rt::Bytes>::Fail (ZipError ("zip: entry is corrupt (size or CRC mismatch)"));
    }
    return inflated;
}

ZipWriter::ZipWriter () :
    out (), central (), count (0)
{
}

// Uses plain 32-bit fields, switching to ZIP64 extra fields only for entries that need them.
void
ZipWriter::AddEntry (rt::StrView path, const u8 * stored, usize stored_size, usize size, u32 crc, u16 method, u32 mode)
{
    u64  offset;
    bool large;

    offset = out.Size ();
    large  = size >= 0xFFFFFFFFu || stored_size >= 0xFFFFFFFFu || offset >= 0xFFFFFFFFu;
    rt::PushU32Le (&out, LocalHeaderSignature);
    rt::PushU16Le (&out, large ? 45 : 20);
    rt::PushU16Le (&out, 0x0800);        // UTF-8 names.
    rt::PushU16Le (&out, method);
    rt::PushU16Le (&out, 0);             // Time.
    rt::PushU16Le (&out, 0x0021);        // Date: 1980-01-01.
    rt::PushU32Le (&out, crc);
    rt::PushU32Le (&out, large ? 0xFFFFFFFFu : (u32) stored_size);
    rt::PushU32Le (&out, large ? 0xFFFFFFFFu : (u32) size);
    rt::PushU16Le (&out, (u16) path.size);
    rt::PushU16Le (&out, large ? 20 : 0);
    rt::BytesAppend (&out, path);
    if (large)
    {
        rt::PushU16Le (&out, 0x0001);
        rt::PushU16Le (&out, 16);
        rt::PushU64Le (&out, size);
        rt::PushU64Le (&out, stored_size);
    }
    out.Append (stored, stored_size);

    rt::PushU32Le (&central, CentralHeaderSignature);
    rt::PushU16Le (&central, MadeByUnix);
    rt::PushU16Le (&central, large ? 45 : 20);
    rt::PushU16Le (&central, 0x0800);
    rt::PushU16Le (&central, method);
    rt::PushU16Le (&central, 0);
    rt::PushU16Le (&central, 0x0021);
    rt::PushU32Le (&central, crc);
    rt::PushU32Le (&central, large ? 0xFFFFFFFFu : (u32) stored_size);
    rt::PushU32Le (&central, large ? 0xFFFFFFFFu : (u32) size);
    rt::PushU16Le (&central, (u16) path.size);
    rt::PushU16Le (&central, large ? 28 : 0);
    rt::PushU16Le (&central, 0);        // Comment.
    rt::PushU16Le (&central, 0);        // Disk.
    rt::PushU16Le (&central, 0);        // Internal attributes.
    rt::PushU32Le (&central, mode << 16);
    rt::PushU32Le (&central, large ? 0xFFFFFFFFu : (u32) offset);
    rt::BytesAppend (&central, path);
    if (large)
    {
        rt::PushU16Le (&central, 0x0001);
        rt::PushU16Le (&central, 24);
        rt::PushU64Le (&central, size);
        rt::PushU64Le (&central, stored_size);
        rt::PushU64Le (&central, offset);
    }
    count++;
}

void
ZipWriter::AddFile (rt::StrView path, const u8 * data, usize size, u32 mode, bool compress)
{
    rt::Bytes compressed;
    rt::Bytes sample;
    u32       crc;

    crc = Crc32 (data, size);
    if (compress && size > SampleSize * 4)
    {
        // Already-compressed or encrypted content (most large app assets) doesn't shrink;
        // a sample decides before spending time on the whole file.
        sample   = Deflate (data, SampleSize);
        compress = sample.Size () < SampleSize * 9 / 10;
    }
    if (compress && size > 64)
    {
        compressed = Deflate (data, size);
        if (compressed.Size () < size)
        {
            AddEntry (path, compressed.Data (), compressed.Size (), size, crc, MethodDeflate, (mode & 07777) | 0100000);
            return;
        }
    }
    AddEntry (path, data, size, size, crc, MethodStored, (mode & 07777) | 0100000);
}

void
ZipWriter::AddDirectory (rt::StrView path)
{
    rt::String name;

    name = rt::String::From (path);
    if (!path.EndsWith ("/"))
    {
        name.AppendChar ('/');
    }
    AddEntry (name.View (), nullptr, 0, 0, 0, MethodStored, UnixDirectory | 0755);
}

void
ZipWriter::AddSymlink (rt::StrView path, rt::StrView target)
{
    AddEntry (path, (const u8 *) target.data, target.size, target.size, Crc32 ((const u8 *) target.data, target.size), MethodStored, UnixSymlink | 0755);
}

rt::Bytes
ZipWriter::Finish ()
{
    u64  directory_offset;
    u64  end64_offset;
    bool large;

    directory_offset = out.Size ();
    out.Append (central.Data (), central.Size ());
    large = count >= 0xFFFF || directory_offset >= 0xFFFFFFFFu || central.Size () >= 0xFFFFFFFFu;
    if (large)
    {
        end64_offset = out.Size ();
        rt::PushU32Le (&out, End64Signature);
        rt::PushU64Le (&out, 44);
        rt::PushU16Le (&out, MadeByUnix);
        rt::PushU16Le (&out, 45);
        rt::PushU32Le (&out, 0);
        rt::PushU32Le (&out, 0);
        rt::PushU64Le (&out, count);
        rt::PushU64Le (&out, count);
        rt::PushU64Le (&out, central.Size ());
        rt::PushU64Le (&out, directory_offset);
        rt::PushU32Le (&out, End64LocatorSignature);
        rt::PushU32Le (&out, 0);
        rt::PushU64Le (&out, end64_offset);
        rt::PushU32Le (&out, 1);
    }
    rt::PushU32Le (&out, EndSignature);
    rt::PushU16Le (&out, 0);
    rt::PushU16Le (&out, 0);
    rt::PushU16Le (&out, large ? 0xFFFF : (u16) count);
    rt::PushU16Le (&out, large ? 0xFFFF : (u16) count);
    rt::PushU32Le (&out, large ? 0xFFFFFFFFu : (u32) central.Size ());
    rt::PushU32Le (&out, large ? 0xFFFFFFFFu : (u32) directory_offset);
    rt::PushU16Le (&out, 0);
    return rt::Move (out);
}

}        // namespace fmt
