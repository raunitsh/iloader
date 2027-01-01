#pragma once

#include "rt/types.h"
#include "rt/util.h"

namespace rt
{

enum class ErrorKind
{
    None,
    System,
    Io,
    Parse,
    Protocol,
    Tls,
    Auth,
    Device,
    Unsupported,
    Other
};

struct Error
{
    ErrorKind    kind;
    i32          code;        // errno for System errors, otherwise kind-specific.
    const char * what;        // Static string describing what failed.
};

Error        MakeError (ErrorKind kind, const char * what);
Error        SystemError (const char * what);        // Captures errno.
const char * ErrorKindName (ErrorKind kind);

struct Status
{
    bool  ok;
    Error error;

    Status ();

    static Status Ok ();
    static Status Fail (Error err);

    bool Failed () const;
};

// Default-constructible so it can be declared at the top of a function and assigned later.
template <typename T>
struct Result
{
    bool  ok;
    T     value;
    Error error;

    Result ();

    static Result Ok (T val);
    static Result Fail (Error err);

    bool Failed () const;
};

template <typename T>
Result<T>::Result () :
    ok (false), value (), error (MakeError (ErrorKind::None, ""))
{
}

template <typename T>
Result<T>
Result<T>::Ok (T val)
{
    Result<T> result;

    result.ok    = true;
    result.value = Move (val);
    return result;
}

template <typename T>
Result<T>
Result<T>::Fail (Error err)
{
    Result<T> result;

    result.error = err;
    return result;
}

template <typename T>
bool
Result<T>::Failed () const
{
    return !ok;
}

}        // namespace rt
