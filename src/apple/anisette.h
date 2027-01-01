#pragma once

#include "fmt/plist.h"
#include "net/http.h"
#include "rt/bytes.h"

namespace apple
{

// Since 2026-12-25 Apple's sign-in service rejects requests (GrandSlam -20970) that don't name
// the calling app, and sign-ins from machine identities provisioned without the same identity
// (-29004 "environment mismatch"). iLoader presents itself as Xcode everywhere.
static const char * const ClientAppName  = "Xcode";
static const char * const ClientBundleId = "com.apple.dt.Xcode";
static const char * const ClientAppInfo  = "com.apple.gs.xcode.auth";
static const char * const XcodeVersion   = "27.0 (27A5218g)";
static const char * const MachineSerial  = "C02000010000";
// A current macOS client (as verified working after the change); used for provisioning and
// sign-in alike, since Apple checks that the two match.
static const char * const MacClientInfo = "<MacBookPro17,1> <Mac OS X;26.2.2;25C56> <com.apple.AuthKit/1 (com.apple.akd/1.0)>";
static const char * const MacUserAgent  = "akd/1.0 CFNetwork/3896.200.61 Darwin/27.2.0";
// Bumped when provisioning changes in a way that makes older saved identities unusable.
static const i64 AnisetteStateVersion = 4;

// Adds the app-identity headers (client app name, bundle id, app info, Xcode version).
void AddClientAppHeaders (net::HttpHeaders * headers);
// The full header set every GrandSlam request (sign-in, provisioning, lookup) carries.
void AddGrandSlamHeaders (net::HttpHeaders * headers, rt::StrView client_info, rt::StrView user_agent);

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
