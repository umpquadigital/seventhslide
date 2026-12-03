#include "seventhslide/model/signage_program.hpp"

#include "seventhslide/util/random_id.hpp"

#include <algorithm>

namespace seventhslide::model {

bool stack_loops(const SignageProgram& program, std::string_view stack_id)
{
    const auto it = program.stack_loops.find(stack_id);
    return it != program.stack_loops.end() && it->second;
}

bool is_program_output_id(std::string_view id) noexcept
{
    return id.size() == 32 && std::ranges::all_of(id, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::string new_program_output_id()
{
    return util::random_hex_id(2);
}

} // namespace seventhslide::model
