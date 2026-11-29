#include <seventhslide/model/songbook.hpp>

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/strings.hpp"

namespace seventhslide::model {

std::vector<SongbookEntry> songbooks_from_json(const nlohmann::json& value)
{
    std::vector<SongbookEntry> out;
    if (!value.is_array()) {
        return out;
    }
    for (const auto& el : value) {
        if (!el.is_object()) {
            continue;
        }
        // Names and numbers: surrounding whitespace is never meant.
        SongbookEntry book{util::trim(json::str_or(el, "name")),
                           util::trim(json::str_or(el, "entry")),
                           util::trim(json::str_or(el, "tune"))};
        if (!book.empty()) {
            out.push_back(std::move(book));
        }
    }
    return out;
}

nlohmann::json songbooks_to_json(const std::vector<SongbookEntry>& songbooks)
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& book : songbooks) {
        if (!book.empty()) {
            arr.push_back({{"name", book.name}, {"entry", book.entry}, {"tune", book.tune}});
        }
    }
    return arr;
}

std::string songbook_label(const SongbookEntry& entry)
{
    if (entry.entry.empty()) {
        return entry.name;
    }
    return entry.name.empty() ? "#" + entry.entry : entry.name + " #" + entry.entry;
}

}  // namespace seventhslide::model
