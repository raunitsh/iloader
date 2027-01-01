#pragma once

#include "device/usbmux.h"
#include "fmt/plist.h"
#include "net/socket.h"
#include "net/tls.h"
#include "rt/bytes.h"

namespace device
{

// The credentials usbmuxd keeps for a paired device.
struct PairRecord
{
    rt::String host_id;
    rt::String system_buid;
    rt::String host_cert_pem;
    rt::String host_key_pem;
    rt::String device_cert_pem;
    rt::String root_cert_pem;
    rt::Bytes  escrow_bag;
};

rt::Result<PairRecord> PairRecordFromPlist (const fmt::Plist & record);

// A device we can talk to: where usbmuxd sees it, plus its pairing credentials.
struct Device
{
    UsbmuxDevice mux;
    PairRecord   pair;
};

// Finds the device (USB preferred over Wi-Fi) and loads its pair record. Empty udid picks the
// first connected device.
rt::Result<Device> OpenDevice (rt::StrView udid);

// A connection to a lockdown-started service (or lockdownd itself), with optional TLS.
// Messages are framed as a 4-byte big-endian length followed by a plist.
struct ServiceConnection
{
    net::Socket *    socket;
    net::TlsStream * tls;

    ServiceConnection ();
    ServiceConnection (const ServiceConnection &) = delete;
    ServiceConnection (ServiceConnection && other);
    ~ServiceConnection ();

    ServiceConnection & operator= (const ServiceConnection &) = delete;
    ServiceConnection & operator= (ServiceConnection && other);

    rt::Status Open (const Device & device, u16 port);
    rt::Status StartTls (const Device & device);
    void       Close ();

    net::Stream *          Channel ();
    rt::Status             SendPlist (const fmt::Plist & message);
    rt::Result<fmt::Plist> ReadPlist ();
};

struct ServiceEndpoint
{
    u16  port;
    bool ssl;
};

struct LockdownClient
{
    ServiceConnection connection;
    rt::String        session_id;

    // Connects to lockdownd and starts an authenticated (TLS) session.
    rt::Status Connect (const Device & device);

    // Sends the request and returns the reply, turning an "Error" reply into a failure.
    rt::Result<fmt::Plist> Request (fmt::Plist request);

    // Empty domain/key mean "not specified" (the whole default domain).
    rt::Result<fmt::Plist>      GetValue (rt::StrView domain, rt::StrView key);
    rt::Result<ServiceEndpoint> StartService (rt::StrView service, const Device & device, bool send_escrow_bag);
    void                        StopSession ();
};

// Starts service on the device through lockdownd and connects to it.
rt::Result<ServiceConnection> ConnectService (const Device & device, rt::StrView service);

// Short description of a lockdown error string such as "PasswordProtected".
const char * LockdownErrorHint (rt::StrView error);

}        // namespace device
