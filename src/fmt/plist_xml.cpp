#include "fmt/plist.h"
#include "rt/encoding.h"
#include "rt/time.h"

#include <stdio.h>
#include <stdlib.h>

namespace fmt
{

static const i32 MaxDepth = 256;

struct XmlCursor
{
    const char * p;
    const char * end;
};

struct XmlTag
{
    rt::StrView name;
    bool        closing;             // </name>
    bool        self_closing;        // <name/>
};

static rt::Error
XmlError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

static bool
IsSpace (char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool
StartsWithText (const XmlCursor * cursor, rt::StrView text)
{
    return (usize) (cursor->end - cursor->p) >= text.size && rt::StrView (cursor->p, text.size).Equals (text);
}

// Skips until just after terminator. Returns false if the input ends first.
static bool
SkipPast (XmlCursor * cursor, rt::StrView terminator)
{
    while (cursor->p < cursor->end)
    {
        if (StartsWithText (cursor, terminator))
        {
            cursor->p += terminator.size;
            return true;
        }
        cursor->p++;
    }
    return false;
}

// Skips whitespace, the XML declaration, processing instructions, comments and DOCTYPE.
static bool
SkipMisc (XmlCursor * cursor)
{
    while (true)
    {
        while (cursor->p < cursor->end && IsSpace (*cursor->p))
        {
            cursor->p++;
        }
        if (StartsWithText (cursor, "<?"))
        {
            if (!SkipPast (cursor, "?>"))
            {
                return false;
            }
        }
        else if (StartsWithText (cursor, "<!--"))
        {
            if (!SkipPast (cursor, "-->"))
            {
                return false;
            }
        }
        else if (StartsWithText (cursor, "<!DOCTYPE"))
        {
            if (!SkipPast (cursor, ">"))
            {
                return false;
            }
        }
        else
        {
            return true;
        }
    }
}

static bool
ReadTag (XmlCursor * cursor, XmlTag * tag)
{
    const char * name_start;

    if (!SkipMisc (cursor) || cursor->p >= cursor->end || *cursor->p != '<')
    {
        return false;
    }
    cursor->p++;
    tag->closing      = false;
    tag->self_closing = false;
    if (cursor->p < cursor->end && *cursor->p == '/')
    {
        tag->closing = true;
        cursor->p++;
    }
    name_start = cursor->p;
    while (cursor->p < cursor->end && !IsSpace (*cursor->p) && *cursor->p != '>' && *cursor->p != '/')
    {
        cursor->p++;
    }
    tag->name = rt::StrView (name_start, (usize) (cursor->p - name_start));
    // Attributes (only <plist version="1.0"> has any) are skipped.
    while (cursor->p < cursor->end && *cursor->p != '>')
    {
        if (*cursor->p == '/' && cursor->p + 1 < cursor->end && cursor->p[1] == '>')
        {
            tag->self_closing = true;
        }
        cursor->p++;
    }
    if (cursor->p >= cursor->end)
    {
        return false;
    }
    cursor->p++;
    return !tag->name.Empty ();
}

static bool
DecodeEntity (rt::StrView entity, rt::String * out)
{
    u32   cp;
    usize i;
    char  c;

    if (entity.Equals ("lt"))
    {
        out->AppendChar ('<');
    }
    else if (entity.Equals ("gt"))
    {
        out->AppendChar ('>');
    }
    else if (entity.Equals ("amp"))
    {
        out->AppendChar ('&');
    }
    else if (entity.Equals ("quot"))
    {
        out->AppendChar ('"');
    }
    else if (entity.Equals ("apos"))
    {
        out->AppendChar ('\'');
    }
    else if (entity.size >= 2 && entity.data[0] == '#')
    {
        cp = 0;
        if (entity.data[1] == 'x' || entity.data[1] == 'X')
        {
            for (i = 2; i < entity.size; i++)
            {
                c = entity.data[i];
                if (c >= '0' && c <= '9')
                {
                    cp = cp * 16 + (u32) (c - '0');
                }
                else if (c >= 'a' && c <= 'f')
                {
                    cp = cp * 16 + (u32) (c - 'a' + 10);
                }
                else if (c >= 'A' && c <= 'F')
                {
                    cp = cp * 16 + (u32) (c - 'A' + 10);
                }
                else
                {
                    return false;
                }
            }
        }
        else
        {
            for (i = 1; i < entity.size; i++)
            {
                c = entity.data[i];
                if (c < '0' || c > '9')
                {
                    return false;
                }
                cp = cp * 10 + (u32) (c - '0');
            }
        }
        if (cp > 0x10FFFF)
        {
            return false;
        }
        rt::AppendUtf8 (out, cp);
    }
    else
    {
        return false;
    }
    return true;
}

// Reads character data up to the closing tag </name> and consumes that tag.
static bool
ReadText (XmlCursor * cursor, rt::StrView name, rt::String * out)
{
    const char * entity_start;
    XmlTag       tag;

    while (cursor->p < cursor->end && *cursor->p != '<')
    {
        if (*cursor->p == '&')
        {
            entity_start = cursor->p + 1;
            while (cursor->p < cursor->end && *cursor->p != ';')
            {
                cursor->p++;
            }
            if (cursor->p >= cursor->end || !DecodeEntity (rt::StrView (entity_start, (usize) (cursor->p - entity_start)), out))
            {
                return false;
            }
            cursor->p++;
            continue;
        }
        out->AppendChar (*cursor->p);
        cursor->p++;
    }
    if (StartsWithText (cursor, "<![CDATA["))
    {
        cursor->p += 9;
        entity_start = cursor->p;
        if (!SkipPast (cursor, "]]>"))
        {
            return false;
        }
        out->Append (rt::StrView (entity_start, (usize) (cursor->p - 3 - entity_start)));
        return ReadText (cursor, name, out);
    }
    if (!ReadTag (cursor, &tag))
    {
        return false;
    }
    return tag.closing && tag.name.Equals (name);
}

static rt::StrView
Trim (rt::StrView text)
{
    while (!text.Empty () && IsSpace (text.data[0]))
    {
        text = text.Sub (1, text.size - 1);
    }
    while (!text.Empty () && IsSpace (text.data[text.size - 1]))
    {
        text.size--;
    }
    return text;
}

static rt::Result<Plist> ParseValue (XmlCursor * cursor, const XmlTag & tag, i32 depth);

static rt::Result<Plist>
ParseDict (XmlCursor * cursor, i32 depth)
{
    Plist             dict;
    XmlTag            tag;
    rt::String        key;
    rt::Result<Plist> value;

    dict = Plist::MakeDict ();
    while (true)
    {
        if (!ReadTag (cursor, &tag))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: unterminated <dict>"));
        }
        if (tag.closing)
        {
            if (!tag.name.Equals ("dict"))
            {
                return rt::Result<Plist>::Fail (XmlError ("plist: mismatched </dict>"));
            }
            return rt::Result<Plist>::Ok (rt::Move (dict));
        }
        if (!tag.name.Equals ("key"))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: expected <key> in <dict>"));
        }
        key.Clear ();
        if (!tag.self_closing && !ReadText (cursor, "key", &key))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad <key>"));
        }
        if (!ReadTag (cursor, &tag) || tag.closing)
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: <key> without a value"));
        }
        value = ParseValue (cursor, tag, depth + 1);
        if (value.Failed ())
        {
            return value;
        }
        dict.keys.Push (rt::Move (key));
        dict.items.Push (rt::Move (value.value));
    }
}

static rt::Result<Plist>
ParseArray (XmlCursor * cursor, i32 depth)
{
    Plist             array;
    XmlTag            tag;
    rt::Result<Plist> value;

    array = Plist::MakeArray ();
    while (true)
    {
        if (!ReadTag (cursor, &tag))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: unterminated <array>"));
        }
        if (tag.closing)
        {
            if (!tag.name.Equals ("array"))
            {
                return rt::Result<Plist>::Fail (XmlError ("plist: mismatched </array>"));
            }
            return rt::Result<Plist>::Ok (rt::Move (array));
        }
        value = ParseValue (cursor, tag, depth + 1);
        if (value.Failed ())
        {
            return value;
        }
        array.items.Push (rt::Move (value.value));
    }
}

static rt::Result<Plist>
ParseValue (XmlCursor * cursor, const XmlTag & tag, i32 depth)
{
    rt::String            text;
    rt::StrView           trimmed;
    rt::Result<rt::Bytes> decoded;
    rt::String            number;
    char *                number_end;
    i64                   unix_seconds;
    Plist                 value;

    if (depth > MaxDepth)
    {
        return rt::Result<Plist>::Fail (XmlError ("plist: nested too deeply"));
    }
    if (tag.name.Equals ("dict"))
    {
        return tag.self_closing ? rt::Result<Plist>::Ok (Plist::MakeDict ()) : ParseDict (cursor, depth);
    }
    if (tag.name.Equals ("array"))
    {
        return tag.self_closing ? rt::Result<Plist>::Ok (Plist::MakeArray ()) : ParseArray (cursor, depth);
    }
    if (tag.name.Equals ("true") || tag.name.Equals ("false"))
    {
        if (!tag.self_closing && !ReadText (cursor, tag.name, &text))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad boolean"));
        }
        return rt::Result<Plist>::Ok (Plist::MakeBool (tag.name.Equals ("true")));
    }
    if (!tag.self_closing && !ReadText (cursor, tag.name, &text))
    {
        return rt::Result<Plist>::Fail (XmlError ("plist: unterminated value element"));
    }
    if (tag.name.Equals ("string"))
    {
        value      = Plist::MakeString ("");
        value.text = rt::Move (text);
        return rt::Result<Plist>::Ok (rt::Move (value));
    }
    trimmed = Trim (text.View ());
    if (tag.name.Equals ("integer"))
    {
        number = rt::String::From (trimmed);
        if (trimmed.StartsWith ("-"))
        {
            value = Plist::MakeInteger ((i64) strtoll (number.CStr (), &number_end, 0));
        }
        else
        {
            // Unsigned values above INT64_MAX keep their bit pattern.
            value = Plist::MakeInteger ((i64) strtoull (number.CStr (), &number_end, 0));
        }
        if (trimmed.Empty () || *number_end != '\0')
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad <integer>"));
        }
        return rt::Result<Plist>::Ok (rt::Move (value));
    }
    if (tag.name.Equals ("real"))
    {
        number = rt::String::From (trimmed);
        value  = Plist::MakeReal (strtod (number.CStr (), &number_end));
        if (trimmed.Empty () || *number_end != '\0')
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad <real>"));
        }
        return rt::Result<Plist>::Ok (rt::Move (value));
    }
    if (tag.name.Equals ("data"))
    {
        decoded = rt::Base64Decode (trimmed);
        if (decoded.Failed ())
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad base64 in <data>"));
        }
        value      = Plist::MakeData (nullptr, 0);
        value.data = rt::Move (decoded.value);
        return rt::Result<Plist>::Ok (rt::Move (value));
    }
    if (tag.name.Equals ("date"))
    {
        if (!rt::ParseIso8601 (trimmed, &unix_seconds))
        {
            return rt::Result<Plist>::Fail (XmlError ("plist: bad <date>"));
        }
        return rt::Result<Plist>::Ok (Plist::MakeDate ((f64) (unix_seconds - rt::AppleEpochOffset)));
    }
    return rt::Result<Plist>::Fail (XmlError ("plist: unknown element"));
}

rt::Result<Plist>
ParsePlistXml (const u8 * bytes, usize size)
{
    XmlCursor         cursor;
    XmlTag            tag;
    rt::Result<Plist> value;

    cursor.p   = (const char *) bytes;
    cursor.end = cursor.p + size;
    if (!ReadTag (&cursor, &tag) || tag.closing)
    {
        return rt::Result<Plist>::Fail (XmlError ("plist: no root element"));
    }
    if (!tag.name.Equals ("plist"))
    {
        return ParseValue (&cursor, tag, 0);
    }
    if (tag.self_closing)
    {
        return rt::Result<Plist>::Ok (Plist ());
    }
    if (!ReadTag (&cursor, &tag))
    {
        return rt::Result<Plist>::Fail (XmlError ("plist: empty <plist>"));
    }
    if (tag.closing)
    {
        return rt::Result<Plist>::Ok (Plist ());
    }
    value = ParseValue (&cursor, tag, 0);
    if (value.Failed ())
    {
        return value;
    }
    if (!ReadTag (&cursor, &tag) || !tag.closing || !tag.name.Equals ("plist"))
    {
        return rt::Result<Plist>::Fail (XmlError ("plist: expected </plist>"));
    }
    return value;
}

static void
AppendEscaped (rt::String * out, rt::StrView text)
{
    usize i;

    for (i = 0; i < text.size; i++)
    {
        switch (text.data[i])
        {
            case '<':
                out->Append ("&lt;");
                break;
            case '>':
                out->Append ("&gt;");
                break;
            case '&':
                out->Append ("&amp;");
                break;
            default:
                out->AppendChar (text.data[i]);
                break;
        }
    }
}

static void
AppendIndent (rt::String * out, i32 depth)
{
    i32 i;

    for (i = 0; i < depth; i++)
    {
        out->AppendChar ('\t');
    }
}

static void
WriteValue (rt::String * out, const Plist & value, i32 depth)
{
    usize      i;
    rt::String encoded;
    char       number[64];

    AppendIndent (out, depth);
    switch (value.type)
    {
        case PlistType::None:
            out->Append ("<string></string>\n");
            break;
        case PlistType::Dict:
            if (value.items.Empty ())
            {
                out->Append ("<dict/>\n");
                break;
            }
            out->Append ("<dict>\n");
            for (i = 0; i < value.keys.Size (); i++)
            {
                AppendIndent (out, depth + 1);
                out->Append ("<key>");
                AppendEscaped (out, value.keys[i].View ());
                out->Append ("</key>\n");
                WriteValue (out, value.items[i], depth + 1);
            }
            AppendIndent (out, depth);
            out->Append ("</dict>\n");
            break;
        case PlistType::Array:
            if (value.items.Empty ())
            {
                out->Append ("<array/>\n");
                break;
            }
            out->Append ("<array>\n");
            for (i = 0; i < value.items.Size (); i++)
            {
                WriteValue (out, value.items[i], depth + 1);
            }
            AppendIndent (out, depth);
            out->Append ("</array>\n");
            break;
        case PlistType::String:
            out->Append ("<string>");
            AppendEscaped (out, value.text.View ());
            out->Append ("</string>\n");
            break;
        case PlistType::Integer:
            out->AppendFormat ("<integer>%lld</integer>\n", (long long) value.integer);
            break;
        case PlistType::Uid:
            // XML has no UID type; CoreFoundation writes it as a dict with CF$UID.
            out->AppendFormat ("<dict>\n");
            AppendIndent (out, depth + 1);
            out->AppendFormat ("<key>CF$UID</key>\n");
            AppendIndent (out, depth + 1);
            out->AppendFormat ("<integer>%lld</integer>\n", (long long) value.integer);
            AppendIndent (out, depth);
            out->Append ("</dict>\n");
            break;
        case PlistType::Real:
            snprintf (number, sizeof (number), "%.17g", value.real);
            out->AppendFormat ("<real>%s</real>\n", number);
            break;
        case PlistType::Bool:
            out->Append (value.boolean ? "<true/>\n" : "<false/>\n");
            break;
        case PlistType::Data:
            encoded = rt::Base64Encode (value.data.Data (), value.data.Size ());
            out->Append ("<data>");
            out->Append (encoded.View ());
            out->Append ("</data>\n");
            break;
        case PlistType::Date:
            encoded = rt::FormatIso8601 ((i64) value.real + rt::AppleEpochOffset);
            out->AppendFormat ("<date>%s</date>\n", encoded.CStr ());
            break;
    }
}

rt::String
WritePlistXml (const Plist & root)
{
    rt::String out;

    out.Append ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                "<plist version=\"1.0\">\n");
    WriteValue (&out, root, 0);
    out.Append ("</plist>\n");
    return out;
}

}        // namespace fmt
