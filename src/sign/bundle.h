#pragma once

#include "fmt/plist.h"
#include "rt/bytes.h"
#include "sign/identity.h"

namespace sign
{

struct PackageFile
{
    rt::String path;        // Relative to the archive root, e.g. "Payload/App.app/Info.plist".
    rt::Bytes  data;        // File contents, or the link target for symlinks.
    u32        mode;
    bool       is_symlink;
};

// An .ipa held in memory.
struct AppPackage
{
    rt::Vec<PackageFile> files;
    rt::String           app_path;        // "Payload/Name.app"

    rt::Status Load (const u8 * data, usize size);
    rt::Bytes  Save (bool compress) const;

    PackageFile *       Find (rt::StrView path);
    const PackageFile * Find (rt::StrView path) const;
    PackageFile *       Put (rt::StrView path, rt::Bytes data, u32 mode);
    void                Remove (rt::StrView path);
    void                RemoveDirectory (rt::StrView directory);
};

enum class BundleKind
{
    App,
    Extension,
    Framework,
    Other
};

struct BundleInfo
{
    rt::String path;              // Archive path of the bundle directory.
    rt::String bundle_id;         // As found in its Info.plist.
    rt::String executable;        // CFBundleExecutable.
    rt::String name;              // CFBundleDisplayName or CFBundleName.
    rt::String version;           // CFBundleShortVersionString.
    BundleKind kind;
    usize      depth;
};

// Removes content that cannot be carried over when re-signing: Watch apps (need provisioning free
// accounts cannot create) and SC_Info (App Store DRM data). Idempotent.
void StripUnsupported (AppPackage * package);

// Every bundle in the package (the app, its extensions and frameworks), deepest first.
rt::Result<rt::Vec<BundleInfo>> ListBundles (const AppPackage & package);

// How one app or extension bundle is to be signed. Frameworks are signed with the identity only.
struct BundlePlan
{
    rt::String                  path;                 // Bundle to apply this to.
    rt::String                  new_bundle_id;        // Written to CFBundleIdentifier and used as the signing identifier.
    const ProvisioningProfile * profile;              // Embedded as embedded.mobileprovision.
    fmt::Plist                  entitlements;
};

typedef void (*SignProgress) (void * ctx, usize done, usize total, rt::StrView item);

// Signs the whole package in place. Bundles without a plan entry get no entitlements or profile.
rt::Status SignPackage (AppPackage * package, const SigningIdentity & identity, const rt::Vec<BundlePlan> & plans, SignProgress progress, void * ctx);

// The _CodeSignature/CodeResources plist for the bundle at bundle_path (exposed for tests).
rt::String BuildCodeResources (const AppPackage & package, rt::StrView bundle_path, rt::StrView executable);

}        // namespace sign
