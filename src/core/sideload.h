#pragma once

#include "apple/anisette.h"
#include "apple/devportal.h"
#include "apple/gsa.h"
#include "core/store.h"
#include "device/lockdown.h"
#include "sign/identity.h"

namespace core
{

typedef void (*StageProgress) (void * ctx, rt::StrView stage, i32 percent);

// Signs in and picks the team (a free team if there are several). Saves the account.
rt::Result<Account> SignIn (rt::StrView apple_id, rt::StrView password, apple::AnisetteProvider * anisette, apple::CodePrompt prompt, void * ctx);

// Looks up the account's developer teams (preferring a free one) and saves the choice.
rt::Status ChooseTeam (Account * account, apple::AnisetteProvider * anisette);

enum class RevokePolicy
{
    Never,          // Fail if Apple refuses a new certificate.
    OwnOnly,        // Revoke certificates this tool created (machine name "iLoader") to make room.
    Any             // Revoke whatever is needed (invalidates apps signed by other tools).
};

// A development certificate whose private key is on this machine, creating one if needed.
rt::Status EnsureIdentity (apple::DevPortal * portal, rt::StrView team, RevokePolicy revoke, sign::SigningIdentity * identity);

struct SideloadOptions
{
    RevokePolicy  revoke;
    StageProgress progress;
    void *        ctx;

    SideloadOptions ();
};

struct SideloadResult
{
    rt::String bundle_id;
    rt::String name;
    i64        expires;
};

// The whole pipeline: register the device, get a certificate, App IDs and profiles for the
// app and its extensions, sign, install, and remember the app for refreshing.
rt::Result<SideloadResult> Sideload (const Account & account, apple::AnisetteProvider * anisette, const device::Device & target, rt::StrView ipa_path, const SideloadOptions & options);

// Re-sideloads every remembered app for target that expires within window_seconds.
rt::Status RefreshApps (const Account & account, apple::AnisetteProvider * anisette, const device::Device & target, i64 window_seconds, const SideloadOptions & options, usize * refreshed);

// The bundle id a free team installs an app under: original + "." + team.
rt::String TeamBundleId (rt::StrView original, rt::StrView team);

}        // namespace core
