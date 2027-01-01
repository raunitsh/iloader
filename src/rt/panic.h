#pragma once

namespace rt
{

// Prints the message to stderr and aborts. Used for broken invariants, never for expected failures (those return Status/Result).
[[noreturn]] void Panic (const char * format, ...) __attribute__ ((format (printf, 1, 2)));

}        // namespace rt

#define RT_ASSERT(cond) ((cond) ? (void) 0 : rt::Panic ("assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__))
