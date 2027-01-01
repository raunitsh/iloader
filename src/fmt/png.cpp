#include "fmt/png.h"
#include "fmt/inflate.h"

namespace fmt
{

static void
WriteChunk (rt::Bytes * out, const char * type, const rt::Bytes & data)
{
    u32 crc;

    rt::PushU32Be (out, (u32) data.Size ());
    rt::BytesAppend (out, type, 4);
    out->Append (data.Data (), data.Size ());
    crc = Crc32Update (0, (const u8 *) type, 4);
    crc = Crc32Update (crc, data.Data (), data.Size ());
    rt::PushU32Be (out, crc);
}

static u32
Adler32 (const u8 * data, usize size)
{
    u32   a;
    u32   b;
    usize i;

    a = 1;
    b = 0;
    for (i = 0; i < size; i++)
    {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

rt::Bytes
WritePng (const u32 * pixels, i32 width, i32 height)
{
    rt::Bytes out;
    rt::Bytes header;
    rt::Bytes raw;
    rt::Bytes compressed;
    rt::Bytes stream;
    i32       x;
    i32       y;
    u32       pixel;
    u32       alpha;

    rt::BytesAppend (&out, "\x89PNG\r\n\x1a\n", 8);
    rt::PushU32Be (&header, (u32) width);
    rt::PushU32Be (&header, (u32) height);
    header.Push (8);        // Bit depth.
    header.Push (6);        // RGBA.
    header.Push (0);
    header.Push (0);
    header.Push (0);
    WriteChunk (&out, "IHDR", header);

    raw.Reserve ((usize) (width * 4 + 1) * (usize) height);
    for (y = 0; y < height; y++)
    {
        raw.Push (0);        // No filter.
        for (x = 0; x < width; x++)
        {
            pixel = pixels[y * width + x];
            alpha = pixel >> 24;
            if (alpha == 0)
            {
                raw.Push (0);
                raw.Push (0);
                raw.Push (0);
                raw.Push (0);
                continue;
            }
            // Undo premultiplication.
            raw.Push ((u8) (((pixel >> 16) & 0xFF) * 255 / alpha));
            raw.Push ((u8) (((pixel >> 8) & 0xFF) * 255 / alpha));
            raw.Push ((u8) ((pixel & 0xFF) * 255 / alpha));
            raw.Push ((u8) alpha);
        }
    }
    compressed = Deflate (raw.Data (), raw.Size ());
    stream.Push (0x78);
    stream.Push (0x01);
    stream.Append (compressed.Data (), compressed.Size ());
    rt::PushU32Be (&stream, Adler32 (raw.Data (), raw.Size ()));
    WriteChunk (&out, "IDAT", stream);
    WriteChunk (&out, "IEND", rt::Bytes ());
    return out;
}

}        // namespace fmt
