#include "test.h"
#include "rt/loop.h"

#include <fcntl.h>
#include <unistd.h>

struct PipeState
{
    i32  reads;
    char last;
};

struct TimerState
{
    rt::EventLoop * loop;
    i32             fires;
    i32             stop_after;
};

static void
OnPipeReadable (void * ctx, i32 fd, u32 events)
{
    PipeState * state;
    char        byte;

    (void) events;
    state = (PipeState *) ctx;
    if (read (fd, &byte, 1) == 1)
    {
        state->reads++;
        state->last = byte;
    }
}

static void
OnTimerFired (void * ctx, i32 timer)
{
    TimerState * state;

    state = (TimerState *) ctx;
    state->fires++;
    if (state->fires >= state->stop_after)
    {
        state->loop->CancelTimer (timer);
        state->loop->Stop ();
    }
}

// Keeps a broken timer test from hanging the whole run.
static void
OnWatchdog (void * ctx, i32 timer)
{
    rt::EventLoop * loop;

    (void) timer;
    loop = (rt::EventLoop *) ctx;
    loop->Stop ();
}

void
TestLoopPipeReadable ()
{
    rt::EventLoop loop;
    rt::Status    status;
    PipeState     state;
    i32           fds[2];

    state.reads = 0;
    state.last  = 0;
    CHECK (pipe2 (fds, O_NONBLOCK | O_CLOEXEC) == 0);
    status = loop.Init ();
    CHECK (!status.Failed ());
    status = loop.WatchFd (fds[0], EPOLLIN, OnPipeReadable, &state);
    CHECK (!status.Failed ());

    CHECK (write (fds[1], "x", 1) == 1);
    status = loop.RunOnce (1000);
    CHECK (!status.Failed ());
    CHECK (state.reads == 1);
    CHECK (state.last == 'x');

    loop.UnwatchFd (fds[0]);
    CHECK (write (fds[1], "y", 1) == 1);
    status = loop.RunOnce (20);
    CHECK (!status.Failed ());
    CHECK (state.reads == 1);

    close (fds[0]);
    close (fds[1]);
}

void
TestLoopOneShotTimer ()
{
    rt::EventLoop   loop;
    rt::Status      status;
    rt::Result<i32> timer;
    rt::Result<i32> watchdog;
    TimerState      state;

    state.loop       = &loop;
    state.fires      = 0;
    state.stop_after = 1;
    status           = loop.Init ();
    CHECK (!status.Failed ());
    timer = loop.AddTimer (5, 0, OnTimerFired, &state);
    CHECK (!timer.Failed ());
    watchdog = loop.AddTimer (2000, 0, OnWatchdog, &loop);
    CHECK (!watchdog.Failed ());
    status = loop.Run ();
    CHECK (!status.Failed ());
    CHECK (state.fires == 1);
    // One-shot timers remove themselves after firing.
    CHECK (loop.FindSlot (timer.value) < 0);
}

void
TestLoopRepeatingTimerCancel ()
{
    rt::EventLoop   loop;
    rt::Status      status;
    rt::Result<i32> timer;
    rt::Result<i32> watchdog;
    TimerState      state;

    state.loop       = &loop;
    state.fires      = 0;
    state.stop_after = 3;
    status           = loop.Init ();
    CHECK (!status.Failed ());
    timer = loop.AddTimer (0, 2, OnTimerFired, &state);
    CHECK (!timer.Failed ());
    watchdog = loop.AddTimer (2000, 0, OnWatchdog, &loop);
    CHECK (!watchdog.Failed ());
    status = loop.Run ();
    CHECK (!status.Failed ());
    CHECK (state.fires == 3);
    CHECK (loop.FindSlot (timer.value) < 0);
}
