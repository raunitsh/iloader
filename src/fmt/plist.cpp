#include "fmt/plist.h"

namespace fmt
{

Plist::Plist () :
    type (PlistType::None), boolean (false), integer (0), real (0.0), text (), data (), keys (), items ()
{
}

Plist
Plist::MakeDict ()
{
    Plist out;

    out.type = PlistType::Dict;
    return out;
}

Plist
Plist::MakeArray ()
{
    Plist out;

    out.type = PlistType::Array;
    return out;
}

Plist
Plist::MakeString (rt::StrView value)
{
    Plist out;

    out.type = PlistType::String;
    out.text = rt::String::From (value);
    return out;
}

Plist
Plist::MakeInteger (i64 value)
{
    Plist out;

    out.type    = PlistType::Integer;
    out.integer = value;
    return out;
}

Plist
Plist::MakeReal (f64 value)
{
    Plist out;

    out.type = PlistType::Real;
    out.real = value;
    return out;
}

Plist
Plist::MakeBool (bool value)
{
    Plist out;

    out.type    = PlistType::Bool;
    out.boolean = value;
    return out;
}

Plist
Plist::MakeData (const void * bytes, usize size)
{
    Plist out;

    out.type = PlistType::Data;
    out.data = rt::BytesFrom (bytes, size);
    return out;
}

Plist
Plist::MakeDate (f64 seconds_since_2001)
{
    Plist out;

    out.type = PlistType::Date;
    out.real = seconds_since_2001;
    return out;
}

Plist
Plist::MakeUid (i64 value)
{
    Plist out;

    out.type    = PlistType::Uid;
    out.integer = value;
    return out;
}

Plist
Plist::Clone () const
{
    Plist out;
    usize i;

    out.type    = type;
    out.boolean = boolean;
    out.integer = integer;
    out.real    = real;
    out.text    = text.Clone ();
    out.data    = rt::BytesClone (data);
    for (i = 0; i < keys.Size (); i++)
    {
        out.keys.Push (keys[i].Clone ());
    }
    for (i = 0; i < items.Size (); i++)
    {
        out.items.Push (items[i].Clone ());
    }
    return out;
}

bool
Plist::Is (PlistType wanted) const
{
    return type == wanted;
}

usize
Plist::Count () const
{
    return items.Size ();
}

Plist *
Plist::Get (rt::StrView key)
{
    usize i;

    if (type != PlistType::Dict)
    {
        return nullptr;
    }
    for (i = 0; i < keys.Size (); i++)
    {
        if (keys[i].View ().Equals (key))
        {
            return &items[i];
        }
    }
    return nullptr;
}

const Plist *
Plist::Get (rt::StrView key) const
{
    usize i;

    if (type != PlistType::Dict)
    {
        return nullptr;
    }
    for (i = 0; i < keys.Size (); i++)
    {
        if (keys[i].View ().Equals (key))
        {
            return &items[i];
        }
    }
    return nullptr;
}

void
Plist::Set (rt::StrView key, Plist value)
{
    Plist * existing;

    RT_ASSERT (type == PlistType::Dict);
    existing = Get (key);
    if (existing != nullptr)
    {
        *existing = rt::Move (value);
        return;
    }
    keys.Push (rt::String::From (key));
    items.Push (rt::Move (value));
}

void
Plist::Remove (rt::StrView key)
{
    usize i;

    for (i = 0; i < keys.Size (); i++)
    {
        if (keys[i].View ().Equals (key))
        {
            keys.RemoveAt (i);
            items.RemoveAt (i);
            return;
        }
    }
}

rt::StrView
Plist::GetString (rt::StrView key) const
{
    const Plist * value;

    value = Get (key);
    if (value == nullptr || value->type != PlistType::String)
    {
        return rt::StrView ();
    }
    return value->text.View ();
}

i64
Plist::GetInteger (rt::StrView key, i64 fallback) const
{
    const Plist * value;

    value = Get (key);
    if (value == nullptr || value->type != PlistType::Integer)
    {
        return fallback;
    }
    return value->integer;
}

bool
Plist::GetBool (rt::StrView key, bool fallback) const
{
    const Plist * value;

    value = Get (key);
    if (value == nullptr || value->type != PlistType::Bool)
    {
        return fallback;
    }
    return value->boolean;
}

const rt::Bytes *
Plist::GetData (rt::StrView key) const
{
    const Plist * value;

    value = Get (key);
    if (value == nullptr || value->type != PlistType::Data)
    {
        return nullptr;
    }
    return &value->data;
}

void
Plist::Push (Plist value)
{
    RT_ASSERT (type == PlistType::Array);
    items.Push (rt::Move (value));
}

Plist *
Plist::At (usize index)
{
    return index < items.Size () ? &items[index] : nullptr;
}

const Plist *
Plist::At (usize index) const
{
    return index < items.Size () ? &items[index] : nullptr;
}

rt::Result<Plist>
ParsePlist (const u8 * bytes, usize size)
{
    if (size >= 8 && rt::StrView ((const char *) bytes, 8).Equals ("bplist00"))
    {
        return ParsePlistBinary (bytes, size);
    }
    return ParsePlistXml (bytes, size);
}

}        // namespace fmt
