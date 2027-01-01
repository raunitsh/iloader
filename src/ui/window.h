#pragma once

#include "rt/str.h"
#include "rt/vec.h"
#include "ui/canvas.h"
#include "ui/keymap.h"
#include "ui/wayland.h"

namespace ui
{

enum class EventType
{
    PointerMove,
    PointerDown,
    PointerUp,
    PointerLeave,
    Scroll,
    KeyDown,
    DropFiles,        // text holds newline-separated local paths.
    Paste,            // text holds the clipboard text.
    FocusLost
};

struct InputEvent
{
    EventType  type;
    f32        x;
    f32        y;
    f32        scroll;        // Positive scrolls content up (wheel down).
    Key        key;
    u32        codepoint;
    bool       ctrl;
    bool       shift;
    rt::String text;
};

enum class CursorShape
{
    Default = 1,
    Pointer = 4,
    Text    = 9
};

struct ShmBuffer
{
    u32   id;
    u32 * pixels;
    usize size;
    i32   width;
    i32   height;
    bool  busy;
};

// A single xdg toplevel window on a Wayland compositor, drawn with shm buffers.
struct Window
{
    WaylandConnection   wl;
    u32                 registry;
    u32                 compositor;
    u32                 shm;
    u32                 wm_base;
    u32                 seat;
    u32                 decoration_manager;
    u32                 cursor_shape_manager;
    u32                 data_device_manager;
    u32                 fractional_manager;
    u32                 viewporter;
    rt::Vec<u32>        outputs;
    rt::Vec<i32>        output_scales;
    u32                 surface;
    u32                 xdg_surface;
    u32                 toplevel;
    u32                 decoration;
    u32                 fractional;
    u32                 viewport;
    u32                 pointer;
    u32                 keyboard;
    u32                 data_device;
    u32                 cursor_device;
    u32                 frame_callback;
    u32                 sync_callback;
    ShmBuffer           buffers[2];
    ShmBuffer *         current;
    rt::Vec<u32>        back;         // Frames are drawn here and copied to the shm buffer in one pass.
    i32                 width;        // Logical size.
    i32                 height;
    i32                 pending_width;
    i32                 pending_height;
    f32                 scale;
    i32                 integer_scale;
    bool                configured;
    bool                closed;
    bool                dirty;
    bool                synced;
    u32                 pointer_serial;
    u32                 input_serial;
    f32                 pointer_x;
    f32                 pointer_y;
    CursorShape         cursor;
    Keymap              keymap;
    bool                shift;
    bool                ctrl;
    bool                caps_lock;
    i32                 repeat_rate;
    i32                 repeat_delay;
    u32                 repeat_key;
    u64                 repeat_next_ms;
    rt::Vec<InputEvent> events;
    u32                 drag_offer;
    bool                drag_offer_has_uris;
    u32                 selection_offer;
    rt::Vec<u32>        offers;             // Live offers and whether they carry text/uri-list or text.
    rt::Vec<u8>         offer_kinds;        // bit 0: text/uri-list, bit 1: text/plain;charset=utf-8
    u32                 drop_serial;

    Window ();

    rt::Status Open (rt::StrView title, i32 initial_width, i32 initial_height);
    // Reads and handles everything the compositor sent. Call when wl.fd is readable.
    rt::Status Dispatch ();
    rt::Status Flush ();
    // Drives key repeat; returns the milliseconds until the next repeat (or -1).
    i32 Tick (u64 now_ms);

    // Sets up canvas on a free buffer. False when no frame should be drawn right now.
    bool BeginFrame (Canvas * canvas);
    void EndFrame ();
    bool CanDraw () const;
    void SetCursor (CursorShape shape);
    void RequestPaste ();
    void StartMove ();

    void       HandleEvent (u32 object, u16 opcode, WireReader * args);
    void       Bind (u32 name, rt::StrView interface, u32 version);
    void       CreateSurface ();
    void       UpdateScale ();
    bool       EnsureBuffers (i32 pixel_width, i32 pixel_height);
    void       DestroyBuffers ();
    void       PushKey (u32 evdev_key);
    rt::String ReceiveOffer (u32 offer, rt::StrView mime);
    u8 *       OfferKind (u32 offer);
};

}        // namespace ui
