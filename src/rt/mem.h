#pragma once

#include "rt/types.h"

namespace rt
{

// All allocation goes through these. They never return null: running out of memory panics.
void * Alloc (usize size);
void * AllocZeroed (usize size);
void * Realloc (void * ptr, usize size);
void   Free (void * ptr);

// Allocates room for count objects of size each, panicking if count * size overflows.
void * AllocArray (usize count, usize size);

}        // namespace rt
