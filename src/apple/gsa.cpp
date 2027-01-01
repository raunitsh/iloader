#include "apple/gsa.h"
#include "apple/certs.h"
#include "apple/srp.h"
#include "crypto/digest.h"
#include "fmt/json.h"
#include "rt/encoding.h"
#include "rt/log.h"
#include "rt/time.h"

#include <string.h>

namespace apple
{

static const char * const GsaUrl           = "https://gsa.apple.com/grandslam/GsService2";
static const char * const TrustedDeviceUrl = "https://gsa.apple.com/auth/verify/trusteddevice";
static const char * const ValidateUrl      = "https://gsa.apple.com/grandslam/GsService2/validate";
static const char * const PhoneUrl         = "https://gsa.apple.com/auth/verify/phone/";
static const char * const PhoneCodeUrl     = "https://gsa.apple.com/auth/verify/phone/securitycode";
static const char * const GsaUserAgent     = "akd/1.0 CFNetwork/978.0.7 Darwin/18.7.0";
static const char * const XcodeVersion     = "11.2 (11B41)";
static const char * const XcodeAppInfo     = "com.apple.gs.xcode.auth";
static const i32          MaxLoginRounds   = 3;

static rt::Error
AuthError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Auth, what);
}

// Maps GrandSlam error codes to something a user can act on.
static rt::Error
StatusError (const fmt::Plist & status)
{
    i64         code;
    rt::StrView message;

    code    = status.GetInteger ("ec", 0);
    message = status.GetString ("em");
    rt::LogError ("Apple sign-in error %lld: %.*s", (long long) code, (int) message.size, message.data);
    if (code == -22406 || code == -20970)
    {
        return AuthError ("incorrect Apple ID or password");
    }
    if (code == -20209 || code == -20283)
    {
        return AuthError ("this Apple ID is locked; unlock it at iforgot.apple.com");
    }
    if (code == -22421)
    {
        return AuthError ("the verification code was wrong or expired");
    }
    if (code == -36607)
    {
        return AuthError ("Apple rejected this machine's anisette data; try another anisette server");
    }
    return AuthError ("Apple sign-in failed");
}

static rt::Result<fmt::Plist>
GsaRequest (const AnisetteData & anisette, fmt::Plist parameters)
{
    fmt::Plist                    body;
    fmt::Plist                    header;
    rt::String                    xml;
    net::HttpRequest              request;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        reply;
    fmt::Plist *                  inner;

    parameters.Set ("cpd", anisette.Cpd ());
    header = fmt::Plist::MakeDict ();
    header.Set ("Version", fmt::Plist::MakeString ("1.0.1"));
    body = fmt::Plist::MakeDict ();
    body.Set ("Header", rt::Move (header));
    body.Set ("Request", rt::Move (parameters));
    xml                   = fmt::WritePlistXml (body);
    request.method        = rt::String::From ("POST");
    request.url           = rt::String::From (GsaUrl);
    request.body          = rt::BytesFrom (xml.CStr (), xml.Size ());
    request.extra_ca_der  = AppleRootCa;
    request.extra_ca_size = AppleRootCaSize;
    request.headers.Set ("Content-Type", "text/x-xml-plist");
    request.headers.Set ("Accept", "*/*");
    request.headers.Set ("User-Agent", GsaUserAgent);
    request.headers.Set ("X-MMe-Client-Info", anisette.client_info.View ());
    rt::LogDebug ("GrandSlam request: client info %s, machine id %zu chars, device id %zu chars", anisette.client_info.Empty () ? "MISSING" : anisette.client_info.CStr (), anisette.machine_id.Size (), anisette.device_id.Size ());
    response = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (response.error);
    }
    reply = fmt::ParsePlist (response.value.body.Data (), response.value.body.Size ());
    if (reply.Failed ())
    {
        rt::LogDebug ("GrandSlam reply (HTTP %d) is not a plist", response.value.status);
        return rt::Result<fmt::Plist>::Fail (AuthError ("unexpected reply from Apple's sign-in service"));
    }
    inner = reply.value.Get ("Response");
    if (inner == nullptr)
    {
        return rt::Result<fmt::Plist>::Fail (AuthError ("Apple's sign-in reply has no Response"));
    }
    return rt::Result<fmt::Plist>::Ok (rt::Move (*inner));
}

rt::Result<rt::Bytes>
GsaPasswordKey (rt::StrView password, const rt::Bytes & salt, u32 iterations, bool hex_variant)
{
    u8         digest[crypto::Sha256Size];
    rt::String hex;
    rt::Bytes  key;
    rt::Status status;

    crypto::Sha256 (password.data, password.size, digest);
    key.Resize (32);
    if (hex_variant)
    {
        hex    = rt::HexEncode (digest, sizeof (digest));
        status = crypto::Pbkdf2Sha256 (hex.CStr (), hex.Size (), salt.Data (), salt.Size (), iterations, key.Data (), key.Size ());
    }
    else
    {
        status = crypto::Pbkdf2Sha256 (digest, sizeof (digest), salt.Data (), salt.Size (), iterations, key.Data (), key.Size ());
    }
    if (status.Failed ())
    {
        return rt::Result<rt::Bytes>::Fail (status.error);
    }
    return rt::Result<rt::Bytes>::Ok (rt::Move (key));
}

static rt::Bytes
SessionHmac (const rt::Bytes & key, const char * label)
{
    u8 mac[crypto::Sha256Size];

    crypto::HmacSha256 (key.Data (), key.Size (), label, strlen (label), mac);
    return rt::BytesFrom (mac, sizeof (mac));
}

static const rt::Bytes *
DataOrNull (const fmt::Plist & dict, rt::StrView key)
{
    return dict.GetData (key);
}

// The identity header the verification endpoints expect: base64("adsid:idms_token").
static rt::String
IdentityToken (const rt::StrView adsid, rt::StrView idms_token)
{
    rt::String joined;

    joined = rt::String::From (adsid);
    joined.AppendChar (':');
    joined.Append (idms_token);
    return rt::Base64Encode ((const u8 *) joined.CStr (), joined.Size ());
}

static net::HttpRequest
VerificationRequest (const AnisetteData & anisette, rt::StrView method, rt::StrView url, rt::StrView identity)
{
    net::HttpRequest request;

    request.method        = rt::String::From (method);
    request.url           = rt::String::From (url);
    request.extra_ca_der  = AppleRootCa;
    request.extra_ca_size = AppleRootCaSize;
    request.headers.Set ("User-Agent", "Xcode");
    request.headers.Set ("Accept-Language", "en-us");
    request.headers.Set ("X-Apple-Identity-Token", identity);
    request.headers.Set ("X-Apple-App-Info", XcodeAppInfo);
    request.headers.Set ("X-Xcode-Version", XcodeVersion);
    anisette.AddHeaders (&request.headers, true);
    return request;
}

static rt::Status
TrustedDeviceVerification (const AnisetteData & anisette, rt::StrView identity, CodePrompt prompt, void * ctx)
{
    net::HttpRequest              request;
    rt::Result<net::HttpResponse> response;
    rt::String                    code;
    rt::Result<fmt::Plist>        reply;
    const fmt::Plist *            status;

    // This asks Apple to show a code on the user's trusted devices.
    request = VerificationRequest (anisette, "GET", TrustedDeviceUrl, identity);
    request.headers.Set ("Content-Type", "text/x-xml-plist");
    request.headers.Set ("Accept", "text/x-xml-plist");
    response = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Status::Fail (response.error);
    }
    if (!prompt (ctx, SecondFactor::TrustedDevice, &code))
    {
        return rt::Status::Fail (AuthError ("verification cancelled"));
    }
    request = VerificationRequest (anisette, "GET", ValidateUrl, identity);
    request.headers.Set ("Content-Type", "text/x-xml-plist");
    request.headers.Set ("Accept", "text/x-xml-plist");
    request.headers.Set ("security-code", code.View ());
    response = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Status::Fail (response.error);
    }
    reply = fmt::ParsePlist (response.value.body.Data (), response.value.body.Size ());
    if (reply.Failed ())
    {
        return rt::Status::Fail (AuthError ("unexpected reply when checking the verification code"));
    }
    status = reply.value.Get ("Status");
    if (status != nullptr && status->GetInteger ("ec", 0) != 0)
    {
        return rt::Status::Fail (StatusError (*status));
    }
    return rt::Status::Ok ();
}

static rt::Status
SmsVerification (const AnisetteData & anisette, rt::StrView identity, CodePrompt prompt, void * ctx)
{
    net::HttpRequest              request;
    rt::Result<net::HttpResponse> response;
    rt::String                    code;
    fmt::Plist                    body;
    fmt::Plist                    phone;
    fmt::Plist                    security_code;
    rt::String                    json;

    phone = fmt::Plist::MakeDict ();
    phone.Set ("id", fmt::Plist::MakeInteger (1));
    body = fmt::Plist::MakeDict ();
    body.Set ("phoneNumber", phone.Clone ());
    body.Set ("mode", fmt::Plist::MakeString ("sms"));
    json    = fmt::WriteJson (body);
    request = VerificationRequest (anisette, "PUT", PhoneUrl, identity);
    request.headers.Set ("Content-Type", "application/json");
    request.headers.Set ("Accept", "application/json");
    request.body = rt::BytesFrom (json.CStr (), json.Size ());
    response     = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Status::Fail (response.error);
    }
    if (!prompt (ctx, SecondFactor::Sms, &code))
    {
        return rt::Status::Fail (AuthError ("verification cancelled"));
    }
    security_code = fmt::Plist::MakeDict ();
    security_code.Set ("code", fmt::Plist::MakeString (code.View ()));
    body.Set ("securityCode", rt::Move (security_code));
    json    = fmt::WriteJson (body);
    request = VerificationRequest (anisette, "POST", PhoneCodeUrl, identity);
    request.headers.Set ("Content-Type", "application/json");
    request.headers.Set ("Accept", "application/json");
    request.body = rt::BytesFrom (json.CStr (), json.Size ());
    response     = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Status::Fail (response.error);
    }
    if (response.value.status < 200 || response.value.status >= 300)
    {
        return rt::Status::Fail (AuthError ("the verification code was wrong or expired"));
    }
    return rt::Status::Ok ();
}

// One SRP exchange. Returns the decrypted session data and the authentication hint ("au").
static rt::Status
SrpLogin (rt::StrView apple_id, rt::StrView password, const AnisetteData & anisette, fmt::Plist * session_data, rt::String * second_factor)
{
    SrpClient              srp;
    rt::Status             status;
    fmt::Plist             request;
    fmt::Plist             protocols;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     reply_status;
    const rt::Bytes *      salt;
    const rt::Bytes *      server_b;
    const rt::Bytes *      m2;
    const rt::Bytes *      encrypted;
    rt::StrView            protocol;
    rt::StrView            cookie;
    rt::Result<rt::Bytes>  password_key;
    rt::Bytes              key;
    rt::Bytes              iv;
    rt::Result<rt::Bytes>  decrypted;
    rt::Result<fmt::Plist> parsed;
    i64                    iterations;

    status = srp.Start (nullptr, 0);
    if (status.Failed ())
    {
        return status;
    }
    protocols = fmt::Plist::MakeArray ();
    protocols.Push (fmt::Plist::MakeString ("s2k"));
    protocols.Push (fmt::Plist::MakeString ("s2k_fo"));
    request = fmt::Plist::MakeDict ();
    request.Set ("A2k", fmt::Plist::MakeData (srp.public_a.Data (), srp.public_a.Size ()));
    request.Set ("ps", rt::Move (protocols));
    request.Set ("u", fmt::Plist::MakeString (apple_id));
    request.Set ("o", fmt::Plist::MakeString ("init"));
    reply = GsaRequest (anisette, rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    reply_status = reply.value.Get ("Status");
    if (reply_status != nullptr && reply_status->GetInteger ("ec", 0) != 0)
    {
        rt::LogDebug ("GrandSlam init was rejected");
        if (reply_status->GetInteger ("ec", 0) == -20970)
        {
            StatusError (*reply_status);
            return rt::Status::Fail (AuthError ("Apple doesn't recognise this Apple ID; check it (phone numbers need the country code, e.g. +91)"));
        }
        return rt::Status::Fail (StatusError (*reply_status));
    }
    salt       = DataOrNull (reply.value, "s");
    server_b   = DataOrNull (reply.value, "B");
    iterations = reply.value.GetInteger ("i", 0);
    protocol   = reply.value.GetString ("sp");
    cookie     = reply.value.GetString ("c");
    if (salt == nullptr || server_b == nullptr || iterations <= 0 || (!protocol.Equals ("s2k") && !protocol.Equals ("s2k_fo")))
    {
        return rt::Status::Fail (AuthError ("Apple's sign-in challenge is incomplete"));
    }
    rt::LogDebug ("GrandSlam init ok: protocol %.*s, %lld iterations, %zu-byte salt, %zu-byte B", (int) protocol.size, protocol.data, (long long) iterations, salt->Size (), server_b->Size ());
    password_key = GsaPasswordKey (password, *salt, (u32) iterations, protocol.Equals ("s2k_fo"));
    if (password_key.Failed ())
    {
        return rt::Status::Fail (password_key.error);
    }
    status = srp.ProcessChallenge (apple_id, password_key.value, *salt, *server_b);
    if (status.Failed ())
    {
        return status;
    }

    request = fmt::Plist::MakeDict ();
    request.Set ("c", fmt::Plist::MakeString (cookie));
    request.Set ("M1", fmt::Plist::MakeData (srp.m1.Data (), srp.m1.Size ()));
    request.Set ("u", fmt::Plist::MakeString (apple_id));
    request.Set ("o", fmt::Plist::MakeString ("complete"));
    reply = GsaRequest (anisette, rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    reply_status = reply.value.Get ("Status");
    if (reply_status != nullptr && reply_status->GetInteger ("ec", 0) != 0)
    {
        rt::LogDebug ("GrandSlam complete was rejected (the password proof did not verify)");
        if (reply_status->GetInteger ("ec", 0) == -20970 || reply_status->GetInteger ("ec", 0) == -22406)
        {
            StatusError (*reply_status);
            return rt::Status::Fail (AuthError ("incorrect password for this Apple ID"));
        }
        return rt::Status::Fail (StatusError (*reply_status));
    }
    m2 = DataOrNull (reply.value, "M2");
    if (m2 == nullptr || !srp.VerifyServer (*m2))
    {
        return rt::Status::Fail (AuthError ("Apple's server failed SRP verification"));
    }
    encrypted = DataOrNull (reply.value, "spd");
    if (encrypted == nullptr)
    {
        return rt::Status::Fail (AuthError ("Apple's sign-in reply has no session data"));
    }
    key       = SessionHmac (srp.session_key, "extra data key:");
    iv        = SessionHmac (srp.session_key, "extra data iv:");
    decrypted = crypto::AesCbcDecrypt (key.Data (), iv.Data (), encrypted->Data (), encrypted->Size ());
    if (decrypted.Failed ())
    {
        return rt::Status::Fail (AuthError ("could not decrypt Apple's session data"));
    }
    parsed = fmt::ParsePlist (decrypted.value.Data (), decrypted.value.Size ());
    if (parsed.Failed ())
    {
        return rt::Status::Fail (AuthError ("Apple's session data is unreadable"));
    }
    *session_data  = rt::Move (parsed.value);
    *second_factor = rt::String ();
    if (reply_status != nullptr)
    {
        *second_factor = rt::String::From (reply_status->GetString ("au"));
    }
    return rt::Status::Ok ();
}

static rt::StrView
TrimSpaces (rt::StrView text)
{
    while (!text.Empty () && (text.data[0] == ' ' || text.data[0] == '\t'))
    {
        text = text.Sub (1, text.size);
    }
    while (!text.Empty () && (text.data[text.size - 1] == ' ' || text.data[text.size - 1] == '\t'))
    {
        text.size--;
    }
    return text;
}

// "r…@gmail.com": enough to spot typing mistakes in logs without recording the address. Phone
// numbers are described by their shape only.
static rt::String
MaskedAppleId (rt::StrView apple_id)
{
    isize at;
    usize digits;
    usize other;
    usize i;

    at = apple_id.FindChar ('@');
    if (at > 0)
    {
        return rt::String::Format ("%c…%.*s (%zu characters)", apple_id.data[0], (int) (apple_id.size - (usize) at), apple_id.data + at, apple_id.size);
    }
    digits = 0;
    other  = 0;
    for (i = 0; i < apple_id.size; i++)
    {
        if (apple_id.data[i] >= '0' && apple_id.data[i] <= '9')
        {
            digits++;
        }
        else if (!(i == 0 && apple_id.data[i] == '+'))
        {
            other++;
        }
    }
    return rt::String::Format ("a phone number: %s%zu digits, %zu other characters", apple_id.StartsWith ("+") ? "+ then " : "no +, ", digits, other);
}

// Phone-number Apple IDs are sent in international form: "+91 98765-43210" -> "+919876543210".
static rt::String
NormalizeAppleId (rt::StrView apple_id)
{
    rt::String out;
    usize      i;
    char       c;
    bool       phone;

    phone = apple_id.FindChar ('@') < 0;
    for (i = 0; phone && i < apple_id.size; i++)
    {
        c     = apple_id.data[i];
        phone = (c >= '0' && c <= '9') || c == '+' || c == ' ' || c == '-' || c == '(' || c == ')' || c == '.';
    }
    if (!phone)
    {
        return rt::String::From (apple_id);
    }
    out.AppendChar ('+');
    for (i = 0; i < apple_id.size; i++)
    {
        c = apple_id.data[i];
        if (c >= '0' && c <= '9')
        {
            out.AppendChar (c);
        }
    }
    // A leading "00" is the international call prefix, not part of the number.
    if (out.View ().StartsWith ("+00"))
    {
        out = rt::String::Format ("+%s", out.CStr () + 3);
    }
    return out;
}

rt::Result<GsaSession>
GsaLogin (rt::StrView apple_id, rt::StrView password, AnisetteProvider * anisette_provider, CodePrompt prompt, void * ctx)
{
    rt::Result<AnisetteData> anisette;
    fmt::Plist               session_data;
    rt::String               second_factor;
    rt::Status               status;
    GsaSession               session;
    rt::String               identity;
    const rt::Bytes *        value;
    i32                      round;
    rt::String               masked;
    rt::String               normalized;

    masked = MaskedAppleId (TrimSpaces (apple_id));
    rt::LogDebug ("Apple ID as typed: %s", masked.CStr ());
    normalized = NormalizeAppleId (TrimSpaces (apple_id));
    apple_id   = normalized.View ();
    masked     = MaskedAppleId (apple_id);
    rt::LogDebug ("signing in as %s", masked.CStr ());
    for (round = 0; round < MaxLoginRounds; round++)
    {
        anisette = anisette_provider->Fetch ();
        if (anisette.Failed ())
        {
            return rt::Result<GsaSession>::Fail (anisette.error);
        }
        status = SrpLogin (apple_id, password, anisette.value, &session_data, &second_factor);
        if (status.Failed ())
        {
            return rt::Result<GsaSession>::Fail (status.error);
        }
        session.apple_id   = rt::String::From (apple_id);
        session.adsid      = rt::String::From (session_data.GetString ("adsid"));
        session.idms_token = rt::String::From (session_data.GetString ("GsIdmsToken"));
        if (second_factor.Empty ())
        {
            value = session_data.GetData ("sk");
            if (value != nullptr)
            {
                session.session_key = rt::BytesClone (*value);
            }
            value = session_data.GetData ("c");
            if (value != nullptr)
            {
                session.cookie = rt::BytesClone (*value);
            }
            if (session.adsid.Empty () || session.session_key.Empty ())
            {
                return rt::Result<GsaSession>::Fail (AuthError ("Apple's session data is missing fields"));
            }
            return rt::Result<GsaSession>::Ok (rt::Move (session));
        }
        // Verification completes out of band; signing in again then yields a full session.
        identity = IdentityToken (session.adsid.View (), session.idms_token.View ());
        rt::LogInfo ("Apple requests two-factor verification (%s)", second_factor.CStr ());
        if (second_factor.View ().Equals ("trustedDeviceSecondaryAuth"))
        {
            status = TrustedDeviceVerification (anisette.value, identity.View (), prompt, ctx);
        }
        else if (second_factor.View ().Equals ("secondaryAuth"))
        {
            status = SmsVerification (anisette.value, identity.View (), prompt, ctx);
        }
        else
        {
            return rt::Result<GsaSession>::Fail (AuthError ("Apple asked for an unsupported kind of verification"));
        }
        if (status.Failed ())
        {
            return rt::Result<GsaSession>::Fail (status.error);
        }
    }
    return rt::Result<GsaSession>::Fail (AuthError ("sign-in did not complete after verification"));
}

rt::Result<AppToken>
GsaAppToken (const GsaSession & session, AnisetteProvider * anisette_provider, rt::StrView app)
{
    rt::Result<AnisetteData> anisette;
    u8                       checksum[crypto::Sha256Size];
    rt::Bytes                checksum_input;
    fmt::Plist               request;
    fmt::Plist               apps;
    rt::Result<fmt::Plist>   reply;
    const fmt::Plist *       reply_status;
    const rt::Bytes *        sealed;
    rt::Result<rt::Bytes>    opened;
    rt::Result<fmt::Plist>   tokens;
    const fmt::Plist *       tokens_dict;
    const fmt::Plist *       entry;
    AppToken                 token;
    const fmt::Plist *       expiry;

    anisette = anisette_provider->Fetch ();
    if (anisette.Failed ())
    {
        return rt::Result<AppToken>::Fail (anisette.error);
    }
    rt::BytesAppend (&checksum_input, "apptokens");
    rt::BytesAppend (&checksum_input, session.adsid.View ());
    rt::BytesAppend (&checksum_input, app);
    crypto::HmacSha256 (session.session_key.Data (), session.session_key.Size (), checksum_input.Data (), checksum_input.Size (), checksum);
    apps = fmt::Plist::MakeArray ();
    apps.Push (fmt::Plist::MakeString (app));
    request = fmt::Plist::MakeDict ();
    request.Set ("app", rt::Move (apps));
    request.Set ("c", fmt::Plist::MakeData (session.cookie.Data (), session.cookie.Size ()));
    request.Set ("checksum", fmt::Plist::MakeData (checksum, sizeof (checksum)));
    request.Set ("o", fmt::Plist::MakeString ("apptokens"));
    request.Set ("t", fmt::Plist::MakeString (session.idms_token.View ()));
    request.Set ("u", fmt::Plist::MakeString (session.adsid.View ()));
    reply = GsaRequest (anisette.value, rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Result<AppToken>::Fail (reply.error);
    }
    reply_status = reply.value.Get ("Status");
    if (reply_status != nullptr && reply_status->GetInteger ("ec", 0) != 0)
    {
        return rt::Result<AppToken>::Fail (StatusError (*reply_status));
    }
    // "et" is "XYZ" | 16-byte IV | AES-256-GCM ciphertext and tag, keyed by the session key,
    // with the 3-byte header as associated data.
    sealed = reply.value.GetData ("et");
    if (sealed == nullptr || sealed->Size () < 3 + 16 + 16 || memcmp (sealed->Data (), "XYZ", 3) != 0 || session.session_key.Size () != 32)
    {
        return rt::Result<AppToken>::Fail (AuthError ("Apple's app token reply is malformed"));
    }
    opened = crypto::AesGcmDecrypt (session.session_key.Data (), 32, sealed->Data () + 3, 16, sealed->Data (), 3, sealed->Data () + 19, sealed->Size () - 19);
    if (opened.Failed ())
    {
        return rt::Result<AppToken>::Fail (opened.error);
    }
    tokens = fmt::ParsePlist (opened.value.Data (), opened.value.Size ());
    if (tokens.Failed ())
    {
        return rt::Result<AppToken>::Fail (AuthError ("Apple's app token data is unreadable"));
    }
    tokens_dict = tokens.value.Get ("t");
    entry       = tokens_dict != nullptr ? tokens_dict->Get (app) : nullptr;
    if (entry == nullptr || entry->GetString ("token").Empty ())
    {
        return rt::Result<AppToken>::Fail (AuthError ("Apple did not issue the requested app token"));
    }
    token.token  = rt::String::From (entry->GetString ("token"));
    expiry       = entry->Get ("expiry");
    token.expiry = 0;
    if (expiry != nullptr && expiry->Is (fmt::PlistType::Integer))
    {
        // Milliseconds since 1970.
        token.expiry = expiry->integer / 1000;
    }
    return rt::Result<AppToken>::Ok (rt::Move (token));
}

}        // namespace apple
