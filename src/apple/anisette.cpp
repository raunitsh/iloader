#include "apple/anisette.h"
#include "apple/certs.h"
#include "crypto/digest.h"
#include "fmt/json.h"
#include "net/tls.h"
#include "rt/encoding.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/time.h"

#include <unistd.h>

namespace apple
{

const char * const DefaultAnisetteServers[]   = {"https://ani.sidestore.io", "https://ani.sidestore.app", "https://anisette.wedotstud.io"};
const usize        DefaultAnisetteServerCount = sizeof (DefaultAnisetteServers) / sizeof (DefaultAnisetteServers[0]);

static const char * const LookupUrl = "https://gsa.apple.com/grandslam/GsService2/lookup";

static rt::Error
AnisetteError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Auth, what);
}

static rt::String
Uppercase (rt::StrView text)
{
    rt::String out;
    usize      i;

    out = rt::String::From (text);
    for (i = 0; i < out.Size (); i++)
    {
        if (out.data[i] >= 'a' && out.data[i] <= 'z')
        {
            out.data[i] = (char) (out.data[i] - 32);
        }
    }
    return out;
}

rt::String
RandomUuid ()
{
    u8         bytes[16];
    rt::String hex;

    net::RandomBytes (bytes, sizeof (bytes));
    bytes[6] = (u8) ((bytes[6] & 0x0F) | 0x40);
    bytes[8] = (u8) ((bytes[8] & 0x3F) | 0x80);
    hex      = Uppercase (rt::HexEncode (bytes, sizeof (bytes)).View ());
    return rt::String::Format ("%.8s-%.4s-%.4s-%.4s-%.12s", hex.CStr (), hex.CStr () + 8, hex.CStr () + 12, hex.CStr () + 16, hex.CStr () + 20);
}

void
AddClientAppHeaders (net::HttpHeaders * headers)
{
    headers->Set ("X-Apple-Client-App-Name", ClientAppName);
    headers->Set ("X-Apple-I-Client-Bundle-Id", ClientBundleId);
    headers->Set ("X-Apple-App-Info", ClientAppInfo);
    headers->Set ("X-Xcode-Version", XcodeVersion);
}

void
AnisetteData::AddHeaders (net::HttpHeaders * headers, bool with_client_info) const
{
    headers->Set ("X-Apple-I-MD", one_time_token.View ());
    headers->Set ("X-Apple-I-MD-M", machine_id.View ());
    headers->Set ("X-Apple-I-MD-RINFO", routing_info.View ());
    headers->Set ("X-Apple-I-MD-LU", local_user_id.View ());
    headers->Set ("X-Apple-I-SRL-NO", MachineSerial);
    headers->Set ("X-Mme-Device-Id", device_id.View ());
    headers->Set ("X-Apple-I-Client-Time", client_time.View ());
    headers->Set ("X-Apple-I-TimeZone", "UTC");
    headers->Set ("X-Apple-Locale", "en_US");
    if (with_client_info)
    {
        headers->Set ("X-Mme-Client-Info", client_info.View ());
    }
}

fmt::Plist
AnisetteData::Cpd () const
{
    fmt::Plist cpd;

    cpd = fmt::Plist::MakeDict ();
    cpd.Set ("bootstrap", fmt::Plist::MakeBool (true));
    cpd.Set ("icscrec", fmt::Plist::MakeBool (true));
    cpd.Set ("loc", fmt::Plist::MakeString ("en_US"));
    cpd.Set ("pbe", fmt::Plist::MakeBool (false));
    cpd.Set ("prkgen", fmt::Plist::MakeBool (true));
    cpd.Set ("svct", fmt::Plist::MakeString ("iCloud"));
    cpd.Set ("X-Apple-I-Client-Time", fmt::Plist::MakeString (client_time.View ()));
    cpd.Set ("X-Apple-Locale", fmt::Plist::MakeString ("en_US"));
    cpd.Set ("X-Apple-I-TimeZone", fmt::Plist::MakeString ("UTC"));
    cpd.Set ("X-Apple-I-MD", fmt::Plist::MakeString (one_time_token.View ()));
    cpd.Set ("X-Apple-I-MD-LU", fmt::Plist::MakeString (local_user_id.View ()));
    cpd.Set ("X-Apple-I-MD-M", fmt::Plist::MakeString (machine_id.View ()));
    cpd.Set ("X-Mme-Device-Id", fmt::Plist::MakeString (device_id.View ()));
    cpd.Set ("X-Apple-I-SRL-NO", fmt::Plist::MakeString (MachineSerial));
    cpd.Set ("capp", fmt::Plist::MakeString (ClientAppName));
    return cpd;
}

AnisetteProvider::AnisetteProvider () :
    server (), identifier (), adi_pb (), client_info (), user_agent (), state_path ()
{
}

rt::String
AnisetteProvider::LocalUserId () const
{
    u8 digest[crypto::Sha256Size];

    crypto::Sha256 (identifier.Data (), identifier.Size (), digest);
    return Uppercase (rt::HexEncode (digest, sizeof (digest)).View ());
}

rt::String
AnisetteProvider::DeviceId () const
{
    rt::String hex;

    hex = Uppercase (rt::HexEncode (identifier.Data (), identifier.Size ()).View ());
    return rt::String::Format ("%.8s-%.4s-%.4s-%.4s-%.12s", hex.CStr (), hex.CStr () + 8, hex.CStr () + 12, hex.CStr () + 16, hex.CStr () + 20);
}

rt::Status
AnisetteProvider::Load (rt::StrView path)
{
    rt::Result<rt::Bytes>  file;
    rt::Result<fmt::Plist> state;
    const rt::Bytes *      value;
    rt::Status             status;
    i64                    version;

    version    = 1;
    state_path = rt::String::From (path);
    file       = rt::ReadFile (path);
    if (!file.Failed ())
    {
        state = fmt::ParsePlist (file.value.Data (), file.value.Size ());
        if (!state.Failed ())
        {
            server  = rt::String::From (state.value.GetString ("server"));
            version = state.value.GetInteger ("version", 1);
            value   = state.value.GetData ("identifier");
            if (value != nullptr && value->Size () == 16)
            {
                identifier = rt::BytesClone (*value);
            }
            value = state.value.GetData ("adi_pb");
            if (value != nullptr && version >= AnisetteStateVersion)
            {
                adi_pb = rt::BytesClone (*value);
            }
            else if (value != nullptr)
            {
                rt::LogInfo ("anisette: the saved machine identity predates Apple's 2026-12-25 change; provisioning a new one");
            }
        }
    }
    if (identifier.Size () != 16)
    {
        identifier.Resize (16);
        status = net::RandomBytes (identifier.Data (), 16);
        if (status.Failed ())
        {
            return status;
        }
        adi_pb.Clear ();
    }
    if (server.Empty ())
    {
        server = rt::String::From (DefaultAnisetteServers[0]);
    }
    return rt::Status::Ok ();
}

rt::Status
AnisetteProvider::Save () const
{
    fmt::Plist state;
    rt::String xml;
    rt::Status status;

    state = fmt::Plist::MakeDict ();
    state.Set ("server", fmt::Plist::MakeString (server.View ()));
    state.Set ("identifier", fmt::Plist::MakeData (identifier.Data (), identifier.Size ()));
    state.Set ("adi_pb", fmt::Plist::MakeData (adi_pb.Data (), adi_pb.Size ()));
    state.Set ("version", fmt::Plist::MakeInteger (AnisetteStateVersion));
    xml    = fmt::WritePlistXml (state);
    status = rt::MakeDirs (rt::DirName (state_path.View ()), 0700);
    if (status.Failed ())
    {
        return status;
    }
    return rt::WriteFileAtomic (state_path.View (), xml.CStr (), xml.Size (), 0600);
}

rt::Status
AnisetteProvider::FetchClientInfo ()
{
    net::HttpRequest              request;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        json;

    request.url = rt::String::Format ("%s/v3/client_info", server.CStr ());
    response    = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Status::Fail (response.error);
    }
    json = fmt::ParseJson (rt::BytesView (response.value.body));
    if (response.value.status != 200 || json.Failed ())
    {
        return rt::Status::Fail (AnisetteError ("anisette server: bad client_info reply"));
    }
    client_info = rt::String::From (json.value.GetString ("client_info"));
    user_agent  = rt::String::From (json.value.GetString ("user_agent"));
    if (client_info.Empty ())
    {
        return rt::Status::Fail (AnisetteError ("anisette server: no client_info"));
    }
    return rt::Status::Ok ();
}

// Builds a request to Apple's provisioning endpoints with the headers a fresh machine sends.
static net::HttpRequest
AppleProvisioningRequest (const AnisetteProvider & provider, rt::StrView method, rt::StrView url)
{
    net::HttpRequest request;
    rt::String       local_user;
    rt::String       device;
    rt::String       now;

    local_user            = provider.LocalUserId ();
    device                = provider.DeviceId ();
    now                   = rt::FormatIso8601 (rt::UnixSeconds ());
    request.method        = rt::String::From (method);
    request.url           = rt::String::From (url);
    request.extra_ca_der  = AppleRootCa;
    request.extra_ca_size = AppleRootCaSize;
    request.headers.Set ("X-Mme-Client-Info", provider.client_info.View ());
    request.headers.Set ("User-Agent", provider.user_agent.View ());
    request.headers.Set ("Content-Type", "text/x-xml-plist");
    request.headers.Set ("X-Apple-I-MD-LU", local_user.View ());
    request.headers.Set ("X-Mme-Device-Id", device.View ());
    request.headers.Set ("X-Apple-I-Client-Time", now.View ());
    request.headers.Set ("X-Apple-I-TimeZone", "UTC");
    request.headers.Set ("X-Apple-Locale", "en_US");
    request.headers.Set ("X-Apple-I-SRL-NO", MachineSerial);
    request.headers.Set ("Accept", "text/x-xml-plist");
    AddClientAppHeaders (&request.headers);
    return request;
}

static rt::Result<fmt::Plist>
ApplePost (const AnisetteProvider & provider, rt::StrView url, fmt::Plist request_body)
{
    net::HttpRequest              request;
    fmt::Plist                    body;
    rt::String                    xml;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        reply;
    fmt::Plist *                  inner;

    body = fmt::Plist::MakeDict ();
    body.Set ("Header", fmt::Plist::MakeDict ());
    body.Set ("Request", rt::Move (request_body));
    xml          = fmt::WritePlistXml (body);
    request      = AppleProvisioningRequest (provider, "POST", url);
    request.body = rt::BytesFrom (xml.CStr (), xml.Size ());
    response     = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (response.error);
    }
    if (response.value.status == 503)
    {
        rt::LogDebug ("Apple provisioning reply: HTTP 503");
        return rt::Result<fmt::Plist>::Fail (AnisetteError ("Apple refused machine provisioning (HTTP 503)"));
    }
    reply = fmt::ParsePlist (response.value.body.Data (), response.value.body.Size ());
    if (reply.Failed ())
    {
        rt::LogDebug ("Apple provisioning reply (HTTP %d): %.*s", response.value.status, (int) response.value.body.Size (), (const char *) response.value.body.Data ());
        return reply;
    }
    inner = reply.value.Get ("Response");
    if (inner == nullptr)
    {
        return rt::Result<fmt::Plist>::Fail (AnisetteError ("Apple provisioning: no Response"));
    }
    return rt::Result<fmt::Plist>::Ok (rt::Move (*inner));
}

static rt::Status
SendJson (net::WebSocket * socket, const fmt::Plist & message)
{
    rt::String text;

    text = fmt::WriteJson (message);
    return socket->SendText (text.View ());
}

rt::Status
AnisetteProvider::Provision ()
{
    net::HttpRequest              lookup;
    rt::Result<net::HttpResponse> lookup_response;
    rt::Result<fmt::Plist>        urls_plist;
    const fmt::Plist *            urls;
    rt::String                    start_url;
    rt::String                    finish_url;
    rt::String                    socket_url;
    net::WebSocket                socket;
    net::HttpHeaders              socket_headers;
    rt::Status                    status;
    rt::Result<rt::String>        text;
    rt::Result<fmt::Plist>        message;
    rt::StrView                   result;
    fmt::Plist                    reply;
    fmt::Plist                    request;
    rt::Result<fmt::Plist>        apple;
    rt::String                    encoded;
    rt::Result<rt::Bytes>         decoded;

    lookup          = AppleProvisioningRequest (*this, "GET", LookupUrl);
    lookup_response = net::HttpSend (lookup);
    if (lookup_response.Failed ())
    {
        return rt::Status::Fail (lookup_response.error);
    }
    urls_plist = fmt::ParsePlist (lookup_response.value.body.Data (), lookup_response.value.body.Size ());
    if (urls_plist.Failed ())
    {
        return rt::Status::Fail (AnisetteError ("Apple lookup: unreadable reply"));
    }
    urls = urls_plist.value.Get ("urls");
    if (urls == nullptr)
    {
        return rt::Status::Fail (AnisetteError ("Apple lookup: no urls"));
    }
    start_url  = rt::String::From (urls->GetString ("midStartProvisioning"));
    finish_url = rt::String::From (urls->GetString ("midFinishProvisioning"));
    if (start_url.Empty () || finish_url.Empty ())
    {
        return rt::Status::Fail (AnisetteError ("Apple lookup: provisioning URLs missing"));
    }

    socket_url = rt::String::From ("wss://");
    socket_url.Append (server.View ().Sub ((usize) server.View ().Find ("://") + 3, server.Size ()));
    socket_url.Append ("/v3/provisioning_session");
    status = socket.Connect (socket_url.View (), socket_headers, nullptr, 0);
    if (status.Failed ())
    {
        return status;
    }
    while (true)
    {
        text = socket.ReceiveText ();
        if (text.Failed ())
        {
            return rt::Status::Fail (text.error);
        }
        message = fmt::ParseJson (text.value.View ());
        if (message.Failed ())
        {
            return rt::Status::Fail (AnisetteError ("anisette server sent malformed JSON"));
        }
        result = message.value.GetString ("result");
        rt::LogDebug ("anisette provisioning: %.*s", (int) result.size, result.data);
        if (result.Equals ("GiveIdentifier"))
        {
            encoded = rt::Base64Encode (identifier.Data (), identifier.Size ());
            reply   = fmt::Plist::MakeDict ();
            reply.Set ("identifier", fmt::Plist::MakeString (encoded.View ()));
            status = SendJson (&socket, reply);
        }
        else if (result.Equals ("GiveStartProvisioningData"))
        {
            apple = ApplePost (*this, start_url.View (), fmt::Plist::MakeDict ());
            if (apple.Failed ())
            {
                return rt::Status::Fail (apple.error);
            }
            reply = fmt::Plist::MakeDict ();
            reply.Set ("spim", fmt::Plist::MakeString (apple.value.GetString ("spim")));
            status = SendJson (&socket, reply);
        }
        else if (result.Equals ("GiveEndProvisioningData"))
        {
            request = fmt::Plist::MakeDict ();
            request.Set ("cpim", fmt::Plist::MakeString (message.value.GetString ("cpim")));
            apple = ApplePost (*this, finish_url.View (), rt::Move (request));
            if (apple.Failed ())
            {
                return rt::Status::Fail (apple.error);
            }
            reply = fmt::Plist::MakeDict ();
            reply.Set ("ptm", fmt::Plist::MakeString (apple.value.GetString ("ptm")));
            reply.Set ("tk", fmt::Plist::MakeString (apple.value.GetString ("tk")));
            status = SendJson (&socket, reply);
        }
        else if (result.Equals ("ProvisioningSuccess"))
        {
            decoded = rt::Base64Decode (message.value.GetString ("adi_pb"));
            if (decoded.Failed () || decoded.value.Empty ())
            {
                return rt::Status::Fail (AnisetteError ("anisette server: bad adi_pb"));
            }
            adi_pb = rt::Move (decoded.value);
            return Save ();
        }
        else
        {
            rt::LogError ("anisette provisioning failed: %s", text.value.CStr ());
            return rt::Status::Fail (AnisetteError ("anisette provisioning was rejected"));
        }
        if (status.Failed ())
        {
            return status;
        }
    }
}

// JSON field lookup ignoring case: servers spell these headers differently (X-MMe-Client-Info).
static rt::StrView
FieldIgnoringCase (const fmt::Plist & dict, rt::StrView name)
{
    usize       i;
    usize       k;
    rt::StrView key;
    bool        same;

    for (i = 0; i < dict.keys.Size (); i++)
    {
        key = dict.keys[i].View ();
        if (key.size != name.size || !dict.items[i].Is (fmt::PlistType::String))
        {
            continue;
        }
        same = true;
        for (k = 0; k < key.size && same; k++)
        {
            same = (key.data[k] | 32) == (name.data[k] | 32);
        }
        if (same)
        {
            return dict.items[i].text.View ();
        }
    }
    return rt::StrView ();
}

static rt::Result<AnisetteData>
FetchSharedFrom (rt::StrView server, const AnisetteProvider & provider)
{
    net::HttpRequest              request;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        reply;
    AnisetteData                  data;

    request.url        = rt::String::Format ("%.*s/", (int) server.size, server.data);
    request.timeout_ms = 15000;
    response           = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Result<AnisetteData>::Fail (response.error);
    }
    reply = fmt::ParseJson (rt::BytesView (response.value.body));
    if (reply.Failed () || FieldIgnoringCase (reply.value, "X-Apple-I-MD").Empty ())
    {
        return rt::Result<AnisetteData>::Fail (AnisetteError ("anisette server has no shared identity available"));
    }
    // The identity only works together with the client info and device id it was provisioned
    // with, so all of them come from the server.
    data.one_time_token = rt::String::From (FieldIgnoringCase (reply.value, "X-Apple-I-MD"));
    data.machine_id     = rt::String::From (FieldIgnoringCase (reply.value, "X-Apple-I-MD-M"));
    data.routing_info   = rt::String::From (FieldIgnoringCase (reply.value, "X-Apple-I-MD-RINFO"));
    data.local_user_id  = rt::String::From (FieldIgnoringCase (reply.value, "X-Apple-I-MD-LU"));
    data.device_id      = rt::String::From (FieldIgnoringCase (reply.value, "X-Mme-Device-Id"));
    data.client_info    = rt::String::From (FieldIgnoringCase (reply.value, "X-MMe-Client-Info"));
    data.user_agent     = provider.user_agent.Clone ();
    data.client_time    = rt::FormatIso8601 (rt::UnixSeconds ());
    if (data.client_info.Empty ())
    {
        data.client_info = provider.client_info.Clone ();
    }
    return rt::Result<AnisetteData>::Ok (rt::Move (data));
}

rt::Result<AnisetteData>
AnisetteProvider::FetchShared ()
{
    rt::Result<AnisetteData> data;
    i32                      attempt;
    usize                    i;

    // The configured server first (with a retry, since busy replies are common), then the defaults.
    for (attempt = 0; attempt < 3; attempt++)
    {
        data = FetchSharedFrom (server.View (), *this);
        if (!data.Failed ())
        {
            return data;
        }
        usleep (1500000);
    }
    for (i = 0; i < DefaultAnisetteServerCount; i++)
    {
        if (server.View ().Equals (DefaultAnisetteServers[i]))
        {
            continue;
        }
        data = FetchSharedFrom (DefaultAnisetteServers[i], *this);
        if (!data.Failed ())
        {
            return data;
        }
    }
    return rt::Result<AnisetteData>::Fail (AnisetteError ("could not get anisette data: Apple is not provisioning new machines from this network right now and no anisette server had a shared identity available; try again later or choose another anisette server"));
}

// Busy servers often fail one provisioning round and pass the next, so each server gets a few
// tries before the next default server is used. A success pins that server.
rt::Status
AnisetteProvider::ProvisionWithRetries ()
{
    rt::Status status;
    rt::String original;
    rt::String original_client_info;
    rt::String original_user_agent;
    i32        attempt;
    usize      i;

    original             = server.Clone ();
    original_client_info = client_info.Clone ();
    original_user_agent  = user_agent.Clone ();
    for (i = 0; i <= DefaultAnisetteServerCount; i++)
    {
        if (i > 0)
        {
            if (rt::StrView (DefaultAnisetteServers[i - 1]).Equals (original.View ()))
            {
                continue;
            }
            server = rt::String::From (DefaultAnisetteServers[i - 1]);
            client_info.Clear ();
            status = FetchClientInfo ();
            if (status.Failed ())
            {
                continue;
            }
        }
        for (attempt = 0; attempt < 3; attempt++)
        {
            rt::LogInfo ("anisette: provisioning with %s (attempt %d of 3)", server.CStr (), attempt + 1);
            status = Provision ();
            if (!status.Failed ())
            {
                return Save ();
            }
            // Apple's 503 on machine provisioning comes and goes, so it is retried like a busy server.
            usleep (2000000);
        }
    }
    server      = rt::Move (original);
    client_info = rt::Move (original_client_info);
    user_agent  = rt::Move (original_user_agent);
    return status;
}

rt::Result<AnisetteData>
AnisetteProvider::Fetch ()
{
    rt::Status                    status;
    net::HttpRequest              request;
    fmt::Plist                    body;
    rt::String                    json;
    rt::String                    encoded;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        reply;
    AnisetteData                  data;
    i32                           attempt;
    i32                           busy_retries;

    busy_retries = 0;
    if (client_info.Empty ())
    {
        status = FetchClientInfo ();
        if (status.Failed ())
        {
            return rt::Result<AnisetteData>::Fail (status.error);
        }
    }
    for (attempt = 0; attempt < 2; attempt++)
    {
        if (adi_pb.Empty ())
        {
            status = ProvisionWithRetries ();
            if (status.Failed ())
            {
                rt::LogWarn ("anisette v3 provisioning failed; trying the server's shared (v1) identity");
                return FetchShared ();
            }
        }
        body    = fmt::Plist::MakeDict ();
        encoded = rt::Base64Encode (identifier.Data (), identifier.Size ());
        body.Set ("identifier", fmt::Plist::MakeString (encoded.View ()));
        encoded = rt::Base64Encode (adi_pb.Data (), adi_pb.Size ());
        body.Set ("adi_pb", fmt::Plist::MakeString (encoded.View ()));
        json           = fmt::WriteJson (body);
        request        = net::HttpRequest ();
        request.method = rt::String::From ("POST");
        request.url    = rt::String::Format ("%s/v3/get_headers", server.CStr ());
        request.headers.Set ("Content-Type", "application/json");
        request.body = rt::BytesFrom (json.CStr (), json.Size ());
        response     = net::HttpSend (request);
        if (response.Failed ())
        {
            return rt::Result<AnisetteData>::Fail (response.error);
        }
        reply = fmt::ParseJson (rt::BytesView (response.value.body));
        if (reply.Failed ())
        {
            return rt::Result<AnisetteData>::Fail (AnisetteError ("anisette server: malformed get_headers reply"));
        }
        if (reply.value.GetString ("result").Equals ("Busy") || reply.value.GetString ("message").Equals ("server busy"))
        {
            // Overloaded, not a verdict on the provisioning: keep it and ask again shortly.
            busy_retries++;
            rt::LogDebug ("anisette: server busy, asking for headers again (%d)", busy_retries);
            if (busy_retries > 12)
            {
                return rt::Result<AnisetteData>::Fail (AnisetteError ("the anisette server stayed busy; try again in a few minutes"));
            }
            usleep (2500000);
            attempt--;
            continue;
        }
        if (!reply.value.GetString ("result").Equals ("Headers"))
        {
            // The server no longer accepts this provisioning; start over once.
            rt::LogWarn ("anisette: %.*s; provisioning again", (int) response.value.body.Size (), (const char *) response.value.body.Data ());
            adi_pb.Clear ();
            continue;
        }
        data.one_time_token = rt::String::From (reply.value.GetString ("X-Apple-I-MD"));
        data.machine_id     = rt::String::From (reply.value.GetString ("X-Apple-I-MD-M"));
        data.routing_info   = rt::String::From (reply.value.GetString ("X-Apple-I-MD-RINFO"));
        data.local_user_id  = LocalUserId ();
        data.device_id      = DeviceId ();
        data.client_info    = client_info.Clone ();
        data.user_agent     = user_agent.Clone ();
        data.client_time    = rt::FormatIso8601 (rt::UnixSeconds ());
        return rt::Result<AnisetteData>::Ok (rt::Move (data));
    }
    return rt::Result<AnisetteData>::Fail (AnisetteError ("anisette server refuses this machine's provisioning"));
}

}        // namespace apple
