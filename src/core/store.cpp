#include "core/store.h"
#include "rt/file.h"
#include "rt/time.h"

namespace core
{

static rt::String
AccountPath ()
{
    return rt::JoinPath (rt::DataDir ().View (), "account.plist");
}

static rt::String
AppsPath ()
{
    return rt::JoinPath (rt::DataDir ().View (), "apps.plist");
}

rt::String
AnisettePath ()
{
    return rt::JoinPath (rt::DataDir ().View (), "anisette.plist");
}

rt::String
IpaStorePath (rt::StrView bundle_id)
{
    rt::String name;

    name = rt::String::From (bundle_id);
    name.Append (".ipa");
    return rt::JoinPath (rt::JoinPath (rt::DataDir ().View (), "ipas").View (), name.View ());
}

rt::String
IdentityPath (rt::StrView team_id)
{
    rt::String name;

    name = rt::String::From (team_id);
    name.Append (".plist");
    return rt::JoinPath (rt::JoinPath (rt::DataDir ().View (), "identities").View (), name.View ());
}

rt::Status
WritePrivatePlist (rt::StrView path, const fmt::Plist & plist)
{
    rt::String xml;
    rt::Status status;

    status = rt::MakeDirs (rt::DirName (path), 0700);
    if (status.Failed ())
    {
        return status;
    }
    xml = fmt::WritePlistXml (plist);
    return rt::WriteFileAtomic (path, xml.CStr (), xml.Size (), 0600);
}

rt::Result<fmt::Plist>
ReadPlistFile (rt::StrView path)
{
    rt::Result<rt::Bytes> file;

    file = rt::ReadFile (path);
    if (file.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (file.error);
    }
    return fmt::ParsePlist (file.value.Data (), file.value.Size ());
}

bool
Account::IsUsable () const
{
    return !adsid.Empty () && !token.Empty () && !team_id.Empty () && (token_expiry == 0 || token_expiry > rt::UnixSeconds () + 60);
}

rt::Status
SaveAccount (const Account & account)
{
    fmt::Plist plist;
    rt::String path;

    plist = fmt::Plist::MakeDict ();
    plist.Set ("apple_id", fmt::Plist::MakeString (account.apple_id.View ()));
    plist.Set ("adsid", fmt::Plist::MakeString (account.adsid.View ()));
    plist.Set ("token", fmt::Plist::MakeString (account.token.View ()));
    plist.Set ("token_expiry", fmt::Plist::MakeInteger (account.token_expiry));
    plist.Set ("team_id", fmt::Plist::MakeString (account.team_id.View ()));
    plist.Set ("team_name", fmt::Plist::MakeString (account.team_name.View ()));
    path = AccountPath ();
    return WritePrivatePlist (path.View (), plist);
}

rt::Result<Account>
LoadAccount ()
{
    rt::String             path;
    rt::Result<fmt::Plist> plist;
    Account                account;

    path  = AccountPath ();
    plist = ReadPlistFile (path.View ());
    if (plist.Failed ())
    {
        return rt::Result<Account>::Fail (rt::MakeError (rt::ErrorKind::Auth, "not signed in"));
    }
    account.apple_id     = rt::String::From (plist.value.GetString ("apple_id"));
    account.adsid        = rt::String::From (plist.value.GetString ("adsid"));
    account.token        = rt::String::From (plist.value.GetString ("token"));
    account.token_expiry = plist.value.GetInteger ("token_expiry", 0);
    account.team_id      = rt::String::From (plist.value.GetString ("team_id"));
    account.team_name    = rt::String::From (plist.value.GetString ("team_name"));
    return rt::Result<Account>::Ok (rt::Move (account));
}

rt::Status
DeleteAccount ()
{
    rt::String path;

    path = AccountPath ();
    return rt::RemovePath (path.View ());
}

SideloadedApp
SideloadedApp::Clone () const
{
    SideloadedApp out;

    out.udid               = udid.Clone ();
    out.bundle_id          = bundle_id.Clone ();
    out.original_bundle_id = original_bundle_id.Clone ();
    out.name               = name.Clone ();
    out.version            = version.Clone ();
    out.team_id            = team_id.Clone ();
    out.installed          = installed;
    out.expires            = expires;
    out.ipa_path           = ipa_path.Clone ();
    return out;
}

rt::Result<rt::Vec<SideloadedApp>>
LoadApps ()
{
    rt::String             path;
    rt::Result<fmt::Plist> plist;
    const fmt::Plist *     list;
    const fmt::Plist *     entry;
    rt::Vec<SideloadedApp> apps;
    SideloadedApp          app;
    usize                  i;

    path  = AppsPath ();
    plist = ReadPlistFile (path.View ());
    if (plist.Failed ())
    {
        return rt::Result<rt::Vec<SideloadedApp>>::Ok (rt::Move (apps));
    }
    list = plist.value.Get ("apps");
    for (i = 0; list != nullptr && i < list->Count (); i++)
    {
        entry                  = list->At (i);
        app.udid               = rt::String::From (entry->GetString ("udid"));
        app.bundle_id          = rt::String::From (entry->GetString ("bundle_id"));
        app.original_bundle_id = rt::String::From (entry->GetString ("original_bundle_id"));
        app.name               = rt::String::From (entry->GetString ("name"));
        app.version            = rt::String::From (entry->GetString ("version"));
        app.team_id            = rt::String::From (entry->GetString ("team_id"));
        app.installed          = entry->GetInteger ("installed", 0);
        app.expires            = entry->GetInteger ("expires", 0);
        app.ipa_path           = rt::String::From (entry->GetString ("ipa_path"));
        apps.Push (rt::Move (app));
    }
    return rt::Result<rt::Vec<SideloadedApp>>::Ok (rt::Move (apps));
}

rt::Status
SaveApps (const rt::Vec<SideloadedApp> & apps)
{
    fmt::Plist root;
    fmt::Plist list;
    fmt::Plist entry;
    usize      i;
    rt::String path;

    list = fmt::Plist::MakeArray ();
    for (i = 0; i < apps.Size (); i++)
    {
        entry = fmt::Plist::MakeDict ();
        entry.Set ("udid", fmt::Plist::MakeString (apps[i].udid.View ()));
        entry.Set ("bundle_id", fmt::Plist::MakeString (apps[i].bundle_id.View ()));
        entry.Set ("original_bundle_id", fmt::Plist::MakeString (apps[i].original_bundle_id.View ()));
        entry.Set ("name", fmt::Plist::MakeString (apps[i].name.View ()));
        entry.Set ("version", fmt::Plist::MakeString (apps[i].version.View ()));
        entry.Set ("team_id", fmt::Plist::MakeString (apps[i].team_id.View ()));
        entry.Set ("installed", fmt::Plist::MakeInteger (apps[i].installed));
        entry.Set ("expires", fmt::Plist::MakeInteger (apps[i].expires));
        entry.Set ("ipa_path", fmt::Plist::MakeString (apps[i].ipa_path.View ()));
        list.Push (rt::Move (entry));
    }
    root = fmt::Plist::MakeDict ();
    root.Set ("apps", rt::Move (list));
    path = AppsPath ();
    return WritePrivatePlist (path.View (), root);
}

rt::Status
RecordApp (const SideloadedApp & app)
{
    rt::Result<rt::Vec<SideloadedApp>> apps;
    usize                              i;

    apps = LoadApps ();
    if (apps.Failed ())
    {
        return rt::Status::Fail (apps.error);
    }
    for (i = 0; i < apps.value.Size (); i++)
    {
        if (apps.value[i].udid.View ().Equals (app.udid.View ()) && apps.value[i].bundle_id.View ().Equals (app.bundle_id.View ()))
        {
            apps.value[i] = app.Clone ();
            return SaveApps (apps.value);
        }
    }
    apps.value.Push (app.Clone ());
    return SaveApps (apps.value);
}

rt::Status
ForgetApp (rt::StrView udid, rt::StrView bundle_id)
{
    rt::Result<rt::Vec<SideloadedApp>> apps;
    usize                              i;

    apps = LoadApps ();
    if (apps.Failed ())
    {
        return rt::Status::Fail (apps.error);
    }
    for (i = 0; i < apps.value.Size (); i++)
    {
        if (apps.value[i].udid.View ().Equals (udid) && apps.value[i].bundle_id.View ().Equals (bundle_id))
        {
            apps.value.RemoveAt (i);
            return SaveApps (apps.value);
        }
    }
    return rt::Status::Ok ();
}

}        // namespace core
