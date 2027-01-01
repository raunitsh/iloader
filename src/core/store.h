#pragma once

#include "fmt/plist.h"
#include "rt/result.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace core
{

// The signed-in Apple account. Only tokens are kept; the password never touches disk.
struct Account
{
    rt::String apple_id;
    rt::String adsid;
    rt::String token;               // Xcode app token ("com.apple.gs.xcode.auth").
    i64        token_expiry;        // Unix seconds; 0 if unknown.
    rt::String team_id;
    rt::String team_name;

    bool IsUsable () const;
};

rt::Status          SaveAccount (const Account & account);
rt::Result<Account> LoadAccount ();
rt::Status          DeleteAccount ();

// An app this tool installed, remembered so it can be refreshed before it expires.
struct SideloadedApp
{
    rt::String udid;
    rt::String bundle_id;                 // As installed (with the team suffix).
    rt::String original_bundle_id;        // From the original .ipa.
    rt::String name;
    rt::String version;
    rt::String team_id;
    i64        installed;        // Unix seconds.
    i64        expires;          // Profile expiry, Unix seconds.
    rt::String ipa_path;         // Copy of the original (unsigned) .ipa used for refreshes.

    SideloadedApp Clone () const;
};

rt::Result<rt::Vec<SideloadedApp>> LoadApps ();
rt::Status                         SaveApps (const rt::Vec<SideloadedApp> & apps);
// Replaces the record with the same device and bundle id, or adds it.
rt::Status RecordApp (const SideloadedApp & app);
rt::Status ForgetApp (rt::StrView udid, rt::StrView bundle_id);

rt::String AnisettePath ();
rt::String IpaStorePath (rt::StrView bundle_id);
rt::String IdentityPath (rt::StrView team_id);

// Writes a plist readable only by the owner (these files hold credentials).
rt::Status             WritePrivatePlist (rt::StrView path, const fmt::Plist & plist);
rt::Result<fmt::Plist> ReadPlistFile (rt::StrView path);

}        // namespace core
