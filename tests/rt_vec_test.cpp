#include "test.h"
#include "rt/str.h"
#include "rt/vec.h"

void
TestVecPushAndIndex ()
{
    rt::Vec<i32> values;
    i32          i;
    i32          sum;

    CHECK (values.Empty ());
    for (i = 0; i < 100; i++)
    {
        values.Push (i);
    }
    CHECK (values.Size () == 100);
    CHECK (values.capacity >= 100);
    sum = 0;
    for (i = 0; i < 100; i++)
    {
        sum += values[(usize) i];
    }
    CHECK (sum == 4950);
    CHECK (values.Last () == 99);
    CHECK (values.End () - values.Begin () == 100);
}

void
TestVecMoveOnlyElements ()
{
    rt::Vec<rt::String> names;
    rt::Vec<rt::String> taken;
    i32                 i;

    for (i = 0; i < 20; i++)
    {
        names.Push (rt::String::Format ("name-%d", i));
    }
    CHECK (names[0].View ().Equals ("name-0"));
    CHECK (names[19].View ().Equals ("name-19"));
    taken = rt::Move (names);
    CHECK (names.Empty ());
    CHECK (names.Data () == nullptr);
    CHECK (taken.Size () == 20);
    CHECK (taken[7].View ().Equals ("name-7"));
}

void
TestVecResizePopRemove ()
{
    rt::Vec<i32> values;
    i32          i;

    values.Resize (5);
    CHECK (values.Size () == 5);
    CHECK (values[4] == 0);
    for (i = 0; i < 5; i++)
    {
        values[(usize) i] = i * 10;
    }
    values.RemoveAt (1);
    CHECK (values.Size () == 4);
    CHECK (values[0] == 0);
    CHECK (values[1] == 20);
    CHECK (values[3] == 40);
    values.Pop ();
    CHECK (values.Size () == 3);
    values.Resize (1);
    CHECK (values.Size () == 1);
    values.Clear ();
    CHECK (values.Empty ());
}

// Pushing an element of the vector itself must survive the reallocation the push triggers.
void
TestVecPushAliasDuringGrow ()
{
    rt::Vec<rt::String> words;
    usize               i;

    words.Push (rt::String::From ("first"));
    for (i = words.Size (); i < words.capacity; i++)
    {
        words.Push (rt::String::From ("filler"));
    }
    CHECK (words.Size () == words.capacity);
    words.Push (words[0].Clone ());
    CHECK (words.Last ().View ().Equals ("first"));
    CHECK (words[0].View ().Equals ("first"));
}
