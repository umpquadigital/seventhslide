#pragma once

// What a show is set up with, and where that is kept.
//
// A show plays on its own outputs and stacks. Where they are kept depends on
// whose show it is: the library's are its `outputs` table and its settings.
// The controllers that edit a show's outputs, their themes and its stacks
// read and keep them through this, and never through the library directly.
// The theme priority is only read here: whoever owns the show edits it with
// the rest of its settings (the library's in Settings).
//
// This computer keeps some things of its own for each show: which outputs
// are off, where each output paints, which stacks have a Preview, and the
// Audio Mixer. Those stores outlive any one show, and keep each show's under
// the key ``store_key`` gives.
//
// LibrarySetup (library_setup.hpp) is the library's.
//
// Seam: plain C++. Call on the GUI thread.

#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/stack.hpp>

#include <string>
#include <vector>

namespace seventhslide::app {

/// A show's stacks in paint order, and the stack each content type plays on.
struct ShowStacks {
    std::vector<model::StackDef> defs;
    model::StackTypeDefaults type_defaults;
};

class IShowSetup {
public:
    IShowSetup() = default;
    virtual ~IShowSetup() = default;
    IShowSetup(const IShowSetup&) = delete;
    IShowSetup& operator=(const IShowSetup&) = delete;
    IShowSetup(IShowSetup&&) = delete;
    IShowSetup& operator=(IShowSetup&&) = delete;

    /// The show's outputs as kept, each with a stable id and the themes and
    /// category defaults every output has.
    [[nodiscard]] virtual std::vector<model::OutputConfig> load_outputs() = 0;
    /// Keep ``outputs`` as the show's. Throws when they cannot be kept.
    virtual void save_outputs(const std::vector<model::OutputConfig>& outputs) = 0;
    /// Keep ``outputs``, and carry everything the show keeps laid out for
    /// output ``output_id`` (each Freeform deck keyed to it) onto its new
    /// ``canvas``: all of it, or none. Returns how many items were carried.
    /// Throws when they cannot be kept.
    [[nodiscard]] virtual int save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                                  const std::string& output_id,
                                                  geom::CanvasSize canvas) = 0;

    /// The show's stacks, as kept.
    [[nodiscard]] virtual ShowStacks stacks() const = 0;
    /// Keep ``stacks`` as the show's. Throws when they cannot be kept, and
    /// then ``stacks()`` is as it was.
    virtual void save_stacks(const ShowStacks& stacks) = 0;

    /// The order theme names are looked for in, when an item names none.
    [[nodiscard]] virtual std::vector<std::string> theme_priority() const = 0;

    /// The key this computer's own stores keep the show's things under: its
    /// outputs off and their destinations, its Preview stacks, its Audio
    /// Mixer. Empty when the show has none: then they are not kept, and last
    /// only as long as the app runs.
    [[nodiscard]] virtual std::string store_key() const = 0;
};

}  // namespace seventhslide::app
