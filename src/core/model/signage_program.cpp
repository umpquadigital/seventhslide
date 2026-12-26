#include "seventhslide/model/signage_program.hpp"

#include "seventhslide/util/random_id.hpp"
#include "seventhslide/util/strings.hpp"

namespace seventhslide::model {

bool stack_loops(const SignageProgram& program, std::string_view stack_id)
{
    const auto it = program.stack_loops.find(stack_id);
    return it != program.stack_loops.end() && it->second;
}

std::map<std::string, bool, std::less<>> stack_loops_from_json(const nlohmann::json& j)
{
    std::map<std::string, bool, std::less<>> out;
    if (!j.is_object()) {
        return out;
    }
    for (const auto& [stack, loop] : j.items()) {
        if (loop.is_boolean()) {
            out.emplace(stack, loop.get<bool>());
        }
    }
    return out;
}

bool is_program_output_id(std::string_view id) noexcept
{
    return util::is_lower_hex(id, 32);
}

std::string new_program_output_id()
{
    return util::random_hex_id(2);
}

} // namespace seventhslide::model
