#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace ui
{

// Wayland wire protocol: a message is [object id][size << 16 | opcode][arguments], with file
// descriptors passed alongside as SCM_RIGHTS ancillary data.
struct WireMessage
{
    rt::Bytes    bytes;
    rt::Vec<i32> fds;

    WireMessage (u32 object, u16 opcode);

    void Uint (u32 value);
    void Int (i32 value);
    void Fixed (f64 value);
    void String (rt::StrView text);        // Nullable strings are not needed here.
    void Array (const u8 * data, usize size);
    void Fd (i32 fd);
    void Finish ();        // Writes the size into the header.
};

// Reads arguments out of a received message body.
struct WireReader
{
    const u8 * data;
    usize      size;
    usize      position;
    bool       overrun;

    u32         Uint ();
    i32         Int ();
    f64         Fixed ();
    rt::StrView String ();
    rt::StrView Array ();
};

struct WaylandConnection
{
    i32          fd;
    rt::Bytes    in;
    usize        in_start;
    rt::Bytes    out;
    rt::Vec<i32> out_fds;
    rt::Vec<i32> in_fds;
    u32          next_id;

    WaylandConnection ();
    WaylandConnection (const WaylandConnection &) = delete;
    ~WaylandConnection ();

    WaylandConnection & operator= (const WaylandConnection &) = delete;

    rt::Status Connect ();
    u32        NewId ();
    void       Send (WireMessage * message);
    rt::Status Flush ();
    // Reads whatever is available (non-blocking). Returns false on a closed connection.
    rt::Status Read ();
    // Pops the next complete message; false when none is buffered.
    bool Next (u32 * object, u16 * opcode, WireReader * args);
    i32  TakeFd ();
};

}        // namespace ui
