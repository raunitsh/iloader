#include "test.h"
#include "rt/sort.h"
#include "rt/vec.h"

struct IntLess
{
    static bool
    Less (const i32 & a, const i32 & b)
    {
        return a < b;
    }
};

struct Entry
{
    i32 key;
    i32 payload;
};

struct EntryByKey
{
    static bool
    Less (const Entry & a, const Entry & b)
    {
        return a.key < b.key;
    }
};

static bool
IsSorted (const i32 * items, usize count)
{
    usize i;

    for (i = 1; i < count; i++)
    {
        if (items[i] < items[i - 1])
        {
            return false;
        }
    }
    return true;
}

void
TestSortSmall ()
{
    i32 items[7];

    items[0] = 5;
    items[1] = -1;
    items[2] = 3;
    items[3] = 3;
    items[4] = 0;
    items[5] = 9;
    items[6] = -7;
    rt::Sort<i32, IntLess> (items, 7);
    CHECK (IsSorted (items, 7));
    CHECK (items[0] == -7);
    CHECK (items[6] == 9);
    rt::Sort<i32, IntLess> (items, 0);
    rt::Sort<i32, IntLess> (items, 1);
}

void
TestSortLarge ()
{
    rt::Vec<i32> items;
    u32          state;
    i64          sum_before;
    i64          sum_after;
    usize        i;

    state      = 12345;
    sum_before = 0;
    for (i = 0; i < 5000; i++)
    {
        // Small LCG so the test is deterministic without a random source.
        state = state * 1103515245u + 12345u;
        items.Push ((i32) (state >> 16) % 1000);
        sum_before += items.Last ();
    }
    rt::Sort<i32, IntLess> (items.Data (), items.Size ());
    CHECK (IsSorted (items.Data (), items.Size ()));
    sum_after = 0;
    for (i = 0; i < items.Size (); i++)
    {
        sum_after += items[i];
    }
    CHECK (sum_before == sum_after);
}

void
TestSortByKey ()
{
    rt::Vec<Entry> entries;
    Entry          entry;
    i32            i;

    for (i = 0; i < 40; i++)
    {
        entry.key     = (i * 17) % 40;
        entry.payload = i;
        entries.Push (entry);
    }
    rt::Sort<Entry, EntryByKey> (entries.Data (), entries.Size ());
    for (i = 0; i < 40; i++)
    {
        CHECK (entries[(usize) i].key == i);
        CHECK ((entries[(usize) i].payload * 17) % 40 == i);
    }
}
