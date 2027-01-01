#pragma once

#include "rt/result.h"
#include "rt/types.h"
#include "rt/vec.h"

#include <sys/epoll.h>

namespace rt
{

typedef void (*IoCallback) (void * ctx, i32 fd, u32 events);
typedef void (*TimerCallback) (void * ctx, i32 timer);

struct LoopSlot
{
    i32           fd;
    u32           generation;        // Bumped on reuse so events queued for an old registration are dropped.
    bool          active;
    bool          is_timer;
    bool          repeating;
    IoCallback    on_io;
    TimerCallback on_timer;
    void *        ctx;
};

// Single-threaded epoll loop. All device, network, Wayland and timer work is driven from one of these.
// Callbacks may add or remove watches and timers, including their own.
struct EventLoop
{
    i32           epoll_fd;
    bool          running;
    Vec<LoopSlot> slots;

    EventLoop ();
    EventLoop (const EventLoop &) = delete;
    ~EventLoop ();

    EventLoop & operator= (const EventLoop &) = delete;

    Status Init ();

    // Does not take ownership of fd. events are EPOLLIN / EPOLLOUT / ... flags.
    Status WatchFd (i32 fd, u32 events, IoCallback on_io, void * ctx);
    Status ModifyFd (i32 fd, u32 events);
    void   UnwatchFd (i32 fd);

    // interval_ms == 0 makes a one-shot timer, removed after it fires. Returns the timer id.
    Result<i32> AddTimer (u64 delay_ms, u64 interval_ms, TimerCallback on_timer, void * ctx);
    void        CancelTimer (i32 timer);

    // Waits up to timeout_ms (-1 = forever) and dispatches whatever is ready.
    Status RunOnce (i32 timeout_ms);
    Status Run ();
    void   Stop ();

    Result<usize> AddSlot (i32 fd, u32 events);
    isize         FindSlot (i32 fd) const;
    void          RemoveSlot (usize index);
};

}        // namespace rt
