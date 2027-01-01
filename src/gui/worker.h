#pragma once

#include "apple/gsa.h"
#include "core/sideload.h"
#include "device/installer.h"
#include "rt/str.h"
#include "rt/vec.h"

#include <pthread.h>

namespace gui
{

enum class JobType
{
    ProbeDevice,
    SignIn,
    Sideload,
    Refresh,
    Uninstall,
    ListDeviceApps,
    AutoRefresh
};

struct Job
{
    JobType    type;
    rt::String udid;
    rt::String text;          // Apple ID, .ipa path or bundle id, by job type.
    rt::String secret;        // Password for SignIn.
    bool       flag;          // Refresh: all apps. Sideload: allow revoking any certificate.

    Job Clone () const;
};

struct DeviceInfo
{
    rt::String udid;
    rt::String name;
    rt::String product;
    rt::String version;
    rt::String connection;
    bool       developer_mode;
    bool       paired;
    rt::String problem;

    DeviceInfo Clone () const;
};

struct JobResult
{
    JobType                       type;
    bool                          ok;
    rt::String                    message;
    rt::String                    udid;
    DeviceInfo                    device;
    core::Account                 account;
    rt::Vec<device::InstalledApp> apps;
};

// Runs long operations (network, device I/O, signing) on a background thread, one at a time,
// and hands results back to the UI thread. The UI is woken through wake_fd (an eventfd).
struct Worker
{
    pthread_t          thread;
    pthread_mutex_t    mutex;
    pthread_cond_t     changed;
    i32                wake_fd;
    bool               started;
    bool               stopping;
    rt::Vec<Job>       queue;
    rt::Vec<JobResult> results;
    bool               busy;
    JobType            current;
    rt::String         stage;
    i32                percent;
    // Two-factor handshake: the worker sets need_code and waits until the UI answers.
    bool                need_code;
    apple::SecondFactor code_kind;
    bool                code_answered;
    rt::String          code;

    Worker ();
    Worker (const Worker &) = delete;
    ~Worker ();

    Worker & operator= (const Worker &) = delete;

    rt::Status Start ();
    void       Stop ();
    void       Submit (Job job);
    // Moves finished results out (UI thread).
    void TakeResults (rt::Vec<JobResult> * out);
    void AnswerCode (rt::StrView answer, bool cancelled);
    void Wake ();
    void Run ();
};

}        // namespace gui
