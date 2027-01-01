#pragma once

#include "rt/mem.h"
#include "rt/panic.h"
#include "rt/types.h"
#include "rt/util.h"

#include <new>
#include <string.h>
#include <type_traits>

namespace rt
{

// Growable array. Move-only: copies are explicit so they never happen by accident.
template <typename T>
struct Vec
{
    T *   data;
    usize size;
    usize capacity;

    Vec ();
    Vec (const Vec &) = delete;
    Vec (Vec && other);
    ~Vec ();

    Vec & operator= (const Vec &) = delete;
    Vec & operator= (Vec && other);

    T &       operator[] (usize index);
    const T & operator[] (usize index) const;

    usize     Size () const;
    bool      Empty () const;
    T *       Data ();
    const T * Data () const;
    T *       Begin ();
    T *       End ();
    T &       Last ();
    const T & Last () const;

    void Reserve (usize wanted);
    void Resize (usize count);
    void Push (const T & value);
    void Push (T && value);
    void Append (const T * items, usize count);        // Copies count items; items must not point into this Vec.
    void Pop ();
    void RemoveAt (usize index);
    void Clear ();

    template <typename U>
    void  PushValue (U && value);
    void  MoveInto (T * fresh);
    usize NextCapacity () const;
};

template <typename T>
Vec<T>::Vec () :
    data (nullptr), size (0), capacity (0)
{
}

template <typename T>
Vec<T>::Vec (Vec && other) :
    data (other.data), size (other.size), capacity (other.capacity)
{
    other.data     = nullptr;
    other.size     = 0;
    other.capacity = 0;
}

template <typename T>
Vec<T>::~Vec ()
{
    Clear ();
    Free (data);
}

template <typename T>
Vec<T> &
Vec<T>::operator= (Vec && other)
{
    if (this == &other)
    {
        return *this;
    }
    Clear ();
    Free (data);
    data           = other.data;
    size           = other.size;
    capacity       = other.capacity;
    other.data     = nullptr;
    other.size     = 0;
    other.capacity = 0;
    return *this;
}

template <typename T>
T &
Vec<T>::operator[] (usize index)
{
    RT_ASSERT (index < size);
    return data[index];
}

template <typename T>
const T &
Vec<T>::operator[] (usize index) const
{
    RT_ASSERT (index < size);
    return data[index];
}

template <typename T>
usize
Vec<T>::Size () const
{
    return size;
}

template <typename T>
bool
Vec<T>::Empty () const
{
    return size == 0;
}

template <typename T>
T *
Vec<T>::Data ()
{
    return data;
}

template <typename T>
const T *
Vec<T>::Data () const
{
    return data;
}

template <typename T>
T *
Vec<T>::Begin ()
{
    return data;
}

template <typename T>
T *
Vec<T>::End ()
{
    return data + size;
}

template <typename T>
T &
Vec<T>::Last ()
{
    RT_ASSERT (size > 0);
    return data[size - 1];
}

template <typename T>
const T &
Vec<T>::Last () const
{
    RT_ASSERT (size > 0);
    return data[size - 1];
}

template <typename T>
void
Vec<T>::Reserve (usize wanted)
{
    T * fresh;

    if (wanted <= capacity)
    {
        return;
    }
    fresh = (T *) AllocArray (wanted, sizeof (T));
    MoveInto (fresh);
    Free (data);
    data     = fresh;
    capacity = wanted;
}

template <typename T>
void
Vec<T>::Resize (usize count)
{
    usize i;

    if (count < size)
    {
        for (i = count; i < size; i++)
        {
            data[i].~T ();
        }
        size = count;
        return;
    }
    Reserve (count);
    for (i = size; i < count; i++)
    {
        new (&data[i]) T ();
    }
    size = count;
}

template <typename T>
void
Vec<T>::Push (const T & value)
{
    PushValue (value);
}

template <typename T>
void
Vec<T>::Push (T && value)
{
    PushValue (Move (value));
}

template <typename T>
void
Vec<T>::Append (const T * items, usize count)
{
    usize i;

    if (count == 0)
    {
        return;
    }
    RT_ASSERT (items + count <= data || items >= data + capacity);
    if (size + count > capacity)
    {
        Reserve (Max (size + count, NextCapacity ()));
    }
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        memcpy ((void *) (data + size), (const void *) items, count * sizeof (T));
    }
    else
    {
        for (i = 0; i < count; i++)
        {
            new (&data[size + i]) T (items[i]);
        }
    }
    size += count;
}

template <typename T>
void
Vec<T>::Pop ()
{
    RT_ASSERT (size > 0);
    size--;
    data[size].~T ();
}

template <typename T>
void
Vec<T>::RemoveAt (usize index)
{
    usize i;

    RT_ASSERT (index < size);
    for (i = index; i + 1 < size; i++)
    {
        data[i] = Move (data[i + 1]);
    }
    Pop ();
}

template <typename T>
void
Vec<T>::Clear ()
{
    usize i;

    for (i = 0; i < size; i++)
    {
        data[i].~T ();
    }
    size = 0;
}

// The new element is constructed before the old ones move, because value may refer to one of them.
template <typename T>
template <typename U>
void
Vec<T>::PushValue (U && value)
{
    T *   fresh;
    usize fresh_capacity;

    if (size < capacity)
    {
        new (&data[size]) T (Forward<U> (value));
        size++;
        return;
    }
    fresh_capacity = NextCapacity ();
    fresh          = (T *) AllocArray (fresh_capacity, sizeof (T));
    new (&fresh[size]) T (Forward<U> (value));
    MoveInto (fresh);
    Free (data);
    data     = fresh;
    capacity = fresh_capacity;
    size++;
}

template <typename T>
void
Vec<T>::MoveInto (T * fresh)
{
    usize i;

    for (i = 0; i < size; i++)
    {
        new (&fresh[i]) T (Move (data[i]));
        data[i].~T ();
    }
}

template <typename T>
usize
Vec<T>::NextCapacity () const
{
    return capacity == 0 ? 8 : capacity * 2;
}

}        // namespace rt
