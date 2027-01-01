#include "net/socket.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace net
{

Stream::~Stream ()
{
}

rt::Status
Stream::RecvAll (void * data, usize size)
{
    u8 *              p;
    rt::Result<usize> got;

    p = (u8 *) data;
    while (size > 0)
    {
        got = RecvSome (p, size);
        if (got.Failed ())
        {
            return rt::Status::Fail (got.error);
        }
        if (got.value == 0)
        {
            return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Io, "connection closed by peer"));
        }
        p += got.value;
        size -= got.value;
    }
    return rt::Status::Ok ();
}

Socket::Socket () :
    fd (-1)
{
}

Socket::Socket (Socket && other) :
    fd (other.fd)
{
    other.fd = -1;
}

Socket::~Socket ()
{
    Close ();
}

Socket &
Socket::operator= (Socket && other)
{
    if (this != &other)
    {
        Close ();
        fd       = other.fd;
        other.fd = -1;
    }
    return *this;
}

rt::Status
Socket::ConnectUnix (rt::StrView path)
{
    sockaddr_un address;
    rt::Status  status;

    Close ();
    if (path.size >= sizeof (address.sun_path))
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "unix socket path too long"));
    }
    fd = socket (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        return rt::Status::Fail (rt::SystemError ("socket"));
    }
    memset (&address, 0, sizeof (address));
    address.sun_family = AF_UNIX;
    memcpy (address.sun_path, path.data, path.size);
    if (connect (fd, (sockaddr *) &address, sizeof (address)) != 0)
    {
        status = rt::Status::Fail (rt::SystemError ("connect"));
        Close ();
        return status;
    }
    return rt::Status::Ok ();
}

rt::Status
Socket::ConnectTcp (rt::StrView host, u16 port)
{
    addrinfo   hints;
    addrinfo * found;
    addrinfo * candidate;
    rt::String host_name;
    rt::String port_name;
    i32        error;
    i32        enable;

    Close ();
    memset (&hints, 0, sizeof (hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    host_name         = rt::String::From (host);
    port_name         = rt::String::Format ("%u", (unsigned) port);
    error             = getaddrinfo (host_name.CStr (), port_name.CStr (), &hints, &found);
    if (error != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Io, "could not resolve host"));
    }
    for (candidate = found; candidate != nullptr; candidate = candidate->ai_next)
    {
        fd = socket (candidate->ai_family, candidate->ai_socktype | SOCK_CLOEXEC, candidate->ai_protocol);
        if (fd < 0)
        {
            continue;
        }
        if (connect (fd, candidate->ai_addr, candidate->ai_addrlen) == 0)
        {
            break;
        }
        close (fd);
        fd = -1;
    }
    freeaddrinfo (found);
    if (fd < 0)
    {
        return rt::Status::Fail (rt::SystemError ("connect"));
    }
    enable = 1;
    setsockopt (fd, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof (enable));
    return rt::Status::Ok ();
}

rt::Status
Socket::SetTimeout (u32 milliseconds)
{
    timeval timeout;

    timeout.tv_sec  = (time_t) (milliseconds / 1000);
    timeout.tv_usec = (suseconds_t) ((milliseconds % 1000) * 1000);
    if (setsockopt (fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof (timeout)) != 0 || setsockopt (fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof (timeout)) != 0)
    {
        return rt::Status::Fail (rt::SystemError ("setsockopt"));
    }
    return rt::Status::Ok ();
}

bool
Socket::IsOpen () const
{
    return fd >= 0;
}

void
Socket::Close ()
{
    if (fd >= 0)
    {
        close (fd);
        fd = -1;
    }
}

rt::Status
Socket::SendAll (const void * data, usize size)
{
    const u8 * p;
    isize      sent;

    p = (const u8 *) data;
    while (size > 0)
    {
        sent = send (fd, p, size, MSG_NOSIGNAL);
        if (sent < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Io, "send timed out"));
            }
            return rt::Status::Fail (rt::SystemError ("send"));
        }
        p += sent;
        size -= (usize) sent;
    }
    return rt::Status::Ok ();
}

rt::Result<usize>
Socket::RecvSome (void * data, usize size)
{
    isize got;

    while (true)
    {
        got = recv (fd, data, size, 0);
        if (got >= 0)
        {
            return rt::Result<usize>::Ok ((usize) got);
        }
        if (errno == EINTR)
        {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            return rt::Result<usize>::Fail (rt::MakeError (rt::ErrorKind::Io, "receive timed out"));
        }
        return rt::Result<usize>::Fail (rt::SystemError ("recv"));
    }
}

}        // namespace net
