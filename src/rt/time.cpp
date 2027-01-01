#include "rt/time.h"

#include <time.h>

namespace rt
{

i64
UnixSeconds ()
{
    return (i64) time (nullptr);
}

u64
MonotonicMs ()
{
    timespec now;

    clock_gettime (CLOCK_MONOTONIC, &now);
    return (u64) now.tv_sec * 1000 + (u64) now.tv_nsec / 1000000;
}

static bool
ParseDigits (StrView text, usize start, usize count, i32 * out)
{
    usize i;
    i32   value;

    if (start + count > text.size)
    {
        return false;
    }
    value = 0;
    for (i = start; i < start + count; i++)
    {
        if (text.data[i] < '0' || text.data[i] > '9')
        {
            return false;
        }
        value = value * 10 + (text.data[i] - '0');
    }
    *out = value;
    return true;
}

// Accepts "YYYY-MM-DDTHH:MM:SS" followed by optional fractional seconds and "Z" (or nothing).
bool
ParseIso8601 (StrView text, i64 * unix_seconds)
{
    tm  parts;
    i32 year;
    i32 month;
    i32 day;
    i32 hour;
    i32 minute;
    i32 second;

    if (text.size < 19 || text.data[4] != '-' || text.data[7] != '-' || (text.data[10] != 'T' && text.data[10] != ' ') || text.data[13] != ':' || text.data[16] != ':')
    {
        return false;
    }
    if (!ParseDigits (text, 0, 4, &year) || !ParseDigits (text, 5, 2, &month) || !ParseDigits (text, 8, 2, &day) || !ParseDigits (text, 11, 2, &hour) || !ParseDigits (text, 14, 2, &minute) || !ParseDigits (text, 17, 2, &second))
    {
        return false;
    }
    parts         = tm ();
    parts.tm_year = year - 1900;
    parts.tm_mon  = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min  = minute;
    parts.tm_sec  = second;
    *unix_seconds = (i64) timegm (&parts);
    return true;
}

String
FormatIso8601 (i64 unix_seconds)
{
    time_t seconds;
    tm     parts;
    char   buffer[32];

    seconds = (time_t) unix_seconds;
    gmtime_r (&seconds, &parts);
    strftime (buffer, sizeof (buffer), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return String::From (buffer);
}

}        // namespace rt
