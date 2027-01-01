#include "ui/wayland.h"
#include "rt/file.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace ui
{

static const usize MaxFdsPerMessage = 28;

WireMessage::WireMessage (u32 object, u16 opcode) :
    bytes (), fds ()
{
    rt::PushU32Le (&bytes, object);
    rt::PushU32Le (&bytes, opcode);
}

void
WireMessage::Uint (u32 value)
{
    rt::PushU32Le (&bytes, value);
}

void
WireMessage::Int (i32 value)
{
    rt::PushU32Le (&bytes, (u32) value);
}

void
WireMessage::Fixed (f64 value)
{
    rt::PushU32Le (&bytes, (u32) (i32) (value * 256.0));
}

void
WireMessage::String (rt::StrView text)
{
    usize padded;

    rt::PushU32Le (&bytes, (u32) (text.size + 1));
    rt::BytesAppend (&bytes, text);
    padded = (text.size + 1 + 3) & ~(usize) 3;
    bytes.Resize (bytes.Size () + padded - text.size);
}

void
WireMessage::Array (const u8 * data, usize size)
{
    rt::PushU32Le (&bytes, (u32) size);
    bytes.Append (data, size);
    bytes.Resize (bytes.Size () + (((size + 3) & ~(usize) 3) - size));
}

void
WireMessage::Fd (i32 fd)
{
    fds.Push (fd);
}

void
WireMessage::Finish ()
{
    u32 word;

    word = rt::ReadU32Le (bytes.Data () + 4);
    rt::WriteU32Le (bytes.Data () + 4, ((u32) bytes.Size () << 16) | (word & 0xFFFF));
}

u32
WireReader::Uint ()
{
    u32 value;

    if (position + 4 > size)
    {
        overrun = true;
        return 0;
    }
    value = rt::ReadU32Le (data + position);
    position += 4;
    return value;
}

i32
WireReader::Int ()
{
    return (i32) Uint ();
}

f64
WireReader::Fixed ()
{
    return (f64) Int () / 256.0;
}

rt::StrView
WireReader::String ()
{
    u32         length;
    rt::StrView text;

    length = Uint ();
    if (length == 0 || position + length > size)
    {
        overrun = overrun || length > 0;
        return rt::StrView ();
    }
    text = rt::StrView ((const char *) data + position, length - 1);
    position += (length + 3) & ~(u32) 3;
    return text;
}

rt::StrView
WireReader::Array ()
{
    u32         length;
    rt::StrView bytes;

    length = Uint ();
    if (position + length > size)
    {
        overrun = true;
        return rt::StrView ();
    }
    bytes = rt::StrView ((const char *) data + position, length);
    position += (length + 3) & ~(u32) 3;
    return bytes;
}

WaylandConnection::WaylandConnection () :
    fd (-1), in (), in_start (0), out (), out_fds (), in_fds (), next_id (2)
{
}

WaylandConnection::~WaylandConnection ()
{
    usize i;

    for (i = 0; i < in_fds.Size (); i++)
    {
        close (in_fds[i]);
    }
    if (fd >= 0)
    {
        close (fd);
    }
}

rt::Status
WaylandConnection::Connect ()
{
    const char * runtime;
    const char * display;
    rt::String   path;
    sockaddr_un  address;

    runtime = getenv ("XDG_RUNTIME_DIR");
    display = getenv ("WAYLAND_DISPLAY");
    if (display == nullptr)
    {
        display = "wayland-0";
    }
    if (display[0] == '/')
    {
        path = rt::String::From (display);
    }
    else
    {
        if (runtime == nullptr)
        {
            return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "XDG_RUNTIME_DIR is not set; is this a Wayland session?"));
        }
        path = rt::JoinPath (runtime, display);
    }
    if (path.Size () >= sizeof (address.sun_path))
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "Wayland socket path too long"));
    }
    fd = socket (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
    {
        return rt::Status::Fail (rt::SystemError ("socket"));
    }
    memset (&address, 0, sizeof (address));
    address.sun_family = AF_UNIX;
    memcpy (address.sun_path, path.CStr (), path.Size ());
    if (connect (fd, (sockaddr *) &address, sizeof (address)) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "cannot connect to the Wayland compositor"));
    }
    return rt::Status::Ok ();
}

u32
WaylandConnection::NewId ()
{
    u32 id;

    id = next_id;
    next_id++;
    return id;
}

void
WaylandConnection::Send (WireMessage * message)
{
    usize i;

    message->Finish ();
    out.Append (message->bytes.Data (), message->bytes.Size ());
    for (i = 0; i < message->fds.Size (); i++)
    {
        out_fds.Push (message->fds[i]);
    }
}

rt::Status
WaylandConnection::Flush ()
{
    msghdr    header;
    iovec     vector;
    u8        control[CMSG_SPACE (sizeof (i32) * MaxFdsPerMessage)];
    cmsghdr * cmsg;
    usize     fd_count;
    isize     sent;
    usize     i;

    while (!out.Empty ())
    {
        memset (&header, 0, sizeof (header));
        vector.iov_base   = out.Data ();
        vector.iov_len    = out.Size ();
        header.msg_iov    = &vector;
        header.msg_iovlen = 1;
        fd_count          = out_fds.Size () < MaxFdsPerMessage ? out_fds.Size () : MaxFdsPerMessage;
        if (fd_count > 0)
        {
            header.msg_control    = control;
            header.msg_controllen = CMSG_SPACE (sizeof (i32) * fd_count);
            cmsg                  = CMSG_FIRSTHDR (&header);
            cmsg->cmsg_level      = SOL_SOCKET;
            cmsg->cmsg_type       = SCM_RIGHTS;
            cmsg->cmsg_len        = CMSG_LEN (sizeof (i32) * fd_count);
            memcpy (CMSG_DATA (cmsg), out_fds.Data (), sizeof (i32) * fd_count);
        }
        sent = sendmsg (fd, &header, MSG_NOSIGNAL);
        if (sent < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN)
            {
                return rt::Status::Ok ();
            }
            return rt::Status::Fail (rt::SystemError ("sendmsg (Wayland)"));
        }
        for (i = 0; i < fd_count; i++)
        {
            // Descriptors we created only to pass along are closed once sent.
            close (out_fds[0]);
            out_fds.RemoveAt (0);
        }
        out.Resize (out.Size ());
        memmove (out.Data (), out.Data () + sent, out.Size () - (usize) sent);
        out.Resize (out.Size () - (usize) sent);
    }
    return rt::Status::Ok ();
}

rt::Status
WaylandConnection::Read ()
{
    u8        buffer[8192];
    u8        control[CMSG_SPACE (sizeof (i32) * MaxFdsPerMessage)];
    msghdr    header;
    iovec     vector;
    isize     got;
    cmsghdr * cmsg;
    usize     count;
    usize     i;
    i32       received;

    while (true)
    {
        memset (&header, 0, sizeof (header));
        vector.iov_base       = buffer;
        vector.iov_len        = sizeof (buffer);
        header.msg_iov        = &vector;
        header.msg_iovlen     = 1;
        header.msg_control    = control;
        header.msg_controllen = sizeof (control);
        got                   = recvmsg (fd, &header, MSG_CMSG_CLOEXEC);
        if (got < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN)
            {
                return rt::Status::Ok ();
            }
            return rt::Status::Fail (rt::SystemError ("recvmsg (Wayland)"));
        }
        if (got == 0)
        {
            return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Io, "the compositor closed the connection"));
        }
        for (cmsg = CMSG_FIRSTHDR (&header); cmsg != nullptr; cmsg = CMSG_NXTHDR (&header, cmsg))
        {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
            {
                count = (cmsg->cmsg_len - CMSG_LEN (0)) / sizeof (i32);
                for (i = 0; i < count; i++)
                {
                    memcpy (&received, CMSG_DATA (cmsg) + i * sizeof (i32), sizeof (i32));
                    in_fds.Push (received);
                }
            }
        }
        if (in_start > 0 && in_start == in.Size ())
        {
            in.Clear ();
            in_start = 0;
        }
        in.Append (buffer, (usize) got);
    }
}

bool
WaylandConnection::Next (u32 * object, u16 * opcode, WireReader * args)
{
    u32 word;
    u32 size;

    if (in.Size () - in_start < 8)
    {
        return false;
    }
    word = rt::ReadU32Le (in.Data () + in_start + 4);
    size = word >> 16;
    if (size < 8 || in.Size () - in_start < size)
    {
        return false;
    }
    *object        = rt::ReadU32Le (in.Data () + in_start);
    *opcode        = (u16) (word & 0xFFFF);
    args->data     = in.Data () + in_start + 8;
    args->size     = size - 8;
    args->position = 0;
    args->overrun  = false;
    in_start += size;
    return true;
}

i32
WaylandConnection::TakeFd ()
{
    i32 taken;

    if (in_fds.Empty ())
    {
        return -1;
    }
    taken = in_fds[0];
    in_fds.RemoveAt (0);
    return taken;
}

}        // namespace ui
