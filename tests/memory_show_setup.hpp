#pragma once

// A show's setup kept in memory (app::IShowSetup): what a test hands a
// controller in place of the library's, to see what it keeps, or to refuse
// to keep anything. It has no theme priority, no Loops, no Audio Mixer and no
// key.

#include "show_setup.hpp"

#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/output_library.hpp>

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::test {

class MemoryShowSetup final : public app::IShowSetup {
public:
    /// A save of output ``output_id`` onto ``canvas`` (``save_outputs_fitted``).
    struct Fitted {
        std::string output_id;
        geom::CanvasSize canvas;
    };

    MemoryShowSetup()
    {
        const model::AppSettings defaults;
        kept_stacks = {defaults.stacks, defaults.stack_type_defaults};
    }

    std::vector<model::OutputConfig> outputs;
    app::ShowStacks kept_stacks;
    /// Each save of outputs or stacks throws, and nothing is kept.
    bool refuse = false;
    int outputs_saved = 0;
    int stacks_saved = 0;
    std::vector<Fitted> fitted;

    [[nodiscard]] std::vector<model::OutputConfig> load_outputs() override { return outputs; }
    [[nodiscard]] std::string new_output_id() const override { return model::new_output_id(); }
    void save_outputs(const std::vector<model::OutputConfig>& next) override
    {
        refuse_if_asked();
        outputs = next;
        ++outputs_saved;
    }
    [[nodiscard]] int save_outputs_fitted(const std::vector<model::OutputConfig>& next,
                                          const std::string& output_id,
                                          geom::CanvasSize canvas) override
    {
        refuse_if_asked();
        outputs = next;
        ++outputs_saved;
        fitted.push_back({output_id, canvas});
        return 0;
    }
    [[nodiscard]] app::ShowStacks stacks() const override { return kept_stacks; }
    void save_stacks(const app::ShowStacks& next) override
    {
        refuse_if_asked();
        kept_stacks = next;
        ++stacks_saved;
    }
    [[nodiscard]] bool keeps_loops() const override { return false; }
    [[nodiscard]] std::vector<std::string> theme_priority() const override { return {}; }
    [[nodiscard]] bool keeps_mix() const override { return false; }
    [[nodiscard]] std::optional<library::LibraryMix> mix() override { return std::nullopt; }
    [[nodiscard]] bool listen_kept() const override { return false; }
    [[nodiscard]] std::optional<QString> save_mix(const library::LibraryMix& /*next*/) override
    {
        return std::nullopt;
    }
    [[nodiscard]] std::string store_key() const override { return {}; }

private:
    void refuse_if_asked() const
    {
        if (refuse) {
            throw std::runtime_error("the setup refuses to keep anything");
        }
    }
};

}  // namespace seventhslide::test
