#pragma once

#include "net/socket.h"
#include "net/tls.h"
#include "rt/bytes.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace net
{

struct Url
{
    rt::String scheme;        // "https", "http", "wss", "ws"
    rt::String host;
    u16        port;
    rt::String path;        // Includes the query string; "/" when empty.

    bool Parse (rt::StrView text);
    bool IsSecure () const;
};

struct HttpHeader
{
    rt::String name;
    rt::String value;
};

struct HttpHeaders
{
    rt::Vec<HttpHeader> items;

    void        Set (rt::StrView name, rt::StrView value);        // Replaces (case-insensitive).
    rt::StrView Get (rt::StrView name) const;
    HttpHeaders Clone () const;
};

struct HttpRequest
{
    rt::String  method;
    rt::String  url;
    HttpHeaders headers;
    rt::Bytes   body;
    const u8 *  extra_ca_der;        // Trust anchor in addition to the system bundle, or null.
    usize       extra_ca_size;
    u32         timeout_ms;

    HttpRequest ();
};

struct HttpResponse
{
    i32         status;
    HttpHeaders headers;
    rt::Bytes   body;
};

// One request over a fresh connection (Connection: close). Supports Content-Length and chunked
// responses. Follows no redirects.
rt::Result<HttpResponse> HttpSend (const HttpRequest & request);

// A WebSocket client connection (text and binary messages, RFC 6455).
struct WebSocket
{
    Socket *    socket;
    TlsStream * tls;
    rt::Bytes   pending;        // Bytes read past the handshake, consumed before the stream.
    usize       pending_start;

    WebSocket ();
    WebSocket (const WebSocket &) = delete;
    ~WebSocket ();

    WebSocket & operator= (const WebSocket &) = delete;

    rt::Status             Connect (rt::StrView url, const HttpHeaders & headers, const u8 * extra_ca_der, usize extra_ca_size);
    rt::Status             SendText (rt::StrView text);
    rt::Result<rt::String> ReceiveText ();        // Answers pings; fails when the peer closes.
    void                   Close ();

    Stream *   Channel ();
    rt::Status SendFrame (u8 opcode, const u8 * payload, usize size);
    rt::Status ReadExact (void * out, usize size);
};

// Decompresses a gzip member (exposed for tests).
rt::Result<rt::Bytes> Gunzip (const rt::Bytes & data);

// Percent-encodes everything except unreserved characters.
rt::String UrlEncode (rt::StrView text);

}        // namespace net
