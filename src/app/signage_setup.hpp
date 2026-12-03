#pragma once

// A signage program's setup (IShowSetup): its outputs, their themes and its
// stacks as the library keeps them (db::SignageRepository).
//
// Its outputs' ids are their records' uids (``model::is_program_output_id``).
// Its stacks each have a Loop. Its Audio Mixer's levels and mutes are the
// program's, kept in the library and synced with it, as a signage machine
// plays them; which strips are on Listen is this computer's alone, kept in
// its AudioMixStore under ``store_key``.
//
// Each write is of what changed alone, so two computers editing the program
// at once each keep their own change.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "open_library.hpp"
#include "show_setup.hpp"

#include <seventhslide/model/signage_program.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::app {

class SignageSetup final : public IShowSetup {
public:
    /// Program ``program_id`` (whose uid is ``uid``) of the library ``library``
    /// has open, which must outlive this.
    SignageSetup(OpenLibrary& library, std::int64_t program_id, std::string uid);

    [[nodiscard]] std::int64_t program_id() const noexcept { return program_id_; }

    /// Each with the themes every output has.
    [[nodiscard]] std::vector<model::OutputConfig> load_outputs() override;
    /// ``model::new_program_output_id``.
    [[nodiscard]] std::string new_output_id() const override;
    void save_outputs(const std::vector<model::OutputConfig>& outputs) override;
    /// The decks of the program's Freeform entries keyed to the output.
    [[nodiscard]] int save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                          const std::string& output_id,
                                          geom::CanvasSize canvas) override;

    [[nodiscard]] ShowStacks stacks() const override;
    void save_stacks(const ShowStacks& stacks) override;
    [[nodiscard]] bool keeps_loops() const override { return true; }
    [[nodiscard]] std::vector<std::string> theme_priority() const override;
    /// No: an entry keeps its file's fades in its copy.
    [[nodiscard]] bool hears_file_fades() const override { return false; }

    [[nodiscard]] bool keeps_mix() const override { return true; }
    /// The program's levels and mutes, and this computer's Listen.
    [[nodiscard]] std::optional<library::LibraryMix> mix() override;
    [[nodiscard]] bool listen_kept() const override;
    /// The levels and mutes changed here since they were last read go to
    /// the program, over what it has now: a strip another computer changed
    /// meanwhile keeps its change. Listen stays on this computer.
    [[nodiscard]] std::optional<QString> save_mix(const library::LibraryMix& mix) override;

    /// "signage-program:<uid>": the program's on every computer.
    [[nodiscard]] std::string store_key() const override;

private:
    /// The program's settings as the library has them now; throws when it
    /// has no such program.
    [[nodiscard]] model::SignageProgram settings() const;

    OpenLibrary& library_;
    std::int64_t program_id_;
    std::string uid_;
    /// The program's levels and mutes as last read or written here.
    library::LibraryMix levels_read_;
};

}  // namespace seventhslide::app
