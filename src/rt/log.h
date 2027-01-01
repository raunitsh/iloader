#pragma once

namespace rt
{

enum class LogLevel
{
    Debug,
    Info,
    Warn,
    Error
};

// Messages below this level are dropped. Defaults to Info.
void SetLogLevel (LogLevel level);

void LogDebug (const char * format, ...) __attribute__ ((format (printf, 1, 2)));
void LogInfo (const char * format, ...) __attribute__ ((format (printf, 1, 2)));
void LogWarn (const char * format, ...) __attribute__ ((format (printf, 1, 2)));
void LogError (const char * format, ...) __attribute__ ((format (printf, 1, 2)));

}        // namespace rt
