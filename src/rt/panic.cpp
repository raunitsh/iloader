#include "rt/panic.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

namespace rt
{

void
Panic (const char * format, ...)
{
    va_list args;

    va_start (args, format);
    fputs ("panic: ", stderr);
    vfprintf (stderr, format, args);
    fputc ('\n', stderr);
    va_end (args);
    abort ();
}

}        // namespace rt
