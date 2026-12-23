#include "seventhslide/model/library.hpp"

#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/util/strings.hpp"

namespace seventhslide::model {

std::string normalize_bible_abbreviation(std::string_view raw)
{
    const std::string line = util::collapse_ws(raw);
    return util::trim(util::utf8_prefix(line, k_max_bible_abbreviation_bytes));
}

std::string freeform_name_or_untitled(std::string name)
{
    if (util::trim(strip_markup_tags(name)).empty()) {
        return std::string(k_untitled_freeform_name);
    }
    return name;
}

nlohmann::json freeform_item_data(const FreeformItem& item)
{
    nlohmann::json data{{"name", item.name.empty() ? std::string(k_untitled_freeform_name) : item.name}};
    if (item.document.is_object() && !item.document.empty()) {
        data["document"] = item.document;
    }
    return data;
}

}  // namespace seventhslide::model
