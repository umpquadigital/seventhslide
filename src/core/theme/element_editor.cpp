#include "seventhslide/theme/element_editor.hpp"

#include "seventhslide/freeform/document.hpp"
#include "seventhslide/geom/shape_path.hpp"
#include "seventhslide/theme/element_properties.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace seventhslide::theme {
namespace {

using seventhslide::freeform::EditResult;
using seventhslide::freeform::ObjectType;

void sort_list(std::vector<Element>& list)
{
    std::stable_sort(list.begin(), list.end(), [](const Element& a, const Element& b) {
        return a.object.z < b.object.z;
    });
}

}  // namespace

void Editor::load(ElementSet set)
{
    for (const auto ctx : k_element_contexts) {
        sort_list(set.at(ctx));
    }
    ctx_ = ElementContext::Song;
    start(Design{.elements = std::move(set)});
}

void Editor::load_theme(nlohmann::json style, std::string name, std::vector<std::string> tags,
                        geom::CanvasSize canvas, std::optional<ElementContext> first)
{
    Design design;
    design.elements.canvas = canvas.valid() ? canvas : geom::k_reference_canvas;
    if (first && has_elements(style)) {
        // The model is kept on the output's canvas, so this moves nothing;
        // one on another canvas is shown as the output paints it.
        if (canvas.valid()) {
            fit_elements_to_canvas(style, canvas);
        }
        design.elements = ElementSet::from_json(style.at(std::string(k_elements_key)));
        for (const auto ctx : k_element_contexts) {
            sort_list(design.elements.at(ctx));
        }
    }
    if (first && style.is_object()) {
        style.erase(std::string(k_elements_key));
    }
    design.style = style.is_object() ? std::move(style) : nlohmann::json::object();
    design.name = std::move(name);
    design.tags = std::move(tags);
    ctx_ = first;
    start(std::move(design));
}

void Editor::clear()
{
    stop();
    ctx_ = ElementContext::Song;
}

const std::vector<Element>& Editor::current() const noexcept
{
    static const std::vector<Element> none;
    const auto* list = stack();
    return list != nullptr ? *list : none;
}

void Editor::set_context(ElementContext ctx)
{
    if (!ctx_) {
        return;
    }
    ctx_ = ctx;
    if (selected_item() == nullptr) {
        clear_selection();
    }
}

std::vector<Element>* context_elements(Design& design, const ElementContext& ctx) noexcept
{
    return &design.elements.at(ctx);
}

int& design_next_id(Design& design) noexcept
{
    return design.elements.next_id;
}

freeform::EditResult Editor::within_limits() const
{
    if (current().size() > k_max_elements) {
        return freeform::EditResult::fail("A design may hold at most "
                                          + std::to_string(k_max_elements) + " elements.");
    }
    return freeform::EditResult::success();
}

std::string Editor::mint_id(char /*kind*/)
{
    return doc_.elements.mint_id();
}

void Editor::prepare_copy(Element& el) const
{
    // A copy may not take a binding the context cannot have, or one that
    // must stay unique; it keeps its look as a static element.
    if (!ctx_ || !binding_fits_context(*ctx_, el.binding)
        || (binding_is_exclusive(el.binding) && has_binding(el.binding))) {
        el.binding = ElementBinding::Static;
    }
}

EditResult Editor::apply_property(Element& el, std::string_view name, const nlohmann::json& value)
{
    return set_element_property(el, name, value);
}

bool Editor::has_binding(ElementBinding binding) const noexcept
{
    return std::any_of(current().begin(), current().end(),
                       [&](const Element& el) { return el.binding == binding; });
}

EditResult Editor::insert(ObjectType type, ElementBinding binding, std::string_view shape_kind)
{
    if (!ctx_) {
        return EditResult::fail("this theme has no elements");
    }
    if (!binding_fits_context(*ctx_, binding)) {
        return EditResult::fail("binding does not fit this context");
    }
    if (binding_is_exclusive(binding) && has_binding(binding)) {
        return EditResult::fail("binding already used");
    }
    return add_item([&](Design& design) {
        auto& set = design.elements;
        auto el = make_element(type, binding, set.mint_id(), set.canvas);
        if (type == ObjectType::Shape) {
            el.object.shape_kind = geom::shape_kind_from_string(shape_kind);
            el.object.shape_adjust =
                geom::clamp_adjust(el.object.shape_kind, el.object.shape_adjust);
        }
        if (type == ObjectType::Text && binding == ElementBinding::Static) {
            el.object.text = "New text";
        }
        return el;
    });
}

EditResult Editor::match_body_type()
{
    const Element* item = selected_item();
    if (item == nullptr || item->binding != ElementBinding::Upcoming) {
        return EditResult::fail("Select an upcoming lines box to match it to the lyrics or Bible box.");
    }
    // A passage's Bible box; else the song's lyrics box, whichever of the
    // song's contexts is edited: a title design has none of its own.
    const bool bible = ctx_ == ElementContext::Bible;
    const auto& list = bible ? doc_.elements.bible : doc_.elements.song;
    const auto body = bible ? ElementBinding::BibleText : ElementBinding::Lyrics;
    const auto source = std::find_if(list.begin(), list.end(), [body](const Element& el) {
        return el.binding == body;
    });
    if (source == list.end()) {
        return EditResult::fail(bible ? "The Bible design has no Bible box to match."
                                      : "The song design has no lyrics box to match.");
    }
    const canvas::BoxType type = source->object;
    const canvas::Effects effects = source->object.effects;
    return mutate_selected([&](Element& el) {
        // Its words look as the body box's do; where it sits, how it
        // fills its frame, and what it shows stay its own.
        auto& o = el.object;
        const std::string anchor = o.vertical_align;
        static_cast<canvas::BoxType&>(o) = type;
        o.vertical_align = anchor;
        o.effects = effects;
        return EditResult::success();
    });
}

template <class Field>
EditResult Editor::set_design(Field Design::* field, Field value)
{
    if (!active()) {
        return EditResult::fail("editor inactive");
    }
    if (doc_.*field == value) {
        return EditResult::success();
    }
    return commit_document([&](Design& design) {
        design.*field = std::move(value);
        return EditResult::success();
    });
}

EditResult Editor::set_style(nlohmann::json style)
{
    if (!style.is_object()) {
        return EditResult::fail("a theme's style is an object");
    }
    return set_design(&Design::style, std::move(style));
}

EditResult Editor::set_name(std::string name)
{
    return set_design(&Design::name, std::move(name));
}

EditResult Editor::set_tags(std::vector<std::string> tags)
{
    return set_design(&Design::tags, std::move(tags));
}

}  // namespace seventhslide::theme
