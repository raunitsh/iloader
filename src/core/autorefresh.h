#pragma once

#include "rt/result.h"
#include "rt/str.h"

namespace core
{

// Automatic refresh runs "iloader-cli refresh" from a systemd user timer every few hours, so
// apps are re-signed before their 7-day profiles expire even when the GUI is closed.
bool       AutoRefreshEnabled ();
rt::Status EnableAutoRefresh (rt::StrView cli_path);
rt::Status DisableAutoRefresh ();

// Path of iloader-cli next to the running executable.
rt::String SiblingExecutable (rt::StrView name);

// Runs a program and waits for it; returns its exit status (or -1).
i32 RunProgram (const char * const * argv);

}        // namespace core
