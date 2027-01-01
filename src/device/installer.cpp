#include "device/installer.h"
#include "rt/file.h"
#include "rt/log.h"

namespace device
{

static const char * const StagingDirectory = "PublicStaging";

rt::Status
InstallationProxy::Open (const Device & device)
{
    rt::Result<ServiceConnection> connected;

    connected = ConnectService (device, "com.apple.mobile.installation_proxy");
    if (connected.Failed ())
    {
        return rt::Status::Fail (connected.error);
    }
    connection = rt::Move (connected.value);
    // Installing a large app can take minutes between status messages.
    connection.socket->SetTimeout (10 * 60 * 1000);
    return rt::Status::Ok ();
}

static rt::Error
InstallError (const fmt::Plist & reply)
{
    rt::StrView error;
    rt::StrView description;

    error       = reply.GetString ("Error");
    description = reply.GetString ("ErrorDescription");
    rt::LogError ("installation_proxy: %.*s: %.*s", (int) error.size, error.data, (int) description.size, description.data);
    if (description.Find ("MaxNumberOfAppsReached") >= 0 || description.Find ("maximum number of installed apps") >= 0)
    {
        return rt::MakeError (rt::ErrorKind::Device, "this device already has 3 apps from free developer accounts (Apple's limit); delete one from the device and try again");
    }
    if (error.Equals ("ApplicationVerificationFailed"))
    {
        return rt::MakeError (rt::ErrorKind::Device, "the device rejected the app's signature");
    }
    if (error.Equals ("DeviceOSVersionTooLow"))
    {
        return rt::MakeError (rt::ErrorKind::Device, "the app needs a newer iOS version");
    }
    if (error.Equals ("PackageInspectionFailed") || error.Equals ("PackageExtractionFailed"))
    {
        return rt::MakeError (rt::ErrorKind::Device, "the device could not read the app package");
    }
    if (error.Equals ("APIInternalError") && description.Find ("developer mode") >= 0)
    {
        return rt::MakeError (rt::ErrorKind::Device, "Developer Mode is off (Settings > Privacy & Security > Developer Mode)");
    }
    return rt::MakeError (rt::ErrorKind::Device, "installation failed");
}

rt::Status
InstallationProxy::RunCommand (fmt::Plist command, InstallProgress progress, void * ctx)
{
    rt::Status             status;
    rt::Result<fmt::Plist> reply;
    rt::StrView            state;
    i64                    percent;

    status = connection.SendPlist (command);
    if (status.Failed ())
    {
        return status;
    }
    while (true)
    {
        reply = connection.ReadPlist ();
        if (reply.Failed ())
        {
            return rt::Status::Fail (reply.error);
        }
        if (reply.value.Get ("Error") != nullptr)
        {
            return rt::Status::Fail (InstallError (reply.value));
        }
        state   = reply.value.GetString ("Status");
        percent = reply.value.GetInteger ("PercentComplete", -1);
        if (progress != nullptr && (percent >= 0 || !state.Empty ()))
        {
            progress (ctx, (i32) percent, state);
        }
        if (state.Equals ("Complete"))
        {
            return rt::Status::Ok ();
        }
    }
}

rt::Status
InstallationProxy::Install (rt::StrView package_path, InstallProgress progress, void * ctx)
{
    fmt::Plist command;
    fmt::Plist options;

    options = fmt::Plist::MakeDict ();
    command = fmt::Plist::MakeDict ();
    command.Set ("Command", fmt::Plist::MakeString ("Install"));
    command.Set ("PackagePath", fmt::Plist::MakeString (package_path));
    command.Set ("ClientOptions", rt::Move (options));
    return RunCommand (rt::Move (command), progress, ctx);
}

rt::Status
InstallationProxy::Uninstall (rt::StrView bundle_id, InstallProgress progress, void * ctx)
{
    fmt::Plist command;

    command = fmt::Plist::MakeDict ();
    command.Set ("Command", fmt::Plist::MakeString ("Uninstall"));
    command.Set ("ApplicationIdentifier", fmt::Plist::MakeString (bundle_id));
    command.Set ("ClientOptions", fmt::Plist::MakeDict ());
    return RunCommand (rt::Move (command), progress, ctx);
}

rt::Result<rt::Vec<InstalledApp>>
InstallationProxy::ListUserApps ()
{
    fmt::Plist             command;
    fmt::Plist             options;
    fmt::Plist             attributes;
    rt::Status             status;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     list;
    const fmt::Plist *     entry;
    rt::Vec<InstalledApp>  apps;
    InstalledApp           app;
    usize                  i;
    rt::StrView            name;

    attributes = fmt::Plist::MakeArray ();
    attributes.Push (fmt::Plist::MakeString ("CFBundleIdentifier"));
    attributes.Push (fmt::Plist::MakeString ("CFBundleDisplayName"));
    attributes.Push (fmt::Plist::MakeString ("CFBundleName"));
    attributes.Push (fmt::Plist::MakeString ("CFBundleShortVersionString"));
    attributes.Push (fmt::Plist::MakeString ("SignerIdentity"));
    attributes.Push (fmt::Plist::MakeString ("ProfileValidated"));
    options = fmt::Plist::MakeDict ();
    options.Set ("ApplicationType", fmt::Plist::MakeString ("User"));
    options.Set ("ReturnAttributes", rt::Move (attributes));
    command = fmt::Plist::MakeDict ();
    command.Set ("Command", fmt::Plist::MakeString ("Browse"));
    command.Set ("ClientOptions", rt::Move (options));
    status = connection.SendPlist (command);
    if (status.Failed ())
    {
        return rt::Result<rt::Vec<InstalledApp>>::Fail (status.error);
    }
    while (true)
    {
        reply = connection.ReadPlist ();
        if (reply.Failed ())
        {
            return rt::Result<rt::Vec<InstalledApp>>::Fail (reply.error);
        }
        if (reply.value.Get ("Error") != nullptr)
        {
            return rt::Result<rt::Vec<InstalledApp>>::Fail (InstallError (reply.value));
        }
        list = reply.value.Get ("CurrentList");
        if (list != nullptr)
        {
            for (i = 0; i < list->Count (); i++)
            {
                entry         = list->At (i);
                app.bundle_id = rt::String::From (entry->GetString ("CFBundleIdentifier"));
                name          = entry->GetString ("CFBundleDisplayName");
                if (name.Empty ())
                {
                    name = entry->GetString ("CFBundleName");
                }
                app.name             = rt::String::From (name);
                app.version          = rt::String::From (entry->GetString ("CFBundleShortVersionString"));
                app.signer           = rt::String::From (entry->GetString ("SignerIdentity"));
                app.is_developer_app = entry->GetBool ("ProfileValidated", false);
                apps.Push (rt::Move (app));
            }
        }
        if (reply.value.GetString ("Status").Equals ("Complete"))
        {
            return rt::Result<rt::Vec<InstalledApp>>::Ok (rt::Move (apps));
        }
    }
}

struct InstallContext
{
    InstallProgress progress;
    void *          ctx;
};

static void
OnUploadProgress (void * ctx, u64 done, u64 total)
{
    InstallContext * install;

    install = (InstallContext *) ctx;
    if (install->progress != nullptr && total > 0)
    {
        install->progress (install->ctx, (i32) (done * 50 / total), "Uploading");
    }
}

static void
OnInstallProgress (void * ctx, i32 percent, rt::StrView status)
{
    InstallContext * install;

    install = (InstallContext *) ctx;
    if (install->progress != nullptr)
    {
        install->progress (install->ctx, percent < 0 ? -1 : 50 + percent / 2, status);
    }
}

rt::Status
InstallIpa (const Device & device, rt::StrView local_path, InstallProgress progress, void * ctx)
{
    rt::Result<rt::Bytes> package;
    AfcClient             afc;
    InstallationProxy     proxy;
    rt::Status            status;
    rt::String            remote_path;
    InstallContext        install;

    install.progress = progress;
    install.ctx      = ctx;
    package          = rt::ReadFile (local_path);
    if (package.Failed ())
    {
        return rt::Status::Fail (package.error);
    }
    status = afc.Open (device);
    if (status.Failed ())
    {
        return status;
    }
    status = afc.MakeDirectory (StagingDirectory);
    if (status.Failed ())
    {
        return status;
    }
    remote_path = rt::String::Format ("%s/iloader-%lld.ipa", StagingDirectory, (long long) package.value.Size ());
    status      = afc.WriteFile (remote_path.View (), package.value.Data (), package.value.Size (), OnUploadProgress, &install);
    if (status.Failed ())
    {
        return status;
    }
    status = proxy.Open (device);
    if (status.Failed ())
    {
        afc.RemovePath (remote_path.View ());
        return status;
    }
    status = proxy.Install (remote_path.View (), OnInstallProgress, &install);
    // installd normally deletes the staged package itself; this covers failures.
    afc.RemovePath (remote_path.View ());
    return status;
}

rt::Result<bool>
DeveloperModeEnabled (const Device & device)
{
    LockdownClient         lockdown;
    rt::Status             status;
    rt::Result<fmt::Plist> value;

    status = lockdown.Connect (device);
    if (status.Failed ())
    {
        return rt::Result<bool>::Fail (status.error);
    }
    value = lockdown.GetValue ("com.apple.security.mac.amfi", "DeveloperModeStatus");
    if (value.Failed ())
    {
        // Systems before iOS 16 have no such key and no such requirement.
        return rt::Result<bool>::Ok (true);
    }
    return rt::Result<bool>::Ok (value.value.Is (fmt::PlistType::Bool) && value.value.boolean);
}

}        // namespace device
