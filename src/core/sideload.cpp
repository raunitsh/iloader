#include "core/sideload.h"
#include "apple/certs.h"
#include "device/installer.h"
#include "net/tls.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/time.h"
#include "sign/bundle.h"
#include "sign/codesign.h"

#include <mbedtls/pem.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_csr.h>

namespace core
{

static const char * const MachineName          = "iLoader";
static const char * const XcodeApp             = "com.apple.gs.xcode.auth";
static const char * const AppGroupsFeature     = "APG3427HIY";
static const char * const AppGroupsKey         = "com.apple.security.application-groups";
static const i64          ResultHasCertificate = 7460;

static rt::Error
SideloadError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Other, what);
}

static void
Report (const SideloadOptions & options, rt::StrView stage, i32 percent)
{
    rt::LogInfo ("%.*s", (int) stage.size, stage.data);
    if (options.progress != nullptr)
    {
        options.progress (options.ctx, stage, percent);
    }
}

SideloadOptions::SideloadOptions () :
    revoke (RevokePolicy::OwnOnly), progress (nullptr), ctx (nullptr)
{
}

rt::String
TeamBundleId (rt::StrView original, rt::StrView team)
{
    rt::String suffix;
    rt::String out;

    suffix = rt::String::Format (".%.*s", (int) team.size, team.data);
    if (original.EndsWith (suffix.View ()))
    {
        return rt::String::From (original);
    }
    out = rt::String::From (original);
    out.Append (suffix.View ());
    return out;
}

rt::Result<Account>
SignIn (rt::StrView apple_id, rt::StrView password, apple::AnisetteProvider * anisette, apple::CodePrompt prompt, void * ctx)
{
    rt::Result<apple::GsaSession> session;
    rt::Result<apple::AppToken>   token;
    Account                       account;
    rt::Status                    status;

    session = apple::GsaLogin (apple_id, password, anisette, prompt, ctx);
    if (session.Failed ())
    {
        return rt::Result<Account>::Fail (session.error);
    }
    token = apple::GsaAppToken (session.value, anisette, XcodeApp);
    if (token.Failed ())
    {
        return rt::Result<Account>::Fail (token.error);
    }
    // Saved before anything else can fail, so a later step can be retried without signing in
    // (and entering a verification code) again.
    account.apple_id     = rt::String::From (apple_id);
    account.adsid        = session.value.adsid.Clone ();
    account.token        = token.value.token.Clone ();
    account.token_expiry = token.value.expiry;
    status               = SaveAccount (account);
    if (status.Failed ())
    {
        return rt::Result<Account>::Fail (status.error);
    }
    status = ChooseTeam (&account, anisette);
    if (status.Failed ())
    {
        return rt::Result<Account>::Fail (status.error);
    }
    return rt::Result<Account>::Ok (rt::Move (account));
}

rt::Status
ChooseTeam (Account * account, apple::AnisetteProvider * anisette)
{
    apple::DevPortal                 portal;
    rt::Result<rt::Vec<apple::Team>> teams;
    usize                            i;
    usize                            chosen;

    portal.adsid    = account->adsid.Clone ();
    portal.token    = account->token.Clone ();
    portal.anisette = anisette;
    teams           = portal.ListTeams ();
    if (teams.Failed ())
    {
        return rt::Status::Fail (teams.error);
    }
    if (teams.value.Empty ())
    {
        return rt::Status::Fail (SideloadError ("this Apple ID has no developer team; sign in to Xcode or developer.apple.com once to accept the terms"));
    }
    chosen = 0;
    for (i = 0; i < teams.value.Size (); i++)
    {
        if (teams.value[i].is_free)
        {
            chosen = i;
            break;
        }
    }
    account->team_id   = teams.value[chosen].id.Clone ();
    account->team_name = teams.value[chosen].name.Clone ();
    return SaveAccount (*account);
}

// --- Certificates

static rt::String
DerToPem (const u8 * der, usize size, const char * header, const char * footer)
{
    rt::Bytes buffer;
    size_t    written;

    buffer.Resize (size * 2 + 256);
    if (mbedtls_pem_write_buffer (header, footer, der, size, buffer.Data (), buffer.Size (), &written) != 0)
    {
        return rt::String ();
    }
    return rt::String::From (rt::StrView ((const char *) buffer.Data (), written > 0 ? written - 1 : 0));
}

// A fresh RSA-2048 key and a certificate signing request for it, both PEM.
static rt::Status
MakeKeyAndCsr (rt::String * key_pem, rt::String * csr_pem)
{
    mbedtls_pk_context    key;
    mbedtls_x509write_csr csr;
    rt::Bytes             buffer;
    int                   code;

    mbedtls_pk_init (&key);
    mbedtls_x509write_csr_init (&csr);
    buffer.Resize (8192);
    code = mbedtls_pk_setup (&key, mbedtls_pk_info_from_type (MBEDTLS_PK_RSA));
    code = code != 0 ? code : mbedtls_rsa_gen_key (mbedtls_pk_rsa (key), mbedtls_ctr_drbg_random, net::SharedRandom (), 2048, 65537);
    code = code != 0 ? code : mbedtls_pk_write_key_pem (&key, buffer.Data (), buffer.Size ());
    if (code == 0)
    {
        *key_pem = rt::String::From ((const char *) buffer.Data ());
        mbedtls_x509write_csr_set_md_alg (&csr, MBEDTLS_MD_SHA256);
        mbedtls_x509write_csr_set_key (&csr, &key);
        code = mbedtls_x509write_csr_set_subject_name (&csr, "CN=iLoader,C=US");
        code = code != 0 ? code : mbedtls_x509write_csr_pem (&csr, buffer.Data (), buffer.Size (), mbedtls_ctr_drbg_random, net::SharedRandom ());
        if (code == 0)
        {
            *csr_pem = rt::String::From ((const char *) buffer.Data ());
        }
    }
    mbedtls_x509write_csr_free (&csr);
    mbedtls_pk_free (&key);
    if (code != 0)
    {
        return rt::Status::Fail (net::TlsError ("creating a certificate request", code));
    }
    return rt::Status::Ok ();
}

static char
LowerHex (char c)
{
    return c >= 'A' && c <= 'F' ? (char) (c + 32) : c;
}

static bool
SameSerial (rt::StrView a, rt::StrView b)
{
    usize i;

    // Apple sometimes omits leading zeros and varies the case of hex digits.
    while (a.StartsWith ("0") && a.size > 1)
    {
        a = a.Sub (1, a.size);
    }
    while (b.StartsWith ("0") && b.size > 1)
    {
        b = b.Sub (1, b.size);
    }
    if (a.size != b.size || a.Empty ())
    {
        return false;
    }
    for (i = 0; i < a.size; i++)
    {
        if (LowerHex (a.data[i]) != LowerHex (b.data[i]))
        {
            return false;
        }
    }
    return true;
}

static rt::Status
LoadIdentity (rt::StrView cert_pem, rt::StrView key_pem, sign::SigningIdentity * identity)
{
    rt::Status status;

    status = identity->Load (cert_pem, key_pem);
    if (status.Failed ())
    {
        return status;
    }
    // Code signatures carry the chain up to Apple's root so the device can build it.
    status = identity->AddChainCertificate (apple::AppleWwdrG3, apple::AppleWwdrG3Size);
    if (status.Failed ())
    {
        return status;
    }
    return identity->AddChainCertificate (apple::AppleRootCa, apple::AppleRootCaSize);
}

rt::Status
EnsureIdentity (apple::DevPortal * portal, rt::StrView team, RevokePolicy revoke, sign::SigningIdentity * identity)
{
    rt::String                                         path;
    rt::Result<fmt::Plist>                             saved;
    rt::Result<rt::Vec<apple::DevelopmentCertificate>> certificates;
    rt::StrView                                        saved_serial;
    usize                                              i;
    rt::String                                         key_pem;
    rt::String                                         csr_pem;
    rt::String                                         cert_pem;
    rt::Result<rt::String>                             serial;
    rt::Status                                         status;
    rt::String                                         machine_id;
    fmt::Plist                                         record;
    i32                                                attempt;
    bool                                               revoked;

    path         = IdentityPath (team);
    saved        = ReadPlistFile (path.View ());
    certificates = portal->ListCertificates (team);
    if (certificates.Failed ())
    {
        return rt::Status::Fail (certificates.error);
    }
    if (!saved.Failed ())
    {
        saved_serial = saved.value.GetString ("serial");
        for (i = 0; i < certificates.value.Size (); i++)
        {
            if (SameSerial (certificates.value[i].serial_number.View (), saved_serial))
            {
                return LoadIdentity (saved.value.GetString ("certificate"), saved.value.GetString ("key"), identity);
            }
        }
        rt::LogInfo ("the saved certificate is no longer valid; creating a new one");
    }

    status = MakeKeyAndCsr (&key_pem, &csr_pem);
    if (status.Failed ())
    {
        return status;
    }
    machine_id = apple::RandomUuid ();
    for (attempt = 0; attempt < 2; attempt++)
    {
        serial = portal->SubmitCsr (team, csr_pem.View (), machine_id.View (), MachineName);
        if (!serial.Failed ())
        {
            break;
        }
        if (serial.error.code != ResultHasCertificate || revoke == RevokePolicy::Never || attempt > 0)
        {
            if (serial.error.code == ResultHasCertificate)
            {
                return rt::Status::Fail (SideloadError ("this Apple ID already has the maximum number of development certificates; allow iLoader to revoke one"));
            }
            return rt::Status::Fail (serial.error);
        }
        // Make room: our own stale certificates first, others only when allowed.
        revoked = false;
        for (i = 0; i < certificates.value.Size (); i++)
        {
            if (revoke == RevokePolicy::Any || certificates.value[i].machine_name.View ().Equals (MachineName))
            {
                rt::LogWarn ("revoking development certificate %s (%s)", certificates.value[i].serial_number.CStr (), certificates.value[i].machine_name.CStr ());
                status = portal->RevokeCertificate (team, certificates.value[i].serial_number.View ());
                if (status.Failed ())
                {
                    return status;
                }
                revoked = true;
            }
        }
        if (!revoked)
        {
            return rt::Status::Fail (SideloadError ("the account's development certificates belong to other tools; allow iLoader to revoke them"));
        }
    }

    certificates = portal->ListCertificates (team);
    if (certificates.Failed ())
    {
        return rt::Status::Fail (certificates.error);
    }
    for (i = 0; i < certificates.value.Size (); i++)
    {
        if (SameSerial (certificates.value[i].serial_number.View (), serial.value.View ()) && !certificates.value[i].der.Empty ())
        {
            cert_pem = DerToPem (certificates.value[i].der.Data (), certificates.value[i].der.Size (), "-----BEGIN CERTIFICATE-----\n", "-----END CERTIFICATE-----\n");
        }
    }
    if (cert_pem.Empty ())
    {
        return rt::Status::Fail (SideloadError ("Apple did not return the new certificate"));
    }
    record = fmt::Plist::MakeDict ();
    record.Set ("serial", fmt::Plist::MakeString (serial.value.View ()));
    record.Set ("certificate", fmt::Plist::MakeString (cert_pem.View ()));
    record.Set ("key", fmt::Plist::MakeString (key_pem.View ()));
    status = WritePrivatePlist (path.View (), record);
    if (status.Failed ())
    {
        return status;
    }
    return LoadIdentity (cert_pem.View (), key_pem.View (), identity);
}

// --- App IDs

// App ID names allow letters, digits and spaces only.
static rt::String
AppIdName (rt::StrView name)
{
    rt::String out;
    usize      i;
    char       c;

    for (i = 0; i < name.size; i++)
    {
        c = name.data[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')
        {
            out.AppendChar (c);
        }
    }
    if (out.Empty ())
    {
        out = rt::String::From ("App");
    }
    return out;
}

static const apple::AppId *
FindAppId (const rt::Vec<apple::AppId> & app_ids, rt::StrView identifier)
{
    usize i;

    for (i = 0; i < app_ids.Size (); i++)
    {
        if (app_ids[i].identifier.View ().Equals (identifier))
        {
            return &app_ids[i];
        }
    }
    return nullptr;
}

// Creates (or reuses) the team's app groups for the groups the original app used, and attaches
// them to the App ID. Returns the new group identifiers.
static rt::Status
SetUpAppGroups (apple::DevPortal * portal, rt::StrView team, const apple::AppId & app_id, const fmt::Plist & original_entitlements, rt::Vec<rt::String> * new_groups)
{
    const fmt::Plist *                   groups;
    rt::Result<rt::Vec<apple::AppGroup>> existing;
    fmt::Plist                           features;
    rt::Vec<rt::String>                  group_ids;
    rt::String                           identifier;
    rt::Result<apple::AppGroup>          added;
    rt::Status                           status;
    usize                                i;
    usize                                j;
    bool                                 found;
    rt::String                           name;

    groups = original_entitlements.Get (AppGroupsKey);
    if (groups == nullptr || groups->Count () == 0)
    {
        return rt::Status::Ok ();
    }
    features = fmt::Plist::MakeDict ();
    features.Set (AppGroupsFeature, fmt::Plist::MakeBool (true));
    status = portal->UpdateAppIdFeatures (team, app_id.id.View (), features);
    if (status.Failed ())
    {
        return status;
    }
    existing = portal->ListAppGroups (team);
    if (existing.Failed ())
    {
        return rt::Status::Fail (existing.error);
    }
    for (i = 0; i < groups->Count (); i++)
    {
        identifier = TeamBundleId (groups->At (i)->text.View (), team);
        found      = false;
        for (j = 0; j < existing.value.Size (); j++)
        {
            if (existing.value[j].identifier.View ().Equals (identifier.View ()))
            {
                group_ids.Push (existing.value[j].id.Clone ());
                found = true;
            }
        }
        if (!found)
        {
            name  = AppIdName (identifier.View ());
            added = portal->AddAppGroup (team, identifier.View (), name.View ());
            if (added.Failed ())
            {
                return rt::Status::Fail (added.error);
            }
            group_ids.Push (added.value.id.Clone ());
        }
        new_groups->Push (rt::Move (identifier));
    }
    return portal->AssignAppGroups (team, app_id.id.View (), group_ids);
}

static rt::String
ExtensionBundleId (rt::StrView original_app, rt::StrView new_app, rt::StrView original)
{
    rt::String out;

    out = rt::String::From (new_app);
    if (original.StartsWith (original_app) && original.size > original_app.size && original.data[original_app.size] == '.')
    {
        out.Append (original.Sub (original_app.size, original.size));
        return out;
    }
    out.AppendChar ('.');
    out.Append (rt::BaseName (original));
    return out;
}

// Everything one bundle needs before signing.
struct PreparedBundle
{
    rt::String                  path;
    rt::String                  bundle_id;
    sign::ProvisioningProfile * profile;
    fmt::Plist                  entitlements;
};

static rt::Status
PrepareBundle (apple::DevPortal * portal, rt::StrView team, rt::Vec<apple::AppId> * app_ids, const sign::AppPackage & package, const sign::BundleInfo & bundle, rt::StrView bundle_id, PreparedBundle * prepared)
{
    const apple::AppId *      app_id;
    apple::AppId              created;
    rt::Result<apple::AppId>  added;
    rt::String                executable_path;
    const sign::PackageFile * executable;
    rt::Result<fmt::Plist>    original;
    rt::Vec<rt::String>       groups;
    rt::Result<rt::Bytes>     profile_bytes;
    rt::Status                status;
    fmt::Plist                group_list;
    usize                     i;
    rt::String                name;

    app_id = FindAppId (*app_ids, bundle_id);
    if (app_id == nullptr)
    {
        name  = AppIdName (bundle.name.Empty () ? rt::BaseName (bundle.path.View ()) : bundle.name.View ());
        added = portal->AddAppId (team, bundle_id, name.View ());
        if (added.Failed ())
        {
            return rt::Status::Fail (added.error);
        }
        app_ids->Push (rt::Move (added.value));
        app_id = &app_ids->Last ();
    }
    executable_path = rt::JoinPath (bundle.path.View (), bundle.executable.View ());
    executable      = package.Find (executable_path.View ());
    original        = executable != nullptr ? sign::ReadEntitlements (executable->data.Data (), executable->data.Size ()) : rt::Result<fmt::Plist>::Ok (fmt::Plist::MakeDict ());
    if (original.Failed ())
    {
        original = rt::Result<fmt::Plist>::Ok (fmt::Plist::MakeDict ());
    }
    status = SetUpAppGroups (portal, team, *app_id, original.value, &groups);
    if (status.Failed ())
    {
        return status;
    }
    profile_bytes = portal->DownloadProfile (team, app_id->id.View ());
    if (profile_bytes.Failed ())
    {
        return rt::Status::Fail (profile_bytes.error);
    }
    prepared->profile = new sign::ProvisioningProfile ();
    status            = prepared->profile->Parse (profile_bytes.value.Data (), profile_bytes.value.Size ());
    if (status.Failed ())
    {
        return status;
    }
    prepared->path      = bundle.path.Clone ();
    prepared->bundle_id = rt::String::From (bundle_id);
    // The profile lists exactly what the account may grant this App ID; that is what gets signed in.
    prepared->entitlements = prepared->profile->Entitlements () != nullptr ? prepared->profile->Entitlements ()->Clone () : fmt::Plist::MakeDict ();
    if (!groups.Empty ())
    {
        group_list = fmt::Plist::MakeArray ();
        for (i = 0; i < groups.Size (); i++)
        {
            group_list.Push (fmt::Plist::MakeString (groups[i].View ()));
        }
        prepared->entitlements.Set (AppGroupsKey, rt::Move (group_list));
    }
    return rt::Status::Ok ();
}

static void
FreePrepared (rt::Vec<PreparedBundle> * prepared)
{
    usize i;

    for (i = 0; i < prepared->Size (); i++)
    {
        delete (*prepared)[i].profile;
        (*prepared)[i].profile = nullptr;
    }
}

static rt::Status
RegisterDevice (apple::DevPortal * portal, rt::StrView team, const device::Device & target)
{
    rt::Result<rt::Vec<apple::RegisteredDevice>> devices;
    device::LockdownClient                       lockdown;
    rt::Result<fmt::Plist>                       name;
    rt::Status                                   status;
    usize                                        i;

    devices = portal->ListDevices (team);
    if (devices.Failed ())
    {
        return rt::Status::Fail (devices.error);
    }
    for (i = 0; i < devices.value.Size (); i++)
    {
        if (devices.value[i].udid.View ().Equals (target.mux.udid.View ()))
        {
            return rt::Status::Ok ();
        }
    }
    status = lockdown.Connect (target);
    if (status.Failed ())
    {
        return status;
    }
    name = lockdown.GetValue ("", "DeviceName");
    lockdown.StopSession ();
    return portal->AddDevice (team, target.mux.udid.View (), name.Failed () ? rt::StrView ("iPhone") : name.value.text.View ());
}

rt::Result<SideloadResult>
Sideload (const Account & account, apple::AnisetteProvider * anisette, const device::Device & target, rt::StrView ipa_path, const SideloadOptions & options)
{
    apple::DevPortal                      portal;
    rt::Status                            status;
    sign::SigningIdentity                 identity;
    rt::Result<rt::Bytes>                 ipa;
    sign::AppPackage                      package;
    rt::Result<rt::Vec<sign::BundleInfo>> bundles;
    rt::Result<rt::Vec<apple::AppId>>     app_ids;
    rt::Vec<PreparedBundle>               prepared;
    PreparedBundle                        entry;
    rt::Vec<sign::BundlePlan>             plans;
    sign::BundlePlan                      plan;
    rt::String                            app_bundle_id;
    rt::String                            bundle_id;
    rt::StrView                           original_app_id;
    const sign::BundleInfo *              app;
    rt::Bytes                             signed_ipa;
    rt::String                            stored_ipa;
    rt::String                            staging;
    SideloadedApp                         record;
    SideloadResult                        result;
    usize                                 i;
    i64                                   expires;

    if (!account.IsUsable ())
    {
        return rt::Result<SideloadResult>::Fail (rt::MakeError (rt::ErrorKind::Auth, "the Apple ID session has expired; sign in again"));
    }
    portal.adsid    = account.adsid.Clone ();
    portal.token    = account.token.Clone ();
    portal.anisette = anisette;

    Report (options, "Reading the app", 2);
    ipa = rt::ReadFile (ipa_path);
    if (ipa.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (ipa.error);
    }
    status = package.Load (ipa.value.Data (), ipa.value.Size ());
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    sign::StripUnsupported (&package);
    bundles = sign::ListBundles (package);
    if (bundles.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (bundles.error);
    }
    app             = &bundles.value.Last ();
    original_app_id = app->bundle_id.View ();
    app_bundle_id   = TeamBundleId (original_app_id, account.team_id.View ());

    Report (options, "Registering the device", 8);
    status = RegisterDevice (&portal, account.team_id.View (), target);
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    Report (options, "Preparing the signing certificate", 14);
    status = EnsureIdentity (&portal, account.team_id.View (), options.revoke, &identity);
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    Report (options, "Registering App IDs and downloading profiles", 22);
    app_ids = portal.ListAppIds (account.team_id.View ());
    if (app_ids.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (app_ids.error);
    }
    for (i = 0; i < bundles.value.Size (); i++)
    {
        if (bundles.value[i].kind != sign::BundleKind::App && bundles.value[i].kind != sign::BundleKind::Extension)
        {
            continue;
        }
        bundle_id     = bundles.value[i].kind == sign::BundleKind::App ? app_bundle_id.Clone () : ExtensionBundleId (original_app_id, app_bundle_id.View (), bundles.value[i].bundle_id.View ());
        entry.profile = nullptr;
        status        = PrepareBundle (&portal, account.team_id.View (), &app_ids.value, package, bundles.value[i], bundle_id.View (), &entry);
        prepared.Push (rt::Move (entry));
        if (status.Failed ())
        {
            FreePrepared (&prepared);
            return rt::Result<SideloadResult>::Fail (status.error);
        }
    }

    Report (options, "Signing", 45);
    expires = 0;
    for (i = 0; i < prepared.Size (); i++)
    {
        plan.path          = prepared[i].path.Clone ();
        plan.new_bundle_id = prepared[i].bundle_id.Clone ();
        plan.profile       = prepared[i].profile;
        plan.entitlements  = prepared[i].entitlements.Clone ();
        plans.Push (rt::Move (plan));
        if (expires == 0 || (prepared[i].profile->expiration != 0 && prepared[i].profile->expiration < expires))
        {
            expires = prepared[i].profile->expiration;
        }
    }
    status = sign::SignPackage (&package, identity, plans, nullptr, nullptr);
    FreePrepared (&prepared);
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    signed_ipa = package.Save (true);

    Report (options, "Installing on the device", 60);
    staging = rt::JoinPath (rt::CacheDir ().View (), "signed.ipa");
    status  = rt::MakeDirs (rt::CacheDir ().View (), 0700);
    if (!status.Failed ())
    {
        status = rt::WriteFileAtomic (staging.View (), signed_ipa.Data (), signed_ipa.Size (), 0600);
    }
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    status = device::InstallIpa (target, staging.View (), nullptr, nullptr);
    rt::RemovePath (staging.View ());
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }

    Report (options, "Remembering the app for refreshes", 96);
    stored_ipa = IpaStorePath (app_bundle_id.View ());
    if (!rt::StrView (ipa_path).Equals (stored_ipa.View ()))
    {
        status = rt::MakeDirs (rt::DirName (stored_ipa.View ()), 0700);
        if (!status.Failed ())
        {
            status = rt::WriteFileAtomic (stored_ipa.View (), ipa.value.Data (), ipa.value.Size (), 0600);
        }
        if (status.Failed ())
        {
            return rt::Result<SideloadResult>::Fail (status.error);
        }
    }
    record.udid               = target.mux.udid.Clone ();
    record.bundle_id          = app_bundle_id.Clone ();
    record.original_bundle_id = rt::String::From (original_app_id);
    record.name               = app->name.Clone ();
    record.version            = app->version.Clone ();
    record.team_id            = account.team_id.Clone ();
    record.installed          = rt::UnixSeconds ();
    record.expires            = expires;
    record.ipa_path           = stored_ipa.Clone ();
    status                    = RecordApp (record);
    if (status.Failed ())
    {
        return rt::Result<SideloadResult>::Fail (status.error);
    }
    Report (options, "Done", 100);
    result.bundle_id = app_bundle_id.Clone ();
    result.name      = app->name.Clone ();
    result.expires   = expires;
    return rt::Result<SideloadResult>::Ok (rt::Move (result));
}

rt::Status
RefreshApps (const Account & account, apple::AnisetteProvider * anisette, const device::Device & target, i64 window_seconds, const SideloadOptions & options, usize * refreshed)
{
    rt::Result<rt::Vec<SideloadedApp>> apps;
    rt::Result<SideloadResult>         result;
    usize                              i;
    i64                                now;
    rt::Status                         failure;

    *refreshed = 0;
    failure    = rt::Status::Ok ();
    apps       = LoadApps ();
    if (apps.Failed ())
    {
        return rt::Status::Fail (apps.error);
    }
    now = rt::UnixSeconds ();
    for (i = 0; i < apps.value.Size (); i++)
    {
        if (!apps.value[i].udid.View ().Equals (target.mux.udid.View ()) || apps.value[i].expires > now + window_seconds)
        {
            continue;
        }
        rt::LogInfo ("refreshing %s", apps.value[i].bundle_id.CStr ());
        result = Sideload (account, anisette, target, apps.value[i].ipa_path.View (), options);
        if (result.Failed ())
        {
            rt::LogError ("refreshing %s failed: %s", apps.value[i].bundle_id.CStr (), result.error.what);
            failure = rt::Status::Fail (result.error);
            continue;
        }
        (*refreshed)++;
    }
    return failure;
}

}        // namespace core
