#pragma once

#include "rt/types.h"
#include "rt/util.h"

namespace rt
{

// Sorts in place. Cmp is a struct with: static bool Less (const T & a, const T & b).
// Not stable. Insertion sort for small inputs, heapsort otherwise (O(n log n), no recursion).
template <typename T, typename Cmp>
void Sort (T * items, usize count);

template <typename T, typename Cmp>
void
SortInsertion (T * items, usize count)
{
    usize i;
    usize j;

    for (i = 1; i < count; i++)
    {
        j = i;
        while (j > 0 && Cmp::Less (items[j], items[j - 1]))
        {
            Swap (items[j], items[j - 1]);
            j--;
        }
    }
}

template <typename T, typename Cmp>
void
SortSiftDown (T * items, usize root, usize end)
{
    usize child;

    while (true)
    {
        child = root * 2 + 1;
        if (child >= end)
        {
            return;
        }
        if (child + 1 < end && Cmp::Less (items[child], items[child + 1]))
        {
            child++;
        }
        if (!Cmp::Less (items[root], items[child]))
        {
            return;
        }
        Swap (items[root], items[child]);
        root = child;
    }
}

template <typename T, typename Cmp>
void
SortHeap (T * items, usize count)
{
    usize start;
    usize end;

    start = count / 2;
    while (start > 0)
    {
        start--;
        SortSiftDown<T, Cmp> (items, start, count);
    }
    end = count;
    while (end > 1)
    {
        end--;
        Swap (items[0], items[end]);
        SortSiftDown<T, Cmp> (items, 0, end);
    }
}

template <typename T, typename Cmp>
void
Sort (T * items, usize count)
{
    if (count < 2)
    {
        return;
    }
    if (count <= 16)
    {
        SortInsertion<T, Cmp> (items, count);
        return;
    }
    SortHeap<T, Cmp> (items, count);
}

}        // namespace rt
