#pragma once

// A name for each enumerator and back, from one table per enum: the stored
// and wire forms of the core's enums.
//
// Plain C++20 (no Qt).

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace seventhslide::util {

/// One enumerator and its name. In a table of them, the first row is the
/// default: what ``name_of`` gives for a value the table lacks and
/// ``value_of`` for a name it lacks.
template <class E>
struct Named {
    E value;
    std::string_view name;
};

template <class E, std::size_t N>
[[nodiscard]] constexpr std::string_view name_of(const Named<E> (&table)[N], E value) noexcept
{
    for (const auto& row : table) {
        if (row.value == value) {
            return row.name;
        }
    }
    return table[0].name;
}

template <class E, std::size_t N>
[[nodiscard]] constexpr E value_of(const Named<E> (&table)[N], std::string_view name) noexcept
{
    for (const auto& row : table) {
        if (row.name == name) {
            return row.value;
        }
    }
    return table[0].value;
}

/// The names of ``table``, in its order.
template <class E, std::size_t N>
[[nodiscard]] constexpr std::array<std::string_view, N> names(const Named<E> (&table)[N]) noexcept
{
    std::array<std::string_view, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out[i] = table[i].name;
    }
    return out;
}

/// The enumerator ``name`` names in ``table``; nullopt for a name it lacks.
template <class E, std::size_t N>
[[nodiscard]] constexpr std::optional<E> find_value(const Named<E> (&table)[N],
                                                    std::string_view name) noexcept
{
    for (const auto& row : table) {
        if (row.name == name) {
            return row.value;
        }
    }
    return std::nullopt;
}

}  // namespace seventhslide::util
