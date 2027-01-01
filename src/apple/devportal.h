#pragma once

#include "apple/anisette.h"
#include "fmt/plist.h"
#include "rt/bytes.h"

namespace apple
{

struct Team
{
    rt::String id;
    rt::String name;
    rt::String type;
    bool       is_free;        // "Xcode Free Provisioning Program" membership.
};

struct RegisteredDevice
{
    rt::String id;
    rt::String udid;
    rt::String name;
};

struct DevelopmentCertificate
{
    rt::String id;
    rt::String serial_number;
    rt::String name;
    rt::String machine_name;
    rt::String machine_id;
    rt::Bytes  der;        // Certificate contents, when the listing includes them.
};

struct AppId
{
    rt::String id;        // appIdId
    rt::String identifier;
    rt::String name;
    fmt::Plist features;
    i64        expiration;        // Unix seconds; free-account App IDs expire after 7 days.
};

struct AppGroup
{
    rt::String id;
    rt::String identifier;
    rt::String name;
};

// Apple's developer services API (the one Xcode uses), authenticated with an Xcode app token.
struct DevPortal
{
    rt::String         adsid;
    rt::String         token;
    AnisetteProvider * anisette;

    DevPortal ();

    // Sends one action and returns the reply, turning a non-zero resultCode into a failure.
    rt::Result<fmt::Plist> Call (rt::StrView action, fmt::Plist parameters);

    rt::Result<rt::Vec<Team>>                   ListTeams ();
    rt::Result<rt::Vec<RegisteredDevice>>       ListDevices (rt::StrView team);
    rt::Status                                  AddDevice (rt::StrView team, rt::StrView udid, rt::StrView name);
    rt::Result<rt::Vec<DevelopmentCertificate>> ListCertificates (rt::StrView team);
    // Submits a PEM CSR; returns the new certificate's serial number.
    rt::Result<rt::String>        SubmitCsr (rt::StrView team, rt::StrView csr_pem, rt::StrView machine_id, rt::StrView machine_name);
    rt::Status                    RevokeCertificate (rt::StrView team, rt::StrView serial_number);
    rt::Result<rt::Vec<AppId>>    ListAppIds (rt::StrView team);
    rt::Result<AppId>             AddAppId (rt::StrView team, rt::StrView identifier, rt::StrView name);
    rt::Status                    UpdateAppIdFeatures (rt::StrView team, rt::StrView app_id, const fmt::Plist & features);
    rt::Status                    DeleteAppId (rt::StrView team, rt::StrView app_id);
    rt::Result<rt::Vec<AppGroup>> ListAppGroups (rt::StrView team);
    rt::Result<AppGroup>          AddAppGroup (rt::StrView team, rt::StrView identifier, rt::StrView name);
    rt::Status                    AssignAppGroups (rt::StrView team, rt::StrView app_id, const rt::Vec<rt::String> & group_ids);
    rt::Result<rt::Bytes>         DownloadProfile (rt::StrView team, rt::StrView app_id);
};

// Result code reported when a free account has hit its App ID limit.
static const i64 ResultMaxAppIds = 9401;

}        // namespace apple
