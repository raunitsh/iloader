#pragma once

#include <type_traits>

namespace rt
{

template <typename T>
constexpr std::remove_reference_t<T> &&
Move (T && value)
{
    return static_cast<std::remove_reference_t<T> &&> (value);
}

template <typename T>
constexpr T &&
Forward (std::remove_reference_t<T> & value)
{
    return static_cast<T &&> (value);
}

template <typename T>
void
Swap (T & a, T & b)
{
    T held = Move (a);

    a = Move (b);
    b = Move (held);
}

template <typename T>
constexpr const T &
Min (const T & a, const T & b)
{
    return b < a ? b : a;
}

template <typename T>
constexpr const T &
Max (const T & a, const T & b)
{
    return a < b ? b : a;
}

}        // namespace rt
