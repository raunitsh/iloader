#include "device/usbmux.h"
#include "rt/bytes.h"

namespace device
{

static const char * const UsbmuxSocketPath = "/var/run/usbmuxd";
static const u32          HeaderSize       = 16;
static const u32          ProtocolVersion  = 1;        // Plist protocol.
static const u32          MessagePlist     = 8;
static const u32          MaxMessageSize   = 16 * 1024 * 1024;

UsbmuxDevice::UsbmuxDevice () :
    device_id (0), udid (), connection_type ()
{
}

UsbmuxDevice
UsbmuxDevice::Clone () const
{
    UsbmuxDevice out;

    out.device_id       = device_id;
    out.udid            = udid.Clone ();
    out.connection_type = connection_type.Clone ();
    return out;
}

bool
UsbmuxDevice::IsNetwork () const
{
    return connection_type.View ().Equals ("Network");
}

static rt::Error
UsbmuxError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Device, what);
}

UsbmuxClient::UsbmuxClient () :
    socket (), tag (0)
{
}

rt::Status
UsbmuxClient::Open ()
{
    rt::Status status;

    status = socket.ConnectUnix (UsbmuxSocketPath);
    if (status.Failed ())
    {
        return rt::Status::Fail (UsbmuxError ("cannot connect to usbmuxd (is it running?)"));
    }
    return socket.SetTimeout (10000);
}

static fmt::Plist
MakeRequest (rt::StrView message_type)
{
    fmt::Plist request;

    request = fmt::Plist::MakeDict ();
    request.Set ("MessageType", fmt::Plist::MakeString (message_type));
    request.Set ("ClientVersionString", fmt::Plist::MakeString ("iloader"));
    request.Set ("ProgName", fmt::Plist::MakeString ("iloader"));
    request.Set ("kLibUSBMuxVersion", fmt::Plist::MakeInteger (3));
    return request;
}

rt::Status
UsbmuxClient::SendRequest (fmt::Plist request)
{
    rt::String body;
    rt::Bytes  packet;

    body = fmt::WritePlistXml (request);
    tag++;
    rt::PushU32Le (&packet, (u32) (HeaderSize + body.Size ()));
    rt::PushU32Le (&packet, ProtocolVersion);
    rt::PushU32Le (&packet, MessagePlist);
    rt::PushU32Le (&packet, tag);
    rt::BytesAppend (&packet, body.View ());
    return socket.SendAll (packet.Data (), packet.Size ());
}

rt::Result<fmt::Plist>
UsbmuxClient::ReadMessage ()
{
    u8         header[HeaderSize];
    u32        length;
    rt::Bytes  body;
    rt::Status status;

    status = socket.RecvAll (header, HeaderSize);
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    length = rt::ReadU32Le (header);
    if (length < HeaderSize || length > MaxMessageSize || rt::ReadU32Le (header + 8) != MessagePlist)
    {
        return rt::Result<fmt::Plist>::Fail (UsbmuxError ("usbmuxd sent an unexpected message"));
    }
    body.Resize (length - HeaderSize);
    status = socket.RecvAll (body.Data (), body.Size ());
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    return fmt::ParsePlist (body.Data (), body.Size ());
}

// Sends a request on a fresh connection and returns the reply.
static rt::Result<fmt::Plist>
Exchange (UsbmuxClient * client, fmt::Plist request)
{
    rt::Status status;

    status = client->Open ();
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    status = client->SendRequest (rt::Move (request));
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    return client->ReadMessage ();
}

// "Result" replies carry Number 0 on success.
static rt::Status
CheckResult (const fmt::Plist & reply, const char * what)
{
    if (!reply.GetString ("MessageType").Equals ("Result"))
    {
        return rt::Status::Ok ();
    }
    if (reply.GetInteger ("Number", -1) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Device, what));
    }
    return rt::Status::Ok ();
}

static UsbmuxDevice
DeviceFromProperties (const fmt::Plist & properties)
{
    UsbmuxDevice device;

    device.device_id       = (u32) properties.GetInteger ("DeviceID", 0);
    device.udid            = rt::String::From (properties.GetString ("SerialNumber"));
    device.connection_type = rt::String::From (properties.GetString ("ConnectionType"));
    return device;
}

rt::Result<rt::Vec<UsbmuxDevice>>
UsbmuxListDevices ()
{
    UsbmuxClient           client;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     list;
    const fmt::Plist *     properties;
    rt::Vec<UsbmuxDevice>  devices;
    usize                  i;

    reply = Exchange (&client, MakeRequest ("ListDevices"));
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<UsbmuxDevice>>::Fail (reply.error);
    }
    list = reply.value.Get ("DeviceList");
    if (list == nullptr || !list->Is (fmt::PlistType::Array))
    {
        return rt::Result<rt::Vec<UsbmuxDevice>>::Fail (UsbmuxError ("usbmuxd: ListDevices reply has no DeviceList"));
    }
    for (i = 0; i < list->Count (); i++)
    {
        properties = list->At (i)->Get ("Properties");
        if (properties != nullptr)
        {
            devices.Push (DeviceFromProperties (*properties));
        }
    }
    return rt::Result<rt::Vec<UsbmuxDevice>>::Ok (rt::Move (devices));
}

rt::Result<fmt::Plist>
UsbmuxReadPairRecord (rt::StrView udid)
{
    UsbmuxClient           client;
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;
    const rt::Bytes *      data;

    request = MakeRequest ("ReadPairRecord");
    request.Set ("PairRecordID", fmt::Plist::MakeString (udid));
    reply = Exchange (&client, rt::Move (request));
    if (reply.Failed ())
    {
        return reply;
    }
    data = reply.value.GetData ("PairRecordData");
    if (data == nullptr)
    {
        return rt::Result<fmt::Plist>::Fail (UsbmuxError ("device is not paired with this computer"));
    }
    return fmt::ParsePlist (data->Data (), data->Size ());
}

rt::Status
UsbmuxSavePairRecord (rt::StrView udid, u32 device_id, const fmt::Plist & record)
{
    UsbmuxClient           client;
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;
    rt::String             body;

    body    = fmt::WritePlistXml (record);
    request = MakeRequest ("SavePairRecord");
    request.Set ("PairRecordID", fmt::Plist::MakeString (udid));
    request.Set ("PairRecordData", fmt::Plist::MakeData (body.CStr (), body.Size ()));
    request.Set ("DeviceID", fmt::Plist::MakeInteger (device_id));
    reply = Exchange (&client, rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return CheckResult (reply.value, "usbmuxd refused to save the pair record");
}

rt::Result<rt::String>
UsbmuxReadBuid ()
{
    UsbmuxClient           client;
    rt::Result<fmt::Plist> reply;
    rt::StrView            buid;

    reply = Exchange (&client, MakeRequest ("ReadBUID"));
    if (reply.Failed ())
    {
        return rt::Result<rt::String>::Fail (reply.error);
    }
    buid = reply.value.GetString ("BUID");
    if (buid.Empty ())
    {
        return rt::Result<rt::String>::Fail (UsbmuxError ("usbmuxd: no BUID"));
    }
    return rt::Result<rt::String>::Ok (rt::String::From (buid));
}

rt::Result<net::Socket>
UsbmuxConnect (u32 device_id, u16 port)
{
    UsbmuxClient           client;
    fmt::Plist             request;
    rt::Result<fmt::Plist> reply;
    i64                    number;

    request = MakeRequest ("Connect");
    request.Set ("DeviceID", fmt::Plist::MakeInteger (device_id));
    // usbmuxd expects the port in network byte order.
    request.Set ("PortNumber", fmt::Plist::MakeInteger ((u16) ((port >> 8) | (port << 8))));
    reply = Exchange (&client, rt::Move (request));
    if (reply.Failed ())
    {
        return rt::Result<net::Socket>::Fail (reply.error);
    }
    number = reply.value.GetInteger ("Number", -1);
    if (number != 0)
    {
        return rt::Result<net::Socket>::Fail (UsbmuxError (number == 3 ? "device refused the connection (port closed)" : "usbmuxd could not connect to the device"));
    }
    client.socket.SetTimeout (30000);
    return rt::Result<net::Socket>::Ok (rt::Move (client.socket));
}

rt::Status
UsbmuxListen (UsbmuxClient * client)
{
    rt::Status             status;
    rt::Result<fmt::Plist> reply;

    status = client->Open ();
    if (status.Failed ())
    {
        return status;
    }
    status = client->SendRequest (MakeRequest ("Listen"));
    if (status.Failed ())
    {
        return status;
    }
    reply = client->ReadMessage ();
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    status = CheckResult (reply.value, "usbmuxd refused Listen");
    if (status.Failed ())
    {
        return status;
    }
    // Events arrive whenever devices come and go, so no timeout from here on.
    return client->socket.SetTimeout (0);
}

rt::Result<UsbmuxEvent>
UsbmuxReadEvent (UsbmuxClient * client)
{
    rt::Result<fmt::Plist> message;
    UsbmuxEvent            event;
    rt::StrView            type;
    const fmt::Plist *     properties;

    while (true)
    {
        message = client->ReadMessage ();
        if (message.Failed ())
        {
            return rt::Result<UsbmuxEvent>::Fail (message.error);
        }
        type = message.value.GetString ("MessageType");
        if (type.Equals ("Attached"))
        {
            properties = message.value.Get ("Properties");
            if (properties == nullptr)
            {
                continue;
            }
            event.attached = true;
            event.device   = DeviceFromProperties (*properties);
            return rt::Result<UsbmuxEvent>::Ok (rt::Move (event));
        }
        if (type.Equals ("Detached"))
        {
            event.attached         = false;
            event.device           = UsbmuxDevice ();
            event.device.device_id = (u32) message.value.GetInteger ("DeviceID", 0);
            return rt::Result<UsbmuxEvent>::Ok (rt::Move (event));
        }
        // "Paired" and other notifications are not interesting here.
    }
}

}        // namespace device
