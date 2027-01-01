#pragma once

#include "core/store.h"
#include "device/usbmux.h"
#include "gui/worker.h"
#include "rt/loop.h"
#include "ui/widgets.h"

namespace gui
{

enum class Page
{
    Install,
    Apps,
    Devices,
    Account,
    Settings
};

struct Toast
{
    rt::String text;
    bool       error;
    u64        until_ms;
};

struct BrowserEntry
{
    rt::String name;
    bool       is_directory;
};

struct ConnectedDevice
{
    u32        device_id;
    DeviceInfo info;
    bool       probed;
};

struct App
{
    ui::Window                    window;
    ui::Canvas                    canvas;
    ui::Ui                        ui;
    ui::Font                      regular;
    ui::Font                      medium;
    Worker                        worker;
    rt::EventLoop                 loop;
    device::UsbmuxClient          usbmux;
    bool                          usbmux_listening;
    Page                          page;
    bool                          dark;
    rt::Vec<ConnectedDevice>      devices;
    rt::String                    selected_udid;
    rt::Result<core::Account>     account;
    rt::Vec<core::SideloadedApp>  installed;
    rt::Vec<device::InstalledApp> device_apps;
    rt::String                    device_apps_udid;
    bool                          device_apps_loading;
    rt::String                    apple_id;
    rt::String                    password;
    rt::String                    code_input;
    rt::String                    ipa_path;
    rt::String                    ipa_info;
    rt::String                    last_result;
    bool                          last_result_ok;
    bool                          revoke_any;
    rt::String                    anisette_server;
    rt::String                    saved_anisette_server;
    bool                          auto_refresh;
    rt::Vec<Toast>                toasts;
    rt::Vec<u32>                  headless_pixels;
    bool                          browser_open;
    rt::String                    browser_path;
    rt::Vec<BrowserEntry>         browser_entries;
    f32                           browser_scroll;
    f32                           apps_scroll;
    f32                           devices_scroll;
    bool                          running;

    App ();

    rt::Status Init ();
    void       Run ();

    void Frame ();
    void DrawAll ();
    // Renders one frame of page to a PNG without a compositor (for tests and screenshots).
    rt::Status RenderPng (Page which, rt::StrView path, i32 width, i32 height, f32 pixel_scale);
    rt::Status InitHeadless ();
    // Replays a UI script (click/type/key/drop/page/wait/shot lines) headlessly, writing PNGs.
    rt::Status RunScript (rt::StrView script_path, rt::StrView output_directory);
    void       HeadlessFrame (i32 width, i32 height);
    void       DrawSidebar (ui::Rect area);
    void       DrawInstall (ui::Rect area);
    void       DrawApps (ui::Rect area);
    void       DrawDevices (ui::Rect area);
    void       DrawAccount (ui::Rect area);
    void       DrawSettings (ui::Rect area);
    void       DrawBrowser ();
    void       DrawCodePrompt ();
    void       DrawToasts ();
    f32        DrawPageHeader (ui::Rect area, rt::StrView title, rt::StrView subtitle);

    void                    OnResults ();
    void                    OnUsbmuxEvent ();
    void                    StartUsbmuxListen ();
    void                    RefreshDeviceList ();
    void                    ReloadInstalled ();
    void                    Notify (rt::StrView text, bool error);
    void                    OpenBrowser ();
    void                    BrowseTo (rt::StrView path);
    void                    ChooseIpa (rt::StrView path);
    void                    LoadSettings ();
    void                    SaveSettings ();
    bool                    IsBusy ();
    const ConnectedDevice * SelectedDevice () const;
};

}        // namespace gui
