#pragma once

// The library show's setup (IShowSetup): the open library's `outputs` table
// and its settings.
//
// Loading the outputs puts right what the app relies on in them. A library
// this computer only views is put right here and not written, as the
// computers that edit it write it; ``write_repairs`` writes it once the
// library can be written here.
//
// SessionFacade owns one over its OpenLibrary.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "open_library.hpp"
#include "show_setup.hpp"

#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

class LibrarySetup final : public IShowSetup {
public:
    explicit LibrarySetup(OpenLibrary& library) noexcept : library_(library) {}

    /// ``load_outputs(false)``.
    [[nodiscard]] std::vector<model::OutputConfig> load_outputs() override;
    /// The open library's outputs, put right, and written back when that
    /// changed anything and the library can be written here. A library
    /// ``made_now`` (its database created by this open) starts with Main;
    /// any other may have none: one joined from another computer gets the
    /// others' outputs as they arrive, and one made here would go to them
    /// all.
    [[nodiscard]] std::vector<model::OutputConfig> load_outputs(bool made_now);
    void save_outputs(const std::vector<model::OutputConfig>& outputs) override;
    [[nodiscard]] int save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                          const std::string& output_id,
                                          geom::CanvasSize canvas) override;
    /// Write ``outputs`` (the show's, as they are now) when loading them put
    /// them right while the library could not be written here. Throws when
    /// that fails.
    void write_repairs(const std::vector<model::OutputConfig>& outputs);

    [[nodiscard]] ShowStacks stacks() const override;
    void save_stacks(const ShowStacks& stacks) override;
    [[nodiscard]] std::vector<std::string> theme_priority() const override;

    /// The library's id in the registry, as it was opened: the stores keep
    /// its things under it even while a switch is changing the active one.
    [[nodiscard]] std::string store_key() const override { return store_key_; }
    void set_store_key(std::string key) { store_key_ = std::move(key); }

private:
    OpenLibrary& library_;
    std::string store_key_;
    /// The outputs were put right when loaded, and not written: the library
    /// was read-only.
    bool outputs_unwritten_ = false;
};

}  // namespace seventhslide::app
