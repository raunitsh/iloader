#include "rt/loop.h"

#include <errno.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace rt
{

static const i32 MaxEventsPerWait = 32;

static u64
PackTag (usize index, u32 generation)
{
    return ((u64) generation << 32) | (u64) index;
}

static timespec
MillisecondsToTimespec (u64 ms)
{
    timespec spec;

    spec.tv_sec  = (time_t) (ms / 1000);
    spec.tv_nsec = (long) ((ms % 1000) * 1000000);
    return spec;
}

EventLoop::EventLoop () :
    epoll_fd (-1), running (false), slots ()
{
}

EventLoop::~EventLoop ()
{
    usize i;

    for (i = 0; i < slots.Size (); i++)
    {
        if (slots[i].active && slots[i].is_timer)
        {
            close (slots[i].fd);
        }
    }
    if (epoll_fd >= 0)
    {
        close (epoll_fd);
    }
}

Status
EventLoop::Init ()
{
    epoll_fd = epoll_create1 (EPOLL_CLOEXEC);
    if (epoll_fd < 0)
    {
        return Status::Fail (SystemError ("epoll_create1"));
    }
    return Status::Ok ();
}

Result<usize>
EventLoop::AddSlot (i32 fd, u32 events)
{
    usize       index;
    LoopSlot    fresh;
    epoll_event event;

    for (index = 0; index < slots.Size (); index++)
    {
        if (!slots[index].active)
        {
            break;
        }
    }
    if (index == slots.Size ())
    {
        fresh.generation = 0;
        slots.Push (fresh);
    }
    slots[index].fd         = fd;
    slots[index].generation = slots[index].generation + 1;
    slots[index].active     = true;
    slots[index].is_timer   = false;
    slots[index].repeating  = false;
    slots[index].on_io      = nullptr;
    slots[index].on_timer   = nullptr;
    slots[index].ctx        = nullptr;

    event.events   = events;
    event.data.u64 = PackTag (index, slots[index].generation);
    if (epoll_ctl (epoll_fd, EPOLL_CTL_ADD, fd, &event) != 0)
    {
        slots[index].active = false;
        return Result<usize>::Fail (SystemError ("epoll_ctl(ADD)"));
    }
    return Result<usize>::Ok (index);
}

isize
EventLoop::FindSlot (i32 fd) const
{
    usize i;

    for (i = 0; i < slots.Size (); i++)
    {
        if (slots[i].active && slots[i].fd == fd)
        {
            return (isize) i;
        }
    }
    return -1;
}

void
EventLoop::RemoveSlot (usize index)
{
    epoll_ctl (epoll_fd, EPOLL_CTL_DEL, slots[index].fd, nullptr);
    if (slots[index].is_timer)
    {
        close (slots[index].fd);
    }
    slots[index].active = false;
}

Status
EventLoop::WatchFd (i32 fd, u32 events, IoCallback on_io, void * ctx)
{
    Result<usize> added;

    added = AddSlot (fd, events);
    if (added.Failed ())
    {
        return Status::Fail (added.error);
    }
    slots[added.value].on_io = on_io;
    slots[added.value].ctx   = ctx;
    return Status::Ok ();
}

Status
EventLoop::ModifyFd (i32 fd, u32 events)
{
    isize       index;
    epoll_event event;

    index = FindSlot (fd);
    if (index < 0)
    {
        return Status::Fail (MakeError (ErrorKind::Other, "ModifyFd: fd is not watched"));
    }
    event.events   = events;
    event.data.u64 = PackTag ((usize) index, slots[(usize) index].generation);
    if (epoll_ctl (epoll_fd, EPOLL_CTL_MOD, fd, &event) != 0)
    {
        return Status::Fail (SystemError ("epoll_ctl(MOD)"));
    }
    return Status::Ok ();
}

void
EventLoop::UnwatchFd (i32 fd)
{
    isize index;

    index = FindSlot (fd);
    if (index >= 0 && !slots[(usize) index].is_timer)
    {
        RemoveSlot ((usize) index);
    }
}

Result<i32>
EventLoop::AddTimer (u64 delay_ms, u64 interval_ms, TimerCallback on_timer, void * ctx)
{
    i32           fd;
    itimerspec    spec;
    Result<usize> added;

    fd = timerfd_create (CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0)
    {
        return Result<i32>::Fail (SystemError ("timerfd_create"));
    }
    spec.it_value    = MillisecondsToTimespec (delay_ms);
    spec.it_interval = MillisecondsToTimespec (interval_ms);
    if (delay_ms == 0)
    {
        // An all-zero it_value disarms the timer, so "now" is expressed as 1ns.
        spec.it_value.tv_nsec = 1;
    }
    if (timerfd_settime (fd, 0, &spec, nullptr) != 0)
    {
        close (fd);
        return Result<i32>::Fail (SystemError ("timerfd_settime"));
    }
    added = AddSlot (fd, EPOLLIN);
    if (added.Failed ())
    {
        close (fd);
        return Result<i32>::Fail (added.error);
    }
    slots[added.value].is_timer  = true;
    slots[added.value].repeating = interval_ms > 0;
    slots[added.value].on_timer  = on_timer;
    slots[added.value].ctx       = ctx;
    return Result<i32>::Ok (fd);
}

void
EventLoop::CancelTimer (i32 timer)
{
    isize index;

    index = FindSlot (timer);
    if (index >= 0 && slots[(usize) index].is_timer)
    {
        RemoveSlot ((usize) index);
    }
}

Status
EventLoop::RunOnce (i32 timeout_ms)
{
    epoll_event events[MaxEventsPerWait];
    i32         count;
    i32         i;
    u64         tag;
    usize       index;
    u32         generation;
    LoopSlot    slot;
    u64         expirations;
    isize       got;

    count = epoll_wait (epoll_fd, events, MaxEventsPerWait, timeout_ms);
    if (count < 0)
    {
        if (errno == EINTR)
        {
            return Status::Ok ();
        }
        return Status::Fail (SystemError ("epoll_wait"));
    }
    for (i = 0; i < count; i++)
    {
        tag        = events[i].data.u64;
        index      = (usize) (tag & 0xffffffffu);
        generation = (u32) (tag >> 32);
        if (index >= slots.Size ())
        {
            continue;
        }
        // Copied because a callback may grow slots and move it.
        slot = slots[index];
        if (!slot.active || slot.generation != generation)
        {
            continue;
        }
        if (!slot.is_timer)
        {
            slot.on_io (slot.ctx, slot.fd, events[i].events);
            continue;
        }
        got = read (slot.fd, &expirations, sizeof (expirations));
        if (got != (isize) sizeof (expirations))
        {
            continue;
        }
        if (!slot.repeating)
        {
            RemoveSlot (index);
        }
        slot.on_timer (slot.ctx, slot.fd);
    }
    return Status::Ok ();
}

Status
EventLoop::Run ()
{
    Status status;

    running = true;
    while (running)
    {
        status = RunOnce (-1);
        if (status.Failed ())
        {
            running = false;
            return status;
        }
    }
    return Status::Ok ();
}

void
EventLoop::Stop ()
{
    running = false;
}

}        // namespace rt
