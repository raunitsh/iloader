#include "rt/str.h"
#include "rt/mem.h"
#include "rt/panic.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace rt
{

StrView::StrView () :
    data (""), size (0)
{
}

StrView::StrView (const char * cstr) :
    data (cstr), size (strlen (cstr))
{
}

StrView::StrView (const char * bytes, usize count) :
    data (bytes), size (count)
{
}

usize
StrView::Size () const
{
    return size;
}

bool
StrView::Empty () const
{
    return size == 0;
}

char
StrView::operator[] (usize index) const
{
    RT_ASSERT (index < size);
    return data[index];
}

bool
StrView::Equals (StrView other) const
{
    return size == other.size && memcmp (data, other.data, size) == 0;
}

bool
StrView::StartsWith (StrView prefix) const
{
    return prefix.size <= size && memcmp (data, prefix.data, prefix.size) == 0;
}

bool
StrView::EndsWith (StrView suffix) const
{
    return suffix.size <= size && memcmp (data + size - suffix.size, suffix.data, suffix.size) == 0;
}

isize
StrView::Find (StrView needle) const
{
    usize i;

    if (needle.size > size)
    {
        return -1;
    }
    for (i = 0; i + needle.size <= size; i++)
    {
        if (memcmp (data + i, needle.data, needle.size) == 0)
        {
            return (isize) i;
        }
    }
    return -1;
}

isize
StrView::FindChar (char c) const
{
    const void * hit;

    hit = memchr (data, c, size);
    if (hit == nullptr)
    {
        return -1;
    }
    return (const char *) hit - data;
}

StrView
StrView::Sub (usize start, usize count) const
{
    if (start > size)
    {
        start = size;
    }
    if (count > size - start)
    {
        count = size - start;
    }
    return StrView (data + start, count);
}

String::String () :
    data (nullptr), size (0), capacity (0)
{
}

String::String (String && other) :
    data (other.data), size (other.size), capacity (other.capacity)
{
    other.data     = nullptr;
    other.size     = 0;
    other.capacity = 0;
}

String::~String ()
{
    Free (data);
}

String &
String::operator= (String && other)
{
    if (this == &other)
    {
        return *this;
    }
    Free (data);
    data           = other.data;
    size           = other.size;
    capacity       = other.capacity;
    other.data     = nullptr;
    other.size     = 0;
    other.capacity = 0;
    return *this;
}

String
String::From (StrView view)
{
    String result;

    result.Append (view);
    return result;
}

static void
AppendFormatV (String * out, const char * format, va_list args)
{
    va_list measure;
    int     length;

    va_copy (measure, args);
    length = vsnprintf (nullptr, 0, format, measure);
    va_end (measure);
    if (length < 0)
    {
        Panic ("invalid format string: %s", format);
    }
    out->Reserve (out->size + (usize) length);
    vsnprintf (out->data + out->size, (usize) length + 1, format, args);
    out->size += (usize) length;
}

String
String::Format (const char * format, ...)
{
    String  result;
    va_list args;

    va_start (args, format);
    AppendFormatV (&result, format, args);
    va_end (args);
    return result;
}

usize
String::Size () const
{
    return size;
}

bool
String::Empty () const
{
    return size == 0;
}

const char *
String::CStr () const
{
    return data == nullptr ? "" : data;
}

StrView
String::View () const
{
    return StrView (CStr (), size);
}

String
String::Clone () const
{
    return From (View ());
}

void
String::Reserve (usize wanted)
{
    usize grown;

    if (data != nullptr && wanted <= capacity)
    {
        return;
    }
    grown = capacity == 0 ? 15 : capacity;
    while (grown < wanted)
    {
        grown = grown * 2 + 1;
    }
    data = (char *) Realloc (data, grown + 1);
    if (capacity == 0)
    {
        data[0] = '\0';
    }
    capacity = grown;
}

void
String::Append (StrView view)
{
    Reserve (size + view.size);
    memcpy (data + size, view.data, view.size);
    size += view.size;
    data[size] = '\0';
}

void
String::AppendChar (char c)
{
    Append (StrView (&c, 1));
}

void
String::AppendFormat (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    AppendFormatV (this, format, args);
    va_end (args);
}

void
String::Clear ()
{
    size = 0;
    if (data != nullptr)
    {
        data[0] = '\0';
    }
}

}        // namespace rt
