#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace fmt
{

enum class PlistType
{
    None,
    Dict,
    Array,
    String,
    Integer,
    Real,
    Bool,
    Data,
    Date,
    Uid
};

// A property list value. Dicts keep insertion order (keys and items are parallel).
struct Plist
{
    PlistType           type;
    bool                boolean;
    i64                 integer;        // Integer and Uid.
    f64                 real;           // Real, and Date as seconds since 2001-01-01 UTC.
    rt::String          text;           // String.
    rt::Bytes           data;           // Data.
    rt::Vec<rt::String> keys;           // Dict.
    rt::Vec<Plist>      items;          // Dict values or Array elements.

    Plist ();
    Plist (const Plist &)  = delete;
    Plist (Plist && other) = default;
    ~Plist ()              = default;

    Plist & operator= (const Plist &)  = delete;
    Plist & operator= (Plist && other) = default;

    static Plist MakeDict ();
    static Plist MakeArray ();
    static Plist MakeString (rt::StrView value);
    static Plist MakeInteger (i64 value);
    static Plist MakeReal (f64 value);
    static Plist MakeBool (bool value);
    static Plist MakeData (const void * bytes, usize size);
    static Plist MakeDate (f64 seconds_since_2001);
    static Plist MakeUid (i64 value);

    Plist Clone () const;
    bool  Is (PlistType wanted) const;
    usize Count () const;

    // Dict access. Set replaces an existing key.
    Plist *       Get (rt::StrView key);
    const Plist * Get (rt::StrView key) const;
    void          Set (rt::StrView key, Plist value);
    void          Remove (rt::StrView key);

    // Typed dict lookups that fall back when the key is missing or has another type.
    rt::StrView       GetString (rt::StrView key) const;
    i64               GetInteger (rt::StrView key, i64 fallback) const;
    bool              GetBool (rt::StrView key, bool fallback) const;
    const rt::Bytes * GetData (rt::StrView key) const;

    // Array access.
    void          Push (Plist value);
    Plist *       At (usize index);
    const Plist * At (usize index) const;
};

// Detects binary ("bplist00") or XML.
rt::Result<Plist> ParsePlist (const u8 * bytes, usize size);
rt::Result<Plist> ParsePlistXml (const u8 * bytes, usize size);
rt::Result<Plist> ParsePlistBinary (const u8 * bytes, usize size);

rt::String WritePlistXml (const Plist & root);
rt::Bytes  WritePlistBinary (const Plist & root);

}        // namespace fmt
