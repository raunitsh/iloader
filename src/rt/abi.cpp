// The pieces of the C++ ABI the compiler expects from libstdc++/libsupc++, which we don't link.
// Names here are fixed by the ABI, so they are exempt from the naming rules.

#include "rt/mem.h"
#include "rt/panic.h"

void *
operator new (usize size)
{
    return rt::Alloc (size);
}

void *
operator new[] (usize size)
{
    return rt::Alloc (size);
}

void
operator delete (void * ptr) noexcept
{
    rt::Free (ptr);
}

void
operator delete[] (void * ptr) noexcept
{
    rt::Free (ptr);
}

void
operator delete (void * ptr, usize) noexcept
{
    rt::Free (ptr);
}

void
operator delete[] (void * ptr, usize) noexcept
{
    rt::Free (ptr);
}

extern "C" void
__cxa_pure_virtual ()
{
    rt::Panic ("pure virtual function called");
}
