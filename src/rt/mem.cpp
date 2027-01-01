#include "rt/mem.h"
#include "rt/panic.h"

#include <stdlib.h>

namespace rt
{

void *
Alloc (usize size)
{
    void * ptr;

    ptr = malloc (size == 0 ? 1 : size);
    if (ptr == nullptr)
    {
        Panic ("out of memory allocating %zu bytes", size);
    }
    return ptr;
}

void *
AllocZeroed (usize size)
{
    void * ptr;

    ptr = calloc (1, size == 0 ? 1 : size);
    if (ptr == nullptr)
    {
        Panic ("out of memory allocating %zu bytes", size);
    }
    return ptr;
}

void *
Realloc (void * ptr, usize size)
{
    void * grown;

    grown = realloc (ptr, size == 0 ? 1 : size);
    if (grown == nullptr)
    {
        Panic ("out of memory reallocating to %zu bytes", size);
    }
    return grown;
}

void
Free (void * ptr)
{
    free (ptr);
}

void *
AllocArray (usize count, usize size)
{
    usize total;

    if (__builtin_mul_overflow (count, size, &total))
    {
        Panic ("allocation of %zu x %zu bytes overflows", count, size);
    }
    return Alloc (total);
}

}        // namespace rt
