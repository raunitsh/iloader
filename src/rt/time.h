#pragma once

#include "rt/str.h"
#include "rt/types.h"

namespace rt
{

i64 UnixSeconds ();
u64 MonotonicMs ();

// Seconds between 1970-01-01 and 2001-01-01, the epoch Apple's plist dates use.
static const i64 AppleEpochOffset = 978307200;

// "2025-01-31T12:00:00Z" <-> unix seconds. Parse returns false on malformed input.
bool   ParseIso8601 (StrView text, i64 * unix_seconds);
String FormatIso8601 (i64 unix_seconds);

}        // namespace rt
