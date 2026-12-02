#pragma once

// Draft theme + undo + selection. QML is chrome over these commands.
// Everything both canvas editors do lives in canvas::ObjectEditor; this adds
// design contexts, element bindings, the theme's text and transition
// commands, and the theme-wide edits (its style, name and tags).
// Seam: plain C++20 (no Qt).

#include "seventhslide/canvas/object_editor.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/model/transition.hpp"
#include "seventhslide/theme/theme_elements.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::theme {

/// A theme as the designer edits it: its elements and everything it saves
/// beside them. The editor's history keeps this one value, so every theme
/// edit, of an element or of the whole theme, is a step of one history.
struct Design {
    ElementSet elements;
    /// The style beside the element model (behaviour, the background, the
    /// contexts' transitions), without ``k_elements_key``.
    nlohmann::json style = nlohmann::json::object();
    std::string name;
    std::vector<std::string> tags;

    [[nodiscard]] bool operator==(const Design&) const = default;
};

/// The elements of ``ctx`` in ``design``.
[[nodiscard]] std::vector<Element>* context_elements(Design& design,
                                                     const ElementContext& ctx) noexcept;
/// The counter ``design``'s element ids come from.
[[nodiscard]] int& design_next_id(Design& design) noexcept;

/// What an edit of one context may change: its elements and the id counter.
using ContextPart = canvas::DocPart<Design, ElementContext, std::vector<Element>,
                                    &context_elements, &design_next_id>;

/// In-memory editor session for one theme.
class Editor : public canvas::ObjectEditor<Editor, Design, Element, ContextPart> {
public:
    /// Edit ``set`` alone (a theme with no style, name or tags), on the Song
    /// context.
    void load(ElementSet set);
    /**
     * Edit a stored theme: ``style`` with its element model nested
     * (``k_elements_key``), laid out on ``canvas``, opened on context
     * ``first``. With no ``first`` the theme has no elements (a background
     * theme): its style is kept whole, and every element command is refused.
     */
    void load_theme(nlohmann::json style, std::string name, std::vector<std::string> tags,
                    geom::CanvasSize canvas, std::optional<ElementContext> first);
    void clear();

    [[nodiscard]] const Design& design() const noexcept { return doc_; }
    [[nodiscard]] const ElementSet& set() const noexcept { return doc_.elements; }
    /// The context being edited; none for a theme without elements.
    [[nodiscard]] std::optional<ElementContext> context() const noexcept { return ctx_; }

    /// The elements of the current context, back to front; none for a theme
    /// without elements.
    [[nodiscard]] const std::vector<Element>& current() const noexcept;

    /// Edit ``ctx``. A theme without elements has no context to switch to.
    void set_context(ElementContext ctx);

    /// New element on the current context, laid out for the set's canvas.
    /// ``shape_kind`` is only used for Shape objects (empty -> rectangle).
    [[nodiscard]] freeform::EditResult insert(freeform::ObjectType type, ElementBinding binding,
                                              std::string_view shape_kind = {});
    /// Persist in-canvas typing: markup + the box B/I/U flags.
    [[nodiscard]] freeform::EditResult set_text(std::string_view id, std::string text, bool bold,
                                                bool italic, bool underline);
    /// Whole-box run style (B/I/U) for a text element that is not being typed.
    [[nodiscard]] freeform::EditResult apply_text_attrs(const model::SpanAttrs& attrs);
    [[nodiscard]] freeform::EditResult set_transition(model::Transition spec);

    // Theme-wide edits: each is one undo step, and a value the theme already
    // has is no step at all.
    [[nodiscard]] freeform::EditResult set_style(nlohmann::json style);
    [[nodiscard]] freeform::EditResult set_name(std::string name);
    [[nodiscard]] freeform::EditResult set_tags(std::vector<std::string> tags);

private:
    friend class canvas::ObjectEditor<Editor, Design, Element, ContextPart>;

    static constexpr auto k_units = freeform::GeometryUnits::WholePixels;
    /// Theme z values leave room between elements.
    static constexpr int k_z_step = 10;

    [[nodiscard]] std::vector<Element>* stack() noexcept
    {
        return ctx_ ? &doc_.elements.at(*ctx_) : nullptr;
    }
    [[nodiscard]] const std::vector<Element>* stack() const noexcept
    {
        return ctx_ ? &doc_.elements.at(*ctx_) : nullptr;
    }
    [[nodiscard]] std::optional<ElementContext> here() const noexcept { return ctx_; }
    [[nodiscard]] geom::CanvasSize canvas() const noexcept { return doc_.elements.canvas; }
    [[nodiscard]] static freeform::EditResult writable() noexcept
    {
        return freeform::EditResult::success();
    }
    /// A context holds at most as many elements as a stored theme keeps
    /// (``k_max_elements``); a theme without elements is always within it.
    [[nodiscard]] freeform::EditResult within_limits() const;
    static void after_edit() noexcept {}
    static void after_restore() noexcept {}
    static void after_gesture() noexcept {}
    /// Theme ids are one sequence: groups and elements alike.
    [[nodiscard]] std::string mint_id(char kind);
    void prepare_copy(Element& el) const;
    [[nodiscard]] static freeform::EditResult apply_property(Element& el,
                                                             std::string_view name,
                                                             const nlohmann::json& value);

    [[nodiscard]] bool has_binding(ElementBinding binding) const noexcept;
    /// ``value`` into ``field`` of the design as one undo step; none when
    /// the design already holds it.
    template <class Field>
    [[nodiscard]] freeform::EditResult set_design(Field Design::* field, Field value);

    std::optional<ElementContext> ctx_ = ElementContext::Song;
};

}  // namespace seventhslide::theme
