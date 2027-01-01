#include "rt/log.h"
#include "rt/loop.h"
#include "rt/str.h"

#include <mbedtls/sha256.h>
#include <mbedtls/version.h>

static void
OnStartupTimer (void * ctx, i32 timer)
{
    rt::EventLoop * loop;

    (void) timer;
    loop = (rt::EventLoop *) ctx;
    rt::LogInfo ("event loop ok");
    loop->Stop ();
}

int
main ()
{
    rt::EventLoop   loop;
    rt::Status      status;
    rt::Result<i32> timer;
    rt::String      digest_hex;
    unsigned char   digest[32];
    usize           i;

    rt::LogInfo ("iloader %s (mbedTLS %s)", ILOADER_VERSION, MBEDTLS_VERSION_STRING);

    if (mbedtls_sha256 ((const unsigned char *) "abc", 3, digest, 0) != 0)
    {
        rt::LogError ("mbedtls_sha256 failed");
        return 1;
    }
    for (i = 0; i < sizeof (digest); i++)
    {
        digest_hex.AppendFormat ("%02x", digest[i]);
    }
    rt::LogInfo ("sha256(\"abc\") = %s", digest_hex.CStr ());

    status = loop.Init ();
    if (status.Failed ())
    {
        rt::LogError ("%s failed (errno %d)", status.error.what, status.error.code);
        return 1;
    }
    timer = loop.AddTimer (10, 0, OnStartupTimer, &loop);
    if (timer.Failed ())
    {
        rt::LogError ("%s failed (errno %d)", timer.error.what, timer.error.code);
        return 1;
    }
    status = loop.Run ();
    if (status.Failed ())
    {
        rt::LogError ("%s failed (errno %d)", status.error.what, status.error.code);
        return 1;
    }
    return 0;
}
