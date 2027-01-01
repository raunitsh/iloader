#pragma once

#include "net/stream.h"
#include "rt/str.h"

namespace net
{

struct Socket : Stream
{
    i32 fd;

    Socket ();
    Socket (const Socket &) = delete;
    Socket (Socket && other);
    ~Socket () override;

    Socket & operator= (const Socket &) = delete;
    Socket & operator= (Socket && other);

    rt::Status ConnectUnix (rt::StrView path);
    rt::Status ConnectTcp (rt::StrView host, u16 port);
    // Applies to every later send and receive. 0 disables the timeout.
    rt::Status SetTimeout (u32 milliseconds);
    bool       IsOpen () const;
    void       Close ();

    rt::Status        SendAll (const void * data, usize size) override;
    rt::Result<usize> RecvSome (void * data, usize size) override;
};

}        // namespace net
