#include "seventhslide/theme/element_properties.hpp"

#include "seventhslide/freeform/object_properties.hpp"
#include "seventhslide/theme/body_fields.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::theme {
namespace {

namespace pv = freeform::property_value;
using freeform::EditResult;
using json = nlohmann::json;

using Apply = EditResult (*)(Element&, const json&);
using canvas::Range;

/// One property: its name, its writer and, for a number held to a span, the
/// span its writer clamps to.
struct Property {
    std::string_view name;
    Apply apply;
    std::optional<Range> range = std::nullopt;
};

// The spans the writers below clamp to.
constexpr Range k_count_range{1, 99};

constexpr std::array k_properties = {
    Property{"label",
             [](Element& el, const json& v) {
                 auto s = pv::text(v);
                 if (!s) {
                     return EditResult::fail("expected a label");
                 }
                 el.label = std::move(*s);
                 return EditResult::success();
             }},
    Property{"rule",
             [](Element& el, const json& v) {
                 const auto rule = pv::named(
                     v, [](std::string_view s) { return slide_rule_from_string(s); },
                     [](SlideRule r) { return to_string(r); });
                 if (!rule) {
                     return EditResult::fail("invalid slide rule");
                 }
                 el.visibility.rule = *rule;
                 return EditResult::success();
             }},
    Property{"count",
             [](Element& el, const json& v) {
                 const auto n = pv::whole(v);
                 if (!n) {
                     return EditResult::fail("expected a slide count");
                 }
                 el.visibility.count = k_count_range.clamp(*n);
                 return EditResult::success();
             },
             k_count_range},
    Property{"conditions",
             [](Element& el, const json& v) {
                 auto conditions = conditions_from_json(v);
                 if (!conditions) {
                     return EditResult::fail("invalid conditions");
                 }
                 el.conditions = std::move(*conditions);
                 return EditResult::success();
             }},
    // The sidebar's Only when list, over ``conditions``: ``custom`` is any but
    // the two it offers, and picks nothing.
    Property{"show_when",
             [](Element& el, const json& v) {
                 const auto when = pv::text(v);
                 if (when == "always") {
                     el.conditions = {};
                 } else if (when == "song_copyright") {
                     el.conditions = when_song_shows_copyright();
                 } else if (when != "custom") {
                     return EditResult::fail("invalid show-when");
                 }
                 return EditResult::success();
             }},
    Property{"ignore_blank",
             [](Element& el, const json& v) {
                 return freeform::set_flag_field(el.ignore_blank, v);
             }},
};

[[nodiscard]] std::string_view show_when_of(const ShowConditions& conditions)
{
    if (conditions.list.empty()) {
        return "always";
    }
    return conditions == when_song_shows_copyright() ? "song_copyright" : "custom";
}

}  // namespace

EditResult set_element_property(Element& el, std::string_view name, const nlohmann::json& value)
{
    for (const auto& property : k_properties) {
        if (property.name == name) {
            return property.apply(el, value);
        }
    }
    for (const auto& row : body_fields()) {
        if (row.kind != BodyFieldKind::LineType) {
            if (row.designer == name) {
                return row.set(row, el.body, {}, value);
            }
        } else if (name.size() > row.designer.size() && name.starts_with(row.designer)
                   && name[row.designer.size()] == '_') {
            return row.set(row, el.body, name.substr(row.designer.size() + 1), value);
        }
    }
    return freeform::set_object_property(el.object, name, value);
}

json element_property_ranges(const Element& el)
{
    json out = freeform::object_property_ranges(el.object);
    for (const auto& property : k_properties) {
        if (property.range) {
            out[std::string(property.name)] = *property.range;
        }
    }
    // After the object's: an object has chord properties of the same names.
    for (const auto& row : body_fields()) {
        if (row.range) {
            const auto name = row.kind == BodyFieldKind::LineType
                                  ? std::string(row.designer) + "_size"
                                  : std::string(row.designer);
            out[name] = *row.range;
        }
    }
    return out;
}

json element_property_values(const Element& el)
{
    json values = freeform::object_property_values(el.object);
    values["label"] = el.label;
    values["rule"] = std::string(to_string(el.visibility.rule));
    values["count"] = el.visibility.count;
    values["conditions"] = conditions_to_json(el.conditions);
    values["show_when"] = show_when_of(el.conditions);
    values["ignore_blank"] = el.ignore_blank;
    // After the object's: an object has chord properties of the same names.
    for (const auto& row : body_fields()) {
        row.value(row, el.body, values);
    }
    return values;
}

}  // namespace seventhslide::theme
