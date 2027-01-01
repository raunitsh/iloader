#include "test.h"
#include "rt/file.h"

void
TestFileRoundTrip ()
{
    rt::Result<rt::String>          dir;
    rt::String                      nested;
    rt::String                      path;
    rt::Status                      status;
    rt::Result<rt::Bytes>           read;
    rt::Result<rt::Vec<rt::String>> listing;
    rt::Result<u64>                 size;

    dir = rt::MakeTempDir ("iloader-test");
    CHECK (!dir.Failed ());
    nested = rt::JoinPath (dir.value.View (), "a/b/c");
    status = rt::MakeDirs (nested.View (), 0700);
    CHECK (!status.Failed ());
    CHECK (rt::IsDirectory (nested.View ()));

    path   = rt::JoinPath (nested.View (), "file.bin");
    status = rt::WriteFileAtomic (path.View (), "hello", 5, 0600);
    CHECK (!status.Failed ());
    read = rt::ReadFile (path.View ());
    CHECK (!read.Failed () && rt::BytesView (read.value).Equals ("hello"));
    size = rt::FileSize (path.View ());
    CHECK (!size.Failed () && size.value == 5);

    listing = rt::ListDirectory (nested.View ());
    CHECK (!listing.Failed () && listing.value.Size () == 1 && listing.value[0].View ().Equals ("file.bin"));

    status = rt::RemoveTree (dir.value.View ());
    CHECK (!status.Failed ());
    CHECK (!rt::PathExists (dir.value.View ()));
    CHECK (rt::ReadFile (path.View ()).Failed ());
}

void
TestPathHelpers ()
{
    rt::String joined;

    joined = rt::JoinPath ("a/", "b");
    CHECK (joined.View ().Equals ("a/b"));
    joined = rt::JoinPath ("a", "b");
    CHECK (joined.View ().Equals ("a/b"));
    CHECK (rt::BaseName ("Payload/App.app/").Equals ("App.app"));
    CHECK (rt::BaseName ("file").Equals ("file"));
    CHECK (rt::DirName ("Payload/App.app/Info.plist").Equals ("Payload/App.app"));
    CHECK (rt::DirName ("/x").Equals ("/"));
    CHECK (rt::DirName ("x").Equals ("."));
}
