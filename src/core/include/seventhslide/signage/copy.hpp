#pragma once

// What a library item becomes as a signage program's entry: a copy of its
// own, which no later edit of the item, renaming or deleting it changes.
//
// The copy is made from the data a service row of that kind gets, and is the
// same shape (model::ServiceItem::data). It keeps what plays and drops what
// only means something in the library it came from: the library rows it was
// made from (``song_id``, ``page_id``, ``bible_id``, ``folder_id``), its Also
// play links, its library stack, its theme picks, which are the library's
// outputs', and a song's mark of being edited apart from its library song. A
// passage keeps its version and verses, and an image folder its pictures, as
// a service row does. How it plays is the entry's (its speed), so ``autoplay``
// and ``loop`` go too.
//
// A Freeform document's decks are each an output's. Its decks go to the
// program's outputs as a Freeform file's do into a library
// (exchange::suggest_mapping, adapt_document): the output of the same name and
// shape, else the first of its shape. An audio item keeps the fades its file
// sets, whatever later happens to the file in the library.
//
// Seam: plain C++20 + nlohmann/json.

#include "seventhslide/model/output_config.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::signage {

struct ProgramCopy {
    /// The entry's data; none when it cannot be one.
    std::optional<nlohmann::json> data;
    /// Why not, for people; empty when it can.
    std::string refusal;
};

/// The copy, for a program whose outputs are ``program_outputs``, of an item
/// of ``item_type`` whose service row data would be ``data``, in a library
/// whose outputs are ``library_outputs``. ``file_fades`` is the fades its
/// audio file sets (``model::set_audio_fades``), for an audio item. Refused for
/// a divider, which is not an entry, and for a Freeform with no slides for
/// any output of the program's shape.
[[nodiscard]] ProgramCopy copy_for_program(std::string_view item_type,
                                           nlohmann::json data,
                                           const std::vector<model::OutputConfig>& library_outputs,
                                           const std::vector<model::OutputConfig>& program_outputs,
                                           const nlohmann::json& file_fades = nlohmann::json::object());

}  // namespace seventhslide::signage
