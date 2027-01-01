#include "gui/worker.h"
#include "core/autorefresh.h"
#include "core/store.h"
#include "rt/log.h"

#include <stdint.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace gui
{

Job
Job::Clone () const
{
    Job out;

    out.type   = type;
    out.udid   = udid.Clone ();
    out.text   = text.Clone ();
    out.secret = secret.Clone ();
    out.flag   = flag;
    return out;
}

DeviceInfo
DeviceInfo::Clone () const
{
    DeviceInfo out;

    out.udid           = udid.Clone ();
    out.name           = name.Clone ();
    out.product        = product.Clone ();
    out.version        = version.Clone ();
    out.connection     = connection.Clone ();
    out.developer_mode = developer_mode;
    out.paired         = paired;
    out.problem        = problem.Clone ();
    return out;
}

Worker::Worker () :
    thread (), mutex (), changed (), wake_fd (-1), started (false), stopping (false), queue (), results (), busy (false), current (JobType::ProbeDevice), stage (), percent (0), need_code (false), code_kind (apple::SecondFactor::TrustedDevice), code_answered (false), code ()
{
    pthread_mutex_init (&mutex, nullptr);
    pthread_cond_init (&changed, nullptr);
}

Worker::~Worker ()
{
    Stop ();
    pthread_cond_destroy (&changed);
    pthread_mutex_destroy (&mutex);
    if (wake_fd >= 0)
    {
        close (wake_fd);
    }
}

static void *
WorkerMain (void * ctx)
{
    ((Worker *) ctx)->Run ();
    return nullptr;
}

rt::Status
Worker::Start ()
{
    wake_fd = eventfd (0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (wake_fd < 0)
    {
        return rt::Status::Fail (rt::SystemError ("eventfd"));
    }
    if (pthread_create (&thread, nullptr, WorkerMain, this) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::System, "could not start the worker thread"));
    }
    started = true;
    return rt::Status::Ok ();
}

void
Worker::Stop ()
{
    if (!started)
    {
        return;
    }
    pthread_mutex_lock (&mutex);
    stopping      = true;
    code_answered = true;
    pthread_cond_broadcast (&changed);
    pthread_mutex_unlock (&mutex);
    pthread_join (thread, nullptr);
    started = false;
}

void
Worker::Wake ()
{
    uint64_t one;

    one = 1;
    if (write (wake_fd, &one, sizeof (one)) < 0)
    {
        rt::LogDebug ("worker wake write failed");
    }
}

void
Worker::Submit (Job job)
{
    pthread_mutex_lock (&mutex);
    queue.Push (rt::Move (job));
    pthread_cond_broadcast (&changed);
    pthread_mutex_unlock (&mutex);
}

void
Worker::TakeResults (rt::Vec<JobResult> * out)
{
    usize i;

    pthread_mutex_lock (&mutex);
    for (i = 0; i < results.Size (); i++)
    {
        out->Push (rt::Move (results[i]));
    }
    results.Clear ();
    pthread_mutex_unlock (&mutex);
}

void
Worker::AnswerCode (rt::StrView answer, bool cancelled)
{
    pthread_mutex_lock (&mutex);
    code          = cancelled ? rt::String () : rt::String::From (answer);
    code_answered = true;
    need_code     = false;
    pthread_cond_broadcast (&changed);
    pthread_mutex_unlock (&mutex);
}

static void
SetStage (Worker * worker, rt::StrView stage, i32 percent)
{
    pthread_mutex_lock (&worker->mutex);
    worker->stage   = rt::String::From (stage);
    worker->percent = percent;
    pthread_mutex_unlock (&worker->mutex);
    worker->Wake ();
}

static void
OnStage (void * ctx, rt::StrView stage, i32 percent)
{
    SetStage ((Worker *) ctx, stage, percent);
}

static bool
AskCode (void * ctx, apple::SecondFactor kind, rt::String * answer)
{
    Worker * worker;
    bool     got;

    worker = (Worker *) ctx;
    pthread_mutex_lock (&worker->mutex);
    worker->need_code     = true;
    worker->code_kind     = kind;
    worker->code_answered = false;
    worker->code.Clear ();
    pthread_mutex_unlock (&worker->mutex);
    worker->Wake ();
    pthread_mutex_lock (&worker->mutex);
    while (!worker->code_answered)
    {
        pthread_cond_wait (&worker->changed, &worker->mutex);
    }
    got     = !worker->code.Empty () && !worker->stopping;
    *answer = worker->code.Clone ();
    pthread_mutex_unlock (&worker->mutex);
    return got;
}

static void
Probe (const Job & job, JobResult * result)
{
    rt::Result<device::Device> opened;
    device::LockdownClient     lockdown;
    rt::Status                 status;
    rt::Result<fmt::Plist>     values;
    rt::Result<bool>           developer_mode;

    result->device.udid = job.udid.Clone ();
    opened              = device::OpenDevice (job.udid.View ());
    if (opened.Failed ())
    {
        result->device.problem = rt::String::From (opened.error.what);
        result->message        = rt::String::From (opened.error.what);
        return;
    }
    result->device.connection = opened.value.mux.connection_type.Clone ();
    result->device.paired     = true;
    status                    = lockdown.Connect (opened.value);
    if (status.Failed ())
    {
        result->device.problem = rt::String::From (status.error.what);
        result->message        = rt::String::From (status.error.what);
        return;
    }
    values = lockdown.GetValue ("", "");
    if (!values.Failed ())
    {
        result->device.name    = rt::String::From (values.value.GetString ("DeviceName"));
        result->device.product = rt::String::From (values.value.GetString ("ProductType"));
        result->device.version = rt::String::From (values.value.GetString ("ProductVersion"));
    }
    lockdown.StopSession ();
    developer_mode                = device::DeveloperModeEnabled (opened.value);
    result->device.developer_mode = !developer_mode.Failed () && developer_mode.value;
    result->ok                    = true;
}

static void
LoadAnisette (apple::AnisetteProvider * anisette)
{
    rt::String path;

    path = core::AnisettePath ();
    anisette->Load (path.View ());
}

void
Worker::Run ()
{
    Job                                       job;
    JobResult                                 result;
    apple::AnisetteProvider                   anisette;
    rt::Result<core::Account>                 account;
    rt::Result<device::Device>                target;
    rt::Result<core::SideloadResult>          sideloaded;
    core::SideloadOptions                     options;
    device::InstallationProxy                 proxy;
    rt::Status                                status;
    rt::Result<rt::Vec<device::InstalledApp>> apps;
    usize                                     refreshed;

    while (true)
    {
        pthread_mutex_lock (&mutex);
        while (queue.Empty () && !stopping)
        {
            pthread_cond_wait (&changed, &mutex);
        }
        if (stopping)
        {
            pthread_mutex_unlock (&mutex);
            return;
        }
        job = rt::Move (queue[0]);
        queue.RemoveAt (0);
        busy    = true;
        current = job.type;
        stage.Clear ();
        percent = -1;
        pthread_mutex_unlock (&mutex);
        Wake ();

        result           = JobResult ();
        result.type      = job.type;
        result.ok        = false;
        result.udid      = job.udid.Clone ();
        options          = core::SideloadOptions ();
        options.progress = OnStage;
        options.ctx      = this;
        switch (job.type)
        {
            case JobType::ProbeDevice:
                Probe (job, &result);
                break;
            case JobType::SignIn:
                SetStage (this, "Getting anisette data…", -1);
                LoadAnisette (&anisette);
                account = core::SignIn (job.text.View (), job.secret.View (), &anisette, AskCode, this);
                job.secret.Clear ();
                if (account.Failed ())
                {
                    result.message = rt::String::From (account.error.what);
                    break;
                }
                result.ok      = true;
                result.account = rt::Move (account.value);
                break;
            case JobType::Sideload:
            case JobType::Refresh:
                account = core::LoadAccount ();
                if (account.Failed () || !account.value.IsUsable ())
                {
                    result.message = rt::String::From ("Sign in with your Apple ID first (Account page).");
                    break;
                }
                target = device::OpenDevice (job.udid.View ());
                if (target.Failed ())
                {
                    result.message = rt::String::From (target.error.what);
                    break;
                }
                LoadAnisette (&anisette);
                options.revoke = job.flag && job.type == JobType::Sideload ? core::RevokePolicy::Any : core::RevokePolicy::OwnOnly;
                if (job.type == JobType::Sideload)
                {
                    sideloaded = core::Sideload (account.value, &anisette, target.value, job.text.View (), options);
                    if (sideloaded.Failed ())
                    {
                        result.message = rt::String::From (sideloaded.error.what);
                        break;
                    }
                    result.message = rt::String::Format ("%s is installed as %s.", sideloaded.value.name.CStr (), sideloaded.value.bundle_id.CStr ());
                    result.ok      = true;
                    break;
                }
                status         = core::RefreshApps (account.value, &anisette, target.value, job.flag ? 400 * 86400 : 2 * 86400, options, &refreshed);
                result.ok      = !status.Failed ();
                result.message = status.Failed () ? rt::String::From (status.error.what) : rt::String::Format ("Refreshed %zu app%s.", refreshed, refreshed == 1 ? "" : "s");
                break;
            case JobType::AutoRefresh:
                // systemctl can take a moment; the UI must not wait for it.
                status    = job.flag ? core::EnableAutoRefresh (job.text.View ()) : core::DisableAutoRefresh ();
                result.ok = !status.Failed ();
                if (status.Failed ())
                {
                    result.message = rt::String::From (status.error.what);
                }
                break;
            case JobType::Uninstall:
            case JobType::ListDeviceApps:
                target = device::OpenDevice (job.udid.View ());
                if (target.Failed ())
                {
                    result.message = rt::String::From (target.error.what);
                    break;
                }
                proxy  = device::InstallationProxy ();
                status = proxy.Open (target.value);
                if (status.Failed ())
                {
                    result.message = rt::String::From (status.error.what);
                    break;
                }
                if (job.type == JobType::Uninstall)
                {
                    SetStage (this, "Removing the app", -1);
                    status = proxy.Uninstall (job.text.View (), nullptr, nullptr);
                    if (status.Failed ())
                    {
                        result.message = rt::String::From (status.error.what);
                        break;
                    }
                    core::ForgetApp (job.udid.View (), job.text.View ());
                    result.ok      = true;
                    result.message = rt::String::Format ("Removed %s.", job.text.CStr ());
                    break;
                }
                apps = proxy.ListUserApps ();
                if (apps.Failed ())
                {
                    result.message = rt::String::From (apps.error.what);
                    break;
                }
                result.ok   = true;
                result.apps = rt::Move (apps.value);
                break;
        }
        pthread_mutex_lock (&mutex);
        results.Push (rt::Move (result));
        busy = false;
        stage.Clear ();
        pthread_mutex_unlock (&mutex);
        Wake ();
    }
}

}        // namespace gui
