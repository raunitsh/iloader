#include "device/lockdown.h"
#include "rt/log.h"

namespace device
{

static const u16          LockdownPort      = 62078;
static const u32          MaxServiceMessage = 64 * 1024 * 1024;
static const char * const ClientLabel       = "iloader";

static rt::Error
DeviceError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Device, what);
}

static rt::StrView
BytesOrString (const fmt::Plist & record, rt::StrView key)
{
    const fmt::Plist * value;

    value = record.Get (key);
    if (value == nullptr)
    {
        return rt::StrView ();
    }
    if (value->Is (fmt::PlistType::Data))
    {
        return rt::BytesView (value->data);
    }
    return value->text.View ();
}

rt::Result<PairRecord>
PairRecordFromPlist (const fmt::Plist & record)
{
    PairRecord        pair;
    const rt::Bytes * escrow;

    pair.host_id         = rt::String::From (record.GetString ("HostID"));
    pair.system_buid     = rt::String::From (record.GetString ("SystemBUID"));
    pair.host_cert_pem   = rt::String::From (BytesOrString (record, "HostCertificate"));
    pair.host_key_pem    = rt::String::From (BytesOrString (record, "HostPrivateKey"));
    pair.device_cert_pem = rt::String::From (BytesOrString (record, "DeviceCertificate"));
    pair.root_cert_pem   = rt::String::From (BytesOrString (record, "RootCertificate"));
    escrow               = record.GetData ("EscrowBag");
    if (escrow != nullptr)
    {
        pair.escrow_bag = rt::BytesClone (*escrow);
    }
    if (pair.host_id.Empty () || pair.host_cert_pem.Empty () || pair.host_key_pem.Empty ())
    {
        return rt::Result<PairRecord>::Fail (DeviceError ("pair record is incomplete"));
    }
    return rt::Result<PairRecord>::Ok (rt::Move (pair));
}

rt::Result<Device>
OpenDevice (rt::StrView udid)
{
    rt::Result<rt::Vec<UsbmuxDevice>> devices;
    rt::Result<fmt::Plist>            record;
    rt::Result<PairRecord>            pair;
    Device                            found;
    bool                              have;
    usize                             i;

    devices = UsbmuxListDevices ();
    if (devices.Failed ())
    {
        return rt::Result<Device>::Fail (devices.error);
    }
    have = false;
    for (i = 0; i < devices.value.Size (); i++)
    {
        if (!udid.Empty () && !devices.value[i].udid.View ().Equals (udid))
        {
            continue;
        }
        // USB is faster and more reliable than Wi-Fi, so it wins when both are present.
        if (!have || (found.mux.IsNetwork () && !devices.value[i].IsNetwork ()))
        {
            found.mux = devices.value[i].Clone ();
            have      = true;
        }
    }
    if (!have)
    {
        return rt::Result<Device>::Fail (DeviceError (udid.Empty () ? "no device connected" : "device not found"));
    }
    record = UsbmuxReadPairRecord (found.mux.udid.View ());
    if (record.Failed ())
    {
        return rt::Result<Device>::Fail (record.error);
    }
    pair = PairRecordFromPlist (record.value);
    if (pair.Failed ())
    {
        return rt::Result<Device>::Fail (pair.error);
    }
    found.pair = rt::Move (pair.value);
    return rt::Result<Device>::Ok (rt::Move (found));
}

ServiceConnection::ServiceConnection () :
    socket (nullptr), tls (nullptr)
{
}

ServiceConnection::ServiceConnection (ServiceConnection && other) :
    socket (other.socket), tls (other.tls)
{
    other.socket = nullptr;
    other.tls    = nullptr;
}

ServiceConnection::~ServiceConnection ()
{
    Close ();
}

ServiceConnection &
ServiceConnection::operator= (ServiceConnection && other)
{
    if (this != &other)
    {
        Close ();
        socket       = other.socket;
        tls          = other.tls;
        other.socket = nullptr;
        other.tls    = nullptr;
    }
    return *this;
}

rt::Status
ServiceConnection::Open (const Device & device, u16 port)
{
    rt::Result<net::Socket> connected;

    Close ();
    connected = UsbmuxConnect (device.mux.device_id, port);
    if (connected.Failed ())
    {
        return rt::Status::Fail (connected.error);
    }
    socket  = new net::Socket ();
    *socket = rt::Move (connected.value);
    return rt::Status::Ok ();
}

rt::Status
ServiceConnection::StartTls (const Device & device)
{
    net::TlsOptions options;
    rt::Status      status;

    RT_ASSERT (socket != nullptr && tls == nullptr);
    // The device presents a certificate from the pairing, not one a CA signed.
    options.verify_peer     = false;
    options.client_cert_pem = device.pair.host_cert_pem.View ();
    options.client_key_pem  = device.pair.host_key_pem.View ();
    tls                     = new net::TlsStream ();
    status                  = tls->Start (socket, options);
    if (status.Failed ())
    {
        delete tls;
        tls = nullptr;
    }
    return status;
}

void
ServiceConnection::Close ()
{
    if (tls != nullptr)
    {
        tls->Shutdown ();
        delete tls;
        tls = nullptr;
    }
    if (socket != nullptr)
    {
        delete socket;
        socket = nullptr;
    }
}

net::Stream *
ServiceConnection::Channel ()
{
    if (tls != nullptr)
    {
        return tls;
    }
    return socket;
}

rt::Status
ServiceConnection::SendPlist (const fmt::Plist & message)
{
    rt::String body;
    rt::Bytes  packet;

    body = fmt::WritePlistXml (message);
    rt::PushU32Be (&packet, (u32) body.Size ());
    rt::BytesAppend (&packet, body.View ());
    return Channel ()->SendAll (packet.Data (), packet.Size ());
}

rt::Result<fmt::Plist>
ServiceConnection::ReadPlist ()
{
    u8         header[4];
    u32        length;
    rt::Bytes  body;
    rt::Status status;

    status = Channel ()->RecvAll (header, 4);
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    length = rt::ReadU32Be (header);
    if (length > MaxServiceMessage)
    {
        return rt::Result<fmt::Plist>::Fail (DeviceError ("device sent an oversized message"));
    }
    body.Resize (length);
    status = Channel ()->RecvAll (body.Data (), length);
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    return fmt::ParsePlist (body.Data (), body.Size ());
}

const char *
LockdownErrorHint (rt::StrView error)
{
    if (error.Equals ("PasswordProtected"))
    {
        return "the device is locked; unlock it and try again";
    }
    if (error.Equals ("InvalidHostID") || error.Equals ("InvalidPairRecord"))
    {
        return "the device no longer trusts this computer; re-pair it";
    }
    if (error.Equals ("PairingDialogResponsePending"))
    {
        return "tap Trust on the device";
    }
    if (error.Equals ("UserDeniedPairing"))
    {
        return "pairing was denied on the device";
    }
    if (error.Equals ("InvalidService"))
    {
        return "the device does not offer this service";
    }
    if (error.Equals ("SessionInactive"))
    {
        return "lockdown session is not active";
    }
    return "lockdownd reported an error";
}

rt::Result<fmt::Plist>
LockdownClient::Request (fmt::Plist request)
{
    rt::Status             status;
    rt::Result<fmt::Plist> reply;
    rt::StrView            error;

    request.Set ("Label", fmt::Plist::MakeString (ClientLabel));
    status = connection.SendPlist (request);
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    reply = connection.ReadPlist ();
    if (reply.Failed ())
    {
        return reply;
    }
    error = reply.value.GetString ("Error");
    if (!error.Empty ())
    {
        rt::LogDebug ("lockdownd %.*s failed: %.*s", (int) request.GetString ("Request").size, request.GetString ("Request").data, (int) error.size, error.data);
        return rt::Result<fmt::Plist>::Fail (DeviceError (LockdownErrorHint (error)));
    }
    return reply;
}

rt::Status
LockdownClient::Connect (const Device & device)
{
    rt::Status             status;
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;

    status = connection.Open (device, LockdownPort);
    if (status.Failed ())
    {
        return status;
    }
    request = fmt::Plist::MakeDict ();
    request.Set ("Request", fmt::Plist::MakeString ("QueryType"));
    reply = Request (rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    if (!reply.value.GetString ("Type").Equals ("com.apple.mobile.lockdown"))
    {
        return rt::Status::Fail (DeviceError ("port 62078 is not lockdownd"));
    }

    request = fmt::Plist::MakeDict ();
    request.Set ("Request", fmt::Plist::MakeString ("StartSession"));
    request.Set ("HostID", fmt::Plist::MakeString (device.pair.host_id.View ()));
    request.Set ("SystemBUID", fmt::Plist::MakeString (device.pair.system_buid.View ()));
    reply = Request (rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    session_id = rt::String::From (reply.value.GetString ("SessionID"));
    if (reply.value.GetBool ("EnableSessionSSL", false))
    {
        status = connection.StartTls (device);
        if (status.Failed ())
        {
            return status;
        }
    }
    return rt::Status::Ok ();
}

rt::Result<fmt::Plist>
LockdownClient::GetValue (rt::StrView domain, rt::StrView key)
{
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;
    fmt::Plist *           value;

    request = fmt::Plist::MakeDict ();
    request.Set ("Request", fmt::Plist::MakeString ("GetValue"));
    if (!domain.Empty ())
    {
        request.Set ("Domain", fmt::Plist::MakeString (domain));
    }
    if (!key.Empty ())
    {
        request.Set ("Key", fmt::Plist::MakeString (key));
    }
    reply = Request (rt::Move (request));
    if (reply.Failed ())
    {
        return reply;
    }
    value = reply.value.Get ("Value");
    if (value == nullptr)
    {
        return rt::Result<fmt::Plist>::Fail (DeviceError ("lockdownd returned no value"));
    }
    return rt::Result<fmt::Plist>::Ok (rt::Move (*value));
}

rt::Result<ServiceEndpoint>
LockdownClient::StartService (rt::StrView service, const Device & device, bool send_escrow_bag)
{
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;
    ServiceEndpoint        endpoint;

    request = fmt::Plist::MakeDict ();
    request.Set ("Request", fmt::Plist::MakeString ("StartService"));
    request.Set ("Service", fmt::Plist::MakeString (service));
    if (send_escrow_bag && !device.pair.escrow_bag.Empty ())
    {
        request.Set ("EscrowBag", fmt::Plist::MakeData (device.pair.escrow_bag.Data (), device.pair.escrow_bag.Size ()));
    }
    reply = Request (rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Result<ServiceEndpoint>::Fail (reply.error);
    }
    endpoint.port = (u16) reply.value.GetInteger ("Port", 0);
    endpoint.ssl  = reply.value.GetBool ("EnableServiceSSL", false);
    if (endpoint.port == 0)
    {
        return rt::Result<ServiceEndpoint>::Fail (DeviceError ("lockdownd did not return a service port"));
    }
    return rt::Result<ServiceEndpoint>::Ok (endpoint);
}

void
LockdownClient::StopSession ()
{
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;

    if (session_id.Empty ())
    {
        return;
    }
    request = fmt::Plist::MakeDict ();
    request.Set ("Request", fmt::Plist::MakeString ("StopSession"));
    request.Set ("SessionID", fmt::Plist::MakeString (session_id.View ()));
    reply = Request (rt::Move (request));
    session_id.Clear ();
}

rt::Result<ServiceConnection>
ConnectService (const Device & device, rt::StrView service)
{
    LockdownClient              lockdown;
    rt::Status                  status;
    rt::Result<ServiceEndpoint> endpoint;
    ServiceConnection           connection;

    status = lockdown.Connect (device);
    if (status.Failed ())
    {
        return rt::Result<ServiceConnection>::Fail (status.error);
    }
    endpoint = lockdown.StartService (service, device, false);
    if (endpoint.Failed ())
    {
        return rt::Result<ServiceConnection>::Fail (endpoint.error);
    }
    status = connection.Open (device, endpoint.value.port);
    if (status.Failed ())
    {
        return rt::Result<ServiceConnection>::Fail (status.error);
    }
    if (endpoint.value.ssl)
    {
        status = connection.StartTls (device);
        if (status.Failed ())
        {
            return rt::Result<ServiceConnection>::Fail (status.error);
        }
    }
    return rt::Result<ServiceConnection>::Ok (rt::Move (connection));
}

}        // namespace device
