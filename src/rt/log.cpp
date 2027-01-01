#include "rt/log.h"

#include <stdarg.h>
#include <stdio.h>

namespace rt
{

static LogLevel min_level = LogLevel::Info;

static const char *
LevelName (LogLevel level)
{
    switch (level)
    {
        case LogLevel::Debug:
            return "debug";
        case LogLevel::Info:
            return "info";
        case LogLevel::Warn:
            return "warn";
        case LogLevel::Error:
            return "error";
    }
    return "?";
}

static void
LogV (LogLevel level, const char * format, va_list args)
{
    if (level < min_level)
    {
        return;
    }
    fprintf (stderr, "[%s] ", LevelName (level));
    vfprintf (stderr, format, args);
    fputc ('\n', stderr);
}

void
SetLogLevel (LogLevel level)
{
    min_level = level;
}

void
LogDebug (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    LogV (LogLevel::Debug, format, args);
    va_end (args);
}

void
LogInfo (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    LogV (LogLevel::Info, format, args);
    va_end (args);
}

void
LogWarn (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    LogV (LogLevel::Warn, format, args);
    va_end (args);
}

void
LogError (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    LogV (LogLevel::Error, format, args);
    va_end (args);
}

}        // namespace rt
