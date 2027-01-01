// iloader-cli: command-line front end. The GUI and the systemd refresh timer share the same core.

#include "apple/anisette.h"
#include "core/autorefresh.h"
#include "core/sideload.h"
#include "core/store.h"
#include "rt/time.h"
#include "device/installer.h"
#include "device/lockdown.h"
#include "device/usbmux.h"
#include "net/tls.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/str.h"
#include "sign/bundle.h"
#include "sign/identity.h"

#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

struct CliArgs
{
    rt::StrView udid;
    rt::StrView command;
    rt::StrView operands[8];
    i32         operand_count;
    bool        verbose;
    rt::StrView cert;
    rt::StrView key;
    rt::StrView chain;
    rt::StrView profile;
    rt::StrView bundle_id;
    bool        revoke_any;
    bool        all;
};

static void
PrintUsage ()
{
    fputs ("usage: iloader-cli [-v] [-u UDID] COMMAND [ARGS]\n"
           "\n"
           "commands:\n"
           "  devices              list connected devices\n"
           "  info                 show device details\n"
           "  apps                 list user-installed apps\n"
           "  install FILE.ipa     install an already-signed .ipa\n"
           "  uninstall BUNDLE_ID  remove an app\n"
           "  login [APPLE_ID]     sign in with an Apple ID (asks for password and 2FA code)\n"
           "  logout               forget the saved session\n"
           "  account              show the signed-in account\n"
           "  teams                look up the developer team again with the saved session\n"
           "  sideload FILE.ipa    sign with your Apple ID and install [--revoke-any]\n"
           "  list                 apps installed by iloader and when they expire\n"
           "  refresh [--all]      re-sign apps expiring within 2 days (or all) on the device\n"
           "  anisette             check the anisette (machine identity) service\n"
           "  timer on|off|status  automatic refresh every 6 hours (systemd user timer)\n"
           "  sign IN.ipa OUT.ipa --cert CERT.pem --key KEY.pem --profile P.mobileprovision\n"
           "       [--chain CA.pem] [--bundle-id ID]\n"
           "                       re-sign with an existing certificate and profile\n",
           stderr);
}

static bool
OptionValue (int argc, char ** argv, i32 * index, const char * name, rt::StrView * value)
{
    if (strcmp (argv[*index], name) != 0 || *index + 1 >= argc)
    {
        return false;
    }
    (*index)++;
    *value = argv[*index];
    return true;
}

static bool
ParseArgs (int argc, char ** argv, CliArgs * args)
{
    i32 i;

    args->operand_count = 0;
    args->verbose       = false;
    args->revoke_any    = false;
    args->all           = false;
    for (i = 1; i < argc; i++)
    {
        if (strcmp (argv[i], "-v") == 0)
        {
            args->verbose = true;
        }
        else if (strcmp (argv[i], "--revoke-any") == 0)
        {
            args->revoke_any = true;
        }
        else if (strcmp (argv[i], "--all") == 0)
        {
            args->all = true;
        }
        else if (strcmp (argv[i], "-u") == 0 && i + 1 < argc)
        {
            i++;
            args->udid = argv[i];
        }
        else if (OptionValue (argc, argv, &i, "--cert", &args->cert) || OptionValue (argc, argv, &i, "--key", &args->key) || OptionValue (argc, argv, &i, "--chain", &args->chain) || OptionValue (argc, argv, &i, "--profile", &args->profile) || OptionValue (argc, argv, &i, "--bundle-id", &args->bundle_id))
        {
        }
        else if (argv[i][0] == '-')
        {
            return false;
        }
        else if (args->command.Empty ())
        {
            args->command = argv[i];
        }
        else if (args->operand_count < 8)
        {
            args->operands[args->operand_count] = argv[i];
            args->operand_count++;
        }
    }
    return !args->command.Empty ();
}

static int
Fail (const rt::Error & error)
{
    if (error.kind == rt::ErrorKind::System)
    {
        fprintf (stderr, "error: %s: %s\n", error.what, strerror (error.code));
    }
    else
    {
        fprintf (stderr, "error: %s\n", error.what);
    }
    return 1;
}

static int
CommandDevices ()
{
    rt::Result<rt::Vec<device::UsbmuxDevice>> devices;
    rt::Result<device::Device>                opened;
    device::LockdownClient                    lockdown;
    rt::Result<fmt::Plist>                    name;
    rt::Status                                status;
    usize                                     i;

    devices = device::UsbmuxListDevices ();
    if (devices.Failed ())
    {
        return Fail (devices.error);
    }
    if (devices.value.Empty ())
    {
        printf ("no devices connected\n");
        return 0;
    }
    for (i = 0; i < devices.value.Size (); i++)
    {
        opened = device::OpenDevice (devices.value[i].udid.View ());
        printf ("%s  %-7s", devices.value[i].udid.CStr (), devices.value[i].connection_type.CStr ());
        if (opened.Failed ())
        {
            printf ("  (%s)\n", opened.error.what);
            continue;
        }
        status = lockdown.Connect (opened.value);
        if (status.Failed ())
        {
            printf ("  (%s)\n", status.error.what);
            continue;
        }
        name = lockdown.GetValue ("", "DeviceName");
        printf ("  %s\n", name.Failed () ? "?" : name.value.text.CStr ());
        lockdown.StopSession ();
    }
    return 0;
}

static int
CommandInfo (const CliArgs & args)
{
    rt::Result<device::Device> opened;
    device::LockdownClient     lockdown;
    rt::Status                 status;
    rt::Result<fmt::Plist>     values;
    rt::Result<bool>           developer_mode;
    const char * const         keys[] = {"DeviceName", "ProductType", "ProductVersion", "BuildVersion", "UniqueDeviceID", "DeviceClass", "CPUArchitecture"};
    usize                      i;
    const fmt::Plist *         value;

    opened = device::OpenDevice (args.udid);
    if (opened.Failed ())
    {
        return Fail (opened.error);
    }
    status = lockdown.Connect (opened.value);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    values = lockdown.GetValue ("", "");
    if (values.Failed ())
    {
        return Fail (values.error);
    }
    for (i = 0; i < sizeof (keys) / sizeof (keys[0]); i++)
    {
        value = values.value.Get (keys[i]);
        printf ("%-16s %s\n", keys[i], value != nullptr && value->Is (fmt::PlistType::String) ? value->text.CStr () : "?");
    }
    lockdown.StopSession ();
    developer_mode = device::DeveloperModeEnabled (opened.value);
    printf ("%-16s %s\n", "DeveloperMode", developer_mode.Failed () ? "?" : (developer_mode.value ? "on" : "off"));
    return 0;
}

static int
CommandApps (const CliArgs & args)
{
    rt::Result<device::Device>                opened;
    device::InstallationProxy                 proxy;
    rt::Status                                status;
    rt::Result<rt::Vec<device::InstalledApp>> apps;
    usize                                     i;

    opened = device::OpenDevice (args.udid);
    if (opened.Failed ())
    {
        return Fail (opened.error);
    }
    status = proxy.Open (opened.value);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    apps = proxy.ListUserApps ();
    if (apps.Failed ())
    {
        return Fail (apps.error);
    }
    for (i = 0; i < apps.value.Size (); i++)
    {
        printf ("%-45s %-10s %s%s\n", apps.value[i].bundle_id.CStr (), apps.value[i].version.CStr (), apps.value[i].name.CStr (), apps.value[i].is_developer_app ? "  [sideloaded]" : "");
    }
    return 0;
}

static void
PrintProgress (void * ctx, i32 percent, rt::StrView status)
{
    (void) ctx;
    if (percent >= 0)
    {
        fprintf (stderr, "\r%3d%%  %-40.*s", percent, (int) status.size, status.data);
    }
    else
    {
        fprintf (stderr, "\r      %-40.*s", (int) status.size, status.data);
    }
}

static int
CommandInstall (const CliArgs & args)
{
    rt::Result<device::Device> opened;
    rt::Status                 status;

    if (args.operand_count != 1)
    {
        PrintUsage ();
        return 2;
    }
    opened = device::OpenDevice (args.udid);
    if (opened.Failed ())
    {
        return Fail (opened.error);
    }
    status = device::InstallIpa (opened.value, args.operands[0], PrintProgress, nullptr);
    fputc ('\n', stderr);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("installed\n");
    return 0;
}

static int
CommandUninstall (const CliArgs & args)
{
    rt::Result<device::Device> opened;
    device::InstallationProxy  proxy;
    rt::Status                 status;

    if (args.operand_count != 1)
    {
        PrintUsage ();
        return 2;
    }
    opened = device::OpenDevice (args.udid);
    if (opened.Failed ())
    {
        return Fail (opened.error);
    }
    status = proxy.Open (opened.value);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    status = proxy.Uninstall (args.operands[0], PrintProgress, nullptr);
    fputc ('\n', stderr);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("uninstalled\n");
    return 0;
}

static void
PrintSignProgress (void * ctx, usize done, usize total, rt::StrView item)
{
    (void) ctx;
    fprintf (stderr, "\rsigning %zu/%zu  %-40.*s", done, total, (int) item.size, item.data);
}

// Extensions keep their suffix relative to the app: com.a.app.widget -> NEW.widget.
static rt::String
ExtensionBundleId (rt::StrView original_app, rt::StrView new_app, rt::StrView original)
{
    rt::String out;

    if (original.StartsWith (original_app) && original.size > original_app.size && original.data[original_app.size] == '.')
    {
        out = rt::String::From (new_app);
        out.Append (original.Sub (original_app.size, original.size));
        return out;
    }
    return rt::String::Format ("%.*s.%.*s", (int) new_app.size, new_app.data, (int) original.size, original.data);
}

static int
CommandAnisette ()
{
    apple::AnisetteProvider         provider;
    rt::Status                      status;
    rt::Result<apple::AnisetteData> data;
    rt::String                      path;

    path   = core::AnisettePath ();
    status = provider.Load (path.View ());
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("server       %s\n", provider.server.CStr ());
    printf ("provisioned  %s\n", provider.adi_pb.Empty () ? "no (provisioning now)" : "yes");
    data = provider.Fetch ();
    if (data.Failed ())
    {
        return Fail (data.error);
    }
    printf ("device id    %s\n", data.value.device_id.CStr ());
    printf ("client info  %s\n", data.value.client_info.CStr ());
    printf ("MD-M         %.12s... (%zu chars)\n", data.value.machine_id.CStr (), data.value.machine_id.Size ());
    printf ("MD           %.12s... (%zu chars)\n", data.value.one_time_token.CStr (), data.value.one_time_token.Size ());
    printf ("RINFO        %s\n", data.value.routing_info.CStr ());
    return 0;
}

static int
CommandSign (const CliArgs & args)
{
    rt::Result<rt::Bytes>                 cert;
    rt::Result<rt::Bytes>                 key;
    rt::Result<rt::Bytes>                 chain;
    rt::Result<rt::Bytes>                 profile_file;
    rt::Result<rt::Bytes>                 input;
    sign::SigningIdentity                 identity;
    sign::ProvisioningProfile             profile;
    sign::AppPackage                      package;
    rt::Result<rt::Vec<sign::BundleInfo>> bundles;
    rt::Vec<sign::BundlePlan>             plans;
    sign::BundlePlan                      plan;
    rt::Status                            status;
    rt::Bytes                             output;
    rt::StrView                           app_id;
    rt::StrView                           original_app_id;
    rt::String                            application_identifier;
    usize                                 i;

    if (args.operand_count != 2 || args.cert.Empty () || args.key.Empty () || args.profile.Empty ())
    {
        PrintUsage ();
        return 2;
    }
    cert         = rt::ReadFile (args.cert);
    key          = rt::ReadFile (args.key);
    profile_file = rt::ReadFile (args.profile);
    input        = rt::ReadFile (args.operands[0]);
    if (cert.Failed () || key.Failed () || profile_file.Failed () || input.Failed ())
    {
        fprintf (stderr, "error: cannot read an input file\n");
        return 1;
    }
    status = identity.Load (rt::BytesView (cert.value), rt::BytesView (key.value));
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    if (!args.chain.Empty ())
    {
        chain = rt::ReadFile (args.chain);
        if (chain.Failed ())
        {
            return Fail (chain.error);
        }
        status = identity.AddChainCertificate (chain.value.Data (), chain.value.Size ());
        if (status.Failed ())
        {
            return Fail (status.error);
        }
    }
    status = profile.Parse (profile_file.value.Data (), profile_file.value.Size ());
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    status = package.Load (input.value.Data (), input.value.Size ());
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    sign::StripUnsupported (&package);
    bundles = sign::ListBundles (package);
    if (bundles.Failed ())
    {
        return Fail (bundles.error);
    }
    original_app_id = bundles.value.Last ().bundle_id.View ();
    app_id          = args.bundle_id.Empty () ? original_app_id : args.bundle_id;
    for (i = 0; i < bundles.value.Size (); i++)
    {
        if (bundles.value[i].kind != sign::BundleKind::App && bundles.value[i].kind != sign::BundleKind::Extension)
        {
            continue;
        }
        plan.path          = bundles.value[i].path.Clone ();
        plan.new_bundle_id = bundles.value[i].kind == sign::BundleKind::App ? rt::String::From (app_id) : ExtensionBundleId (original_app_id, app_id, bundles.value[i].bundle_id.View ());
        plan.profile       = &profile;
        plan.entitlements  = profile.Entitlements () != nullptr ? profile.Entitlements ()->Clone () : fmt::Plist::MakeDict ();
        // One profile is used for everything here, so the identifier is adjusted per bundle.
        application_identifier = rt::String::Format ("%s.%s", identity.team_id.CStr (), plan.new_bundle_id.CStr ());
        plan.entitlements.Set ("application-identifier", fmt::Plist::MakeString (application_identifier.View ()));
        plans.Push (rt::Move (plan));
    }
    status = sign::SignPackage (&package, identity, plans, PrintSignProgress, nullptr);
    fputc ('\n', stderr);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    output = package.Save (true);
    status = rt::WriteFileAtomic (args.operands[1], output.Data (), output.Size (), 0644);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("signed as %.*s (%zu bytes)\n", (int) app_id.size, app_id.data, output.Size ());
    return 0;
}

// Reads a line from the terminal; echo off for secrets.
static bool
ReadLine (const char * prompt, bool secret, rt::String * out)
{
    char    buffer[512];
    termios original;
    termios quiet;
    bool    restore;
    usize   length;

    fputs (prompt, stderr);
    fflush (stderr);
    restore = false;
    if (secret && isatty (STDIN_FILENO) && tcgetattr (STDIN_FILENO, &original) == 0)
    {
        quiet = original;
        quiet.c_lflag &= ~(tcflag_t) ECHO;
        tcsetattr (STDIN_FILENO, TCSAFLUSH, &quiet);
        restore = true;
    }
    if (fgets (buffer, sizeof (buffer), stdin) == nullptr)
    {
        buffer[0] = '\0';
    }
    if (restore)
    {
        tcsetattr (STDIN_FILENO, TCSAFLUSH, &original);
        fputc ('\n', stderr);
    }
    length = strlen (buffer);
    while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
    {
        length--;
    }
    *out = rt::String::From (rt::StrView (buffer, length));
    return !out->Empty ();
}

static bool
PromptCode (void * ctx, apple::SecondFactor kind, rt::String * code)
{
    (void) ctx;
    if (kind == apple::SecondFactor::TrustedDevice)
    {
        return ReadLine ("Enter the verification code shown on your Apple device: ", false, code);
    }
    return ReadLine ("Enter the verification code sent by SMS: ", false, code);
}

static rt::Status
LoadAnisette (apple::AnisetteProvider * provider)
{
    rt::String path;

    path = core::AnisettePath ();
    return provider->Load (path.View ());
}

static int
CommandLogin (const CliArgs & args)
{
    apple::AnisetteProvider   anisette;
    rt::String                apple_id;
    rt::String                password;
    rt::Status                status;
    rt::Result<core::Account> account;

    if (args.operand_count >= 1)
    {
        apple_id = rt::String::From (args.operands[0]);
    }
    else if (!ReadLine ("Apple ID: ", false, &apple_id))
    {
        return 2;
    }
    if (!ReadLine ("Password (not stored): ", true, &password))
    {
        return 2;
    }
    status = LoadAnisette (&anisette);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    account = core::SignIn (apple_id.View (), password.View (), &anisette, PromptCode, nullptr);
    memset (password.data, 0, password.Size ());
    if (account.Failed ())
    {
        return Fail (account.error);
    }
    printf ("signed in as %s, team %s (%s)\n", account.value.apple_id.CStr (), account.value.team_name.CStr (), account.value.team_id.CStr ());
    return 0;
}

static int
CommandAccount ()
{
    rt::Result<core::Account> account;
    rt::String                expiry;

    account = core::LoadAccount ();
    if (account.Failed ())
    {
        printf ("not signed in\n");
        return 1;
    }
    expiry = account.value.token_expiry > 0 ? rt::FormatIso8601 (account.value.token_expiry) : rt::String::From ("unknown");
    printf ("apple id   %s\nteam       %s (%s)\nsession    %s (expires %s)\n", account.value.apple_id.CStr (), account.value.team_name.CStr (), account.value.team_id.CStr (), account.value.IsUsable () ? "valid" : "expired", expiry.CStr ());
    return 0;
}

static int
CommandTeams ()
{
    rt::Result<core::Account> account;
    apple::AnisetteProvider   anisette;
    rt::Status                status;

    account = core::LoadAccount ();
    if (account.Failed () || account.value.token.Empty ())
    {
        fprintf (stderr, "error: not signed in; run: iloader-cli login\n");
        return 1;
    }
    status = LoadAnisette (&anisette);
    if (!status.Failed ())
    {
        status = core::ChooseTeam (&account.value, &anisette);
    }
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("team %s (%s)\n", account.value.team_name.CStr (), account.value.team_id.CStr ());
    return 0;
}

static void
PrintStage (void * ctx, rt::StrView stage, i32 percent)
{
    (void) ctx;
    fprintf (stderr, "[%3d%%] %.*s\n", percent, (int) stage.size, stage.data);
}

static int
CommandSideload (const CliArgs & args)
{
    rt::Result<core::Account>        account;
    apple::AnisetteProvider          anisette;
    rt::Result<device::Device>       target;
    rt::Status                       status;
    core::SideloadOptions            options;
    rt::Result<core::SideloadResult> result;
    rt::String                       expiry;

    if (args.operand_count != 1)
    {
        PrintUsage ();
        return 2;
    }
    account = core::LoadAccount ();
    if (account.Failed ())
    {
        fprintf (stderr, "error: not signed in; run: iloader-cli login\n");
        return 1;
    }
    status = LoadAnisette (&anisette);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    target = device::OpenDevice (args.udid);
    if (target.Failed ())
    {
        return Fail (target.error);
    }
    options.revoke   = args.revoke_any ? core::RevokePolicy::Any : core::RevokePolicy::OwnOnly;
    options.progress = PrintStage;
    result           = core::Sideload (account.value, &anisette, target.value, args.operands[0], options);
    if (result.Failed ())
    {
        return Fail (result.error);
    }
    expiry = rt::FormatIso8601 (result.value.expires);
    printf ("installed %s as %s; expires %s\n", result.value.name.CStr (), result.value.bundle_id.CStr (), expiry.CStr ());
    return 0;
}

static int
CommandList ()
{
    rt::Result<rt::Vec<core::SideloadedApp>> apps;
    usize                                    i;
    i64                                      now;
    i64                                      left;

    apps = core::LoadApps ();
    if (apps.Failed ())
    {
        return Fail (apps.error);
    }
    if (apps.value.Empty ())
    {
        printf ("no apps installed with iloader yet\n");
        return 0;
    }
    now = rt::UnixSeconds ();
    for (i = 0; i < apps.value.Size (); i++)
    {
        left = apps.value[i].expires - now;
        printf ("%-40s %-20s %s  %s\n", apps.value[i].bundle_id.CStr (), apps.value[i].name.CStr (), apps.value[i].udid.CStr (), left <= 0 ? "EXPIRED" : rt::String::Format ("%lldd %lldh left", (long long) (left / 86400), (long long) (left % 86400 / 3600)).CStr ());
    }
    return 0;
}

static int
CommandRefresh (const CliArgs & args)
{
    rt::Result<core::Account>  account;
    apple::AnisetteProvider    anisette;
    rt::Result<device::Device> target;
    rt::Status                 status;
    core::SideloadOptions      options;
    usize                      refreshed;

    account = core::LoadAccount ();
    if (account.Failed ())
    {
        fprintf (stderr, "error: not signed in; run: iloader-cli login\n");
        return 1;
    }
    status = LoadAnisette (&anisette);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    target = device::OpenDevice (args.udid);
    if (target.Failed ())
    {
        return Fail (target.error);
    }
    options.progress = PrintStage;
    status           = core::RefreshApps (account.value, &anisette, target.value, args.all ? 400 * 86400 : 2 * 86400, options, &refreshed);
    printf ("refreshed %zu app(s)\n", refreshed);
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    return 0;
}

static int
CommandTimer (const CliArgs & args)
{
    rt::Status status;
    rt::String cli;

    if (args.operand_count == 1 && args.operands[0].Equals ("on"))
    {
        cli    = core::SiblingExecutable ("iloader-cli");
        status = core::EnableAutoRefresh (cli.View ());
    }
    else if (args.operand_count == 1 && args.operands[0].Equals ("off"))
    {
        status = core::DisableAutoRefresh ();
    }
    else
    {
        status = rt::Status::Ok ();
    }
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    printf ("automatic refresh is %s\n", core::AutoRefreshEnabled () ? "on" : "off");
    return 0;
}

int
main (int argc, char ** argv)
{
    CliArgs    args;
    rt::Status status;

    if (!ParseArgs (argc, argv, &args))
    {
        PrintUsage ();
        return 2;
    }
    if (args.verbose)
    {
        rt::SetLogLevel (rt::LogLevel::Debug);
    }
    status = net::CryptoInit ();
    if (status.Failed ())
    {
        return Fail (status.error);
    }
    if (args.command.Equals ("devices"))
    {
        return CommandDevices ();
    }
    if (args.command.Equals ("info"))
    {
        return CommandInfo (args);
    }
    if (args.command.Equals ("apps"))
    {
        return CommandApps (args);
    }
    if (args.command.Equals ("install"))
    {
        return CommandInstall (args);
    }
    if (args.command.Equals ("uninstall"))
    {
        return CommandUninstall (args);
    }
    if (args.command.Equals ("sign"))
    {
        return CommandSign (args);
    }
    if (args.command.Equals ("anisette"))
    {
        return CommandAnisette ();
    }
    if (args.command.Equals ("login"))
    {
        return CommandLogin (args);
    }
    if (args.command.Equals ("logout"))
    {
        return core::DeleteAccount ().Failed () ? 1 : 0;
    }
    if (args.command.Equals ("account"))
    {
        return CommandAccount ();
    }
    if (args.command.Equals ("teams"))
    {
        return CommandTeams ();
    }
    if (args.command.Equals ("sideload"))
    {
        return CommandSideload (args);
    }
    if (args.command.Equals ("list"))
    {
        return CommandList ();
    }
    if (args.command.Equals ("refresh"))
    {
        return CommandRefresh (args);
    }
    if (args.command.Equals ("timer"))
    {
        return CommandTimer (args);
    }
    PrintUsage ();
    return 2;
}
