#include "fmt/json.h"
#include "rt/encoding.h"

#include <stdio.h>
#include <stdlib.h>

namespace fmt
{

static const i32 MaxJsonDepth = 256;

struct JsonCursor
{
    const char * p;
    const char * end;
};

static rt::Error
JsonError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

static void
SkipSpace (JsonCursor * cursor)
{
    while (cursor->p < cursor->end && (*cursor->p == ' ' || *cursor->p == '\t' || *cursor->p == '\n' || *cursor->p == '\r'))
    {
        cursor->p++;
    }
}

static bool
ReadHex4 (JsonCursor * cursor, u32 * value)
{
    i32  i;
    char c;

    if (cursor->end - cursor->p < 4)
    {
        return false;
    }
    *value = 0;
    for (i = 0; i < 4; i++)
    {
        c = cursor->p[i];
        *value <<= 4;
        if (c >= '0' && c <= '9')
        {
            *value |= (u32) (c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            *value |= (u32) (c - 'a' + 10);
        }
        else if (c >= 'A' && c <= 'F')
        {
            *value |= (u32) (c - 'A' + 10);
        }
        else
        {
            return false;
        }
    }
    cursor->p += 4;
    return true;
}

static bool
ReadString (JsonCursor * cursor, rt::String * out)
{
    char c;
    u32  cp;
    u32  low;

    cursor->p++;        // Opening quote.
    while (cursor->p < cursor->end)
    {
        c = *cursor->p;
        cursor->p++;
        if (c == '"')
        {
            return true;
        }
        if (c != '\\')
        {
            out->AppendChar (c);
            continue;
        }
        if (cursor->p >= cursor->end)
        {
            return false;
        }
        c = *cursor->p;
        cursor->p++;
        switch (c)
        {
            case '"':
            case '\\':
            case '/':
                out->AppendChar (c);
                break;
            case 'b':
                out->AppendChar ('\b');
                break;
            case 'f':
                out->AppendChar ('\f');
                break;
            case 'n':
                out->AppendChar ('\n');
                break;
            case 'r':
                out->AppendChar ('\r');
                break;
            case 't':
                out->AppendChar ('\t');
                break;
            case 'u':
                if (!ReadHex4 (cursor, &cp))
                {
                    return false;
                }
                if (cp >= 0xD800 && cp < 0xDC00 && cursor->end - cursor->p >= 6 && cursor->p[0] == '\\' && cursor->p[1] == 'u')
                {
                    cursor->p += 2;
                    if (!ReadHex4 (cursor, &low))
                    {
                        return false;
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                rt::AppendUtf8 (out, cp);
                break;
            default:
                return false;
        }
    }
    return false;
}

static bool
MatchWord (JsonCursor * cursor, rt::StrView word)
{
    if ((usize) (cursor->end - cursor->p) < word.size || !rt::StrView (cursor->p, word.size).Equals (word))
    {
        return false;
    }
    cursor->p += word.size;
    return true;
}

static rt::Result<Plist>
ParseValue (JsonCursor * cursor, i32 depth)
{
    Plist             out;
    rt::String        key;
    rt::Result<Plist> item;
    const char *      start;
    bool              integral;
    rt::String        number;

    if (depth > MaxJsonDepth)
    {
        return rt::Result<Plist>::Fail (JsonError ("json: nested too deeply"));
    }
    SkipSpace (cursor);
    if (cursor->p >= cursor->end)
    {
        return rt::Result<Plist>::Fail (JsonError ("json: unexpected end"));
    }
    if (*cursor->p == '{')
    {
        cursor->p++;
        out = Plist::MakeDict ();
        SkipSpace (cursor);
        if (cursor->p < cursor->end && *cursor->p == '}')
        {
            cursor->p++;
            return rt::Result<Plist>::Ok (rt::Move (out));
        }
        while (true)
        {
            SkipSpace (cursor);
            key.Clear ();
            if (cursor->p >= cursor->end || *cursor->p != '"' || !ReadString (cursor, &key))
            {
                return rt::Result<Plist>::Fail (JsonError ("json: expected a string key"));
            }
            SkipSpace (cursor);
            if (cursor->p >= cursor->end || *cursor->p != ':')
            {
                return rt::Result<Plist>::Fail (JsonError ("json: expected ':'"));
            }
            cursor->p++;
            item = ParseValue (cursor, depth + 1);
            if (item.Failed ())
            {
                return item;
            }
            out.Set (key.View (), rt::Move (item.value));
            SkipSpace (cursor);
            if (cursor->p < cursor->end && *cursor->p == ',')
            {
                cursor->p++;
                continue;
            }
            if (cursor->p < cursor->end && *cursor->p == '}')
            {
                cursor->p++;
                return rt::Result<Plist>::Ok (rt::Move (out));
            }
            return rt::Result<Plist>::Fail (JsonError ("json: expected ',' or '}'"));
        }
    }
    if (*cursor->p == '[')
    {
        cursor->p++;
        out = Plist::MakeArray ();
        SkipSpace (cursor);
        if (cursor->p < cursor->end && *cursor->p == ']')
        {
            cursor->p++;
            return rt::Result<Plist>::Ok (rt::Move (out));
        }
        while (true)
        {
            item = ParseValue (cursor, depth + 1);
            if (item.Failed ())
            {
                return item;
            }
            out.Push (rt::Move (item.value));
            SkipSpace (cursor);
            if (cursor->p < cursor->end && *cursor->p == ',')
            {
                cursor->p++;
                continue;
            }
            if (cursor->p < cursor->end && *cursor->p == ']')
            {
                cursor->p++;
                return rt::Result<Plist>::Ok (rt::Move (out));
            }
            return rt::Result<Plist>::Fail (JsonError ("json: expected ',' or ']'"));
        }
    }
    if (*cursor->p == '"')
    {
        if (!ReadString (cursor, &key))
        {
            return rt::Result<Plist>::Fail (JsonError ("json: bad string"));
        }
        out      = Plist::MakeString ("");
        out.text = rt::Move (key);
        return rt::Result<Plist>::Ok (rt::Move (out));
    }
    if (MatchWord (cursor, "true"))
    {
        return rt::Result<Plist>::Ok (Plist::MakeBool (true));
    }
    if (MatchWord (cursor, "false"))
    {
        return rt::Result<Plist>::Ok (Plist::MakeBool (false));
    }
    if (MatchWord (cursor, "null"))
    {
        return rt::Result<Plist>::Ok (Plist ());
    }
    start    = cursor->p;
    integral = true;
    while (cursor->p < cursor->end && ((*cursor->p >= '0' && *cursor->p <= '9') || *cursor->p == '-' || *cursor->p == '+' || *cursor->p == '.' || *cursor->p == 'e' || *cursor->p == 'E'))
    {
        if (*cursor->p == '.' || *cursor->p == 'e' || *cursor->p == 'E')
        {
            integral = false;
        }
        cursor->p++;
    }
    if (cursor->p == start)
    {
        return rt::Result<Plist>::Fail (JsonError ("json: unexpected character"));
    }
    number = rt::String::From (rt::StrView (start, (usize) (cursor->p - start)));
    if (integral)
    {
        return rt::Result<Plist>::Ok (Plist::MakeInteger ((i64) strtoll (number.CStr (), nullptr, 10)));
    }
    return rt::Result<Plist>::Ok (Plist::MakeReal (strtod (number.CStr (), nullptr)));
}

rt::Result<Plist>
ParseJson (rt::StrView text)
{
    JsonCursor        cursor;
    rt::Result<Plist> value;

    cursor.p   = text.data;
    cursor.end = text.data + text.size;
    value      = ParseValue (&cursor, 0);
    if (value.Failed ())
    {
        return value;
    }
    SkipSpace (&cursor);
    if (cursor.p != cursor.end)
    {
        return rt::Result<Plist>::Fail (JsonError ("json: trailing characters"));
    }
    return value;
}

static void
WriteString (rt::String * out, rt::StrView text)
{
    usize i;
    u8    c;

    out->AppendChar ('"');
    for (i = 0; i < text.size; i++)
    {
        c = (u8) text.data[i];
        if (c == '"' || c == '\\')
        {
            out->AppendChar ('\\');
            out->AppendChar ((char) c);
        }
        else if (c == '\n')
        {
            out->Append ("\\n");
        }
        else if (c == '\r')
        {
            out->Append ("\\r");
        }
        else if (c == '\t')
        {
            out->Append ("\\t");
        }
        else if (c < 0x20)
        {
            out->AppendFormat ("\\u%04x", c);
        }
        else
        {
            out->AppendChar ((char) c);
        }
    }
    out->AppendChar ('"');
}

static void
WriteValue (rt::String * out, const Plist & value)
{
    usize      i;
    rt::String encoded;
    char       number[64];

    switch (value.type)
    {
        case PlistType::None:
            out->Append ("null");
            break;
        case PlistType::Dict:
            out->AppendChar ('{');
            for (i = 0; i < value.keys.Size (); i++)
            {
                if (i > 0)
                {
                    out->AppendChar (',');
                }
                WriteString (out, value.keys[i].View ());
                out->AppendChar (':');
                WriteValue (out, value.items[i]);
            }
            out->AppendChar ('}');
            break;
        case PlistType::Array:
            out->AppendChar ('[');
            for (i = 0; i < value.items.Size (); i++)
            {
                if (i > 0)
                {
                    out->AppendChar (',');
                }
                WriteValue (out, value.items[i]);
            }
            out->AppendChar (']');
            break;
        case PlistType::String:
            WriteString (out, value.text.View ());
            break;
        case PlistType::Integer:
        case PlistType::Uid:
            out->AppendFormat ("%lld", (long long) value.integer);
            break;
        case PlistType::Real:
        case PlistType::Date:
            snprintf (number, sizeof (number), "%.17g", value.real);
            out->Append (number);
            break;
        case PlistType::Bool:
            out->Append (value.boolean ? "true" : "false");
            break;
        case PlistType::Data:
            encoded = rt::Base64Encode (value.data.Data (), value.data.Size ());
            WriteString (out, encoded.View ());
            break;
    }
}

rt::String
WriteJson (const Plist & value)
{
    rt::String out;

    WriteValue (&out, value);
    return out;
}

}        // namespace fmt
