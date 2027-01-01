#include "net/http.h"
#include "fmt/inflate.h"
#include "rt/encoding.h"
#include "rt/log.h"

#include <stdlib.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace net
{

static const usize MaxHeaderBytes = 64 * 1024;
static const usize MaxBodyBytes   = 256 * 1024 * 1024;

static rt::Error
HttpError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Protocol, what);
}

bool
Url::Parse (rt::StrView text)
{
    isize       separator;
    rt::StrView rest;
    rt::StrView authority;
    isize       slash;
    isize       colon;
    rt::String  port_text;

    separator = text.Find ("://");
    if (separator <= 0)
    {
        return false;
    }
    scheme = rt::String::From (text.Sub (0, (usize) separator));
    rest   = text.Sub ((usize) separator + 3, text.size);
    slash  = rest.FindChar ('/');
    if (slash < 0)
    {
        authority = rest;
        path      = rt::String::From ("/");
    }
    else
    {
        authority = rest.Sub (0, (usize) slash);
        path      = rt::String::From (rest.Sub ((usize) slash, rest.size));
    }
    colon = authority.FindChar (':');
    port  = IsSecure () ? 443 : 80;
    if (colon >= 0)
    {
        port_text = rt::String::From (authority.Sub ((usize) colon + 1, authority.size));
        port      = (u16) atoi (port_text.CStr ());
        authority = authority.Sub (0, (usize) colon);
    }
    host = rt::String::From (authority);
    return !host.Empty ();
}

bool
Url::IsSecure () const
{
    return scheme.View ().Equals ("https") || scheme.View ().Equals ("wss");
}

static bool
EqualsIgnoreCase (rt::StrView a, rt::StrView b)
{
    usize i;
    char  x;
    char  y;

    if (a.size != b.size)
    {
        return false;
    }
    for (i = 0; i < a.size; i++)
    {
        x = a.data[i] >= 'A' && a.data[i] <= 'Z' ? (char) (a.data[i] + 32) : a.data[i];
        y = b.data[i] >= 'A' && b.data[i] <= 'Z' ? (char) (b.data[i] + 32) : b.data[i];
        if (x != y)
        {
            return false;
        }
    }
    return true;
}

void
HttpHeaders::Set (rt::StrView name, rt::StrView value)
{
    usize      i;
    HttpHeader header;

    for (i = 0; i < items.Size (); i++)
    {
        if (EqualsIgnoreCase (items[i].name.View (), name))
        {
            items[i].value = rt::String::From (value);
            return;
        }
    }
    header.name  = rt::String::From (name);
    header.value = rt::String::From (value);
    items.Push (rt::Move (header));
}

rt::StrView
HttpHeaders::Get (rt::StrView name) const
{
    usize i;

    for (i = 0; i < items.Size (); i++)
    {
        if (EqualsIgnoreCase (items[i].name.View (), name))
        {
            return items[i].value.View ();
        }
    }
    return rt::StrView ();
}

HttpHeaders
HttpHeaders::Clone () const
{
    HttpHeaders out;
    usize       i;

    for (i = 0; i < items.Size (); i++)
    {
        out.Set (items[i].name.View (), items[i].value.View ());
    }
    return out;
}

HttpRequest::HttpRequest () :
    method (rt::String::From ("GET")), url (), headers (), body (), extra_ca_der (nullptr), extra_ca_size (0), timeout_ms (30000)
{
}

// A buffered reader over a stream, for line-oriented headers followed by a body.
struct LineReader
{
    Stream *  stream;
    rt::Bytes buffer;
    usize     start;

    rt::Status             Fill ();
    rt::Result<rt::String> ReadLine ();
    rt::Status             ReadExact (usize size, rt::Bytes * out);
    rt::Status             ReadToEnd (rt::Bytes * out);
};

rt::Status
LineReader::Fill ()
{
    u8                chunk[16384];
    rt::Result<usize> got;

    if (start > 0 && start == buffer.Size ())
    {
        buffer.Clear ();
        start = 0;
    }
    got = stream->RecvSome (chunk, sizeof (chunk));
    if (got.Failed ())
    {
        return rt::Status::Fail (got.error);
    }
    if (got.value == 0)
    {
        return rt::Status::Fail (HttpError ("connection closed"));
    }
    buffer.Append (chunk, got.value);
    return rt::Status::Ok ();
}

rt::Result<rt::String>
LineReader::ReadLine ()
{
    usize      i;
    rt::String line;
    rt::Status status;

    while (true)
    {
        for (i = start; i < buffer.Size (); i++)
        {
            if (buffer[i] == '\n')
            {
                line = rt::String::From (rt::StrView ((const char *) buffer.Data () + start, i - start));
                if (!line.Empty () && line.data[line.size - 1] == '\r')
                {
                    line.size--;
                    line.data[line.size] = '\0';
                }
                start = i + 1;
                return rt::Result<rt::String>::Ok (rt::Move (line));
            }
        }
        if (buffer.Size () - start > MaxHeaderBytes)
        {
            return rt::Result<rt::String>::Fail (HttpError ("HTTP header line too long"));
        }
        status = Fill ();
        if (status.Failed ())
        {
            return rt::Result<rt::String>::Fail (status.error);
        }
    }
}

rt::Status
LineReader::ReadExact (usize size, rt::Bytes * out)
{
    rt::Status status;

    while (buffer.Size () - start < size)
    {
        status = Fill ();
        if (status.Failed ())
        {
            return status;
        }
    }
    out->Append (buffer.Data () + start, size);
    start += size;
    return rt::Status::Ok ();
}

rt::Status
LineReader::ReadToEnd (rt::Bytes * out)
{
    u8                chunk[16384];
    rt::Result<usize> got;

    out->Append (buffer.Data () + start, buffer.Size () - start);
    start = buffer.Size ();
    while (true)
    {
        got = stream->RecvSome (chunk, sizeof (chunk));
        if (got.Failed ())
        {
            return rt::Status::Fail (got.error);
        }
        if (got.value == 0)
        {
            return rt::Status::Ok ();
        }
        out->Append (chunk, got.value);
        if (out->Size () > MaxBodyBytes)
        {
            return rt::Status::Fail (HttpError ("HTTP response too large"));
        }
    }
}

static rt::Status
ReadHeaders (LineReader * reader, HttpHeaders * headers)
{
    rt::Result<rt::String> line;
    isize                  colon;
    rt::StrView            name;
    rt::StrView            value;

    while (true)
    {
        line = reader->ReadLine ();
        if (line.Failed ())
        {
            return rt::Status::Fail (line.error);
        }
        if (line.value.Empty ())
        {
            return rt::Status::Ok ();
        }
        colon = line.value.View ().FindChar (':');
        if (colon <= 0)
        {
            continue;
        }
        name  = line.value.View ().Sub (0, (usize) colon);
        value = line.value.View ().Sub ((usize) colon + 1, line.value.Size ());
        while (!value.Empty () && (value.data[0] == ' ' || value.data[0] == '\t'))
        {
            value = value.Sub (1, value.size);
        }
        headers->Set (name, value);
    }
}

static rt::Status
OpenConnection (const Url & url, const u8 * extra_ca_der, usize extra_ca_size, u32 timeout_ms, Socket * socket, TlsStream ** tls)
{
    rt::Status status;
    TlsOptions options;

    status = socket->ConnectTcp (url.host.View (), url.port);
    if (status.Failed ())
    {
        return status;
    }
    socket->SetTimeout (timeout_ms);
    if (!url.IsSecure ())
    {
        return rt::Status::Ok ();
    }
    options.hostname      = url.host.View ();
    options.verify_peer   = true;
    options.extra_ca_der  = extra_ca_der;
    options.extra_ca_size = extra_ca_size;
    *tls                  = new TlsStream ();
    status                = (*tls)->Start (socket, options);
    if (status.Failed ())
    {
        delete *tls;
        *tls = nullptr;
    }
    return status;
}

static rt::Status
ReadChunkedBody (LineReader * reader, rt::Bytes * body)
{
    rt::Result<rt::String> line;
    usize                  size;
    rt::Status             status;

    while (true)
    {
        line = reader->ReadLine ();
        if (line.Failed ())
        {
            return rt::Status::Fail (line.error);
        }
        size = (usize) strtoull (line.value.CStr (), nullptr, 16);
        if (size == 0)
        {
            // Trailers end with an empty line.
            while (true)
            {
                line = reader->ReadLine ();
                if (line.Failed () || line.value.Empty ())
                {
                    return rt::Status::Ok ();
                }
            }
        }
        if (body->Size () + size > MaxBodyBytes)
        {
            return rt::Status::Fail (HttpError ("HTTP response too large"));
        }
        status = reader->ReadExact (size, body);
        if (status.Failed ())
        {
            return status;
        }
        line = reader->ReadLine ();
        if (line.Failed ())
        {
            return rt::Status::Fail (line.error);
        }
    }
}

// Unwraps a gzip member (RFC 1952): header, raw DEFLATE data, CRC-32 and size trailer.
rt::Result<rt::Bytes>
Gunzip (const rt::Bytes & data)
{
    usize                 position;
    u8                    flags;
    rt::Result<rt::Bytes> inflated;

    if (data.Size () < 18 || data[0] != 0x1f || data[1] != 0x8b || data[2] != 8)
    {
        return rt::Result<rt::Bytes>::Fail (HttpError ("bad gzip header"));
    }
    flags    = data[3];
    position = 10;
    if ((flags & 0x04) != 0 && position + 2 <= data.Size ())
    {
        position += 2 + rt::ReadU16Le (data.Data () + position);        // FEXTRA
    }
    if ((flags & 0x08) != 0)
    {
        while (position < data.Size () && data[position] != 0)        // FNAME
        {
            position++;
        }
        position++;
    }
    if ((flags & 0x10) != 0)
    {
        while (position < data.Size () && data[position] != 0)        // FCOMMENT
        {
            position++;
        }
        position++;
    }
    if ((flags & 0x02) != 0)
    {
        position += 2;        // FHCRC
    }
    if (position + 8 > data.Size ())
    {
        return rt::Result<rt::Bytes>::Fail (HttpError ("truncated gzip data"));
    }
    inflated = fmt::Inflate (data.Data () + position, data.Size () - position - 8, rt::ReadU32Le (data.Data () + data.Size () - 4));
    if (inflated.Failed ())
    {
        return inflated;
    }
    if (fmt::Crc32 (inflated.value.Data (), inflated.value.Size ()) != rt::ReadU32Le (data.Data () + data.Size () - 8))
    {
        return rt::Result<rt::Bytes>::Fail (HttpError ("gzip checksum mismatch"));
    }
    return inflated;
}

rt::Result<HttpResponse>
HttpSend (const HttpRequest & request)
{
    Url                    url;
    Socket                 socket;
    TlsStream *            tls;
    Stream *               stream;
    rt::Status             status;
    rt::String             head;
    usize                  i;
    LineReader             reader;
    rt::Result<rt::String> line;
    HttpResponse           response;
    rt::StrView            length;
    rt::StrView            status_text;
    i32                    attempt;
    rt::Result<rt::Bytes>  unzipped;

    if (!url.Parse (request.url.View ()))
    {
        return rt::Result<HttpResponse>::Fail (HttpError ("bad URL"));
    }
    // Connecting and the TLS handshake send nothing of the request yet, so retrying a dropped
    // connection is always safe; busy servers drop handshakes now and then.
    for (attempt = 0; attempt < 3; attempt++)
    {
        tls    = nullptr;
        status = OpenConnection (url, request.extra_ca_der, request.extra_ca_size, request.timeout_ms, &socket, &tls);
        if (!status.Failed ())
        {
            break;
        }
        rt::LogDebug ("connecting to %s failed (%s), attempt %d of 3", url.host.CStr (), status.error.what, attempt + 1);
        socket.Close ();
        usleep (800000 * (useconds_t) (attempt + 1));
    }
    if (status.Failed ())
    {
        rt::LogWarn ("could not connect to %s: %s", url.host.CStr (), status.error.what);
        return rt::Result<HttpResponse>::Fail (status.error);
    }
    stream = tls != nullptr ? (Stream *) tls : (Stream *) &socket;
    head   = rt::String::Format ("%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n", request.method.CStr (), url.path.CStr (), url.host.CStr ());
    for (i = 0; i < request.headers.items.Size (); i++)
    {
        head.AppendFormat ("%s: %s\r\n", request.headers.items[i].name.CStr (), request.headers.items[i].value.CStr ());
    }
    if (!request.body.Empty () || request.method.View ().Equals ("POST") || request.method.View ().Equals ("PUT"))
    {
        head.AppendFormat ("Content-Length: %zu\r\n", request.body.Size ());
    }
    head.Append ("\r\n");
    if (getenv ("ILOADER_TRACE_HTTP") != nullptr && url.host.View ().Equals (getenv ("ILOADER_TRACE_HTTP")))
    {
        rt::LogInfo ("HTTP trace:\n%s%.*s", head.CStr (), (int) request.body.Size (), (const char *) request.body.Data ());
    }
    status = stream->SendAll (head.CStr (), head.Size ());
    if (!status.Failed () && !request.body.Empty ())
    {
        status = stream->SendAll (request.body.Data (), request.body.Size ());
    }
    if (status.Failed ())
    {
        delete tls;
        return rt::Result<HttpResponse>::Fail (status.error);
    }

    reader.stream = stream;
    reader.start  = 0;
    line          = reader.ReadLine ();
    if (line.Failed ())
    {
        delete tls;
        return rt::Result<HttpResponse>::Fail (line.error);
    }
    status_text     = line.value.View ();
    response.status = status_text.size > 12 ? atoi (status_text.data + 9) : 0;
    if (!status_text.StartsWith ("HTTP/1.") || response.status == 0)
    {
        delete tls;
        return rt::Result<HttpResponse>::Fail (HttpError ("malformed HTTP status line"));
    }
    status = ReadHeaders (&reader, &response.headers);
    if (!status.Failed ())
    {
        length = response.headers.Get ("Content-Length");
        if (EqualsIgnoreCase (response.headers.Get ("Transfer-Encoding"), "chunked"))
        {
            status = ReadChunkedBody (&reader, &response.body);
        }
        else if (!length.Empty ())
        {
            status = reader.ReadExact ((usize) strtoull (rt::String::From (length).CStr (), nullptr, 10), &response.body);
        }
        else if (response.status != 204 && response.status != 304 && !request.method.View ().Equals ("HEAD"))
        {
            status = reader.ReadToEnd (&response.body);
        }
    }
    if (tls != nullptr)
    {
        tls->Shutdown ();
        delete tls;
    }
    if (status.Failed ())
    {
        return rt::Result<HttpResponse>::Fail (status.error);
    }
    // Apple's developer services compress replies even when not asked to.
    if (EqualsIgnoreCase (response.headers.Get ("Content-Encoding"), "gzip") && !response.body.Empty ())
    {
        unzipped = Gunzip (response.body);
        if (unzipped.Failed ())
        {
            return rt::Result<HttpResponse>::Fail (unzipped.error);
        }
        response.body = rt::Move (unzipped.value);
    }
    return rt::Result<HttpResponse>::Ok (rt::Move (response));
}

rt::String
UrlEncode (rt::StrView text)
{
    rt::String out;
    usize      i;
    char       c;

    for (i = 0; i < text.size; i++)
    {
        c = text.data[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
        {
            out.AppendChar (c);
        }
        else
        {
            out.AppendFormat ("%%%02X", (u8) c);
        }
    }
    return out;
}

// --- WebSocket

static const u8 OpText   = 0x1;
static const u8 OpBinary = 0x2;
static const u8 OpClose  = 0x8;
static const u8 OpPing   = 0x9;
static const u8 OpPong   = 0xA;

WebSocket::WebSocket () :
    socket (nullptr), tls (nullptr), pending (), pending_start (0)
{
}

rt::Status
WebSocket::ReadExact (void * out, usize size)
{
    usize take;
    u8 *  p;

    p    = (u8 *) out;
    take = pending.Size () - pending_start;
    if (take > size)
    {
        take = size;
    }
    if (take > 0)
    {
        memcpy (p, pending.Data () + pending_start, take);
        pending_start += take;
    }
    if (take == size)
    {
        return rt::Status::Ok ();
    }
    return Channel ()->RecvAll (p + take, size - take);
}

WebSocket::~WebSocket ()
{
    Close ();
}

Stream *
WebSocket::Channel ()
{
    return tls != nullptr ? (Stream *) tls : (Stream *) socket;
}

void
WebSocket::Close ()
{
    if (socket != nullptr && socket->IsOpen ())
    {
        SendFrame (OpClose, nullptr, 0);
    }
    if (tls != nullptr)
    {
        tls->Shutdown ();
        delete tls;
        tls = nullptr;
    }
    delete socket;
    socket = nullptr;
}

rt::Status
WebSocket::Connect (rt::StrView address, const HttpHeaders & headers, const u8 * extra_ca_der, usize extra_ca_size)
{
    Url                    url;
    rt::Status             status;
    u8                     nonce[16];
    rt::String             key;
    rt::String             head;
    usize                  i;
    LineReader             reader;
    rt::Result<rt::String> line;
    HttpHeaders            response_headers;

    if (!url.Parse (address))
    {
        return rt::Status::Fail (HttpError ("bad WebSocket URL"));
    }
    Close ();
    socket = new Socket ();
    status = OpenConnection (url, extra_ca_der, extra_ca_size, 60000, socket, &tls);
    if (status.Failed ())
    {
        return status;
    }
    status = RandomBytes (nonce, sizeof (nonce));
    if (status.Failed ())
    {
        return status;
    }
    key  = rt::Base64Encode (nonce, sizeof (nonce));
    head = rt::String::Format ("GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n", url.path.CStr (), url.host.CStr (), key.CStr ());
    for (i = 0; i < headers.items.Size (); i++)
    {
        head.AppendFormat ("%s: %s\r\n", headers.items[i].name.CStr (), headers.items[i].value.CStr ());
    }
    head.Append ("\r\n");
    status = Channel ()->SendAll (head.CStr (), head.Size ());
    if (status.Failed ())
    {
        return status;
    }
    reader.stream = Channel ();
    reader.start  = 0;
    line          = reader.ReadLine ();
    if (line.Failed ())
    {
        return rt::Status::Fail (line.error);
    }
    if (line.value.View ().Find (" 101") < 0)
    {
        rt::LogDebug ("websocket handshake: %s", line.value.CStr ());
        return rt::Status::Fail (HttpError ("WebSocket handshake rejected"));
    }
    status = ReadHeaders (&reader, &response_headers);
    if (status.Failed ())
    {
        return status;
    }
    // The server may send its first frame in the same packet as the handshake reply.
    pending.Clear ();
    pending.Append (reader.buffer.Data () + reader.start, reader.buffer.Size () - reader.start);
    pending_start = 0;
    return rt::Status::Ok ();
}

rt::Status
WebSocket::SendFrame (u8 opcode, const u8 * payload, usize size)
{
    rt::Bytes  frame;
    u8         mask[4];
    usize      i;
    rt::Status status;

    status = RandomBytes (mask, sizeof (mask));
    if (status.Failed ())
    {
        return status;
    }
    frame.Push ((u8) (0x80 | opcode));
    if (size < 126)
    {
        frame.Push ((u8) (0x80 | size));
    }
    else if (size <= 0xFFFF)
    {
        frame.Push (0x80 | 126);
        rt::PushU16Be (&frame, (u16) size);
    }
    else
    {
        frame.Push (0x80 | 127);
        rt::PushU64Be (&frame, size);
    }
    frame.Append (mask, 4);
    for (i = 0; i < size; i++)
    {
        frame.Push ((u8) (payload[i] ^ mask[i % 4]));
    }
    return Channel ()->SendAll (frame.Data (), frame.Size ());
}

rt::Status
WebSocket::SendText (rt::StrView text)
{
    return SendFrame (OpText, (const u8 *) text.data, text.size);
}

rt::Result<rt::String>
WebSocket::ReceiveText ()
{
    u8         header[2];
    u8         extended[8];
    u8         mask[4];
    u64        length;
    bool       masked;
    u8         opcode;
    bool       final;
    rt::Bytes  payload;
    rt::Bytes  message;
    rt::Status status;
    usize      i;

    while (true)
    {
        status = ReadExact (header, 2);
        if (status.Failed ())
        {
            return rt::Result<rt::String>::Fail (status.error);
        }
        final  = (header[0] & 0x80) != 0;
        opcode = header[0] & 0x0F;
        masked = (header[1] & 0x80) != 0;
        length = header[1] & 0x7F;
        if (length == 126)
        {
            status = ReadExact (extended, 2);
            length = rt::ReadU16Be (extended);
        }
        else if (length == 127)
        {
            status = ReadExact (extended, 8);
            length = rt::ReadU64Be (extended);
        }
        if (!status.Failed () && masked)
        {
            status = ReadExact (mask, 4);
        }
        if (status.Failed ())
        {
            return rt::Result<rt::String>::Fail (status.error);
        }
        if (length > MaxBodyBytes)
        {
            return rt::Result<rt::String>::Fail (HttpError ("WebSocket message too large"));
        }
        payload.Resize ((usize) length);
        status = ReadExact (payload.Data (), payload.Size ());
        if (status.Failed ())
        {
            return rt::Result<rt::String>::Fail (status.error);
        }
        if (masked)
        {
            for (i = 0; i < payload.Size (); i++)
            {
                payload[i] = (u8) (payload[i] ^ mask[i % 4]);
            }
        }
        if (opcode == OpPing)
        {
            SendFrame (OpPong, payload.Data (), payload.Size ());
            continue;
        }
        if (opcode == OpPong)
        {
            continue;
        }
        if (opcode == OpClose)
        {
            return rt::Result<rt::String>::Fail (HttpError ("WebSocket closed by peer"));
        }
        if (opcode == OpText || opcode == OpBinary || opcode == 0)
        {
            message.Append (payload.Data (), payload.Size ());
            if (final)
            {
                return rt::Result<rt::String>::Ok (rt::String::From (rt::BytesView (message)));
            }
        }
    }
}

}        // namespace net
