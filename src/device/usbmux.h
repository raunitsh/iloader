#pragma once

#include "fmt/plist.h"
#include "net/socket.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace device
{

struct UsbmuxDevice
{
    u32        device_id;        // usbmuxd's handle for this connection; changes on replug.
    rt::String udid;
    rt::String connection_type;        // "USB" or "Network".

    UsbmuxDevice ();
    UsbmuxDevice (UsbmuxDevice && other)             = default;
    UsbmuxDevice & operator= (UsbmuxDevice && other) = default;

    UsbmuxDevice Clone () const;
    bool         IsNetwork () const;
};

// Attached/detached notification from a Listen connection.
struct UsbmuxEvent
{
    bool         attached;
    UsbmuxDevice device;
};

// Talks to the system usbmuxd (/var/run/usbmuxd) using its plist protocol. Each request
// opens a fresh connection, as usbmuxd expects.
struct UsbmuxClient
{
    net::Socket socket;
    u32         tag;

    UsbmuxClient ();

    rt::Status             Open ();
    rt::Status             SendRequest (fmt::Plist request);
    rt::Result<fmt::Plist> ReadMessage ();
};

rt::Result<rt::Vec<UsbmuxDevice>> UsbmuxListDevices ();
// The pair record usbmuxd stores for udid (HostCertificate, HostPrivateKey, ...).
rt::Result<fmt::Plist> UsbmuxReadPairRecord (rt::StrView udid);
rt::Status             UsbmuxSavePairRecord (rt::StrView udid, u32 device_id, const fmt::Plist & record);
rt::Result<rt::String> UsbmuxReadBuid ();
// Opens a tunnel to port on the device. The returned socket talks directly to the device.
rt::Result<net::Socket> UsbmuxConnect (u32 device_id, u16 port);

// Starts a Listen connection; read events with UsbmuxReadEvent (blocking) or watch client.socket.fd.
rt::Status              UsbmuxListen (UsbmuxClient * client);
rt::Result<UsbmuxEvent> UsbmuxReadEvent (UsbmuxClient * client);

}        // namespace device
