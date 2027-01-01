#include "device/afc.h"

#include <string.h>

namespace device
{

static const char  AfcMagic[]    = "CFA6LPAA";
static const usize AfcHeaderSize = 40;
static const usize AfcWriteChunk = 1024 * 1024;
static const u64   AfcMaxReply   = 64 * 1024 * 1024;

static const u64 OpStatus        = 0x01;
static const u64 OpReadDir       = 0x03;
static const u64 OpRemovePath    = 0x08;
static const u64 OpMakeDir       = 0x09;
static const u64 OpGetFileInfo   = 0x0A;
static const u64 OpFileOpen      = 0x0D;
static const u64 OpFileOpenReply = 0x0E;
static const u64 OpFileWrite     = 0x10;
static const u64 OpFileClose     = 0x14;
static const u64 OpRemoveTree    = 0x22;

static const u64 ModeWriteOnly = 3;        // O_WRONLY | O_CREAT | O_TRUNC

static rt::Error
AfcError (u64 code)
{
    switch (code)
    {
        case 7:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: invalid argument");
        case 8:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: object not found");
        case 9:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: path is a directory");
        case 10:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: permission denied");
        case 16:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: object exists");
        case 18:
            return rt::MakeError (rt::ErrorKind::Device, "AFC: device is out of space");
        default:
            return rt::MakeError (rt::ErrorKind::Device, "AFC operation failed");
    }
}

AfcClient::AfcClient () :
    connection (), packet_number (0)
{
}

rt::Status
AfcClient::Open (const Device & device)
{
    rt::Result<ServiceConnection> connected;

    connected = ConnectService (device, "com.apple.afc");
    if (connected.Failed ())
    {
        return rt::Status::Fail (connected.error);
    }
    connection = rt::Move (connected.value);
    return rt::Status::Ok ();
}

rt::Status
AfcClient::Exchange (u64 operation, const rt::Bytes & header_data, const u8 * payload, usize payload_size, u64 * reply_operation, rt::Bytes * reply_data)
{
    rt::Bytes     packet;
    u8            header[AfcHeaderSize];
    u64           entire_length;
    u64           this_length;
    rt::Status    status;
    net::Stream * stream;

    stream = connection.Channel ();
    rt::BytesAppend (&packet, AfcMagic, 8);
    rt::PushU64Le (&packet, AfcHeaderSize + header_data.Size () + payload_size);
    rt::PushU64Le (&packet, AfcHeaderSize + header_data.Size ());
    rt::PushU64Le (&packet, packet_number);
    rt::PushU64Le (&packet, operation);
    packet.Append (header_data.Data (), header_data.Size ());
    packet_number++;
    status = stream->SendAll (packet.Data (), packet.Size ());
    if (status.Failed ())
    {
        return status;
    }
    if (payload_size > 0)
    {
        status = stream->SendAll (payload, payload_size);
        if (status.Failed ())
        {
            return status;
        }
    }

    status = stream->RecvAll (header, AfcHeaderSize);
    if (status.Failed ())
    {
        return status;
    }
    if (memcmp (header, AfcMagic, 8) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Protocol, "AFC: bad reply magic"));
    }
    entire_length = rt::ReadU64Le (header + 8);
    this_length   = rt::ReadU64Le (header + 16);
    if (entire_length < AfcHeaderSize || this_length < AfcHeaderSize || entire_length > AfcMaxReply)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Protocol, "AFC: bad reply length"));
    }
    *reply_operation = rt::ReadU64Le (header + 32);
    reply_data->Resize ((usize) (entire_length - AfcHeaderSize));
    status = stream->RecvAll (reply_data->Data (), reply_data->Size ());
    if (status.Failed ())
    {
        return status;
    }
    if (*reply_operation == OpStatus)
    {
        if (reply_data->Size () < 8)
        {
            return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Protocol, "AFC: short status reply"));
        }
        if (rt::ReadU64Le (reply_data->Data ()) != 0)
        {
            return rt::Status::Fail (AfcError (rt::ReadU64Le (reply_data->Data ())));
        }
    }
    return rt::Status::Ok ();
}

static rt::Bytes
PathArgument (rt::StrView path)
{
    rt::Bytes out;

    rt::BytesAppend (&out, path);
    out.Push (0);
    return out;
}

rt::Status
AfcClient::MakeDirectory (rt::StrView path)
{
    u64       reply_operation;
    rt::Bytes reply;

    return Exchange (OpMakeDir, PathArgument (path), nullptr, 0, &reply_operation, &reply);
}

rt::Status
AfcClient::RemovePath (rt::StrView path)
{
    u64       reply_operation;
    rt::Bytes reply;

    return Exchange (OpRemovePath, PathArgument (path), nullptr, 0, &reply_operation, &reply);
}

rt::Status
AfcClient::RemoveTree (rt::StrView path)
{
    u64       reply_operation;
    rt::Bytes reply;

    return Exchange (OpRemoveTree, PathArgument (path), nullptr, 0, &reply_operation, &reply);
}

// Splits a reply made of NUL-terminated strings.
static rt::Vec<rt::String>
SplitStrings (const rt::Bytes & data)
{
    rt::Vec<rt::String> out;
    usize               start;
    usize               i;

    start = 0;
    for (i = 0; i < data.Size (); i++)
    {
        if (data[i] == 0)
        {
            out.Push (rt::String::From (rt::StrView ((const char *) data.Data () + start, i - start)));
            start = i + 1;
        }
    }
    return out;
}

rt::Result<rt::Vec<rt::String>>
AfcClient::ReadDirectory (rt::StrView path)
{
    u64                 reply_operation;
    rt::Bytes           reply;
    rt::Status          status;
    rt::Vec<rt::String> names;
    rt::Vec<rt::String> all;
    usize               i;

    status = Exchange (OpReadDir, PathArgument (path), nullptr, 0, &reply_operation, &reply);
    if (status.Failed ())
    {
        return rt::Result<rt::Vec<rt::String>>::Fail (status.error);
    }
    all = SplitStrings (reply);
    for (i = 0; i < all.Size (); i++)
    {
        if (!all[i].View ().Equals (".") && !all[i].View ().Equals (".."))
        {
            names.Push (rt::Move (all[i]));
        }
    }
    return rt::Result<rt::Vec<rt::String>>::Ok (rt::Move (names));
}

rt::Result<fmt::Plist>
AfcClient::FileInfo (rt::StrView path)
{
    u64                 reply_operation;
    rt::Bytes           reply;
    rt::Status          status;
    rt::Vec<rt::String> parts;
    fmt::Plist          info;
    usize               i;

    status = Exchange (OpGetFileInfo, PathArgument (path), nullptr, 0, &reply_operation, &reply);
    if (status.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (status.error);
    }
    parts = SplitStrings (reply);
    info  = fmt::Plist::MakeDict ();
    for (i = 0; i + 1 < parts.Size (); i += 2)
    {
        info.Set (parts[i].View (), fmt::Plist::MakeString (parts[i + 1].View ()));
    }
    return rt::Result<fmt::Plist>::Ok (rt::Move (info));
}

rt::Result<u64>
AfcClient::FileOpen (rt::StrView path, u64 mode)
{
    rt::Bytes  argument;
    u64        reply_operation;
    rt::Bytes  reply;
    rt::Status status;

    rt::PushU64Le (&argument, mode);
    rt::BytesAppend (&argument, path);
    argument.Push (0);
    status = Exchange (OpFileOpen, argument, nullptr, 0, &reply_operation, &reply);
    if (status.Failed ())
    {
        return rt::Result<u64>::Fail (status.error);
    }
    if (reply_operation != OpFileOpenReply || reply.Size () < 8)
    {
        return rt::Result<u64>::Fail (rt::MakeError (rt::ErrorKind::Protocol, "AFC: unexpected reply to FileOpen"));
    }
    return rt::Result<u64>::Ok (rt::ReadU64Le (reply.Data ()));
}

rt::Status
AfcClient::FileWrite (u64 handle, const void * data, usize size)
{
    rt::Bytes argument;
    u64       reply_operation;
    rt::Bytes reply;

    rt::PushU64Le (&argument, handle);
    return Exchange (OpFileWrite, argument, (const u8 *) data, size, &reply_operation, &reply);
}

rt::Status
AfcClient::FileClose (u64 handle)
{
    rt::Bytes argument;
    u64       reply_operation;
    rt::Bytes reply;

    rt::PushU64Le (&argument, handle);
    return Exchange (OpFileClose, argument, nullptr, 0, &reply_operation, &reply);
}

rt::Status
AfcClient::WriteFile (rt::StrView path, const u8 * data, usize size, TransferProgress progress, void * ctx)
{
    rt::Result<u64> handle;
    rt::Status      status;
    usize           offset;
    usize           chunk;

    handle = FileOpen (path, ModeWriteOnly);
    if (handle.Failed ())
    {
        return rt::Status::Fail (handle.error);
    }
    offset = 0;
    while (offset < size)
    {
        chunk  = size - offset < AfcWriteChunk ? size - offset : AfcWriteChunk;
        status = FileWrite (handle.value, data + offset, chunk);
        if (status.Failed ())
        {
            FileClose (handle.value);
            return status;
        }
        offset += chunk;
        if (progress != nullptr)
        {
            progress (ctx, offset, size);
        }
    }
    return FileClose (handle.value);
}

}        // namespace device
