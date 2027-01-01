#pragma once

#include "rt/str.h"
#include "rt/types.h"
#include "rt/vec.h"

namespace rt
{

typedef Vec<u8> Bytes;

inline void
BytesAppend (Bytes * out, const void * data, usize size)
{
    out->Append ((const u8 *) data, size);
}

inline void
BytesAppend (Bytes * out, StrView text)
{
    out->Append ((const u8 *) text.data, text.size);
}

inline Bytes
BytesFrom (const void * data, usize size)
{
    Bytes out;

    out.Append ((const u8 *) data, size);
    return out;
}

inline Bytes
BytesClone (const Bytes & bytes)
{
    return BytesFrom (bytes.Data (), bytes.Size ());
}

inline StrView
BytesView (const Bytes & bytes)
{
    return StrView ((const char *) bytes.Data (), bytes.Size ());
}

inline u16
ReadU16Be (const u8 * p)
{
    return (u16) ((u16) (p[0] << 8) | p[1]);
}

inline u32
ReadU32Be (const u8 * p)
{
    return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | (u32) p[3];
}

inline u64
ReadU64Be (const u8 * p)
{
    return ((u64) ReadU32Be (p) << 32) | (u64) ReadU32Be (p + 4);
}

inline u16
ReadU16Le (const u8 * p)
{
    return (u16) ((u16) (p[1] << 8) | p[0]);
}

inline u32
ReadU32Le (const u8 * p)
{
    return ((u32) p[3] << 24) | ((u32) p[2] << 16) | ((u32) p[1] << 8) | (u32) p[0];
}

inline u64
ReadU64Le (const u8 * p)
{
    return ((u64) ReadU32Le (p + 4) << 32) | (u64) ReadU32Le (p);
}

inline void
WriteU16Be (u8 * p, u16 v)
{
    p[0] = (u8) (v >> 8);
    p[1] = (u8) v;
}

inline void
WriteU32Be (u8 * p, u32 v)
{
    p[0] = (u8) (v >> 24);
    p[1] = (u8) (v >> 16);
    p[2] = (u8) (v >> 8);
    p[3] = (u8) v;
}

inline void
WriteU64Be (u8 * p, u64 v)
{
    WriteU32Be (p, (u32) (v >> 32));
    WriteU32Be (p + 4, (u32) v);
}

inline void
WriteU16Le (u8 * p, u16 v)
{
    p[0] = (u8) v;
    p[1] = (u8) (v >> 8);
}

inline void
WriteU32Le (u8 * p, u32 v)
{
    p[0] = (u8) v;
    p[1] = (u8) (v >> 8);
    p[2] = (u8) (v >> 16);
    p[3] = (u8) (v >> 24);
}

inline void
WriteU64Le (u8 * p, u64 v)
{
    WriteU32Le (p, (u32) v);
    WriteU32Le (p + 4, (u32) (v >> 32));
}

inline void
PushU16Be (Bytes * out, u16 v)
{
    u8 buffer[2];

    WriteU16Be (buffer, v);
    out->Append (buffer, 2);
}

inline void
PushU32Be (Bytes * out, u32 v)
{
    u8 buffer[4];

    WriteU32Be (buffer, v);
    out->Append (buffer, 4);
}

inline void
PushU64Be (Bytes * out, u64 v)
{
    u8 buffer[8];

    WriteU64Be (buffer, v);
    out->Append (buffer, 8);
}

inline void
PushU16Le (Bytes * out, u16 v)
{
    u8 buffer[2];

    WriteU16Le (buffer, v);
    out->Append (buffer, 2);
}

inline void
PushU32Le (Bytes * out, u32 v)
{
    u8 buffer[4];

    WriteU32Le (buffer, v);
    out->Append (buffer, 4);
}

inline void
PushU64Le (Bytes * out, u64 v)
{
    u8 buffer[8];

    WriteU64Le (buffer, v);
    out->Append (buffer, 8);
}

}        // namespace rt
