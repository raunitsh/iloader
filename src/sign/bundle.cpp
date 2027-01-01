#include "sign/bundle.h"
#include "crypto/digest.h"
#include "fmt/zip.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/sort.h"
#include "sign/codesign.h"

namespace sign
{

static rt::Error
BundleError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Other, what);
}

// --- Package

rt::Status
AppPackage::Load (const u8 * data, usize size)
{
    fmt::ZipReader        reader;
    rt::Status            status;
    rt::Result<rt::Bytes> contents;
    PackageFile           file;
    usize                 i;
    rt::StrView           path;
    isize                 slash;

    files.Clear ();
    app_path.Clear ();
    status = reader.Open (data, size);
    if (status.Failed ())
    {
        return status;
    }
    for (i = 0; i < reader.entries.Size (); i++)
    {
        path = reader.entries[i].path.View ();
        if (reader.entries[i].is_directory || path.StartsWith ("__MACOSX/") || path.Find ("/.DS_Store") >= 0 || path.Equals (".DS_Store"))
        {
            continue;
        }
        if (path.StartsWith ("/") || path.Find ("../") >= 0)
        {
            return rt::Status::Fail (BundleError ("archive contains an unsafe path"));
        }
        contents = reader.Extract (reader.entries[i]);
        if (contents.Failed ())
        {
            return rt::Status::Fail (contents.error);
        }
        file.path       = rt::String::From (path);
        file.data       = rt::Move (contents.value);
        file.mode       = reader.entries[i].mode & 07777;
        file.is_symlink = reader.entries[i].is_symlink;
        if (file.mode == 0)
        {
            file.mode = 0644;
        }
        if (app_path.Empty () && path.StartsWith ("Payload/"))
        {
            slash = path.Sub (8, path.size).FindChar ('/');
            if (slash > 0 && path.Sub (8, (usize) slash).EndsWith (".app"))
            {
                app_path = rt::String::From (path.Sub (0, 8 + (usize) slash));
            }
        }
        files.Push (rt::Move (file));
    }
    if (app_path.Empty ())
    {
        return rt::Status::Fail (BundleError ("not an iOS app: no Payload/*.app in the archive"));
    }
    return rt::Status::Ok ();
}

rt::Bytes
AppPackage::Save (bool compress) const
{
    fmt::ZipWriter writer;
    usize          i;

    for (i = 0; i < files.Size (); i++)
    {
        if (files[i].is_symlink)
        {
            writer.AddSymlink (files[i].path.View (), rt::BytesView (files[i].data));
        }
        else
        {
            writer.AddFile (files[i].path.View (), files[i].data.Data (), files[i].data.Size (), files[i].mode, compress);
        }
    }
    return writer.Finish ();
}

PackageFile *
AppPackage::Find (rt::StrView path)
{
    usize i;

    for (i = 0; i < files.Size (); i++)
    {
        if (files[i].path.View ().Equals (path))
        {
            return &files[i];
        }
    }
    return nullptr;
}

const PackageFile *
AppPackage::Find (rt::StrView path) const
{
    usize i;

    for (i = 0; i < files.Size (); i++)
    {
        if (files[i].path.View ().Equals (path))
        {
            return &files[i];
        }
    }
    return nullptr;
}

PackageFile *
AppPackage::Put (rt::StrView path, rt::Bytes data, u32 mode)
{
    PackageFile * existing;
    PackageFile   file;

    existing = Find (path);
    if (existing != nullptr)
    {
        existing->data       = rt::Move (data);
        existing->is_symlink = false;
        return existing;
    }
    file.path       = rt::String::From (path);
    file.data       = rt::Move (data);
    file.mode       = mode;
    file.is_symlink = false;
    files.Push (rt::Move (file));
    return &files.Last ();
}

void
AppPackage::Remove (rt::StrView path)
{
    usize i;

    for (i = 0; i < files.Size (); i++)
    {
        if (files[i].path.View ().Equals (path))
        {
            files.RemoveAt (i);
            return;
        }
    }
}

static bool
IsInside (rt::StrView path, rt::StrView directory)
{
    return path.size > directory.size && path.StartsWith (directory) && path.data[directory.size] == '/';
}

void
AppPackage::RemoveDirectory (rt::StrView directory)
{
    rt::Vec<PackageFile> kept;
    usize                i;

    for (i = 0; i < files.Size (); i++)
    {
        if (!IsInside (files[i].path.View (), directory))
        {
            kept.Push (rt::Move (files[i]));
        }
    }
    files = rt::Move (kept);
}

// --- Bundles

static bool
IsBundleDirectoryName (rt::StrView name)
{
    return name.EndsWith (".app") || name.EndsWith (".appex") || name.EndsWith (".framework");
}

static BundleKind
KindOf (rt::StrView path)
{
    if (path.EndsWith (".appex"))
    {
        return BundleKind::Extension;
    }
    if (path.EndsWith (".framework"))
    {
        return BundleKind::Framework;
    }
    if (path.EndsWith (".app"))
    {
        return BundleKind::App;
    }
    return BundleKind::Other;
}

static usize
Depth (rt::StrView path)
{
    usize i;
    usize depth;

    depth = 0;
    for (i = 0; i < path.size; i++)
    {
        if (path.data[i] == '/')
        {
            depth++;
        }
    }
    return depth;
}

struct BundleDepthGreater
{
    static bool
    Less (const BundleInfo & a, const BundleInfo & b)
    {
        return a.depth > b.depth;
    }
};

static rt::Result<fmt::Plist>
ReadInfoPlist (const AppPackage & package, rt::StrView bundle_path)
{
    rt::String          path;
    const PackageFile * file;

    path = rt::JoinPath (bundle_path, "Info.plist");
    file = package.Find (path.View ());
    if (file == nullptr)
    {
        return rt::Result<fmt::Plist>::Fail (BundleError ("bundle has no Info.plist"));
    }
    return fmt::ParsePlist (file->data.Data (), file->data.Size ());
}

rt::Result<rt::Vec<BundleInfo>>
ListBundles (const AppPackage & package)
{
    rt::Vec<BundleInfo>    bundles;
    BundleInfo             bundle;
    usize                  i;
    usize                  j;
    rt::StrView            path;
    rt::StrView            directory;
    rt::Result<fmt::Plist> info;
    bool                   seen;
    rt::StrView            name;

    for (i = 0; i < package.files.Size (); i++)
    {
        path = package.files[i].path.View ();
        if (!path.EndsWith ("/Info.plist"))
        {
            continue;
        }
        directory = rt::DirName (path);
        if (!IsBundleDirectoryName (directory) || !(directory.Equals (package.app_path.View ()) || IsInside (directory, package.app_path.View ())))
        {
            continue;
        }
        seen = false;
        for (j = 0; j < bundles.Size (); j++)
        {
            seen = seen || bundles[j].path.View ().Equals (directory);
        }
        if (seen)
        {
            continue;
        }
        info = ReadInfoPlist (package, directory);
        if (info.Failed ())
        {
            return rt::Result<rt::Vec<BundleInfo>>::Fail (info.error);
        }
        bundle.path       = rt::String::From (directory);
        bundle.bundle_id  = rt::String::From (info.value.GetString ("CFBundleIdentifier"));
        bundle.executable = rt::String::From (info.value.GetString ("CFBundleExecutable"));
        name              = info.value.GetString ("CFBundleDisplayName");
        bundle.name       = rt::String::From (name.Empty () ? info.value.GetString ("CFBundleName") : name);
        bundle.version    = rt::String::From (info.value.GetString ("CFBundleShortVersionString"));
        bundle.kind       = KindOf (directory);
        bundle.depth      = Depth (directory);
        bundles.Push (rt::Move (bundle));
    }
    rt::Sort<BundleInfo, BundleDepthGreater> (bundles.Data (), bundles.Size ());
    if (bundles.Empty () || !bundles.Last ().path.View ().Equals (package.app_path.View ()))
    {
        return rt::Result<rt::Vec<BundleInfo>>::Fail (BundleError ("the app bundle has no Info.plist"));
    }
    return rt::Result<rt::Vec<BundleInfo>>::Ok (rt::Move (bundles));
}

// --- CodeResources

static fmt::Plist
RuleWithWeight (f64 weight, bool omit, bool optional)
{
    fmt::Plist rule;

    rule = fmt::Plist::MakeDict ();
    if (omit)
    {
        rule.Set ("omit", fmt::Plist::MakeBool (true));
    }
    if (optional)
    {
        rule.Set ("optional", fmt::Plist::MakeBool (true));
    }
    rule.Set ("weight", fmt::Plist::MakeReal (weight));
    return rule;
}

// The rule sets Xcode writes for iOS bundles.
static fmt::Plist
MakeRules ()
{
    fmt::Plist rules;

    rules = fmt::Plist::MakeDict ();
    rules.Set ("^.*", fmt::Plist::MakeBool (true));
    rules.Set ("^.*\\.lproj/", RuleWithWeight (1000, false, true));
    rules.Set ("^.*\\.lproj/locversion.plist$", RuleWithWeight (1100, true, false));
    rules.Set ("^Base\\.lproj/", RuleWithWeight (1010, false, false));
    rules.Set ("^version.plist$", fmt::Plist::MakeBool (true));
    return rules;
}

static fmt::Plist
MakeRules2 ()
{
    fmt::Plist rules;

    rules = fmt::Plist::MakeDict ();
    rules.Set (".*\\.dSYM($|/)", RuleWithWeight (11, false, false));
    rules.Set ("^(.*/)?\\.DS_Store$", RuleWithWeight (2000, true, false));
    rules.Set ("^.*", fmt::Plist::MakeBool (true));
    rules.Set ("^.*\\.lproj/", RuleWithWeight (1000, false, true));
    rules.Set ("^.*\\.lproj/locversion.plist$", RuleWithWeight (1100, true, false));
    rules.Set ("^Base\\.lproj/", RuleWithWeight (1010, false, false));
    rules.Set ("^Info\\.plist$", RuleWithWeight (20, true, false));
    rules.Set ("^PkgInfo$", RuleWithWeight (20, true, false));
    rules.Set ("^embedded\\.provisionprofile$", RuleWithWeight (20, false, false));
    rules.Set ("^version\\.plist$", RuleWithWeight (20, false, false));
    return rules;
}

static bool
IsLocalized (rt::StrView relative)
{
    isize slash;

    slash = relative.FindChar ('/');
    while (slash >= 0)
    {
        if (relative.Sub (0, (usize) slash).EndsWith (".lproj"))
        {
            return true;
        }
        relative = relative.Sub ((usize) slash + 1, relative.size);
        slash    = relative.FindChar ('/');
    }
    return false;
}

struct PackageFileLess
{
    static bool
    Less (const PackageFile * const & a, const PackageFile * const & b)
    {
        rt::StrView x;
        rt::StrView y;
        usize       common;
        usize       i;

        x      = a->path.View ();
        y      = b->path.View ();
        common = x.size < y.size ? x.size : y.size;
        for (i = 0; i < common; i++)
        {
            if (x.data[i] != y.data[i])
            {
                return (u8) x.data[i] < (u8) y.data[i];
            }
        }
        return x.size < y.size;
    }
};

rt::String
BuildCodeResources (const AppPackage & package, rt::StrView bundle_path, rt::StrView executable)
{
    rt::Vec<const PackageFile *> members;
    fmt::Plist                   files;
    fmt::Plist                   files2;
    fmt::Plist                   entry;
    fmt::Plist                   root;
    usize                        i;
    rt::StrView                  relative;
    u8                           sha1[crypto::Sha1Size];
    u8                           sha256[crypto::Sha256Size];
    bool                         localized;
    const PackageFile *          file;

    for (i = 0; i < package.files.Size (); i++)
    {
        if (IsInside (package.files[i].path.View (), bundle_path))
        {
            members.Push (&package.files[i]);
        }
    }
    rt::Sort<const PackageFile *, PackageFileLess> (members.Data (), members.Size ());
    files  = fmt::Plist::MakeDict ();
    files2 = fmt::Plist::MakeDict ();
    for (i = 0; i < members.Size (); i++)
    {
        file     = members[i];
        relative = file->path.View ().Sub (bundle_path.size + 1, file->path.Size ());
        if (relative.Equals (executable) || relative.Equals ("_CodeSignature/CodeResources"))
        {
            continue;
        }
        if (relative.EndsWith (".DS_Store"))
        {
            continue;
        }
        localized = IsLocalized (relative);
        if (file->is_symlink)
        {
            entry = fmt::Plist::MakeDict ();
            entry.Set ("symlink", fmt::Plist::MakeString (rt::BytesView (file->data)));
            files2.Set (relative, rt::Move (entry));
            continue;
        }
        crypto::Sha1 (file->data.Data (), file->data.Size (), sha1);
        crypto::Sha256 (file->data.Data (), file->data.Size (), sha256);
        if (relative.EndsWith (".lproj/locversion.plist"))
        {
            continue;
        }
        if (localized)
        {
            entry = fmt::Plist::MakeDict ();
            entry.Set ("hash", fmt::Plist::MakeData (sha1, crypto::Sha1Size));
            entry.Set ("optional", fmt::Plist::MakeBool (true));
            files.Set (relative, rt::Move (entry));
        }
        else
        {
            files.Set (relative, fmt::Plist::MakeData (sha1, crypto::Sha1Size));
        }
        if (relative.Equals ("Info.plist") || relative.Equals ("PkgInfo"))
        {
            continue;
        }
        entry = fmt::Plist::MakeDict ();
        entry.Set ("hash", fmt::Plist::MakeData (sha1, crypto::Sha1Size));
        entry.Set ("hash2", fmt::Plist::MakeData (sha256, crypto::Sha256Size));
        if (localized)
        {
            entry.Set ("optional", fmt::Plist::MakeBool (true));
        }
        files2.Set (relative, rt::Move (entry));
    }
    root = fmt::Plist::MakeDict ();
    root.Set ("files", rt::Move (files));
    root.Set ("files2", rt::Move (files2));
    root.Set ("rules", MakeRules ());
    root.Set ("rules2", MakeRules2 ());
    return fmt::WritePlistXml (root);
}

// --- Signing

static const BundlePlan *
PlanFor (const rt::Vec<BundlePlan> & plans, rt::StrView path)
{
    usize i;

    for (i = 0; i < plans.Size (); i++)
    {
        if (plans[i].path.View ().Equals (path))
        {
            return &plans[i];
        }
    }
    return nullptr;
}

// True when path lies inside one of the bundles nested in bundle (so it is signed with that one).
static bool
InNestedBundle (const rt::Vec<BundleInfo> & bundles, const BundleInfo & bundle, rt::StrView path)
{
    usize i;

    for (i = 0; i < bundles.Size (); i++)
    {
        if (IsInside (bundles[i].path.View (), bundle.path.View ()) && IsInside (path, bundles[i].path.View ()))
        {
            return true;
        }
    }
    return false;
}

static rt::Status
SignFile (PackageFile * file, const CodeSignOptions & options)
{
    rt::Result<rt::Bytes> signed_binary;

    signed_binary = SignMachO (file->data.Data (), file->data.Size (), options);
    if (signed_binary.Failed ())
    {
        rt::LogError ("signing %s failed", file->path.CStr ());
        return rt::Status::Fail (signed_binary.error);
    }
    file->data = rt::Move (signed_binary.value);
    return rt::Status::Ok ();
}

static rt::Bytes
SerializeLike (const PackageFile & original, const fmt::Plist & plist)
{
    rt::String xml;

    if (original.data.Size () >= 8 && rt::BytesView (original.data).StartsWith ("bplist00"))
    {
        return fmt::WritePlistBinary (plist);
    }
    xml = fmt::WritePlistXml (plist);
    return rt::BytesFrom (xml.CStr (), xml.Size ());
}

static rt::Status
SignBundle (AppPackage * package, const rt::Vec<BundleInfo> & bundles, const BundleInfo & bundle, const SigningIdentity & identity, const BundlePlan * plan)
{
    rt::String             info_path;
    PackageFile *          info_file;
    rt::Result<fmt::Plist> info;
    rt::String             profile_path;
    rt::String             executable_path;
    PackageFile *          executable;
    rt::String             resources;
    rt::String             resources_path;
    u8                     info_hash[crypto::Sha256Size];
    u8                     resources_hash[crypto::Sha256Size];
    CodeSignOptions        options;
    rt::Status             status;
    usize                  i;
    rt::StrView            path;
    rt::StrView            file_name;
    rt::StrView            identifier;
    isize                  dot;

    package->RemoveDirectory (rt::JoinPath (bundle.path.View (), "_CodeSignature").View ());
    info_path = rt::JoinPath (bundle.path.View (), "Info.plist");
    info_file = package->Find (info_path.View ());
    if (info_file == nullptr)
    {
        return rt::Status::Fail (BundleError ("bundle has no Info.plist"));
    }
    identifier = bundle.bundle_id.View ();
    if (plan != nullptr)
    {
        info = fmt::ParsePlist (info_file->data.Data (), info_file->data.Size ());
        if (info.Failed ())
        {
            return rt::Status::Fail (info.error);
        }
        info.value.Set ("CFBundleIdentifier", fmt::Plist::MakeString (plan->new_bundle_id.View ()));
        info_file->data = SerializeLike (*info_file, info.value);
        identifier      = plan->new_bundle_id.View ();
        profile_path    = rt::JoinPath (bundle.path.View (), "embedded.mobileprovision");
        if (plan->profile != nullptr)
        {
            package->Put (profile_path.View (), rt::BytesClone (plan->profile->raw), 0644);
        }
    }

    options.team_id  = identity.team_id.View ();
    options.identity = &identity;
    // Loose code (dylibs, helper binaries) directly in this bundle is signed before the resource
    // seal is computed, since the seal covers it.
    for (i = 0; i < package->files.Size (); i++)
    {
        path = package->files[i].path.View ();
        if (!IsInside (path, bundle.path.View ()) || InNestedBundle (bundles, bundle, path) || package->files[i].is_symlink)
        {
            continue;
        }
        if (path.Sub (bundle.path.Size () + 1, path.size).Equals (bundle.executable.View ()))
        {
            continue;
        }
        if (!IsMachO (package->files[i].data.Data (), package->files[i].data.Size ()))
        {
            continue;
        }
        file_name          = rt::BaseName (path);
        dot                = file_name.FindChar ('.');
        options.identifier = dot > 0 ? file_name.Sub (0, (usize) dot) : file_name;
        status             = SignFile (&package->files[i], options);
        if (status.Failed ())
        {
            return status;
        }
    }

    resources      = BuildCodeResources (*package, bundle.path.View (), bundle.executable.View ());
    resources_path = rt::JoinPath (bundle.path.View (), "_CodeSignature/CodeResources");
    package->Put (resources_path.View (), rt::BytesFrom (resources.CStr (), resources.Size ()), 0644);
    crypto::Sha256 (resources.CStr (), resources.Size (), resources_hash);
    info_file = package->Find (info_path.View ());
    crypto::Sha256 (info_file->data.Data (), info_file->data.Size (), info_hash);

    executable_path = rt::JoinPath (bundle.path.View (), bundle.executable.View ());
    executable      = package->Find (executable_path.View ());
    if (bundle.executable.Empty () || executable == nullptr)
    {
        return rt::Status::Fail (BundleError ("bundle executable is missing"));
    }
    options.identifier      = identifier;
    options.info_plist_hash = info_hash;
    options.resources_hash  = resources_hash;
    options.entitlements    = plan != nullptr ? &plan->entitlements : nullptr;
    return SignFile (executable, options);
}

void
StripUnsupported (AppPackage * package)
{
    rt::String path;

    path = rt::JoinPath (package->app_path.View (), "Watch");
    package->RemoveDirectory (path.View ());
    path = rt::JoinPath (package->app_path.View (), "SC_Info");
    package->RemoveDirectory (path.View ());
    path = rt::JoinPath (package->app_path.View (), "com.apple.WatchPlaceholder");
    package->RemoveDirectory (path.View ());
}

rt::Status
SignPackage (AppPackage * package, const SigningIdentity & identity, const rt::Vec<BundlePlan> & plans, SignProgress progress, void * ctx)
{
    rt::Result<rt::Vec<BundleInfo>> bundles;
    rt::Status                      status;
    usize                           i;

    StripUnsupported (package);
    bundles = ListBundles (*package);
    if (bundles.Failed ())
    {
        return rt::Status::Fail (bundles.error);
    }
    for (i = 0; i < bundles.value.Size (); i++)
    {
        if (progress != nullptr)
        {
            progress (ctx, i, bundles.value.Size (), rt::BaseName (bundles.value[i].path.View ()));
        }
        status = SignBundle (package, bundles.value, bundles.value[i], identity, PlanFor (plans, bundles.value[i].path.View ()));
        if (status.Failed ())
        {
            rt::LogError ("signing bundle %s failed", bundles.value[i].path.CStr ());
            return status;
        }
    }
    if (progress != nullptr)
    {
        progress (ctx, bundles.value.Size (), bundles.value.Size (), "done");
    }
    return rt::Status::Ok ();
}

}        // namespace sign
