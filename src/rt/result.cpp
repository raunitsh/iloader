#include "rt/result.h"

#include <errno.h>

namespace rt
{

Error
MakeError (ErrorKind kind, const char * what)
{
    Error error;

    error.kind = kind;
    error.code = 0;
    error.what = what;
    return error;
}

Error
SystemError (const char * what)
{
    Error error;

    error.kind = ErrorKind::System;
    error.code = errno;
    error.what = what;
    return error;
}

const char *
ErrorKindName (ErrorKind kind)
{
    switch (kind)
    {
        case ErrorKind::None:
            return "none";
        case ErrorKind::System:
            return "system";
        case ErrorKind::Io:
            return "io";
        case ErrorKind::Parse:
            return "parse";
        case ErrorKind::Protocol:
            return "protocol";
        case ErrorKind::Tls:
            return "tls";
        case ErrorKind::Auth:
            return "auth";
        case ErrorKind::Device:
            return "device";
        case ErrorKind::Unsupported:
            return "unsupported";
        case ErrorKind::Other:
            return "other";
    }
    return "?";
}

Status::Status () :
    ok (false), error (MakeError (ErrorKind::None, ""))
{
}

Status
Status::Ok ()
{
    Status status;

    status.ok = true;
    return status;
}

Status
Status::Fail (Error err)
{
    Status status;

    status.error = err;
    return status;
}

bool
Status::Failed () const
{
    return !ok;
}

}        // namespace rt
