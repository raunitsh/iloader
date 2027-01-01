// iloader-cli: command-line front end. The GUI and the systemd refresh timer share the same core.

#include "device/installer.h"
#include "device/lockdown.h"
#include "device/usbmux.h"
#include "net/tls.h"
#include "rt/log.h"
#include "rt/str.h"

#include <stdio.h>
#include <string.h>

struct CliArgs
{
    rt::StrView udid;
    rt::StrView command;
    rt::StrView operands[8];
    i32         operand_count;
    bool        verbose;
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
           "  uninstall BUNDLE_ID  remove an app\n",
           stderr);
}

static bool
ParseArgs (int argc, char ** argv, CliArgs * args)
{
    i32 i;

    args->operand_count = 0;
    args->verbose       = false;
    for (i = 1; i < argc; i++)
    {
        if (strcmp (argv[i], "-v") == 0)
        {
            args->verbose = true;
        }
        else if (strcmp (argv[i], "-u") == 0 && i + 1 < argc)
        {
            i++;
            args->udid = argv[i];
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
    PrintUsage ();
    return 2;
}
