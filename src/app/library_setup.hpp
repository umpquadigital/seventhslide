#pragma once

// The library show's setup (IShowSetup): the open library's `outputs` table
// and its settings.
//
// Loading the outputs puts right what the app relies on in them. A library
// this computer only views is put right here and not written, as the
// computers that edit it write it; one that waits for that
// (``repairs_wait``) is written by the next load once it can be here.

#include "default_outputs.hpp"
#include "open_library.hpp"
#include "show_setup.hpp"

#include <QString>

#include <optional>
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
    /// ``made_now`` (its database created by this open) starts with Main; an
    /// install's first (``library::k_default_library_id``) starts with the
    /// shipped outputs (default_outputs.hpp) and an Audio stack. Any other may
    /// have none: one joined from another computer gets the others' outputs
    /// as they arrive, and one made here would go to them all.
    [[nodiscard]] std::vector<model::OutputConfig> load_outputs(bool made_now);
    void save_outputs(const std::vector<model::OutputConfig>& outputs) override;
    /// ``model::new_output_id``.
    [[nodiscard]] std::string new_output_id() const override;
    [[nodiscard]] int save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                          const std::string& output_id,
                                          geom::CanvasSize canvas) override;
    /// The outputs as last loaded were put right, and are not written yet:
    /// the library could not be written here. Loading them again writes them
    /// once it can.
    [[nodiscard]] bool repairs_wait() const noexcept { return outputs_unwritten_; }

    [[nodiscard]] ShowStacks stacks() const override;
    void save_stacks(const ShowStacks& stacks) override;
    /// No: a service's stacks play its rows as the operator moves on.
    [[nodiscard]] bool keeps_loops() const override { return false; }
    [[nodiscard]] std::vector<std::string> theme_priority() const override;

    /// The Audio Mixer is this computer's, as its sound system is: kept in
    /// its AudioMixStore under ``store_key``.
    [[nodiscard]] std::optional<library::LibraryMix> mix() override;
    /// Kept with the rest of it.
    [[nodiscard]] bool listen_kept() const override;
    [[nodiscard]] std::optional<QString> save_mix(const library::LibraryMix& mix) override;

    /// The library's id in the registry, as it was opened: the stores keep
    /// its things under it even while a switch is changing the active one.
    [[nodiscard]] std::string store_key() const override { return store_key_; }
    void set_store_key(std::string key) { store_key_ = std::move(key); }

    // ---- For tests ----------------------------------------------------
    /// Take the shipped outputs from ``dir`` instead of the program's own.
    void set_default_outputs_dir(QString dir) { default_outputs_dir_ = std::move(dir); }

private:
    [[nodiscard]] bool keeps_mix() const;
    /// The shipped outputs, once the Audio stack is saved. None when the
    /// program has none or they could not be taken.
    [[nodiscard]] std::vector<model::OutputConfig> take_shipped_outputs();

    OpenLibrary& library_;
    std::string store_key_;
    QString default_outputs_dir_ = QLatin1String(k_default_outputs_dir);
    /// ``repairs_wait``.
    bool outputs_unwritten_ = false;
};

}  // namespace seventhslide::app
