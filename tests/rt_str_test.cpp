#include "test.h"
#include "rt/str.h"
#include "rt/util.h"

void
TestStrViewBasics ()
{
    rt::StrView empty;
    rt::StrView path;

    path = "Payload/App.app/Info.plist";
    CHECK (empty.Empty ());
    CHECK (path.Size () == 26);
    CHECK (path.StartsWith ("Payload/"));
    CHECK (path.EndsWith (".plist"));
    CHECK (!path.EndsWith ("Payload/App.app/Info.plist.bak"));
    CHECK (path.Find ("App.app") == 8);
    CHECK (path.Find ("missing") == -1);
    CHECK (path.FindChar ('/') == 7);
    CHECK (path.FindChar ('#') == -1);
    CHECK (path.Equals ("Payload/App.app/Info.plist"));
    CHECK (!path.Equals ("Payload"));
}

void
TestStrViewSub ()
{
    rt::StrView text;

    text = "hello world";
    CHECK (text.Sub (6, 5).Equals ("world"));
    CHECK (text.Sub (6, 100).Equals ("world"));
    CHECK (text.Sub (100, 5).Empty ());
    CHECK (text.Sub (0, 0).Empty ());
}

void
TestStringAppendAndFormat ()
{
    rt::String text;
    i32        i;

    CHECK (text.Empty ());
    CHECK (text.CStr ()[0] == '\0');
    text.Append ("abc");
    text.AppendChar ('-');
    text.AppendFormat ("%d:%s", 42, "x");
    CHECK (text.View ().Equals ("abc-42:x"));
    CHECK (text.CStr ()[text.Size ()] == '\0');
    for (i = 0; i < 1000; i++)
    {
        text.AppendChar ('z');
    }
    CHECK (text.Size () == 1008);
    text.Clear ();
    CHECK (text.Empty ());
    CHECK (text.CStr ()[0] == '\0');
}

void
TestStringMoveAndClone ()
{
    rt::String original;
    rt::String moved;
    rt::String copy;

    original = rt::String::From ("bundle.id");
    copy     = original.Clone ();
    moved    = rt::Move (original);
    CHECK (original.Empty ());
    CHECK (moved.View ().Equals ("bundle.id"));
    CHECK (copy.View ().Equals ("bundle.id"));
    CHECK (copy.CStr () != moved.CStr ());
}
