#pragma once

// The stack a send from QML names: the library's and the rundown's play
// calls take one when a row is dropped on a stack's tab.

#include <seventhslide/session/session.hpp>

#include <QString>

#include <optional>
#include <string>

namespace seventhslide::app {

/// ``stack_id`` trimmed, empty for the stack the content goes to by itself
/// (the armed one, else its type's; for a rundown row, the one planned). None
/// when it names a stack the session does not have, so the send is refused
/// rather than landing on the focused stack.
[[nodiscard]] inline std::optional<std::string> send_target(const session::Session& session,
                                                            const QString& stack_id)
{
    auto id = stack_id.trimmed().toStdString();
    if (!id.empty() && session.find_stack(id) == nullptr) {
        return std::nullopt;
    }
    return id;
}

}  // namespace seventhslide::app
