#pragma once

// The one way a list model's rows become new ones: ``RowSteps::replace``,
// keyed by a key each model names. A view of the rows keeps its delegates
// and where it is scrolled (ListView keeps contentY on dataChanged;
// beginResetModel jumps scroll to the top).
//
// The same list with rows come and gone (an edit, another computer's sync)
// changes by those rows alone, and stays where it is scrolled. A list with
// nothing in common is another list: a reset, as is one whose keys repeat.
// So is another view of the rows, as a search: the model says which. Rows
// that can be compared are said to change only where they did.

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace seventhslide::app {

/// Move ``rows[from]`` to ``to`` (both in range), the others keeping their
/// order. A model brackets it with ``beginMoveRows(..., move_destination(from,
/// to))``.
template<typename T>
void move_element(std::vector<T>& rows, std::size_t from, std::size_t to)
{
    const auto at = rows.begin();
    const auto f = static_cast<std::ptrdiff_t>(from);
    const auto t = static_cast<std::ptrdiff_t>(to);
    if (f < t) {
        std::rotate(at + f, at + f + 1, at + t + 1);
    } else if (t < f) {
        std::rotate(at + t, at + f, at + f + 1);
    }
}

/// Where Qt's ``beginMoveRows`` is told row ``from`` lands when it moves to
/// ``to``: the row before which it goes, counted before it moves.
[[nodiscard]] constexpr int move_destination(int from, int to) noexcept
{
    return to > from ? to + 1 : to;
}

/// What a list becoming another is, by the keys of its rows: nothing, the
/// same rows (perhaps in another order), or another list.
enum class ListReplace { Noop, DataChanged, Reset };

template<typename Key>
ListReplace classify_identity_keys(const std::vector<Key>& dest, const std::vector<Key>& next)
{
    if (dest.empty() && next.empty()) {
        return ListReplace::Noop;
    }
    if (dest.size() != next.size()) {
        return ListReplace::Reset;
    }
    auto a = dest;
    auto b = next;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    return a == b ? ListReplace::DataChanged : ListReplace::Reset;
}

/// The rows that stay on the way from one list to another, marked in each.
struct KeptRows {
    std::vector<char> before;
    std::vector<char> after;
};

/// As many rows as can stay, those both lists hold in the same order; one that
/// moved goes and comes back. None when the lists have nothing in common or
/// their keys repeat.
template<typename Key>
std::optional<KeptRows> kept_rows(const std::vector<Key>& before, const std::vector<Key>& after)
{
    std::map<Key, int> place;
    for (int i = 0; i < static_cast<int>(after.size()); ++i) {
        if (!place.emplace(after[static_cast<std::size_t>(i)], i).second) {
            return std::nullopt;
        }
    }
    std::map<Key, int> seen;
    std::vector<int> rows;
    std::vector<int> places;
    for (int i = 0; i < static_cast<int>(before.size()); ++i) {
        const auto& key = before[static_cast<std::size_t>(i)];
        if (!seen.emplace(key, i).second) {
            return std::nullopt;
        }
        if (const auto it = place.find(key); it != place.end()) {
            rows.push_back(i);
            places.push_back(it->second);
        }
    }
    if (rows.empty()) {
        return std::nullopt;
    }
    // The longest run of places that only rises. ``ends[n]`` is the entry
    // ending the best run of n + 1, ``previous`` the entry before each.
    std::vector<int> ends;
    std::vector<int> previous(places.size(), -1);
    for (int i = 0; i < static_cast<int>(places.size()); ++i) {
        const auto at = std::lower_bound(ends.begin(), ends.end(), places[static_cast<std::size_t>(i)],
                                         [&](int end, int value) {
                                             return places[static_cast<std::size_t>(end)] < value;
                                         });
        if (at != ends.begin()) {
            previous[static_cast<std::size_t>(i)] = *std::prev(at);
        }
        if (at == ends.end()) {
            ends.push_back(i);
        } else {
            *at = i;
        }
    }
    KeptRows kept{std::vector<char>(before.size()), std::vector<char>(after.size())};
    for (int i = ends.back(); i >= 0; i = previous[static_cast<std::size_t>(i)]) {
        kept.before[static_cast<std::size_t>(rows[static_cast<std::size_t>(i)])] = 1;
        kept.after[static_cast<std::size_t>(places[static_cast<std::size_t>(i)])] = 1;
    }
    return kept;
}

/// What becomes of rows that changed places: each place reads its new row
/// (another sort of the same rows); a row that moved goes and comes back
/// where it now is (a row a view may be holding, as one being typed in); or
/// a row that moved is moved there, and a view keeps its delegate (a slide's
/// thumbnail, an object on the stage). Rows that came or went come and go
/// either way. Carried rows whose keys repeat are another list.
enum class Reordered { InPlace, Moved, Carried };

/// A list model's rows changed step by step, each announced as it happens. A
/// model using this declares it a friend, for its begin and end calls.
struct RowSteps {
    /// ``drop(first, last)`` for each run of rows going, last first, then
    /// ``settle()``, then ``add(first, last)`` for each run coming, in order.
    template<typename Model, typename Drop, typename Settle, typename Add>
    static void apply(Model& model, const KeptRows& kept, Drop drop, Settle settle, Add add)
    {
        for (int last = static_cast<int>(kept.before.size()) - 1; last >= 0; --last) {
            if (kept.before[static_cast<std::size_t>(last)]) {
                continue;
            }
            int first = last;
            while (first > 0 && !kept.before[static_cast<std::size_t>(first - 1)]) {
                --first;
            }
            model.beginRemoveRows({}, first, last);
            drop(first, last);
            model.endRemoveRows();
            last = first;
        }
        settle();
        const int rows = static_cast<int>(kept.after.size());
        for (int first = 0; first < rows; ++first) {
            if (kept.after[static_cast<std::size_t>(first)]) {
                continue;
            }
            int last = first;
            while (last + 1 < rows && !kept.after[static_cast<std::size_t>(last + 1)]) {
                ++last;
            }
            model.beginInsertRows({}, first, last);
            add(first, last);
            model.endInsertRows();
            first = last;
        }
    }

    /// ``rows`` becomes ``next``, as little of the view changing as may be:
    /// rows come and go by key, and the rows that stay are a ``dataChanged``,
    /// of only those that differ when ``T`` can be compared. ``reordered``
    /// says what rows in another order are.
    template<typename Model, typename T, typename KeyFn>
    static void replace(Model& model, std::vector<T>& rows, std::vector<T> next, KeyFn key,
                        Reordered reordered = Reordered::InPlace)
    {
        const auto keys = [&](const std::vector<T>& list) {
            using Key = std::decay_t<std::invoke_result_t<KeyFn&, const T&>>;
            std::vector<Key> out;
            out.reserve(list.size());
            std::transform(list.begin(), list.end(), std::back_inserter(out),
                           [&](const T& row) { return std::invoke(key, row); });
            return out;
        };
        const auto before = keys(rows);
        const auto after = keys(next);
        auto kind = classify_identity_keys(before, after);
        if (kind == ListReplace::Noop) {
            return;
        }
        if (kind == ListReplace::DataChanged && reordered != Reordered::InPlace
            && (before != after || (reordered == Reordered::Carried && repeats(after)))) {
            kind = ListReplace::Reset;
        }
        const auto kept = kind == ListReplace::Reset ? kept_rows(before, after) : std::nullopt;
        // Per row of ``next``: whether a view must read it again.
        std::vector<char> differs(next.size(), 1);
        if (kind == ListReplace::DataChanged) {
            if constexpr (std::equality_comparable<T>) {
                for (std::size_t i = 0; i < next.size(); ++i) {
                    differs[i] = !(rows[i] == next[i]);
                }
            }
            rows = std::move(next);
        } else if (kept && reordered == Reordered::Carried) {
            carry(model, rows, next, before, after, *kept, differs);
        } else if (kept) {
            apply(
                model, *kept,
                [&](int first, int last) { rows.erase(rows.begin() + first, rows.begin() + last + 1); },
                [&] {
                    // What stays reads as it is now.
                    std::size_t at = 0;
                    for (std::size_t i = 0; i < next.size(); ++i) {
                        if (kept->after[i]) {
                            if constexpr (std::equality_comparable<T>) {
                                differs[i] = !(rows[at] == next[i]);
                            }
                            rows[at++] = next[i];
                        }
                    }
                },
                [&](int first, int last) {
                    rows.insert(rows.begin() + first, next.begin() + first, next.begin() + last + 1);
                    if constexpr (std::equality_comparable<T>) {
                        // Come now: read as it is made.
                        std::fill(differs.begin() + first, differs.begin() + last + 1, 0);
                    }
                });
        } else {
            model.beginResetModel();
            rows = std::move(next);
            model.endResetModel();
            return;
        }
        announce_differing(model, differs);
    }

private:
    /// Whether any of ``keys`` repeats.
    template<typename Key>
    [[nodiscard]] static bool repeats(const std::vector<Key>& keys)
    {
        auto sorted = keys;
        std::sort(sorted.begin(), sorted.end());
        return std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end();
    }

    /// ``replace`` for ``Reordered::Carried``: the rows only ``before`` holds
    /// go, each row both hold that ``kept`` does not keep is moved to its new
    /// place, then the rows only ``after`` holds come. ``differs`` is marked
    /// for the rows that stay and read otherwise now.
    template<typename Model, typename T, typename Key>
    static void carry(Model& model, std::vector<T>& rows, std::vector<T>& next,
                      const std::vector<Key>& before, const std::vector<Key>& after,
                      const KeptRows& kept, std::vector<char>& differs)
    {
        // The rows both lists hold, marked in each.
        std::map<Key, std::size_t> place;
        for (std::size_t i = 0; i < after.size(); ++i) {
            place.emplace(after[i], i);
        }
        KeptRows both{std::vector<char>(before.size()), std::vector<char>(after.size())};
        for (std::size_t i = 0; i < before.size(); ++i) {
            if (const auto it = place.find(before[i]); it != place.end()) {
                both.before[i] = 1;
                both.after[it->second] = 1;
            }
        }
        // The keys of the rows held, as they move.
        std::vector<Key> held;
        apply(
            model, both,
            [&](int first, int last) { rows.erase(rows.begin() + first, rows.begin() + last + 1); },
            [&] {
                for (std::size_t i = 0; i < before.size(); ++i) {
                    if (both.before[i]) {
                        held.push_back(before[i]);
                    }
                }
                const auto at = [&](const Key& k) {
                    return static_cast<int>(std::find(held.begin(), held.end(), k) - held.begin());
                };
                // Each row not kept goes just after the one before it in
                // ``after``, which is in its place already: kept, or moved
                // there first.
                const Key* previous = nullptr;
                for (std::size_t i = 0; i < after.size(); ++i) {
                    if (!both.after[i]) {
                        continue;
                    }
                    if (!kept.after[i]) {
                        const int from = at(after[i]);
                        const int behind = previous != nullptr ? at(*previous) : -1;
                        const int to = from < behind ? behind : behind + 1;
                        if (from != to) {
                            model.beginMoveRows({}, from, from, {}, move_destination(from, to));
                            move_element(rows, static_cast<std::size_t>(from), static_cast<std::size_t>(to));
                            move_element(held, static_cast<std::size_t>(from), static_cast<std::size_t>(to));
                            model.endMoveRows();
                        }
                    }
                    previous = &after[i];
                }
                // What stays reads as it is now.
                std::size_t row = 0;
                for (std::size_t i = 0; i < next.size(); ++i) {
                    if (both.after[i]) {
                        if constexpr (std::equality_comparable<T>) {
                            differs[i] = !(rows[row] == next[i]);
                        }
                        rows[row++] = next[i];
                    }
                }
            },
            [&](int first, int last) {
                rows.insert(rows.begin() + first, next.begin() + first, next.begin() + last + 1);
                if constexpr (std::equality_comparable<T>) {
                    // Come now: read as it is made.
                    std::fill(differs.begin() + first, differs.begin() + last + 1, 0);
                }
            });
    }

    /// A ``dataChanged`` for each run of rows ``differs`` marks.
    template<typename Model>
    static void announce_differing(Model& model, const std::vector<char>& differs)
    {
        const int rows = static_cast<int>(differs.size());
        for (int first = 0; first < rows; ++first) {
            if (!differs[static_cast<std::size_t>(first)]) {
                continue;
            }
            int last = first;
            while (last + 1 < rows && differs[static_cast<std::size_t>(last + 1)]) {
                ++last;
            }
            emit model.dataChanged(model.index(first), model.index(last));
            first = last;
        }
    }
};

} // namespace seventhslide::app
