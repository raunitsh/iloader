#pragma once

#include "fmt/plist.h"
#include "net/http.h"
#include "rt/bytes.h"

namespace apple
{

// Default anisette-v3 servers, tried in order.
extern const char * const DefaultAnisetteServers[];
extern const usize        DefaultAnisetteServerCount;

// One set of anisette values ("machine identity" headers Apple's services require).
struct AnisetteData
{
    rt::String machine_id;            // X-Apple-I-MD-M
    rt::String one_time_token;        // X-Apple-I-MD
    rt::String routing_info;          // X-Apple-I-MD-RINFO
    rt::String local_user_id;         // X-Apple-I-MD-LU
    rt::String device_id;             // X-Mme-Device-Id
    rt::String client_info;           // X-Mme-Client-Info
    rt::String user_agent;
    rt::String client_time;        // X-Apple-I-Client-Time

    // The anisette headers, plus X-Mme-Client-Info when with_client_info is set.
    void AddHeaders (net::HttpHeaders * headers, bool with_client_info) const;
    // The "cpd" dictionary GrandSlam requests embed.
    fmt::Plist Cpd () const;
};

// anisette-v3 client (the protocol SideStore's servers speak): this machine provisions its own
// identity with Apple through the server once, then asks the server for fresh headers. The
// identity (a random identifier and the provisioning blob) is kept in DataDir/anisette.plist.
struct AnisetteProvider
{
    rt::String server;
    rt::Bytes  identifier;        // 16 random bytes, created on first use.
    rt::Bytes  adi_pb;            // Provisioning blob from the server; empty until provisioned.
    rt::String client_info;
    rt::String user_agent;
    rt::String state_path;

    AnisetteProvider ();

    // Loads saved state; picks a reachable default server when none was saved.
    rt::Status               Load (rt::StrView path);
    rt::Status               Save () const;
    rt::Result<AnisetteData> Fetch ();

    rt::Status FetchClientInfo ();
    rt::Status Provision ();
    rt::Status ProvisionWithRetries ();
    // anisette v1: headers from the server's own provisioned identity (shared by its users).
    rt::Result<AnisetteData> FetchShared ();
    rt::String               LocalUserId () const;
    rt::String               DeviceId () const;
};

// Random version-4 UUID, uppercase.
rt::String RandomUuid ();

}        // namespace apple
