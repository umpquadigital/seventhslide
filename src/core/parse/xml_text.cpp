#include "xml_text_internal.hpp"

#include <seventhslide/parse/xml_safe.hpp>
#include <seventhslide/util/strings.hpp>

#include <algorithm>

namespace seventhslide::parse {
namespace {

[[nodiscard]] bool named(std::initializer_list<std::string_view> names, std::string_view name)
{
    return std::any_of(names.begin(), names.end(), [&](std::string_view n) { return util::iequals(n, name); });
}

}  // namespace

std::string xml_text(pugi::xml_node node,
                     std::initializer_list<std::string_view> dropped,
                     std::initializer_list<std::string_view> spaces,
                     std::string_view gap)
{
    std::string out;
    pugi::xml_node n = node.first_child();
    while (n) {
        bool enter = false;
        if (n.type() == pugi::node_pcdata || n.type() == pugi::node_cdata) {
            out += n.value();
        } else if (n.type() == pugi::node_element) {
            const auto name = xml_local_name(n.name());
            if (named(dropped, name)) {
                out += gap;
            } else if (named(spaces, name)) {
                out += ' ';
            } else {
                enter = true;
            }
        }
        if (enter && n.first_child()) {
            n = n.first_child();
            continue;
        }
        while (n != node && !n.next_sibling()) {
            n = n.parent();
        }
        if (n == node) {
            break;
        }
        n = n.next_sibling();
    }
    return out;
}

}  // namespace seventhslide::parse
