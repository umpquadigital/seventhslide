#include "seventhslide/update/update_target.hpp"

#include <algorithm>

namespace seventhslide::update {

Standing standing(const Version& running, const std::vector<Version>& editors)
{
    Standing out;
    const auto newest = std::max_element(editors.begin(), editors.end(), [](const Version& a, const Version& b) {
        return a < b;
    });
    if (newest == editors.end()) {
        return out;
    }
    if (*newest > running) {
        out.target = *newest;
    } else {
        out.ahead = *newest < running;
    }
    return out;
}

}  // namespace seventhslide::update
