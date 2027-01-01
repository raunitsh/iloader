#include "core/autorefresh.h"
#include "rt/file.h"

#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

extern char ** environ;

namespace core
{

static rt::String
UnitDirectory ()
{
    const char * config;
    const char * home;

    config = getenv ("XDG_CONFIG_HOME");
    if (config != nullptr && config[0] == '/')
    {
        return rt::JoinPath (config, "systemd/user");
    }
    home = getenv ("HOME");
    return rt::String::Format ("%s/.config/systemd/user", home != nullptr ? home : "/tmp");
}

i32
RunProgram (const char * const * argv)
{
    pid_t pid;
    int   status;

    if (posix_spawnp (&pid, argv[0], nullptr, nullptr, (char * const *) argv, environ) != 0)
    {
        return -1;
    }
    if (waitpid (pid, &status, 0) < 0)
    {
        return -1;
    }
    return WIFEXITED (status) ? WEXITSTATUS (status) : -1;
}

rt::String
SiblingExecutable (rt::StrView name)
{
    char  buffer[4096];
    isize length;

    length = readlink ("/proc/self/exe", buffer, sizeof (buffer) - 1);
    if (length <= 0)
    {
        return rt::String::From (name);
    }
    return rt::JoinPath (rt::DirName (rt::StrView (buffer, (usize) length)), name);
}

bool
AutoRefreshEnabled ()
{
    rt::String timer;

    timer = rt::JoinPath (UnitDirectory ().View (), "timers.target.wants/iloader-refresh.timer");
    return rt::PathExists (timer.View ());
}

rt::Status
EnableAutoRefresh (rt::StrView cli_path)
{
    rt::String         directory;
    rt::String         path;
    rt::String         service;
    rt::String         timer;
    rt::Status         status;
    const char * const reload[] = {"systemctl", "--user", "daemon-reload", nullptr};
    const char * const enable[] = {"systemctl", "--user", "enable", "--now", "iloader-refresh.timer", nullptr};

    directory = UnitDirectory ();
    status    = rt::MakeDirs (directory.View (), 0755);
    if (status.Failed ())
    {
        return status;
    }
    service = rt::String::Format ("[Unit]\n"
                                  "Description=Re-sign apps installed with iLoader before they expire\n"
                                  "\n"
                                  "[Service]\n"
                                  "Type=oneshot\n"
                                  "ExecStart=\"%.*s\" refresh\n",
                                  (int) cli_path.size, cli_path.data);
    timer   = rt::String::From ("[Unit]\n"
                                "Description=Refresh iLoader apps every 6 hours\n"
                                "\n"
                                "[Timer]\n"
                                "OnBootSec=10min\n"
                                "OnUnitActiveSec=6h\n"
                                "Persistent=true\n"
                                "\n"
                                "[Install]\n"
                                "WantedBy=timers.target\n");
    path    = rt::JoinPath (directory.View (), "iloader-refresh.service");
    status  = rt::WriteFileAtomic (path.View (), service.CStr (), service.Size (), 0644);
    if (status.Failed ())
    {
        return status;
    }
    path   = rt::JoinPath (directory.View (), "iloader-refresh.timer");
    status = rt::WriteFileAtomic (path.View (), timer.CStr (), timer.Size (), 0644);
    if (status.Failed ())
    {
        return status;
    }
    RunProgram (reload);
    if (RunProgram (enable) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "systemctl --user enable failed"));
    }
    return rt::Status::Ok ();
}

rt::Status
DisableAutoRefresh ()
{
    const char * const disable[] = {"systemctl", "--user", "disable", "--now", "iloader-refresh.timer", nullptr};

    if (RunProgram (disable) != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "systemctl --user disable failed"));
    }
    return rt::Status::Ok ();
}

}        // namespace core
