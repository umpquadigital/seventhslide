#pragma once

// The values a text theme can show as ``{token}``s, by name. What each reads
// comes from the item playing and the slide shown, or from the library's
// settings.

#include "seventhslide/theme/theme_elements.hpp"

#include <map>
#include <string>
#include <vector>

namespace seventhslide::theme {

/// The tokens a text box designed in ``ctx`` can use, in the order a picker
/// lists them. Each of ``songbooks`` (book names, as the library has them)
/// gives its ``layout::k_songbook_variables`` after ``songbooks``. A book whose
/// name holds a brace cannot be named in a token: it is left out. The stage
/// message's (``layout::k_message_token``) is last, in every theme.
[[nodiscard]] std::vector<std::string> token_names(ElementContext ctx,
                                                   const std::vector<std::string>& songbooks);

/// Every value by its ``layout::token_key``: those in ``values``, and the rest
/// empty, so a token the item has nothing for shows nothing and only an
/// unknown one stays as written.
[[nodiscard]] std::map<std::string, std::string> value_pool(
    const std::map<std::string, std::string>& values);

}  // namespace seventhslide::theme
