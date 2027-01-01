#include "ui/window.h"
#include "rt/file.h"
#include "rt/log.h"
#include "rt/time.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

namespace ui
{

// Request opcodes used below (see the Wayland, xdg-shell and staging protocol XML).
static const u16 DisplaySync             = 0;
static const u16 DisplayGetRegistry      = 1;
static const u16 RegistryBind            = 0;
static const u16 CompositorCreateSurface = 0;
static const u16 SurfaceAttach           = 1;
static const u16 SurfaceFrame            = 3;
static const u16 SurfaceCommit           = 6;
static const u16 SurfaceSetBufferScale   = 8;
static const u16 SurfaceDamageBuffer     = 9;
static const u16 ShmCreatePool           = 0;
static const u16 PoolCreateBuffer        = 0;
static const u16 PoolDestroy             = 1;
static const u16 BufferDestroy           = 0;
static const u16 SeatGetPointer          = 0;
static const u16 SeatGetKeyboard         = 1;
static const u16 WmBasePong              = 3;
static const u16 WmBaseGetXdgSurface     = 2;
static const u16 XdgSurfaceGetToplevel   = 1;
static const u16 XdgSurfaceAckConfigure  = 4;
static const u16 ToplevelSetTitle        = 2;
static const u16 ToplevelSetAppId        = 3;
static const u16 ToplevelMove            = 5;
static const u16 ToplevelSetMinSize      = 8;
static const u16 DecorationManagerGet    = 1;
static const u16 DecorationSetMode       = 1;
static const u16 CursorManagerGetPointer = 1;
static const u16 CursorDeviceSetShape    = 1;
static const u16 DataManagerGetDevice    = 1;
static const u16 OfferAccept             = 0;
static const u16 OfferReceive            = 1;
static const u16 OfferDestroy            = 2;
static const u16 OfferFinish             = 3;
static const u16 OfferSetActions         = 4;
static const u16 FractionalGet           = 1;
static const u16 ViewporterGet           = 1;
static const u16 ViewportSetDestination  = 2;

static const u32 ShmFormatArgb8888 = 0;
static const u32 DndActionCopy     = 1;
static const u32 EvdevButtonLeft   = 0x110;
static const u32 SeatHasPointer    = 1;
static const u32 SeatHasKeyboard   = 2;
static const u32 ModShift          = 1;
static const u32 ModLock           = 2;
static const u32 ModControl        = 4;

Window::Window () :
    wl (), registry (0), compositor (0), shm (0), wm_base (0), seat (0), decoration_manager (0), cursor_shape_manager (0), data_device_manager (0), fractional_manager (0), viewporter (0), outputs (), output_scales (), surface (0), xdg_surface (0), toplevel (0), decoration (0), fractional (0), viewport (0), pointer (0), keyboard (0), data_device (0), cursor_device (0), frame_callback (0), sync_callback (0), current (nullptr), back (), width (0), height (0), pending_width (0), pending_height (0), scale (1.0f), integer_scale (1), configured (false), closed (false), dirty (true), synced (false), pointer_serial (0), input_serial (0), pointer_x (0), pointer_y (0), cursor (CursorShape::Default), keymap (), shift (false), ctrl (false), caps_lock (false), repeat_rate (25), repeat_delay (500), repeat_key (0), repeat_next_ms (0), events (), drag_offer (0), drag_offer_has_uris (false), selection_offer (0), offers (), offer_kinds (), drop_serial (0)
{
    memset (buffers, 0, sizeof (buffers));
}

rt::Status
Window::Open (rt::StrView title, i32 initial_width, i32 initial_height)
{
    rt::Status  status;
    WireMessage get_registry (1, DisplayGetRegistry);
    WireMessage sync (1, DisplaySync);
    WireMessage set_title (0, 0);
    WireMessage set_app_id (0, 0);
    WireMessage min_size (0, 0);
    u64         deadline;

    keymap.LoadUsFallback ();
    width  = initial_width;
    height = initial_height;
    status = wl.Connect ();
    if (status.Failed ())
    {
        return status;
    }
    registry = wl.NewId ();
    get_registry.Uint (registry);
    wl.Send (&get_registry);
    sync_callback = wl.NewId ();
    sync.Uint (sync_callback);
    wl.Send (&sync);
    status = wl.Flush ();
    // Wait for the registry round trip so the globals are bound before the surface is made.
    deadline = rt::MonotonicMs () + 3000;
    while (!synced && !status.Failed () && rt::MonotonicMs () < deadline)
    {
        status = Dispatch ();
        if (status.Failed ())
        {
            return status;
        }
        if (!synced)
        {
            usleep (2000);
        }
    }
    if (compositor == 0 || shm == 0 || wm_base == 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "the compositor lacks wl_compositor, wl_shm or xdg_wm_base"));
    }
    CreateSurface ();
    set_title = WireMessage (toplevel, ToplevelSetTitle);
    set_title.String (title);
    wl.Send (&set_title);
    set_app_id = WireMessage (toplevel, ToplevelSetAppId);
    set_app_id.String ("dev.iloader.iLoader");
    wl.Send (&set_app_id);
    min_size = WireMessage (toplevel, ToplevelSetMinSize);
    min_size.Int (720);
    min_size.Int (480);
    wl.Send (&min_size);
    return Flush ();
}

void
Window::Bind (u32 name, rt::StrView interface, u32 version)
{
    WireMessage bind (registry, RegistryBind);
    u32         id;
    u32         wanted;

    wanted = 0;
    if (interface.Equals ("wl_compositor"))
    {
        wanted = 4;
    }
    else if (interface.Equals ("wl_shm") || interface.Equals ("wp_viewporter") || interface.Equals ("wp_fractional_scale_manager_v1") || interface.Equals ("zxdg_decoration_manager_v1") || interface.Equals ("wp_cursor_shape_manager_v1"))
    {
        wanted = 1;
    }
    else if (interface.Equals ("wl_seat"))
    {
        wanted = 5;
    }
    else if (interface.Equals ("xdg_wm_base"))
    {
        wanted = 2;
    }
    else if (interface.Equals ("wl_data_device_manager"))
    {
        wanted = 3;
    }
    else if (interface.Equals ("wl_output"))
    {
        wanted = 2;
    }
    if (wanted == 0)
    {
        return;
    }
    if (version < wanted)
    {
        wanted = version;
    }
    id = wl.NewId ();
    bind.Uint (name);
    bind.String (interface);
    bind.Uint (wanted);
    bind.Uint (id);
    wl.Send (&bind);
    if (interface.Equals ("wl_compositor"))
    {
        compositor = id;
    }
    else if (interface.Equals ("wl_shm"))
    {
        shm = id;
    }
    else if (interface.Equals ("wl_seat"))
    {
        seat = id;
    }
    else if (interface.Equals ("xdg_wm_base"))
    {
        wm_base = id;
    }
    else if (interface.Equals ("zxdg_decoration_manager_v1"))
    {
        decoration_manager = id;
    }
    else if (interface.Equals ("wp_cursor_shape_manager_v1"))
    {
        cursor_shape_manager = id;
    }
    else if (interface.Equals ("wl_data_device_manager"))
    {
        data_device_manager = id;
    }
    else if (interface.Equals ("wp_fractional_scale_manager_v1"))
    {
        fractional_manager = id;
    }
    else if (interface.Equals ("wp_viewporter"))
    {
        viewporter = id;
    }
    else if (interface.Equals ("wl_output"))
    {
        outputs.Push (id);
        output_scales.Push (1);
    }
}

void
Window::CreateSurface ()
{
    WireMessage create (compositor, CompositorCreateSurface);
    WireMessage get_xdg (0, 0);
    WireMessage get_toplevel (0, 0);
    WireMessage get_decoration (0, 0);
    WireMessage set_mode (0, 0);
    WireMessage get_fractional (0, 0);
    WireMessage get_viewport (0, 0);
    WireMessage commit (0, 0);
    WireMessage get_device (0, 0);

    surface = wl.NewId ();
    create.Uint (surface);
    wl.Send (&create);
    xdg_surface = wl.NewId ();
    get_xdg     = WireMessage (wm_base, WmBaseGetXdgSurface);
    get_xdg.Uint (xdg_surface);
    get_xdg.Uint (surface);
    wl.Send (&get_xdg);
    toplevel     = wl.NewId ();
    get_toplevel = WireMessage (xdg_surface, XdgSurfaceGetToplevel);
    get_toplevel.Uint (toplevel);
    wl.Send (&get_toplevel);
    if (decoration_manager != 0)
    {
        // Server-side decorations (title bar, resize borders) where the compositor offers them.
        decoration     = wl.NewId ();
        get_decoration = WireMessage (decoration_manager, DecorationManagerGet);
        get_decoration.Uint (decoration);
        get_decoration.Uint (toplevel);
        wl.Send (&get_decoration);
        set_mode = WireMessage (decoration, DecorationSetMode);
        set_mode.Uint (2);
        wl.Send (&set_mode);
    }
    if (fractional_manager != 0 && viewporter != 0)
    {
        fractional     = wl.NewId ();
        get_fractional = WireMessage (fractional_manager, FractionalGet);
        get_fractional.Uint (fractional);
        get_fractional.Uint (surface);
        wl.Send (&get_fractional);
        viewport     = wl.NewId ();
        get_viewport = WireMessage (viewporter, ViewporterGet);
        get_viewport.Uint (viewport);
        get_viewport.Uint (surface);
        wl.Send (&get_viewport);
    }
    if (data_device_manager != 0 && seat != 0)
    {
        data_device = wl.NewId ();
        get_device  = WireMessage (data_device_manager, DataManagerGetDevice);
        get_device.Uint (data_device);
        get_device.Uint (seat);
        wl.Send (&get_device);
    }
    // The first commit without a buffer asks the compositor for the initial configure.
    commit = WireMessage (surface, SurfaceCommit);
    wl.Send (&commit);
}

rt::Status
Window::Flush ()
{
    return wl.Flush ();
}

rt::Status
Window::Dispatch ()
{
    rt::Status status;
    u32        object;
    u16        opcode;
    WireReader args;

    status = wl.Read ();
    if (status.Failed ())
    {
        return status;
    }
    while (wl.Next (&object, &opcode, &args))
    {
        HandleEvent (object, opcode, &args);
    }
    return wl.Flush ();
}

u8 *
Window::OfferKind (u32 offer)
{
    usize i;

    for (i = 0; i < offers.Size (); i++)
    {
        if (offers[i] == offer)
        {
            return &offer_kinds[i];
        }
    }
    return nullptr;
}

static void
DestroyOffer (WaylandConnection * wl, u32 offer)
{
    WireMessage destroy (offer, OfferDestroy);

    wl->Send (&destroy);
}

void
Window::UpdateScale ()
{
    WireMessage set_scale (0, 0);

    // With fractional scaling the buffer is sized explicitly and mapped through the viewport.
    if (viewport != 0)
    {
        return;
    }
    set_scale = WireMessage (surface, SurfaceSetBufferScale);
    set_scale.Int (integer_scale);
    wl.Send (&set_scale);
    scale = (f32) integer_scale;
    dirty = true;
}

void
Window::PushKey (u32 evdev_key)
{
    InputEvent event;
    Key        key;
    u32        codepoint;

    keymap.Translate (evdev_key, shift, caps_lock, &key, &codepoint);
    if (key == Key::None)
    {
        return;
    }
    event.type      = EventType::KeyDown;
    event.x         = 0;
    event.y         = 0;
    event.scroll    = 0;
    event.key       = key;
    event.codepoint = codepoint;
    event.ctrl      = ctrl;
    event.shift     = shift;
    events.Push (rt::Move (event));
    dirty = true;
}

static i32
HexDigit (char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if ((c | 32) >= 'a' && (c | 32) <= 'f')
    {
        return (c | 32) - 'a' + 10;
    }
    return -1;
}

// "file:///path%20name\r\n..." -> "/path name\n..." (other schemes are dropped).
static rt::String
FilePathsFromUriList (rt::StrView list)
{
    rt::String  paths;
    rt::StrView line;
    isize       newline;
    usize       i;
    isize       slash;

    while (!list.Empty ())
    {
        newline = list.FindChar ('\n');
        line    = newline >= 0 ? list.Sub (0, (usize) newline) : list;
        list    = newline >= 0 ? list.Sub ((usize) newline + 1, list.size) : rt::StrView ();
        if (line.EndsWith ("\r"))
        {
            line.size--;
        }
        if (!line.StartsWith ("file://"))
        {
            continue;
        }
        line  = line.Sub (7, line.size);
        slash = line.FindChar ('/');
        if (slash < 0)
        {
            continue;
        }
        line = line.Sub ((usize) slash, line.size);        // Skip an optional host name.
        for (i = 0; i < line.size; i++)
        {
            if (line.data[i] == '%' && i + 2 < line.size && HexDigit (line.data[i + 1]) >= 0 && HexDigit (line.data[i + 2]) >= 0)
            {
                paths.AppendChar ((char) (HexDigit (line.data[i + 1]) * 16 + HexDigit (line.data[i + 2])));
                i += 2;
            }
            else
            {
                paths.AppendChar (line.data[i]);
            }
        }
        paths.AppendChar ('\n');
    }
    return paths;
}

static InputEvent
PointerEvent (EventType type, f32 x, f32 y)
{
    InputEvent event;

    event.type      = type;
    event.x         = x;
    event.y         = y;
    event.scroll    = 0;
    event.key       = Key::None;
    event.codepoint = 0;
    event.ctrl      = false;
    event.shift     = false;
    return event;
}

void
Window::HandleEvent (u32 object, u16 opcode, WireReader * args)
{
    u32         name;
    rt::StrView interface;
    u32         version;
    u32         serial;
    WireMessage reply (0, 0);
    i32         w;
    i32         h;
    u32         caps;
    u32         id;
    i32         fd;
    u32         size;
    void *      mapped;
    u32         mods;
    u32         state;
    u32         key;
    usize       i;
    u8 *        kind;
    rt::StrView mime;
    InputEvent  event;
    rt::String  uris;
    u32         code;
    rt::String  paths;

    if (object == 1)
    {
        if (opcode == 0)
        {
            id   = args->Uint ();
            code = args->Uint ();
            rt::LogError ("Wayland protocol error on object %u (code %u): %.*s", id, code, (int) args->String ().size, args->String ().data);
            closed = true;
        }
        return;
    }
    if (object == registry)
    {
        if (opcode == 0)
        {
            name      = args->Uint ();
            interface = args->String ();
            version   = args->Uint ();
            Bind (name, interface, version);
        }
        return;
    }
    if (object == sync_callback && opcode == 0)
    {
        synced = true;
        return;
    }
    if (object == frame_callback && opcode == 0)
    {
        frame_callback = 0;
        return;
    }
    if (object == wm_base && opcode == 0)
    {
        reply = WireMessage (wm_base, WmBasePong);
        reply.Uint (args->Uint ());
        wl.Send (&reply);
        return;
    }
    if (object == xdg_surface && opcode == 0)
    {
        serial = args->Uint ();
        reply  = WireMessage (xdg_surface, XdgSurfaceAckConfigure);
        reply.Uint (serial);
        wl.Send (&reply);
        if (pending_width > 0 && pending_height > 0)
        {
            width  = pending_width;
            height = pending_height;
        }
        configured = true;
        dirty      = true;
        return;
    }
    if (object == toplevel)
    {
        if (opcode == 0)
        {
            w              = args->Int ();
            h              = args->Int ();
            pending_width  = w;
            pending_height = h;
        }
        else if (opcode == 1)
        {
            closed = true;
        }
        return;
    }
    if (object == fractional && opcode == 0)
    {
        scale = (f32) args->Uint () / 120.0f;
        dirty = true;
        return;
    }
    for (i = 0; i < outputs.Size (); i++)
    {
        if (object == outputs[i])
        {
            if (opcode == 3)
            {
                output_scales[i] = args->Int ();
            }
            return;
        }
    }
    if (object == surface)
    {
        if (opcode == 0)
        {
            // Entering an output: use its integer scale unless fractional scaling is active.
            id = args->Uint ();
            for (i = 0; i < outputs.Size (); i++)
            {
                if (outputs[i] == id && output_scales[i] != integer_scale && viewport == 0)
                {
                    integer_scale = output_scales[i] > 0 ? output_scales[i] : 1;
                    UpdateScale ();
                }
            }
        }
        return;
    }
    for (i = 0; i < 2; i++)
    {
        if (buffers[i].id != 0 && object == buffers[i].id && opcode == 0)
        {
            buffers[i].busy = false;
            return;
        }
    }
    if (object == seat)
    {
        if (opcode == 0)
        {
            caps = args->Uint ();
            if ((caps & SeatHasPointer) != 0 && pointer == 0)
            {
                pointer = wl.NewId ();
                reply   = WireMessage (seat, SeatGetPointer);
                reply.Uint (pointer);
                wl.Send (&reply);
                if (cursor_shape_manager != 0)
                {
                    cursor_device = wl.NewId ();
                    reply         = WireMessage (cursor_shape_manager, CursorManagerGetPointer);
                    reply.Uint (cursor_device);
                    reply.Uint (pointer);
                    wl.Send (&reply);
                }
            }
            if ((caps & SeatHasKeyboard) != 0 && keyboard == 0)
            {
                keyboard = wl.NewId ();
                reply    = WireMessage (seat, SeatGetKeyboard);
                reply.Uint (keyboard);
                wl.Send (&reply);
            }
        }
        return;
    }
    if (object == pointer)
    {
        switch (opcode)
        {
            case 0:        // enter
                pointer_serial = args->Uint ();
                args->Uint ();
                pointer_x = (f32) args->Fixed ();
                pointer_y = (f32) args->Fixed ();
                cursor    = (CursorShape) 0;
                SetCursor (CursorShape::Default);
                events.Push (PointerEvent (EventType::PointerMove, pointer_x, pointer_y));
                break;
            case 1:        // leave
                events.Push (PointerEvent (EventType::PointerLeave, -1, -1));
                break;
            case 2:        // motion
                args->Uint ();
                pointer_x = (f32) args->Fixed ();
                pointer_y = (f32) args->Fixed ();
                events.Push (PointerEvent (EventType::PointerMove, pointer_x, pointer_y));
                break;
            case 3:        // button
                input_serial = args->Uint ();
                args->Uint ();
                key   = args->Uint ();
                state = args->Uint ();
                if (key == EvdevButtonLeft)
                {
                    events.Push (PointerEvent (state == 1 ? EventType::PointerDown : EventType::PointerUp, pointer_x, pointer_y));
                }
                break;
            case 4:        // axis
                args->Uint ();
                if (args->Uint () == 0)
                {
                    event        = PointerEvent (EventType::Scroll, pointer_x, pointer_y);
                    event.scroll = (f32) args->Fixed ();
                    events.Push (rt::Move (event));
                }
                break;
            default:
                break;
        }
        dirty = true;
        return;
    }
    if (object == keyboard)
    {
        switch (opcode)
        {
            case 0:        // keymap
                args->Uint ();
                fd   = wl.TakeFd ();
                size = args->Uint ();
                if (fd >= 0)
                {
                    mapped = mmap (nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
                    if (mapped != MAP_FAILED)
                    {
                        if (getenv ("ILOADER_DUMP_KEYMAP") != nullptr)
                        {
                            rt::WriteFile (getenv ("ILOADER_DUMP_KEYMAP"), mapped, strnlen ((const char *) mapped, size));
                        }
                        keymap.Load (rt::StrView ((const char *) mapped, strnlen ((const char *) mapped, size)));
                        munmap (mapped, size);
                    }
                    close (fd);
                }
                break;
            case 2:        // leave
                repeat_key = 0;
                events.Push (PointerEvent (EventType::FocusLost, 0, 0));
                break;
            case 3:        // key
                input_serial = args->Uint ();
                args->Uint ();
                key   = args->Uint ();
                state = args->Uint ();
                if (state == 1)
                {
                    PushKey (key);
                    repeat_key     = key;
                    repeat_next_ms = rt::MonotonicMs () + (u64) repeat_delay;
                }
                else if (key == repeat_key)
                {
                    repeat_key = 0;
                }
                break;
            case 4:        // modifiers
                args->Uint ();
                mods = args->Uint ();
                args->Uint ();
                mods |= args->Uint ();
                shift     = (mods & ModShift) != 0;
                ctrl      = (mods & ModControl) != 0;
                caps_lock = (mods & ModLock) != 0;
                break;
            case 5:        // repeat_info
                repeat_rate  = args->Int ();
                repeat_delay = args->Int ();
                break;
            default:
                break;
        }
        return;
    }
    if (object == data_device)
    {
        switch (opcode)
        {
            case 0:        // data_offer: a new offer object announced by the compositor
                id = args->Uint ();
                offers.Push (id);
                offer_kinds.Push (0);
                break;
            case 1:        // enter
                drop_serial = args->Uint ();
                args->Uint ();
                args->Fixed ();
                args->Fixed ();
                drag_offer = args->Uint ();
                kind       = OfferKind (drag_offer);
                reply      = WireMessage (drag_offer, OfferAccept);
                reply.Uint (drop_serial);
                if (kind != nullptr && (*kind & 1) != 0)
                {
                    reply.String ("text/uri-list");
                    wl.Send (&reply);
                    reply = WireMessage (drag_offer, OfferSetActions);
                    reply.Uint (DndActionCopy);
                    reply.Uint (DndActionCopy);
                    wl.Send (&reply);
                }
                else
                {
                    reply.Uint (0);        // null mime type: nothing acceptable
                    wl.Send (&reply);
                }
                break;
            case 2:        // leave
                drag_offer = 0;
                break;
            case 4:        // drop
                kind = OfferKind (drag_offer);
                if (drag_offer != 0 && kind != nullptr && (*kind & 1) != 0)
                {
                    uris  = ReceiveOffer (drag_offer, "text/uri-list");
                    reply = WireMessage (drag_offer, OfferFinish);
                    wl.Send (&reply);
                    paths      = FilePathsFromUriList (uris.View ());
                    event      = PointerEvent (EventType::DropFiles, pointer_x, pointer_y);
                    event.text = rt::Move (paths);
                    events.Push (rt::Move (event));
                    dirty = true;
                }
                break;
            case 5:        // selection
                if (selection_offer != 0)
                {
                    DestroyOffer (&wl, selection_offer);
                }
                selection_offer = args->Uint ();
                break;
            default:
                break;
        }
        return;
    }
    kind = OfferKind (object);
    if (kind != nullptr && opcode == 0)
    {
        mime = args->String ();
        if (mime.Equals ("text/uri-list"))
        {
            *kind |= 1;
        }
        if (mime.Equals ("text/plain;charset=utf-8") || mime.Equals ("UTF8_STRING") || mime.Equals ("text/plain"))
        {
            *kind |= 2;
        }
    }
}

// Reads what the offer's source sends for mime, waiting up to two seconds.
rt::String
Window::ReceiveOffer (u32 offer, rt::StrView mime)
{
    i32         pipe_fds[2];
    WireMessage receive (offer, OfferReceive);
    rt::String  out;
    char        buffer[4096];
    isize       got;
    pollfd      waiter;
    u64         deadline;
    i32         remaining;

    if (pipe2 (pipe_fds, O_CLOEXEC) != 0)
    {
        return out;
    }
    receive.String (mime);
    receive.Fd (pipe_fds[1]);
    wl.Send (&receive);
    wl.Flush ();
    deadline = rt::MonotonicMs () + 2000;
    while (true)
    {
        remaining = (i32) ((i64) deadline - (i64) rt::MonotonicMs ());
        if (remaining <= 0)
        {
            break;
        }
        waiter.fd      = pipe_fds[0];
        waiter.events  = POLLIN;
        waiter.revents = 0;
        if (poll (&waiter, 1, remaining) <= 0)
        {
            break;
        }
        got = read (pipe_fds[0], buffer, sizeof (buffer));
        if (got <= 0)
        {
            break;
        }
        out.Append (rt::StrView (buffer, (usize) got));
    }
    close (pipe_fds[0]);
    return out;
}

void
Window::RequestPaste ()
{
    u8 *       kind;
    rt::String text;
    InputEvent event;

    kind = OfferKind (selection_offer);
    if (selection_offer == 0 || kind == nullptr || (*kind & 2) == 0)
    {
        return;
    }
    text       = ReceiveOffer (selection_offer, "text/plain;charset=utf-8");
    event      = PointerEvent (EventType::Paste, 0, 0);
    event.text = rt::Move (text);
    events.Push (rt::Move (event));
    dirty = true;
}

void
Window::SetCursor (CursorShape shape)
{
    WireMessage set_shape (0, 0);

    if (cursor_device == 0 || shape == cursor)
    {
        return;
    }
    cursor    = shape;
    set_shape = WireMessage (cursor_device, CursorDeviceSetShape);
    set_shape.Uint (pointer_serial);
    set_shape.Uint ((u32) shape);
    wl.Send (&set_shape);
}

void
Window::StartMove ()
{
    WireMessage move (toplevel, ToplevelMove);

    move.Uint (seat);
    move.Uint (input_serial);
    wl.Send (&move);
}

i32
Window::Tick (u64 now_ms)
{
    i32 interval;

    if (repeat_key == 0 || repeat_rate <= 0)
    {
        return -1;
    }
    interval = 1000 / repeat_rate;
    while (now_ms >= repeat_next_ms)
    {
        PushKey (repeat_key);
        repeat_next_ms += (u64) interval;
    }
    return (i32) (repeat_next_ms - now_ms);
}

void
Window::DestroyBuffers ()
{
    usize       i;
    WireMessage destroy (0, 0);

    for (i = 0; i < 2; i++)
    {
        if (buffers[i].id != 0)
        {
            destroy = WireMessage (buffers[i].id, BufferDestroy);
            wl.Send (&destroy);
            munmap (buffers[i].pixels, buffers[i].size);
        }
        memset (&buffers[i], 0, sizeof (ShmBuffer));
    }
}

bool
Window::EnsureBuffers (i32 pixel_width, i32 pixel_height)
{
    usize       i;
    i32         fd;
    usize       size;
    void *      mapped;
    u32         pool;
    WireMessage create_pool (0, 0);
    WireMessage create_buffer (0, 0);
    WireMessage destroy_pool (0, 0);

    if (buffers[0].id != 0 && buffers[0].width == pixel_width && buffers[0].height == pixel_height)
    {
        return true;
    }
    DestroyBuffers ();
    size = (usize) pixel_width * (usize) pixel_height * 4;
    for (i = 0; i < 2; i++)
    {
        fd = memfd_create ("iloader-buffer", MFD_CLOEXEC);
        if (fd < 0 || ftruncate (fd, (off_t) size) != 0)
        {
            return false;
        }
        mapped = mmap (nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped == MAP_FAILED)
        {
            close (fd);
            return false;
        }
        pool        = wl.NewId ();
        create_pool = WireMessage (shm, ShmCreatePool);
        create_pool.Uint (pool);
        create_pool.Fd (fd);        // Closed by the connection once sent.
        create_pool.Int ((i32) size);
        wl.Send (&create_pool);
        buffers[i].id = wl.NewId ();
        create_buffer = WireMessage (pool, PoolCreateBuffer);
        create_buffer.Uint (buffers[i].id);
        create_buffer.Int (0);
        create_buffer.Int (pixel_width);
        create_buffer.Int (pixel_height);
        create_buffer.Int (pixel_width * 4);
        create_buffer.Uint (ShmFormatArgb8888);
        wl.Send (&create_buffer);
        destroy_pool = WireMessage (pool, PoolDestroy);
        wl.Send (&destroy_pool);
        buffers[i].pixels = (u32 *) mapped;
        buffers[i].size   = size;
        buffers[i].width  = pixel_width;
        buffers[i].height = pixel_height;
        buffers[i].busy   = false;
    }
    return true;
}

bool
Window::CanDraw () const
{
    return configured && frame_callback == 0 && !closed;
}

bool
Window::BeginFrame (Canvas * canvas)
{
    i32   pixel_width;
    i32   pixel_height;
    usize i;

    if (!CanDraw ())
    {
        return false;
    }
    if (width <= 0 || height <= 0)
    {
        width  = 960;
        height = 640;
    }
    pixel_width  = (i32) ceilf ((f32) width * scale);
    pixel_height = (i32) ceilf ((f32) height * scale);
    if (!EnsureBuffers (pixel_width, pixel_height))
    {
        return false;
    }
    current = nullptr;
    for (i = 0; i < 2; i++)
    {
        if (!buffers[i].busy)
        {
            current = &buffers[i];
            break;
        }
    }
    if (current == nullptr)
    {
        return false;
    }
    // Drawing reads and writes pixels many times; shared memory is slow for that, so the frame
    // is composed in private memory and copied over once in EndFrame.
    back.Resize ((usize) pixel_width * (usize) pixel_height);
    canvas->Begin (back.Data (), pixel_width, pixel_height, scale);
    return true;
}

void
Window::EndFrame ()
{
    WireMessage attach (surface, SurfaceAttach);
    WireMessage damage (surface, SurfaceDamageBuffer);
    WireMessage frame (surface, SurfaceFrame);
    WireMessage destination (0, 0);
    WireMessage commit (surface, SurfaceCommit);

    memcpy (current->pixels, back.Data (), back.Size () * sizeof (u32));
    attach.Uint (current->id);
    attach.Int (0);
    attach.Int (0);
    wl.Send (&attach);
    damage.Int (0);
    damage.Int (0);
    damage.Int (current->width);
    damage.Int (current->height);
    wl.Send (&damage);
    if (viewport != 0)
    {
        destination = WireMessage (viewport, ViewportSetDestination);
        destination.Int (width);
        destination.Int (height);
        wl.Send (&destination);
    }
    frame_callback = wl.NewId ();
    frame.Uint (frame_callback);
    wl.Send (&frame);
    wl.Send (&commit);
    current->busy = true;
    dirty         = false;
    wl.Flush ();
}

}        // namespace ui
