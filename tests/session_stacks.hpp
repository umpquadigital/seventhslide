#pragma once

// Stacks for the tests of a Session.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/session.hpp>

#include <initializer_list>
#include <string>
#include <utility>

namespace seventhslide::test {

/// Add a stack to ``session``, in front of those it has; its id. Items of
/// ``types`` play there by default.
inline std::string add_stack(session::Session& session, const char* name, const char* icon,
                             std::initializer_list<const char*> types = {})
{
    auto stacks = session.stack_defs();
    const auto added = model::add_stack(stacks, name, icon);
    REQUIRE(added.ok);
    auto defaults = session.type_defaults();
    for (const char* type : types) {
        defaults.for_type(type) = added.id;
    }
    session.set_stacks(std::move(stacks), std::move(defaults));
    return added.id;
}

}  // namespace seventhslide::test
