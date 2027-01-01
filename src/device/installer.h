#pragma once

#include "device/afc.h"
#include "device/lockdown.h"

namespace device
{

typedef void (*InstallProgress) (void * ctx, i32 percent, rt::StrView status);

struct InstalledApp
{
    rt::String bundle_id;
    rt::String name;
    rt::String version;
    rt::String signer;        // SignerIdentity, when the device reports it.
    bool       is_developer_app;
};

// com.apple.mobile.installation_proxy
struct InstallationProxy
{
    ServiceConnection connection;

    rt::Status Open (const Device & device);

    // Installs (or upgrades) the package already uploaded to package_path on the AFC partition.
    rt::Status Install (rt::StrView package_path, InstallProgress progress, void * ctx);
    rt::Status Uninstall (rt::StrView bundle_id, InstallProgress progress, void * ctx);
    // User-installed apps.
    rt::Result<rt::Vec<InstalledApp>> ListUserApps ();

    // Sends command and follows the status stream until Complete or an error.
    rt::Status RunCommand (fmt::Plist command, InstallProgress progress, void * ctx);
};

// Uploads the .ipa at local_path to the device and installs it. Progress covers both steps:
// upload is reported as 0-50%, installation as 50-100%.
rt::Status InstallIpa (const Device & device, rt::StrView local_path, InstallProgress progress, void * ctx);

// Whether Developer Mode is on (iOS 16+). Older systems report true.
rt::Result<bool> DeveloperModeEnabled (const Device & device);

}        // namespace device
