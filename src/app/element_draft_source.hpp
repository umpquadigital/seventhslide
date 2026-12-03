#pragma once

// Where a theme controller gets the elements of the theme being designed:
// the designer's draft, folded into a style before it is painted or saved.
// Each show's theme controller asks, naming its show by its session; the
// draft is only the one show's whose theme is open.
// Seam: plain C++20 + nlohmann/json.

#include <nlohmann/json.hpp>

namespace seventhslide::session {
class Session;
}

namespace seventhslide::app {

class ElementDraftSource {
public:
    virtual ~ElementDraftSource() = default;
    /// Put the elements being edited into ``style`` under ``elements``;
    /// nothing when no theme of the show whose session is ``show`` is being
    /// designed here.
    virtual void apply_elements(const session::Session& show, nlohmann::json& style) const = 0;

protected:
    ElementDraftSource() = default;
    ElementDraftSource(const ElementDraftSource&) = default;
    ElementDraftSource& operator=(const ElementDraftSource&) = default;
};

}  // namespace seventhslide::app
