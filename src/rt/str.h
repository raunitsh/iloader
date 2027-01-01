#pragma once

#include "rt/types.h"

namespace rt
{

// Non-owning view of bytes. Not necessarily NUL-terminated.
struct StrView
{
    const char * data;
    usize        size;

    StrView ();
    StrView (const char * cstr);        // Implicit on purpose, so string literals convert.
    StrView (const char * bytes, usize count);

    usize   Size () const;
    bool    Empty () const;
    char    operator[] (usize index) const;
    bool    Equals (StrView other) const;
    bool    StartsWith (StrView prefix) const;
    bool    EndsWith (StrView suffix) const;
    isize   Find (StrView needle) const;
    isize   FindChar (char c) const;
    StrView Sub (usize start, usize count) const;        // Clamped to the view.
};

// Owned, growable, always NUL-terminated byte string. Move-only; use Clone for copies.
struct String
{
    char * data;
    usize  size;
    usize  capacity;        // Excludes the NUL byte.

    String ();
    String (const String &) = delete;
    String (String && other);
    ~String ();

    String & operator= (const String &) = delete;
    String & operator= (String && other);

    static String From (StrView view);
    static String Format (const char * format, ...) __attribute__ ((format (printf, 1, 2)));

    usize        Size () const;
    bool         Empty () const;
    const char * CStr () const;
    StrView      View () const;
    String       Clone () const;
    void         Reserve (usize wanted);
    void         Append (StrView view);
    void         AppendChar (char c);
    void         AppendFormat (const char * format, ...) __attribute__ ((format (printf, 2, 3)));
    void         Clear ();
};

}        // namespace rt
