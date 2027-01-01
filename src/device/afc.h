#pragma once

#include "device/lockdown.h"
#include "rt/bytes.h"

namespace device
{

typedef void (*TransferProgress) (void * ctx, u64 done, u64 total);

// Apple File Conduit: file access to the media partition (/var/mobile/Media).
struct AfcClient
{
    ServiceConnection connection;
    u64               packet_number;

    AfcClient ();

    rt::Status Open (const Device & device);

    rt::Status                      MakeDirectory (rt::StrView path);
    rt::Status                      RemovePath (rt::StrView path);
    rt::Status                      RemoveTree (rt::StrView path);
    rt::Result<rt::Vec<rt::String>> ReadDirectory (rt::StrView path);
    // Key/value pairs such as st_size and st_ifmt, or a failure when the path does not exist.
    rt::Result<fmt::Plist> FileInfo (rt::StrView path);

    rt::Result<u64> FileOpen (rt::StrView path, u64 mode);
    rt::Status      FileWrite (u64 handle, const void * data, usize size);
    rt::Status      FileClose (u64 handle);

    // Writes data to path (created or truncated), reporting progress as chunks complete.
    rt::Status WriteFile (rt::StrView path, const u8 * data, usize size, TransferProgress progress, void * ctx);

    // One request/response round trip. header_data follows the packet header; payload follows that.
    rt::Status Exchange (u64 operation, const rt::Bytes & header_data, const u8 * payload, usize payload_size, u64 * reply_operation, rt::Bytes * reply_data);
};

}        // namespace device
