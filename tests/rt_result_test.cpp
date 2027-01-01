#include "test.h"
#include "rt/result.h"
#include "rt/str.h"

#include <errno.h>

void
TestResultOkAndFail ()
{
    rt::Result<i32>        number;
    rt::Result<rt::String> text;
    rt::Status             status;

    CHECK (number.Failed ());
    number = rt::Result<i32>::Ok (5);
    CHECK (!number.Failed ());
    CHECK (number.value == 5);

    text = rt::Result<rt::String>::Ok (rt::String::From ("hi"));
    CHECK (!text.Failed ());
    CHECK (text.value.View ().Equals ("hi"));

    text = rt::Result<rt::String>::Fail (rt::MakeError (rt::ErrorKind::Parse, "bad plist"));
    CHECK (text.Failed ());
    CHECK (text.error.kind == rt::ErrorKind::Parse);
    CHECK (rt::StrView (rt::ErrorKindName (text.error.kind)).Equals ("parse"));

    errno  = ENOENT;
    status = rt::Status::Fail (rt::SystemError ("open"));
    CHECK (status.Failed ());
    CHECK (status.error.code == ENOENT);
    status = rt::Status::Ok ();
    CHECK (!status.Failed ());
}
