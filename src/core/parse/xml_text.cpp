#include "xml_text_internal.hpp"

#include <seventhslide/parse/xml_safe.hpp>
#include <seventhslide/util/strings.hpp>

#include <algorithm>
#include <stdexcept>

namespace seventhslide::parse {
namespace {

/// Stops where an element is too deep. pugixml's traverse keeps its place
/// through parent links, not the call stack; ``depth()`` is 0 for the document
/// element.
struct DepthCheck : pugi::xml_tree_walker {
    bool for_each(pugi::xml_node& node) override
    {
        return node.type() != pugi::node_element || depth() < k_max_xml_depth;
    }
};

}  // namespace

bool is_one_of(std::initializer_list<std::string_view> names, std::string_view name)
{
    return std::any_of(names.begin(), names.end(), [&](std::string_view n) { return util::iequals(n, name); });
}

pugi::xml_document load_xml(std::string_view data, unsigned flags, pugi::xml_encoding encoding)
{
    if (util::contains_ci(data, "<!DOCTYPE")) {
        throw std::runtime_error("Failed to parse XML: DOCTYPE/DTD declarations are not allowed");
    }
    pugi::xml_document doc;
    if (const auto result = doc.load_buffer(data.data(), data.size(), flags, encoding); !result) {
        throw std::runtime_error(std::string("Failed to parse XML: ") + result.description());
    }
    DepthCheck check;
    if (!doc.traverse(check)) {
        throw std::runtime_error("Failed to parse XML: elements are nested more than "
                                 + std::to_string(k_max_xml_depth) + " deep");
    }
    return doc;
}

pugi::xml_node child_named(pugi::xml_node node, std::string_view name)
{
    return node.find_child([&](pugi::xml_node child) { return xml_local_name(child.name()) == name; });
}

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
            if (is_one_of(dropped, name)) {
                out += gap;
            } else if (is_one_of(spaces, name)) {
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
