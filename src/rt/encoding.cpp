#include "rt/encoding.h"

namespace rt
{

static const char Base64Alphabet[]    = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char Base64UrlAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static String
Base64EncodeWith (const u8 * data, usize size, const char * alphabet, bool pad)
{
    String out;
    usize  i;
    u32    chunk;
    usize  remaining;

    out.Reserve ((size + 2) / 3 * 4);
    for (i = 0; i + 3 <= size; i += 3)
    {
        chunk = ((u32) data[i] << 16) | ((u32) data[i + 1] << 8) | (u32) data[i + 2];
        out.AppendChar (alphabet[(chunk >> 18) & 63]);
        out.AppendChar (alphabet[(chunk >> 12) & 63]);
        out.AppendChar (alphabet[(chunk >> 6) & 63]);
        out.AppendChar (alphabet[chunk & 63]);
    }
    remaining = size - i;
    if (remaining == 1)
    {
        chunk = (u32) data[i] << 16;
        out.AppendChar (alphabet[(chunk >> 18) & 63]);
        out.AppendChar (alphabet[(chunk >> 12) & 63]);
        if (pad)
        {
            out.Append ("==");
        }
    }
    else if (remaining == 2)
    {
        chunk = ((u32) data[i] << 16) | ((u32) data[i + 1] << 8);
        out.AppendChar (alphabet[(chunk >> 18) & 63]);
        out.AppendChar (alphabet[(chunk >> 12) & 63]);
        out.AppendChar (alphabet[(chunk >> 6) & 63]);
        if (pad)
        {
            out.AppendChar ('=');
        }
    }
    return out;
}

String
Base64Encode (const u8 * data, usize size)
{
    return Base64EncodeWith (data, size, Base64Alphabet, true);
}

String
Base64UrlEncode (const u8 * data, usize size)
{
    return Base64EncodeWith (data, size, Base64UrlAlphabet, false);
}

static i32
Base64Value (char c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z')
    {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9')
    {
        return c - '0' + 52;
    }
    if (c == '+' || c == '-')
    {
        return 62;
    }
    if (c == '/' || c == '_')
    {
        return 63;
    }
    return -1;
}

Result<Bytes>
Base64Decode (StrView text)
{
    Bytes out;
    usize i;
    u32   chunk;
    i32   bits;
    i32   value;
    char  c;

    chunk = 0;
    bits  = 0;
    for (i = 0; i < text.size; i++)
    {
        c = text.data[i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
        {
            continue;
        }
        if (c == '=')
        {
            break;
        }
        value = Base64Value (c);
        if (value < 0)
        {
            return Result<Bytes>::Fail (MakeError (ErrorKind::Parse, "invalid base64 character"));
        }
        chunk = (chunk << 6) | (u32) value;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.Push ((u8) (chunk >> bits));
        }
    }
    return Result<Bytes>::Ok (Move (out));
}

String
HexEncode (const u8 * data, usize size)
{
    static const char Digits[] = "0123456789abcdef";
    String            out;
    usize             i;

    out.Reserve (size * 2);
    for (i = 0; i < size; i++)
    {
        out.AppendChar (Digits[data[i] >> 4]);
        out.AppendChar (Digits[data[i] & 15]);
    }
    return out;
}

static i32
HexValue (char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

Result<Bytes>
HexDecode (StrView text)
{
    Bytes out;
    usize i;
    i32   high;
    i32   low;

    if (text.size % 2 != 0)
    {
        return Result<Bytes>::Fail (MakeError (ErrorKind::Parse, "odd-length hex string"));
    }
    for (i = 0; i < text.size; i += 2)
    {
        high = HexValue (text.data[i]);
        low  = HexValue (text.data[i + 1]);
        if (high < 0 || low < 0)
        {
            return Result<Bytes>::Fail (MakeError (ErrorKind::Parse, "invalid hex character"));
        }
        out.Push ((u8) ((high << 4) | low));
    }
    return Result<Bytes>::Ok (Move (out));
}

void
AppendUtf8 (String * out, u32 cp)
{
    if (cp < 0x80)
    {
        out->AppendChar ((char) cp);
    }
    else if (cp < 0x800)
    {
        out->AppendChar ((char) (0xC0 | (cp >> 6)));
        out->AppendChar ((char) (0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out->AppendChar ((char) (0xE0 | (cp >> 12)));
        out->AppendChar ((char) (0x80 | ((cp >> 6) & 0x3F)));
        out->AppendChar ((char) (0x80 | (cp & 0x3F)));
    }
    else
    {
        out->AppendChar ((char) (0xF0 | (cp >> 18)));
        out->AppendChar ((char) (0x80 | ((cp >> 12) & 0x3F)));
        out->AppendChar ((char) (0x80 | ((cp >> 6) & 0x3F)));
        out->AppendChar ((char) (0x80 | (cp & 0x3F)));
    }
}

}        // namespace rt
