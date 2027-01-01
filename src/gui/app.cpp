#include "gui/app.h"
#include "apple/anisette.h"
#include "core/autorefresh.h"
#include "fmt/png.h"
#include "fmt/zip.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/sort.h"
#include "rt/time.h"

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace gui
{

static const f32 SidebarWidth = 228;
static const f32 Padding      = 32;
static const u64 ToastMs      = 6000;

// --- Helpers

static bool
LockedBool (Worker * worker, const bool * flag)
{
    bool value;

    pthread_mutex_lock (&worker->mutex);
    value = *flag;
    pthread_mutex_unlock (&worker->mutex);
    return value;
}

static rt::String
FormatSize (u64 bytes)
{
    if (bytes >= 1024 * 1024)
    {
        return rt::String::Format ("%.1f MB", (f64) bytes / (1024.0 * 1024.0));
    }
    return rt::String::Format ("%llu KB", (unsigned long long) (bytes / 1024));
}

static rt::String
FormatRemaining (i64 seconds)
{
    if (seconds <= 0)
    {
        return rt::String::From ("Expired");
    }
    if (seconds >= 86400)
    {
        return rt::String::Format ("%lld day%s left", (long long) (seconds / 86400), seconds / 86400 == 1 ? "" : "s");
    }
    if (seconds >= 3600)
    {
        return rt::String::Format ("%lld hour%s left", (long long) (seconds / 3600), seconds / 3600 == 1 ? "" : "s");
    }
    return rt::String::Format ("%lld min left", (long long) (seconds / 60 + 1));
}

// Friendly names for the common device identifiers; others show the raw identifier.
static rt::StrView
ProductName (rt::StrView product)
{
    if (product.StartsWith ("iPhone"))
    {
        return "iPhone";
    }
    if (product.StartsWith ("iPad"))
    {
        return "iPad";
    }
    if (product.StartsWith ("iPod"))
    {
        return "iPod touch";
    }
    return product;
}

static rt::String
SettingsPath ()
{
    return rt::JoinPath (rt::DataDir ().View (), "settings.plist");
}

// --- Event loop callbacks

static void
OnWaylandReadable (void * ctx, i32 fd, u32 events)
{
    App *      app;
    rt::Status status;

    (void) fd;
    (void) events;
    app    = (App *) ctx;
    status = app->window.Dispatch ();
    if (status.Failed ())
    {
        rt::LogError ("Wayland connection lost: %s", status.error.what);
        app->running = false;
    }
}

static void
OnWorkerWake (void * ctx, i32 fd, u32 events)
{
    App *    app;
    uint64_t count;

    (void) events;
    app = (App *) ctx;
    while (read (fd, &count, sizeof (count)) > 0)
    {
    }
    app->window.dirty = true;
}

static void
OnUsbmuxReadable (void * ctx, i32 fd, u32 events)
{
    (void) fd;
    (void) events;
    ((App *) ctx)->OnUsbmuxEvent ();
}

// --- Lifecycle

App::App () :
    window (), canvas (), ui (), regular (), medium (), worker (), loop (), usbmux (), usbmux_listening (false), page (Page::Install), dark (false), devices (), selected_udid (), account (), installed (), device_apps (), device_apps_udid (), device_apps_loading (false), apple_id (), password (), code_input (), ipa_path (), ipa_info (), last_result (), last_result_ok (false), revoke_any (false), anisette_server (), saved_anisette_server (), auto_refresh (false), toasts (), headless_pixels (), browser_open (false), browser_path (), browser_entries (), browser_scroll (0), apps_scroll (0), devices_scroll (0), running (true)
{
}

rt::Status
App::Init ()
{
    rt::Status status;
    rt::String path;

    path = ui::FindSystemFont ("regular");
    if (path.Empty ())
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "no usable TrueType font found (install Noto Sans or DejaVu Sans)"));
    }
    status = regular.Load (path.View ());
    if (status.Failed ())
    {
        return status;
    }
    path   = ui::FindSystemFont ("medium");
    status = medium.Load (path.View ());
    if (status.Failed ())
    {
        return status;
    }
    ui.regular = &regular;
    ui.medium  = &medium;
    LoadSettings ();
    ui.theme = dark ? ui::DarkTheme () : ui::LightTheme ();

    status = window.Open ("iLoader", 1000, 680);
    if (status.Failed ())
    {
        return status;
    }
    status = loop.Init ();
    if (status.Failed ())
    {
        return status;
    }
    status = worker.Start ();
    if (status.Failed ())
    {
        return status;
    }
    status = loop.WatchFd (window.wl.fd, EPOLLIN, OnWaylandReadable, this);
    if (status.Failed ())
    {
        return status;
    }
    status = loop.WatchFd (worker.wake_fd, EPOLLIN, OnWorkerWake, this);
    if (status.Failed ())
    {
        return status;
    }
    account      = core::LoadAccount ();
    auto_refresh = core::AutoRefreshEnabled ();
    ReloadInstalled ();
    StartUsbmuxListen ();
    RefreshDeviceList ();
    return rt::Status::Ok ();
}

void
App::Run ()
{
    i32 timeout;
    i32 repeat;
    u64 now;
    u64 last_minute;
    u64 last_usbmux_try;

    last_minute     = rt::MonotonicMs ();
    last_usbmux_try = last_minute;
    while (running && !window.closed)
    {
        now     = rt::MonotonicMs ();
        timeout = 1000;
        if (ui.animating)
        {
            timeout = 16;
        }
        else if (ui.wake_ms != 0)
        {
            timeout = ui.wake_ms > now ? (i32) (ui.wake_ms - now) : 0;
            if (ui.wake_ms <= now)
            {
                window.dirty = true;
            }
        }
        repeat = window.Tick (now);
        if (repeat >= 0 && repeat < timeout)
        {
            timeout = repeat;
        }
        if (window.dirty && !window.CanDraw ())
        {
            timeout = timeout < 16 ? timeout : 16;
        }
        window.Flush ();
        loop.RunOnce (timeout);
        OnResults ();
        now = rt::MonotonicMs ();
        if (now - last_minute > 5000)
        {
            // Expiry countdowns move on, and the CLI or the refresh timer may have changed the
            // saved account or app list.
            last_minute = now;
            if (!IsBusy ())
            {
                account = core::LoadAccount ();
                ReloadInstalled ();
            }
            window.dirty = true;
        }
        if (!usbmux_listening && now - last_usbmux_try > 2000)
        {
            // usbmuxd is socket-activated on many systems and only runs while a device is plugged in.
            last_usbmux_try = now;
            StartUsbmuxListen ();
            if (usbmux_listening)
            {
                RefreshDeviceList ();
            }
        }
        if (!toasts.Empty () && toasts[0].until_ms <= now)
        {
            toasts.RemoveAt (0);
            window.dirty = true;
        }
        if ((window.dirty || ui.animating || ui.redraw || !window.events.Empty ()) && window.CanDraw ())
        {
            Frame ();
        }
    }
    worker.Stop ();
}

void
App::Notify (rt::StrView text, bool error)
{
    Toast toast;

    toast.text     = rt::String::From (text);
    toast.error    = error;
    toast.until_ms = rt::MonotonicMs () + ToastMs;
    toasts.Push (rt::Move (toast));
    if (toasts.Size () > 3)
    {
        toasts.RemoveAt (0);
    }
    window.dirty = true;
}

bool
App::IsBusy ()
{
    return LockedBool (&worker, &worker.busy);
}

void
App::LoadSettings ()
{
    rt::String              path;
    rt::Result<fmt::Plist>  settings;
    apple::AnisetteProvider provider;
    rt::String              anisette_path;

    path     = SettingsPath ();
    settings = core::ReadPlistFile (path.View ());
    if (!settings.Failed ())
    {
        dark       = settings.value.GetBool ("dark", false);
        revoke_any = settings.value.GetBool ("revoke_any", false);
    }
    anisette_path = core::AnisettePath ();
    provider.Load (anisette_path.View ());
    anisette_server       = provider.server.Clone ();
    saved_anisette_server = provider.server.Clone ();
}

void
App::SaveSettings ()
{
    fmt::Plist              settings;
    rt::String              path;
    rt::String              xml;
    apple::AnisetteProvider provider;
    rt::String              anisette_path;

    settings = fmt::Plist::MakeDict ();
    settings.Set ("dark", fmt::Plist::MakeBool (dark));
    settings.Set ("revoke_any", fmt::Plist::MakeBool (revoke_any));
    path = SettingsPath ();
    xml  = fmt::WritePlistXml (settings);
    // Called from the UI thread on clicks: no fsync, so the window never waits on the disk.
    rt::MakeDirs (rt::DirName (path.View ()), 0700);
    rt::ReplaceFile (path.View (), xml.CStr (), xml.Size (), 0600);
    if (anisette_server.View ().Equals (saved_anisette_server.View ()))
    {
        return;
    }
    // A different server means provisioning this machine again with it.
    anisette_path = core::AnisettePath ();
    provider.Load (anisette_path.View ());
    provider.server = anisette_server.Clone ();
    provider.adi_pb.Clear ();
    provider.Save ();
    saved_anisette_server = anisette_server.Clone ();
}

void
App::ReloadInstalled ()
{
    rt::Result<rt::Vec<core::SideloadedApp>> apps;

    apps = core::LoadApps ();
    if (!apps.Failed ())
    {
        installed = rt::Move (apps.value);
    }
}

// --- Devices

void
App::StartUsbmuxListen ()
{
    rt::Status status;

    status = device::UsbmuxListen (&usbmux);
    if (status.Failed ())
    {
        rt::LogDebug ("usbmuxd: %s", status.error.what);
        return;
    }
    if (!loop.WatchFd (usbmux.socket.fd, EPOLLIN, OnUsbmuxReadable, this).Failed ())
    {
        usbmux_listening = true;
    }
}

void
App::RefreshDeviceList ()
{
    rt::Result<rt::Vec<device::UsbmuxDevice>> listed;
    usize                                     i;
    usize                                     j;
    bool                                      known;
    ConnectedDevice                           entry;
    Job                                       job;

    listed = device::UsbmuxListDevices ();
    if (listed.Failed ())
    {
        return;
    }
    for (i = 0; i < listed.value.Size (); i++)
    {
        known = false;
        for (j = 0; j < devices.Size (); j++)
        {
            known = known || devices[j].info.udid.View ().Equals (listed.value[i].udid.View ());
        }
        if (known)
        {
            continue;
        }
        entry.device_id       = listed.value[i].device_id;
        entry.info            = DeviceInfo ();
        entry.info.udid       = listed.value[i].udid.Clone ();
        entry.info.connection = listed.value[i].connection_type.Clone ();
        entry.probed          = false;
        devices.Push (rt::Move (entry));
        job      = Job ();
        job.type = JobType::ProbeDevice;
        job.udid = listed.value[i].udid.Clone ();
        worker.Submit (rt::Move (job));
    }
    if (selected_udid.Empty () && !devices.Empty ())
    {
        selected_udid = devices[0].info.udid.Clone ();
    }
    window.dirty = true;
}

void
App::OnUsbmuxEvent ()
{
    rt::Result<device::UsbmuxEvent> event;
    usize                           i;

    event = device::UsbmuxReadEvent (&usbmux);
    if (event.Failed ())
    {
        loop.UnwatchFd (usbmux.socket.fd);
        usbmux.socket.Close ();
        usbmux_listening = false;
        return;
    }
    if (event.value.attached)
    {
        RefreshDeviceList ();
        return;
    }
    for (i = 0; i < devices.Size (); i++)
    {
        if (devices[i].device_id == event.value.device.device_id)
        {
            if (devices[i].info.udid.View ().Equals (selected_udid.View ()))
            {
                selected_udid.Clear ();
            }
            devices.RemoveAt (i);
            break;
        }
    }
    if (selected_udid.Empty () && !devices.Empty ())
    {
        selected_udid = devices[0].info.udid.Clone ();
    }
    window.dirty = true;
}

const ConnectedDevice *
App::SelectedDevice () const
{
    usize i;

    for (i = 0; i < devices.Size (); i++)
    {
        if (devices[i].info.udid.View ().Equals (selected_udid.View ()))
        {
            return &devices[i];
        }
    }
    return nullptr;
}

void
App::OnResults ()
{
    rt::Vec<JobResult> results;
    usize              i;
    usize              j;

    worker.TakeResults (&results);
    for (i = 0; i < results.Size (); i++)
    {
        window.dirty = true;
        switch (results[i].type)
        {
            case JobType::ProbeDevice:
                for (j = 0; j < devices.Size (); j++)
                {
                    if (devices[j].info.udid.View ().Equals (results[i].udid.View ()))
                    {
                        devices[j].info            = results[i].device.Clone ();
                        devices[j].info.connection = devices[j].info.connection.Empty () ? rt::String::From ("USB") : devices[j].info.connection.Clone ();
                        devices[j].probed          = true;
                    }
                }
                break;
            case JobType::SignIn:
                if (results[i].ok)
                {
                    account = rt::Result<core::Account>::Ok (rt::Move (results[i].account));
                    password.Clear ();
                    Notify ("Signed in.", false);
                }
                else
                {
                    Notify (results[i].message.View (), true);
                    account = core::LoadAccount ();
                }
                break;
            case JobType::Sideload:
            case JobType::Refresh:
            case JobType::Uninstall:
                last_result    = results[i].message.Clone ();
                last_result_ok = results[i].ok;
                Notify (results[i].message.View (), !results[i].ok);
                ReloadInstalled ();
                account = core::LoadAccount ();
                break;
            case JobType::AutoRefresh:
                auto_refresh = core::AutoRefreshEnabled ();
                if (!results[i].ok)
                {
                    Notify (results[i].message.View (), true);
                }
                break;
            case JobType::ListDeviceApps:
                device_apps_loading = false;
                if (results[i].ok)
                {
                    device_apps      = rt::Move (results[i].apps);
                    device_apps_udid = results[i].udid.Clone ();
                }
                else
                {
                    Notify (results[i].message.View (), true);
                }
                break;
        }
    }
}

// --- IPA selection

void
App::ChooseIpa (rt::StrView path)
{
    i32                    fd;
    struct stat            info;
    void *                 mapped;
    fmt::ZipReader         reader;
    usize                  i;
    rt::StrView            name;
    rt::Result<rt::Bytes>  plist_bytes;
    rt::Result<fmt::Plist> plist;
    rt::StrView            display;

    ipa_path = rt::String::From (path);
    ipa_info = rt::String::From ("Not a readable .ipa");
    last_result.Clear ();
    fd = open (ipa_path.CStr (), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return;
    }
    if (fstat (fd, &info) != 0 || info.st_size <= 0)
    {
        close (fd);
        return;
    }
    // Only the central directory and Info.plist are touched, so mapping keeps this quick.
    mapped = mmap (nullptr, (usize) info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close (fd);
    if (mapped == MAP_FAILED)
    {
        return;
    }
    if (!reader.Open ((const u8 *) mapped, (usize) info.st_size).Failed ())
    {
        for (i = 0; i < reader.entries.Size (); i++)
        {
            name = reader.entries[i].path.View ();
            if (name.StartsWith ("Payload/") && name.EndsWith (".app/Info.plist") && name.Sub (8, name.size).FindChar ('/') == (isize) (name.size - 8 - 11))
            {
                plist_bytes = reader.Extract (reader.entries[i]);
                if (!plist_bytes.Failed ())
                {
                    plist = fmt::ParsePlist (plist_bytes.value.Data (), plist_bytes.value.Size ());
                    if (!plist.Failed ())
                    {
                        display = plist.value.GetString ("CFBundleDisplayName");
                        if (display.Empty ())
                        {
                            display = plist.value.GetString ("CFBundleName");
                        }
                        ipa_info = rt::String::Format ("%.*s %.*s  ·  %.*s  ·  %s", (int) display.size, display.data, (int) plist.value.GetString ("CFBundleShortVersionString").size, plist.value.GetString ("CFBundleShortVersionString").data, (int) plist.value.GetString ("CFBundleIdentifier").size, plist.value.GetString ("CFBundleIdentifier").data, FormatSize ((u64) info.st_size).CStr ());
                    }
                }
                break;
            }
        }
    }
    munmap (mapped, (usize) info.st_size);
    window.dirty = true;
}

struct BrowserEntryLess
{
    static bool
    Less (const BrowserEntry & a, const BrowserEntry & b)
    {
        usize i;
        char  x;
        char  y;

        if (a.is_directory != b.is_directory)
        {
            return a.is_directory;
        }
        for (i = 0; i < a.name.Size () && i < b.name.Size (); i++)
        {
            x = (char) (a.name.data[i] >= 'A' && a.name.data[i] <= 'Z' ? a.name.data[i] + 32 : a.name.data[i]);
            y = (char) (b.name.data[i] >= 'A' && b.name.data[i] <= 'Z' ? b.name.data[i] + 32 : b.name.data[i]);
            if (x != y)
            {
                return x < y;
            }
        }
        return a.name.Size () < b.name.Size ();
    }
};

void
App::BrowseTo (rt::StrView path)
{
    rt::Result<rt::Vec<rt::String>> listing;
    usize                           i;
    BrowserEntry                    entry;
    rt::String                      full;

    listing = rt::ListDirectory (path);
    if (listing.Failed ())
    {
        Notify ("That folder cannot be opened.", true);
        return;
    }
    browser_path = rt::String::From (path);
    browser_entries.Clear ();
    browser_scroll = 0;
    for (i = 0; i < listing.value.Size (); i++)
    {
        if (listing.value[i].View ().StartsWith ("."))
        {
            continue;
        }
        full               = rt::JoinPath (path, listing.value[i].View ());
        entry.is_directory = rt::IsDirectory (full.View ());
        if (!entry.is_directory && !listing.value[i].View ().EndsWith (".ipa"))
        {
            continue;
        }
        entry.name = rt::Move (listing.value[i]);
        browser_entries.Push (rt::Move (entry));
    }
    rt::Sort<BrowserEntry, BrowserEntryLess> (browser_entries.Data (), browser_entries.Size ());
}

void
App::OpenBrowser ()
{
    const char * home;
    rt::String   downloads;

    home = getenv ("HOME");
    if (browser_path.Empty ())
    {
        downloads = rt::JoinPath (home != nullptr ? home : "/", "Downloads");
        BrowseTo (rt::IsDirectory (downloads.View ()) ? downloads.View () : rt::StrView (home != nullptr ? home : "/"));
    }
    else
    {
        BrowseTo (browser_path.View ());
    }
    browser_open = true;
}

// --- Drawing

static void
DrawIcon (ui::Canvas * canvas, Page page, f32 x, f32 y, ui::Color color)
{
    switch (page)
    {
        case Page::Install:
            canvas->Line (x + 8, y + 2, x + 8, y + 11, 1.8f, color);
            canvas->Line (x + 4, y + 7.5f, x + 8, y + 11.5f, 1.8f, color);
            canvas->Line (x + 12, y + 7.5f, x + 8, y + 11.5f, 1.8f, color);
            canvas->Line (x + 2, y + 14, x + 14, y + 14, 1.8f, color);
            break;
        case Page::Apps:
            canvas->StrokeRoundedRect (ui::MakeRect (x + 1, y + 1, 6, 6), 1.5f, 1.6f, color);
            canvas->StrokeRoundedRect (ui::MakeRect (x + 9, y + 1, 6, 6), 1.5f, 1.6f, color);
            canvas->StrokeRoundedRect (ui::MakeRect (x + 1, y + 9, 6, 6), 1.5f, 1.6f, color);
            canvas->StrokeRoundedRect (ui::MakeRect (x + 9, y + 9, 6, 6), 1.5f, 1.6f, color);
            break;
        case Page::Devices:
            canvas->StrokeRoundedRect (ui::MakeRect (x + 3.5f, y, 9, 16), 2.2f, 1.6f, color);
            canvas->Line (x + 7, y + 13, x + 9, y + 13, 1.6f, color);
            break;
        case Page::Account:
            canvas->StrokeRoundedRect (ui::MakeRect (x + 4.5f, y + 0.5f, 7, 7), 3.5f, 1.6f, color);
            canvas->StrokeRoundedRect (ui::MakeRect (x + 1.5f, y + 9.5f, 13, 7), 3.5f, 1.6f, color);
            break;
        case Page::Settings:
            canvas->Line (x + 1, y + 4, x + 15, y + 4, 1.6f, color);
            canvas->Line (x + 1, y + 12, x + 15, y + 12, 1.6f, color);
            canvas->FillCircle (x + 5, y + 4, 2.4f, color);
            canvas->FillCircle (x + 11, y + 12, 2.4f, color);
            break;
    }
}

void
App::DrawSidebar (ui::Rect area)
{
    const Page              pages[]  = {Page::Install, Page::Apps, Page::Devices, Page::Account, Page::Settings};
    const char * const      labels[] = {"Install", "My Apps", "Devices", "Account", "Settings"};
    usize                   i;
    ui::Rect                row;
    bool                    selected;
    const ConnectedDevice * device;
    rt::String              text;
    f32                     y;
    ui::Color               color;

    canvas.FillRect (area, ui.theme.sidebar);
    canvas.FillRect (ui::MakeRect (area.x + area.w - 1, area.y, 1, area.h), ui.theme.border);
    canvas.FillRoundedRect (ui::MakeRect (24, 24, 30, 30), 8, ui.theme.accent);
    canvas.Line (39, 31, 39, 43, 2.2f, 0xFFFFFFFF);
    canvas.Line (34, 38, 39, 43, 2.2f, 0xFFFFFFFF);
    canvas.Line (44, 38, 39, 43, 2.2f, 0xFFFFFFFF);
    canvas.Line (33, 47, 45, 47, 2.2f, 0xFFFFFFFF);
    ui.Label (64, 22, "iLoader", 18, ui.theme.text, &medium);
    ui.Label (64, 44, "Sideloading for Linux", 12, ui.theme.muted, &regular);
    for (i = 0; i < 5; i++)
    {
        row      = ui::MakeRect (12, 84 + (f32) i * 42, area.w - 24, 38);
        selected = page == pages[i];
        if (ui.Selectable (ui::HashId (labels[i], 0x51DE), row, selected))
        {
            page = pages[i];
            if (page == Page::Apps)
            {
                ReloadInstalled ();
            }
        }
        color = selected ? ui.theme.accent : ui.theme.muted;
        DrawIcon (&canvas, pages[i], row.x + 14, row.y + 11, color);
        ui.LabelIn (ui::MakeRect (row.x + 42, row.y, row.w - 42, row.h), labels[i], 14, selected ? ui.theme.text : ui::Mix (ui.theme.text, ui.theme.muted, 0.35f), &medium, ui::Align::Left);
    }

    // Status footer: the target device and the account.
    y = area.h - 124;
    ui.Separator (16, y, area.w - 32);
    device = SelectedDevice ();
    ui.Label (20, y + 16, "DEVICE", 11, ui.theme.muted, &medium);
    if (device == nullptr)
    {
        ui.Label (20, y + 34, "No device connected", 13, ui.theme.muted, &regular);
    }
    else
    {
        text = device->probed && !device->info.name.Empty () ? device->info.name.Clone () : rt::String::From ("Connecting…");
        canvas.FillCircle (24, y + 43, 4, device->probed && device->info.problem.Empty () ? ui.theme.success : ui.theme.warning);
        ui.Label (34, y + 34, text.View (), 13, ui.theme.text, &medium);
    }
    ui.Label (20, y + 64, "ACCOUNT", 11, ui.theme.muted, &medium);
    if (!account.Failed () && account.value.IsUsable ())
    {
        canvas.FillCircle (24, y + 91, 4, ui.theme.success);
        ui.Label (34, y + 82, account.value.apple_id.View (), 13, ui.theme.text, &medium);
    }
    else
    {
        ui.Label (20, y + 82, "Not signed in", 13, ui.theme.muted, &regular);
    }
}

f32
App::DrawPageHeader (ui::Rect area, rt::StrView title, rt::StrView subtitle)
{
    ui.Label (area.x, area.y, title, 24, ui.theme.text, &medium);
    ui.Label (area.x, area.y + 36, subtitle, 13, ui.theme.muted, &regular);
    return area.y + 76;
}

static void
DrawCheck (ui::Ui * ui, f32 x, f32 y, bool ok, rt::StrView text, rt::StrView hint)
{
    if (ok)
    {
        ui->canvas->FillCircle (x + 9, y + 9, 9, ui::WithAlpha (ui->theme.success, 0.16f));
        ui->canvas->Line (x + 5, y + 9.5f, x + 8, y + 12.5f, 1.8f, ui->theme.success);
        ui->canvas->Line (x + 8, y + 12.5f, x + 13, y + 6, 1.8f, ui->theme.success);
    }
    else
    {
        ui->canvas->StrokeRoundedRect (ui::MakeRect (x, y, 18, 18), 9, 1.5f, ui->theme.muted);
    }
    ui->Label (x + 28, y, text, 14, ok ? ui->theme.text : ui->theme.muted, ui->medium);
    if (!ok && !hint.Empty ())
    {
        ui->Label (x + 28, y + 20, hint, 12, ui->theme.muted, ui->regular);
    }
}

void
App::DrawInstall (ui::Rect area)
{
    f32                     y;
    ui::Rect                zone;
    const ConnectedDevice * device;
    bool                    device_ok;
    bool                    account_ok;
    bool                    busy;
    bool                    can_install;
    rt::String              stage;
    i32                     percent;
    rt::String              label;
    Job                     job;
    ui::Rect                result_card;
    f32                     height;

    y          = DrawPageHeader (area, "Install an app", "Sign an .ipa with your Apple ID and install it on your device.");
    device     = SelectedDevice ();
    device_ok  = device != nullptr && device->probed && device->info.problem.Empty ();
    account_ok = !account.Failed () && account.value.IsUsable ();
    busy       = IsBusy ();

    zone = ui::MakeRect (area.x, y, area.w, 190);
    ui.Card (zone);
    if (ui.dropped.Size () > 0 && !busy)
    {
        ChooseIpa (ui.dropped[0].View ());
    }
    if (ipa_path.Empty ())
    {
        canvas.StrokeRoundedRect (zone.Inset (14), 8, 1.5f, ui::Mix (ui.theme.border, ui.theme.muted, 0.3f));
        ui.LabelIn (ui::MakeRect (zone.x, zone.y + 40, zone.w, 30), "Drop an .ipa file here", 17, ui.theme.text, &medium, ui::Align::Center);
        ui.LabelIn (ui::MakeRect (zone.x, zone.y + 70, zone.w, 24), "or", 13, ui.theme.muted, &regular, ui::Align::Center);
        if (ui.Button (0xB0001, ui::MakeRect (zone.x + zone.w * 0.5f - 80, zone.y + 104, 160, 38), "Choose file…", ui::ButtonStyle::Secondary, !busy))
        {
            OpenBrowser ();
        }
    }
    else
    {
        ui.Label (zone.x + 24, zone.y + 24, rt::BaseName (ipa_path.View ()), 17, ui.theme.text, &medium);
        ui.Label (zone.x + 24, zone.y + 52, ipa_info.View (), 13, ui.theme.muted, &regular);
        if (ui.Button (0xB0002, ui::MakeRect (zone.x + 24, zone.y + 128, 110, 38), "Change…", ui::ButtonStyle::Secondary, !busy))
        {
            OpenBrowser ();
        }
        can_install = device_ok && account_ok && !busy;
        label       = device_ok ? rt::String::Format ("Install on %s", device->info.name.CStr ()) : rt::String::From ("Install");
        if (ui.Button (0xB0003, ui::MakeRect (zone.x + zone.w - 244, zone.y + 128, 220, 38), label.View (), ui::ButtonStyle::Primary, can_install))
        {
            job      = Job ();
            job.type = JobType::Sideload;
            job.udid = selected_udid.Clone ();
            job.text = ipa_path.Clone ();
            job.flag = revoke_any;
            worker.Submit (rt::Move (job));
            last_result.Clear ();
        }
    }
    y = zone.y + zone.h + 24;

    pthread_mutex_lock (&worker.mutex);
    stage   = worker.stage.Clone ();
    percent = worker.percent;
    busy    = worker.busy;
    pthread_mutex_unlock (&worker.mutex);
    if (busy && !stage.Empty ())
    {
        ui.Card (ui::MakeRect (area.x, y, area.w, 86));
        ui.Spinner (area.x + 34, y + 30, 9);
        ui.Label (area.x + 56, y + 20, stage.View (), 14, ui.theme.text, &medium);
        ui.Progress (ui::MakeRect (area.x + 24, y + 56, area.w - 48, 6), percent < 0 ? -1.0f : (f32) percent / 100.0f);
        y += 110;
    }
    else if (!last_result.Empty ())
    {
        height      = 24 + ui.Paragraph (-10000, 0, area.w - 76, last_result.View (), 14, 0) + 20;
        result_card = ui::MakeRect (area.x, y, area.w, height);
        ui.Card (result_card);
        canvas.FillRoundedRect (ui::MakeRect (area.x, y, 4, height), 2, last_result_ok ? ui.theme.success : ui.theme.danger);
        ui.Paragraph (area.x + 24, y + 20, area.w - 76, last_result.View (), 14, ui.theme.text);
        y += height + 24;
    }

    ui.Label (area.x, y, "BEFORE YOU INSTALL", 11, ui.theme.muted, &medium);
    y += 26;
    DrawCheck (&ui, area.x, y, device_ok, "A device is connected and trusts this computer", "Connect your iPhone or iPad with a cable and tap Trust on it.");
    y += 48;
    DrawCheck (&ui, area.x, y, account_ok, "Signed in with an Apple ID", "Open the Account page. A free Apple ID works.");
    y += 48;
    DrawCheck (&ui, area.x, y, device != nullptr && device->info.developer_mode, "Developer Mode is on", "On the device: Settings > Privacy & Security > Developer Mode.");
}

void
App::DrawApps (ui::Rect area)
{
    f32        y;
    f32        top;
    usize      i;
    usize      count;
    ui::Rect   row;
    i64        left;
    rt::String remaining;
    ui::Color  color;
    Job        job;
    bool       busy;
    f32        content;
    ui::Rect   viewport;

    y    = DrawPageHeader (area, "My Apps", "Apps installed with iLoader expire after 7 days with a free Apple ID. Refresh them before then.");
    busy = IsBusy ();
    if (ui.Button (0xA0001, ui::MakeRect (area.x + area.w - 140, area.y + 4, 140, 36), "Refresh all", ui::ButtonStyle::Secondary, !busy && SelectedDevice () != nullptr && !installed.Empty ()))
    {
        job      = Job ();
        job.type = JobType::Refresh;
        job.udid = selected_udid.Clone ();
        job.flag = true;
        worker.Submit (rt::Move (job));
    }
    if (installed.Empty ())
    {
        ui.Card (ui::MakeRect (area.x, y, area.w, 120));
        ui.LabelIn (ui::MakeRect (area.x, y + 30, area.w, 30), "No apps yet", 16, ui.theme.text, &medium, ui::Align::Center);
        ui.LabelIn (ui::MakeRect (area.x, y + 60, area.w, 24), "Apps you install with iLoader appear here.", 13, ui.theme.muted, &regular, ui::Align::Center);
        return;
    }
    count = 0;
    for (i = 0; i < installed.Size (); i++)
    {
        count += installed[i].expires > rt::UnixSeconds () ? 1 : 0;
    }
    ui.Label (area.x, y - 20, rt::String::Format ("%zu active · free accounts allow 3 sideloaded apps at a time", count).View (), 12, ui.theme.muted, &regular);
    content  = (f32) installed.Size () * 80;
    viewport = ui::MakeRect (area.x - 4, y + 4, area.w + 8, area.h - (y - area.y) - 4);
    top      = ui.BeginScroll (0xA0002, viewport, content, &apps_scroll);
    for (i = 0; i < installed.Size (); i++)
    {
        row = ui::MakeRect (area.x, top + 4 + (f32) i * 80, area.w, 70);
        ui.Card (row);
        ui.Label (row.x + 20, row.y + 14, installed[i].name.Empty () ? installed[i].bundle_id.View () : installed[i].name.View (), 15, ui.theme.text, &medium);
        ui.Label (row.x + 20, row.y + 38, rt::String::Format ("%s  ·  %s", installed[i].bundle_id.CStr (), installed[i].version.CStr ()).View (), 12, ui.theme.muted, &regular);
        left      = installed[i].expires - rt::UnixSeconds ();
        remaining = FormatRemaining (left);
        color     = left <= 0 ? ui.theme.danger : (left < 2 * 86400 ? ui.theme.warning : ui.theme.success);
        ui.Badge (row.x + row.w - 330, row.y + 24, remaining.View (), color);
        if (ui.Button (ui::HashId (installed[i].bundle_id.View (), 0xA1), ui::MakeRect (row.x + row.w - 196, row.y + 17, 90, 36), "Refresh", ui::ButtonStyle::Secondary, !busy && rt::PathExists (installed[i].ipa_path.View ()) && SelectedDevice () != nullptr && installed[i].udid.View ().Equals (selected_udid.View ())))
        {
            job      = Job ();
            job.type = JobType::Sideload;
            job.udid = installed[i].udid.Clone ();
            job.text = installed[i].ipa_path.Clone ();
            job.flag = revoke_any;
            worker.Submit (rt::Move (job));
            page = Page::Install;
        }
        if (ui.Button (ui::HashId (installed[i].bundle_id.View (), 0xA2), ui::MakeRect (row.x + row.w - 98, row.y + 17, 82, 36), "Remove", ui::ButtonStyle::Ghost, !busy && installed[i].udid.View ().Equals (selected_udid.View ())))
        {
            job      = Job ();
            job.type = JobType::Uninstall;
            job.udid = installed[i].udid.Clone ();
            job.text = installed[i].bundle_id.Clone ();
            worker.Submit (rt::Move (job));
        }
    }
    ui.EndScroll ();
}

void
App::DrawDevices (ui::Rect area)
{
    f32        y;
    usize      i;
    ui::Rect   row;
    bool       selected;
    rt::String detail;
    Job        job;
    f32        top;
    ui::Rect   viewport;
    f32        content;

    y = DrawPageHeader (area, "Devices", "Devices connected over USB or Wi-Fi through usbmuxd.");
    if (!usbmux_listening)
    {
        ui.Card (ui::MakeRect (area.x, y, area.w, 90));
        ui.Label (area.x + 20, y + 18, "Waiting for a device", 15, ui.theme.text, &medium);
        ui.Label (area.x + 20, y + 44, "Plug in your iPhone or iPad. (usbmuxd starts when a device connects; if it doesn't, run: sudo systemctl start usbmuxd)", 13, ui.theme.muted, &regular);
        if (ui.Button (0xD0001, ui::MakeRect (area.x + area.w - 120, y + 26, 100, 36), "Retry", ui::ButtonStyle::Secondary, true))
        {
            StartUsbmuxListen ();
            RefreshDeviceList ();
        }
        return;
    }
    if (devices.Empty ())
    {
        ui.Card (ui::MakeRect (area.x, y, area.w, 110));
        ui.LabelIn (ui::MakeRect (area.x, y + 28, area.w, 28), "No devices connected", 16, ui.theme.text, &medium, ui::Align::Center);
        ui.LabelIn (ui::MakeRect (area.x, y + 58, area.w, 24), "Connect an iPhone or iPad with a cable, unlock it and tap Trust.", 13, ui.theme.muted, &regular, ui::Align::Center);
        return;
    }
    for (i = 0; i < devices.Size (); i++)
    {
        row      = ui::MakeRect (area.x, y, area.w, 84);
        selected = devices[i].info.udid.View ().Equals (selected_udid.View ());
        ui.Card (row);
        if (ui.Selectable (ui::HashId (devices[i].info.udid.View (), 0xD1), row.Inset (2), selected))
        {
            selected_udid = devices[i].info.udid.Clone ();
        }
        canvas.StrokeRoundedRect (ui::MakeRect (row.x + 22, row.y + 18, 28, 48), 6, 2, selected ? ui.theme.accent : ui.theme.muted);
        if (!devices[i].probed)
        {
            ui.Label (row.x + 70, row.y + 18, "Connecting…", 15, ui.theme.text, &medium);
            ui.Spinner (row.x + row.w - 40, row.y + 42, 8);
        }
        else if (!devices[i].info.problem.Empty ())
        {
            ui.Label (row.x + 70, row.y + 18, devices[i].info.udid.View (), 15, ui.theme.text, &medium);
            ui.Label (row.x + 70, row.y + 44, devices[i].info.problem.View (), 13, ui.theme.danger, &regular);
        }
        else
        {
            detail = rt::String::Format ("%.*s · iOS %s · %s · %s", (int) ProductName (devices[i].info.product.View ()).size, ProductName (devices[i].info.product.View ()).data, devices[i].info.version.CStr (), devices[i].info.connection.CStr (), devices[i].info.udid.CStr ());
            ui.Label (row.x + 70, row.y + 16, devices[i].info.name.View (), 15, ui.theme.text, &medium);
            ui.Label (row.x + 70, row.y + 42, detail.View (), 12, ui.theme.muted, &regular);
            ui.Badge (row.x + row.w - 170, row.y + 30, devices[i].info.developer_mode ? "Developer Mode on" : "Developer Mode off", devices[i].info.developer_mode ? ui.theme.success : ui.theme.warning);
        }
        y += 96;
    }
    if (SelectedDevice () != nullptr && SelectedDevice ()->probed)
    {
        if (ui.Button (0xD0002, ui::MakeRect (area.x, y, 200, 36), device_apps_loading ? "Loading…" : "Show installed apps", ui::ButtonStyle::Secondary, !IsBusy ()))
        {
            job                 = Job ();
            job.type            = JobType::ListDeviceApps;
            job.udid            = selected_udid.Clone ();
            device_apps_loading = true;
            worker.Submit (rt::Move (job));
        }
        y += 52;
        if (device_apps_udid.View ().Equals (selected_udid.View ()) && !device_apps.Empty ())
        {
            content  = (f32) device_apps.Size () * 30 + 8;
            viewport = ui::MakeRect (area.x, y, area.w, area.h - (y - area.y));
            top      = ui.BeginScroll (0xD0003, viewport, content, &devices_scroll);
            for (i = 0; i < device_apps.Size (); i++)
            {
                ui.Label (area.x + 4, top + (f32) i * 30, device_apps[i].name.View (), 13, ui.theme.text, &medium);
                ui.Label (area.x + 260, top + (f32) i * 30, device_apps[i].bundle_id.View (), 13, ui.theme.muted, &regular);
                if (device_apps[i].is_developer_app)
                {
                    ui.Badge (area.x + area.w - 110, top + (f32) i * 30 - 2, "sideloaded", ui.theme.accent);
                }
            }
            ui.EndScroll ();
        }
    }
}

void
App::DrawAccount (ui::Rect area)
{
    f32        y;
    ui::Rect   card;
    bool       busy;
    bool       submit;
    Job        job;
    rt::String expiry;
    bool       signing_in;
    rt::String stage;

    y    = DrawPageHeader (area, "Account", "iLoader signs apps with your Apple ID's free developer certificate.");
    busy = IsBusy ();
    if (!account.Failed () && !account.value.apple_id.Empty ())
    {
        card = ui::MakeRect (area.x, y, area.w, 170);
        ui.Card (card);
        ui.Label (card.x + 24, card.y + 22, account.value.apple_id.View (), 17, ui.theme.text, &medium);
        ui.Label (card.x + 24, card.y + 52, rt::String::Format ("Team: %s (%s)", account.value.team_name.CStr (), account.value.team_id.CStr ()).View (), 13, ui.theme.muted, &regular);
        expiry = account.value.token_expiry > 0 ? rt::FormatIso8601 (account.value.token_expiry) : rt::String::From ("unknown");
        ui.Label (card.x + 24, card.y + 74, rt::String::Format ("Session %s · expires %.10s", account.value.IsUsable () ? "active" : "expired", expiry.CStr ()).View (), 13, account.value.IsUsable () ? ui.theme.muted : ui.theme.danger, &regular);
        if (ui.Button (0xC0001, ui::MakeRect (card.x + 24, card.y + 112, 110, 36), "Sign out", ui::ButtonStyle::Secondary, !busy))
        {
            core::DeleteAccount ();
            account  = core::LoadAccount ();
            apple_id = rt::String ();
        }
        if (!account.value.IsUsable ())
        {
            apple_id = account.value.apple_id.Clone ();
            ui.Label (card.x + 150, card.y + 121, "Sign in again below to renew the session.", 13, ui.theme.muted, &regular);
        }
        else
        {
            return;
        }
        y = card.y + card.h + 24;
    }

    card = ui::MakeRect (area.x, y, fminf (area.w, 460), 300);
    ui.Card (card);
    ui.Label (card.x + 24, card.y + 22, "Sign in with your Apple ID", 16, ui.theme.text, &medium);
    ui.Label (card.x + 24, card.y + 62, "Apple ID", 12, ui.theme.muted, &medium);
    submit = ui.TextField (0xC0002, ui::MakeRect (card.x + 24, card.y + 80, card.w - 48, 38), &apple_id, "name@example.com", false);
    ui.Label (card.x + 24, card.y + 130, "Password", 12, ui.theme.muted, &medium);
    submit = ui.TextField (0xC0003, ui::MakeRect (card.x + 24, card.y + 148, card.w - 48, 38), &password, "Password", true) || submit;
    if ((ui.Button (0xC0004, ui::MakeRect (card.x + 24, card.y + 206, card.w - 48, 40), busy ? "Signing in…" : "Sign in", ui::ButtonStyle::Primary, !busy && !apple_id.Empty () && !password.Empty ()) || submit) && !busy && !apple_id.Empty () && !password.Empty ())
    {
        job        = Job ();
        job.type   = JobType::SignIn;
        job.text   = apple_id.Clone ();
        job.secret = password.Clone ();
        worker.Submit (rt::Move (job));
        password.Clear ();
        ui.focus = 0;
    }
    pthread_mutex_lock (&worker.mutex);
    signing_in = worker.busy && worker.current == JobType::SignIn;
    stage      = worker.stage.Clone ();
    pthread_mutex_unlock (&worker.mutex);
    if (signing_in)
    {
        ui.Spinner (card.x + 32, card.y + 270, 7);
        ui.Label (card.x + 48, card.y + 262, stage.Empty () ? rt::StrView ("Contacting Apple…") : stage.View (), 12, ui.theme.text, &medium);
    }
    else
    {
        ui.Label (card.x + 24, card.y + 262, "Your password goes only to Apple and is never stored.", 12, ui.theme.muted, &regular);
    }
    ui.Paragraph (card.x + card.w + 32, card.y + 24, area.w - card.w - 32, "Apple may ask for a verification code; it appears here when needed.\n\nA free Apple ID can keep 3 sideloaded apps active, each valid for 7 days. iLoader refreshes them automatically when enabled in Settings.", 13, ui.theme.muted);
}

void
App::DrawSettings (ui::Rect area)
{
    f32      y;
    ui::Rect card;
    bool     save;
    Job      job;

    y    = DrawPageHeader (area, "Settings", "");
    card = ui::MakeRect (area.x, y, area.w, 120);
    ui.Card (card);
    ui.Label (card.x + 24, card.y + 20, "Automatic refresh", 15, ui.theme.text, &medium);
    ui.Paragraph (card.x + 24, card.y + 46, card.w - 220, "Re-signs apps every 6 hours in the background (a systemd user timer) while a device is connected, so they don't expire.", 13, ui.theme.muted);
    if (ui.Button (0xE0001, ui::MakeRect (card.x + card.w - 150, card.y + 40, 126, 36), auto_refresh ? "Turn off" : "Turn on", auto_refresh ? ui::ButtonStyle::Secondary : ui::ButtonStyle::Primary, true))
    {
        job      = Job ();
        job.type = JobType::AutoRefresh;
        job.flag = !auto_refresh;
        job.text = core::SiblingExecutable ("iloader-cli");
        worker.Submit (rt::Move (job));
        auto_refresh = !auto_refresh;        // Shown right away; corrected if the job fails.
    }
    y += 136;

    card = ui::MakeRect (area.x, y, area.w, 100);
    ui.Card (card);
    ui.Label (card.x + 24, card.y + 20, "Appearance", 15, ui.theme.text, &medium);
    if (ui.Button (0xE0002, ui::MakeRect (card.x + 24, card.y + 48, 100, 34), "Light", dark ? ui::ButtonStyle::Secondary : ui::ButtonStyle::Primary, true))
    {
        dark     = false;
        ui.theme = ui::LightTheme ();
        SaveSettings ();
    }
    if (ui.Button (0xE0003, ui::MakeRect (card.x + 132, card.y + 48, 100, 34), "Dark", dark ? ui::ButtonStyle::Primary : ui::ButtonStyle::Secondary, true))
    {
        dark     = true;
        ui.theme = ui::DarkTheme ();
        SaveSettings ();
    }
    y += 116;

    card = ui::MakeRect (area.x, y, area.w, 110);
    ui.Card (card);
    ui.Label (card.x + 24, card.y + 20, "Anisette server", 15, ui.theme.text, &medium);
    ui.Label (card.x + 24, card.y + 44, "Provides the machine identity Apple's sign-in requires.", 13, ui.theme.muted, &regular);
    save = ui.TextField (0xE0004, ui::MakeRect (card.x + 24, card.y + 62, card.w - 170, 36), &anisette_server, "https://ani.sidestore.io", false);
    save = ui.Button (0xE0005, ui::MakeRect (card.x + card.w - 134, card.y + 62, 110, 36), "Save", ui::ButtonStyle::Secondary, true) || save;
    if (save)
    {
        SaveSettings ();
        Notify ("Anisette server saved.", false);
    }
    y += 126;

    card = ui::MakeRect (area.x, y, area.w, 92);
    ui.Card (card);
    ui.Label (card.x + 24, card.y + 20, "Certificates", 15, ui.theme.text, &medium);
    ui.Paragraph (card.x + 24, card.y + 46, card.w - 220, "Allow revoking development certificates made by other tools when the account has no room for a new one.", 13, ui.theme.muted);
    if (ui.Button (0xE0006, ui::MakeRect (card.x + card.w - 150, card.y + 28, 126, 36), revoke_any ? "Allowed" : "Not allowed", revoke_any ? ui::ButtonStyle::Primary : ui::ButtonStyle::Secondary, true))
    {
        revoke_any = !revoke_any;
        SaveSettings ();
    }
    y += 108;
    ui.Label (area.x, y, rt::String::Format ("Data folder: %s", rt::DataDir ().CStr ()).View (), 12, ui.theme.muted, &regular);
}

void
App::DrawBrowser ()
{
    ui::Rect     panel;
    f32          width;
    f32          height;
    f32          top;
    usize        i;
    ui::Rect     row;
    rt::String   path;
    rt::String   parent;
    const char * home;

    width  = (f32) window.width;
    height = (f32) window.height;
    canvas.FillRect (ui::MakeRect (0, 0, width, height), ui::WithAlpha (0xFF000000, 0.35f));
    panel = ui::MakeRect (width * 0.5f - 300, 60, 600, height - 120);
    ui.Card (panel);
    ui.Label (panel.x + 24, panel.y + 20, "Choose an .ipa", 17, ui.theme.text, &medium);
    ui.Label (panel.x + 24, panel.y + 48, browser_path.View (), 12, ui.theme.muted, &regular);
    if (ui.Button (0xF0001, ui::MakeRect (panel.x + 24, panel.y + 74, 70, 32), "Up", ui::ButtonStyle::Secondary, !browser_path.View ().Equals ("/")))
    {
        parent = rt::String::From (rt::DirName (browser_path.View ()));
        BrowseTo (parent.View ());
    }
    if (ui.Button (0xF0002, ui::MakeRect (panel.x + 102, panel.y + 74, 80, 32), "Home", ui::ButtonStyle::Secondary, true))
    {
        home = getenv ("HOME");
        BrowseTo (home != nullptr ? home : "/");
    }
    top = ui.BeginScroll (0xF0003, ui::MakeRect (panel.x + 12, panel.y + 118, panel.w - 24, panel.h - 180), (f32) browser_entries.Size () * 36, &browser_scroll);
    for (i = 0; i < browser_entries.Size (); i++)
    {
        row = ui::MakeRect (panel.x + 12, top + (f32) i * 36, panel.w - 30, 34);
        if (ui.Selectable (ui::HashId (browser_entries[i].name.View (), 0xF1), row, false))
        {
            path = rt::JoinPath (browser_path.View (), browser_entries[i].name.View ());
            if (browser_entries[i].is_directory)
            {
                BrowseTo (path.View ());
                ui.EndScroll ();
                return;
            }
            ChooseIpa (path.View ());
            browser_open = false;
        }
        if (browser_entries[i].is_directory)
        {
            canvas.FillRoundedRect (ui::MakeRect (row.x + 12, row.y + 11, 16, 12), 2, ui::WithAlpha (ui.theme.accent, 0.7f));
        }
        else
        {
            canvas.StrokeRoundedRect (ui::MakeRect (row.x + 14, row.y + 8, 12, 18), 2, 1.5f, ui.theme.muted);
        }
        ui.LabelIn (ui::MakeRect (row.x + 40, row.y, row.w - 40, row.h), browser_entries[i].name.View (), 14, ui.theme.text, browser_entries[i].is_directory ? &medium : &regular, ui::Align::Left);
    }
    if (browser_entries.Empty ())
    {
        ui.LabelIn (ui::MakeRect (panel.x, top + 20, panel.w, 24), "No folders or .ipa files here", 13, ui.theme.muted, &regular, ui::Align::Center);
    }
    ui.EndScroll ();
    if (ui.Button (0xF0004, ui::MakeRect (panel.x + panel.w - 124, panel.y + panel.h - 52, 100, 36), "Cancel", ui::ButtonStyle::Secondary, true))
    {
        browser_open = false;
    }
}

void
App::DrawCodePrompt ()
{
    ui::Rect            panel;
    f32                 width;
    f32                 height;
    apple::SecondFactor kind;
    bool                submit;

    pthread_mutex_lock (&worker.mutex);
    kind = worker.code_kind;
    pthread_mutex_unlock (&worker.mutex);
    width  = (f32) window.width;
    height = (f32) window.height;
    canvas.FillRect (ui::MakeRect (0, 0, width, height), ui::WithAlpha (0xFF000000, 0.35f));
    panel = ui::MakeRect (width * 0.5f - 210, height * 0.5f - 130, 420, 250);
    ui.Card (panel);
    ui.Label (panel.x + 24, panel.y + 22, "Two-factor verification", 17, ui.theme.text, &medium);
    ui.Paragraph (panel.x + 24, panel.y + 54, panel.w - 48, kind == apple::SecondFactor::TrustedDevice ? "Enter the 6-digit code shown on your other Apple devices." : "Enter the 6-digit code sent to your phone.", 13, ui.theme.muted);
    if (ui.focus == 0)
    {
        ui.focus = 0xC0DE;
    }
    submit = ui.TextField (0xC0DE, ui::MakeRect (panel.x + 24, panel.y + 112, panel.w - 48, 42), &code_input, "123456", false);
    if (ui.Button (0xC0DF, ui::MakeRect (panel.x + 24, panel.y + 180, 120, 38), "Cancel", ui::ButtonStyle::Secondary, true))
    {
        worker.AnswerCode ("", true);
        code_input.Clear ();
    }
    if ((ui.Button (0xC0E0, ui::MakeRect (panel.x + panel.w - 144, panel.y + 180, 120, 38), "Verify", ui::ButtonStyle::Primary, code_input.Size () >= 6) || submit) && code_input.Size () >= 6)
    {
        worker.AnswerCode (code_input.View (), false);
        code_input.Clear ();
        ui.focus = 0;
    }
}

void
App::DrawToasts ()
{
    usize    i;
    f32      y;
    f32      width;
    f32      text_width;
    ui::Rect box;

    y = (f32) window.height - 24;
    for (i = toasts.Size (); i > 0; i--)
    {
        text_width = fminf (MeasureText (&regular, toasts[i - 1].text.View (), 13, canvas.scale), 520);
        width      = text_width + 48;
        box        = ui::MakeRect ((f32) window.width - width - 24, y - 48, width, 44);
        canvas.FillRoundedRect (box, 10, toasts[i - 1].error ? ui::Mix (ui.theme.danger, 0xFF000000, 0.15f) : 0xF0202328);
        canvas.PushClip (box.Inset (12, 0));
        ui.LabelIn (box.Inset (24, 0), toasts[i - 1].text.View (), 13, 0xFFFFFFFF, &regular, ui::Align::Left);
        canvas.PopClip ();
        y -= 54;
    }
}

void
App::DrawAll ()
{
    ui::Rect content;
    bool     need_code;
    f32      saved_x;
    f32      saved_y;
    bool     saved_pressed;
    bool     saved_released;
    bool     modal;
    usize    i;

    need_code = LockedBool (&worker, &worker.need_code);
    modal     = browser_open || need_code;
    if (need_code && ui.focus != 0xC0DE)
    {
        // Keystrokes belong to the verification code field while the dialog is up.
        ui.focus = 0xC0DE;
    }
    for (i = 0; i < ui.keys.Size (); i++)
    {
        if (ui.keys[i].key == ui::Key::Escape && browser_open)
        {
            browser_open = false;
        }
    }
    // A modal dialog takes all input; the page underneath is drawn inert.
    saved_x        = ui.mouse_x;
    saved_y        = ui.mouse_y;
    saved_pressed  = ui.mouse_pressed;
    saved_released = ui.mouse_released;
    if (modal)
    {
        ui.mouse_x        = -1;
        ui.mouse_y        = -1;
        ui.mouse_pressed  = false;
        ui.mouse_released = false;
    }
    DrawSidebar (ui::MakeRect (0, 0, SidebarWidth, (f32) window.height));
    content = ui::MakeRect (SidebarWidth + Padding, Padding, (f32) window.width - SidebarWidth - Padding * 2, (f32) window.height - Padding * 2);
    switch (page)
    {
        case Page::Install:
            DrawInstall (content);
            break;
        case Page::Apps:
            DrawApps (content);
            break;
        case Page::Devices:
            DrawDevices (content);
            break;
        case Page::Account:
            DrawAccount (content);
            break;
        case Page::Settings:
            DrawSettings (content);
            break;
    }
    ui.mouse_x        = saved_x;
    ui.mouse_y        = saved_y;
    ui.mouse_pressed  = saved_pressed;
    ui.mouse_released = saved_released;
    if (need_code)
    {
        DrawCodePrompt ();
    }
    else if (browser_open)
    {
        DrawBrowser ();
    }
    DrawToasts ();
}

void
App::Frame ()
{
    u64 started;
    u64 elapsed;
    u64 cleared;
    u64 drawn;

    if (!window.BeginFrame (&canvas))
    {
        return;
    }
    started = rt::MonotonicMs ();
    ui.BeginFrame (&canvas, &window, started);
    cleared = rt::MonotonicMs ();
    DrawAll ();
    drawn = rt::MonotonicMs ();
    ui.EndFrame ();
    window.EndFrame ();
    elapsed = rt::MonotonicMs () - started;
    if (elapsed > 12)
    {
        rt::LogDebug ("slow frame: %llu ms on page %d%s (clear %llu, draw %llu, submit %llu; %dx%d at scale %.2f)", (unsigned long long) elapsed, (int) page, browser_open ? " + file browser" : "", (unsigned long long) (cleared - started), (unsigned long long) (drawn - cleared), (unsigned long long) (started + elapsed - drawn), canvas.width, canvas.height, (f64) canvas.scale);
    }
}

rt::Status
App::InitHeadless ()
{
    rt::Status status;
    rt::String path;

    path   = ui::FindSystemFont ("regular");
    status = regular.Load (path.View ());
    if (status.Failed ())
    {
        return status;
    }
    path   = ui::FindSystemFont ("medium");
    status = medium.Load (path.View ());
    if (status.Failed ())
    {
        return status;
    }
    ui.regular = &regular;
    ui.medium  = &medium;
    LoadSettings ();
    ui.theme = dark ? ui::DarkTheme () : ui::LightTheme ();
    account  = core::LoadAccount ();
    status   = worker.Start ();
    if (status.Failed ())
    {
        return status;
    }
    ReloadInstalled ();
    RefreshDeviceList ();
    return rt::Status::Ok ();
}

void
App::HeadlessFrame (i32 width, i32 height)
{
    OnResults ();
    window.width  = width;
    window.height = height;
    headless_pixels.Resize ((usize) (width * height));
    canvas.Begin (headless_pixels.Data (), width, height, 1.0f);
    ui.BeginFrame (&canvas, &window, rt::MonotonicMs ());
    DrawAll ();
    ui.EndFrame ();
}

static ui::InputEvent
ScriptEvent (ui::EventType type, f32 x, f32 y)
{
    ui::InputEvent event;

    event.type      = type;
    event.x         = x;
    event.y         = y;
    event.scroll    = 0;
    event.key       = ui::Key::None;
    event.codepoint = 0;
    event.ctrl      = false;
    event.shift     = false;
    return event;
}

static ui::Key
ScriptKey (rt::StrView name)
{
    if (name.Equals ("enter"))
    {
        return ui::Key::Enter;
    }
    if (name.Equals ("tab"))
    {
        return ui::Key::Tab;
    }
    if (name.Equals ("backspace"))
    {
        return ui::Key::Backspace;
    }
    if (name.Equals ("escape"))
    {
        return ui::Key::Escape;
    }
    if (name.Equals ("left"))
    {
        return ui::Key::Left;
    }
    if (name.Equals ("right"))
    {
        return ui::Key::Right;
    }
    return ui::Key::None;
}

rt::Status
App::RunScript (rt::StrView script_path, rt::StrView output_directory)
{
    rt::Result<rt::Bytes> script;
    rt::StrView           rest;
    rt::StrView           line;
    isize                 newline;
    rt::StrView           command;
    rt::StrView           argument;
    isize                 space;
    f32                   x;
    f32                   y;
    ui::InputEvent        event;
    rt::String            text;
    usize                 i;
    rt::String            path;
    rt::Vec<u32>          pixels;
    rt::Bytes             png;
    rt::Status            status;
    i32                   frames;
    u64                   started;
    u64                   total;

    script = rt::ReadFile (script_path);
    if (script.Failed ())
    {
        return rt::Status::Fail (script.error);
    }
    HeadlessFrame (1000, 680);
    rest = rt::BytesView (script.value);
    while (!rest.Empty ())
    {
        newline = rest.FindChar ('\n');
        line    = newline >= 0 ? rest.Sub (0, (usize) newline) : rest;
        rest    = newline >= 0 ? rest.Sub ((usize) newline + 1, rest.size) : rt::StrView ();
        if (line.Empty () || line.StartsWith ("#"))
        {
            continue;
        }
        space    = line.FindChar (' ');
        command  = space >= 0 ? line.Sub (0, (usize) space) : line;
        argument = space >= 0 ? line.Sub ((usize) space + 1, line.size) : rt::StrView ();
        text     = rt::String::From (argument);
        x        = (f32) atof (text.CStr ());
        y        = (f32) atof (argument.FindChar (' ') >= 0 ? text.CStr () + argument.FindChar (' ') + 1 : "0");
        if (command.Equals ("click"))
        {
            window.events.Push (ScriptEvent (ui::EventType::PointerMove, x, y));
            window.events.Push (ScriptEvent (ui::EventType::PointerDown, x, y));
            HeadlessFrame (1000, 680);
            window.events.Push (ScriptEvent (ui::EventType::PointerUp, x, y));
        }
        else if (command.Equals ("move"))
        {
            window.events.Push (ScriptEvent (ui::EventType::PointerMove, x, y));
        }
        else if (command.Equals ("type"))
        {
            i = 0;
            while (i < argument.size)
            {
                event           = ScriptEvent (ui::EventType::KeyDown, 0, 0);
                event.key       = ui::Key::Character;
                event.codepoint = ui::NextCodepoint (argument, &i);
                window.events.Push (rt::Move (event));
            }
        }
        else if (command.Equals ("key"))
        {
            event     = ScriptEvent (ui::EventType::KeyDown, 0, 0);
            event.key = ScriptKey (argument);
            window.events.Push (rt::Move (event));
        }
        else if (command.Equals ("drop"))
        {
            event      = ScriptEvent (ui::EventType::DropFiles, 500, 200);
            event.text = rt::String::From (argument);
            window.events.Push (rt::Move (event));
        }
        else if (command.Equals ("wait"))
        {
            // Lets background jobs finish, drawing frames meanwhile.
            for (frames = 0; frames < (i32) x / 50; frames++)
            {
                usleep (50000);
                HeadlessFrame (1000, 680);
            }
        }
        else if (command.Equals ("bench"))
        {
            // Draws the current page x times and reports the average frame time.
            started = rt::MonotonicMs ();
            for (frames = 0; frames < (i32) x; frames++)
            {
                HeadlessFrame (1000, 680);
            }
            rt::LogInfo ("bench: %.2f ms per frame over %d frames", (f64) (rt::MonotonicMs () - started) / (f64) (x > 0 ? x : 1), (i32) x);
        }
        else if (command.Equals ("benchidle"))
        {
            // Like bench, but idle 100 ms between frames, as the live app is between inputs.
            total = 0;
            for (frames = 0; frames < (i32) x; frames++)
            {
                usleep (100000);
                started = rt::MonotonicMs ();
                HeadlessFrame (1000, 680);
                total += rt::MonotonicMs () - started;
            }
            rt::LogInfo ("benchidle: %.2f ms per frame over %d frames", (f64) total / (f64) (x > 0 ? x : 1), (i32) x);
        }
        else if (command.Equals ("shot"))
        {
            HeadlessFrame (1000, 680);
            path   = rt::String::Format ("%.*s/%.*s.png", (int) output_directory.size, output_directory.data, (int) argument.size, argument.data);
            png    = fmt::WritePng (headless_pixels.Data (), 1000, 680);
            status = rt::WriteFile (path.View (), png.Data (), png.Size ());
            if (status.Failed ())
            {
                return status;
            }
            continue;
        }
        HeadlessFrame (1000, 680);
    }
    return rt::Status::Ok ();
}

rt::Status
App::RenderPng (Page which, rt::StrView path, i32 width, i32 height, f32 pixel_scale)
{
    rt::Vec<u32> pixels;
    i32          pixel_width;
    i32          pixel_height;
    rt::Bytes    png;

    page          = which;
    window.width  = width;
    window.height = height;
    pixel_width   = (i32) ((f32) width * pixel_scale);
    pixel_height  = (i32) ((f32) height * pixel_scale);
    pixels.Resize ((usize) (pixel_width * pixel_height));
    canvas.Begin (pixels.Data (), pixel_width, pixel_height, pixel_scale);
    ui.BeginFrame (&canvas, &window, 0);
    DrawAll ();
    ui.EndFrame ();
    png = fmt::WritePng (pixels.Data (), pixel_width, pixel_height);
    return rt::WriteFile (path, png.Data (), png.Size ());
}

}        // namespace gui
