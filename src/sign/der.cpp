#include "sign/der.h"
#include "rt/sort.h"

#include <stdlib.h>
#include <string.h>

namespace sign
{
namespace der
{

void
AppendLength (rt::Bytes * out, usize length)
{
    u8  bytes[8];
    i32 count;
    i32 i;

    if (length < 0x80)
    {
        out->Push ((u8) length);
        return;
    }
    count = 0;
    while (length > 0)
    {
        bytes[count] = (u8) length;
        length >>= 8;
        count++;
    }
    out->Push ((u8) (0x80 | count));
    for (i = count - 1; i >= 0; i--)
    {
        out->Push (bytes[i]);
    }
}

void
AppendTlv (rt::Bytes * out, u8 tag, const u8 * value, usize size)
{
    out->Push (tag);
    AppendLength (out, size);
    out->Append (value, size);
}

void
AppendTlv (rt::Bytes * out, u8 tag, const rt::Bytes & value)
{
    AppendTlv (out, tag, value.Data (), value.Size ());
}

static void
AppendBase128 (rt::Bytes * body, u64 value)
{
    u8  bytes[10];
    i32 count;
    i32 i;

    count = 0;
    do
    {
        bytes[count] = (u8) (value & 0x7F);
        value >>= 7;
        count++;
    } while (value > 0);
    for (i = count - 1; i >= 0; i--)
    {
        body->Push ((u8) (bytes[i] | (i > 0 ? 0x80 : 0)));
    }
}

void
AppendOid (rt::Bytes * out, rt::StrView dotted)
{
    rt::Bytes    body;
    u64          arcs[32];
    i32          count;
    i32          k;
    rt::String   text;
    char *       end;
    const char * p;

    text  = rt::String::From (dotted);
    p     = text.CStr ();
    count = 0;
    while (*p != '\0' && count < 32)
    {
        arcs[count] = strtoull (p, &end, 10);
        count++;
        p = *end == '.' ? end + 1 : end;
    }
    RT_ASSERT (count >= 2);
    AppendBase128 (&body, arcs[0] * 40 + arcs[1]);
    for (k = 2; k < count; k++)
    {
        AppendBase128 (&body, arcs[k]);
    }
    AppendTlv (out, Oid, body);
}

void
AppendSmallInteger (rt::Bytes * out, i64 value)
{
    u8  bytes[9];
    i32 count;
    i32 i;

    count = 0;
    do
    {
        bytes[count] = (u8) value;
        value >>= 8;
        count++;
        // Stop once the remaining value is pure sign extension of the byte just written.
    } while (!((value == 0 && (bytes[count - 1] & 0x80) == 0) || (value == -1 && (bytes[count - 1] & 0x80) != 0)));
    out->Push (Integer);
    AppendLength (out, (usize) count);
    for (i = count - 1; i >= 0; i--)
    {
        out->Push (bytes[i]);
    }
}

void
AppendBoolean (rt::Bytes * out, bool value)
{
    out->Push (Boolean);
    out->Push (1);
    out->Push (value ? 0xFF : 0x00);
}

void
AppendUtf8 (rt::Bytes * out, rt::StrView text)
{
    AppendTlv (out, Utf8String, (const u8 *) text.data, text.size);
}

struct EncodingLess
{
    static bool
    Less (const rt::Bytes & a, const rt::Bytes & b)
    {
        usize common;
        int   order;

        common = a.Size () < b.Size () ? a.Size () : b.Size ();
        order  = memcmp (a.Data (), b.Data (), common);
        if (order != 0)
        {
            return order < 0;
        }
        return a.Size () < b.Size ();
    }
};

void
AppendSetOf (rt::Bytes * out, u8 tag, rt::Vec<rt::Bytes> * elements)
{
    rt::Bytes body;
    usize     i;

    rt::Sort<rt::Bytes, EncodingLess> (elements->Data (), elements->Size ());
    for (i = 0; i < elements->Size (); i++)
    {
        body.Append ((*elements)[i].Data (), (*elements)[i].Size ());
    }
    AppendTlv (out, tag, body);
}

}        // namespace der
}        // namespace sign
