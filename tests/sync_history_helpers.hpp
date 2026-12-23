#pragma once

// What the tests of the replicated state and its rules make libraries of.

#include <cstddef>
#include <iterator>
#include <random>
#include <string>

namespace seventhslide::test {

/// A uid of its own for each letter, in the letters' order.
inline std::string uid(char letter)
{
    return std::string(32, letter);
}

/// Numbers from the engine alone: the library's distributions differ between
/// platforms.
class Dice {
public:
    explicit Dice(unsigned seed)
        : engine_(seed)
    {
    }
    std::size_t below(std::size_t n) { return engine_() % n; }
    bool one_in(std::size_t n) { return below(n) == 0; }
    template <typename List>
    auto& of(List& from)
    {
        return *std::next(std::begin(from), static_cast<std::ptrdiff_t>(below(std::size(from))));
    }

private:
    std::mt19937 engine_;
};

}  // namespace seventhslide::test
