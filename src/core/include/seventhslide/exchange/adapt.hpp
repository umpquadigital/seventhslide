#pragma once

// What a Freeform file's documents become on the way out of one library and
// into another: the decks that go, which output each lands on, and the files
// they name. Pure: no IO, so every rule is tested on its own.

#include "seventhslide/exchange/bundle.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/model/output_config.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::exchange {

/// An output of the library a file is imported into.
using LibraryOutput = BundleOutput;

/// ``outputs`` as a file lists them.
[[nodiscard]] std::vector<BundleOutput> outputs_of(const std::vector<model::OutputConfig>& outputs);

/// For each of a file's outputs, by place, the library output it goes to;
/// empty: it is not imported.
using OutputMapping = std::vector<std::string>;

/// Out: ``doc`` with only the decks of ``outputs`` (the library's: a deck for
/// any other is never shown). True when a deck is left.
bool keep_decks_of(freeform::Document& doc, const std::vector<BundleOutput>& outputs);

/// In: the library outputs ``output`` may go to, by place in ``outputs``:
/// those of exactly its shape (``geom::same_aspect``).
[[nodiscard]] std::vector<std::size_t> outputs_that_fit(const BundleOutput& output,
                                                        const std::vector<LibraryOutput>& outputs);

/// The first choice for each of ``file`` 's outputs, each library output
/// given at most once, in this order: the output of the same id; else of the
/// same name (case aside) and shape; else the first of its shape not given;
/// else none. Each rule is tried for every file output before the next.
[[nodiscard]] OutputMapping suggest_mapping(const std::vector<BundleOutput>& file,
                                            const std::vector<LibraryOutput>& outputs);

/// Why ``mapping`` cannot be used, or empty when it can: a target that is not
/// a library output or not of its output's shape, one given twice, or none
/// given at all.
[[nodiscard]] std::string mapping_refusal(const std::vector<BundleOutput>& file,
                                          const std::vector<LibraryOutput>& outputs,
                                          const OutputMapping& mapping);

/// Every file entry ``doc`` names (``media/…``).
[[nodiscard]] std::set<std::string> entries_named(const freeform::Document& doc);

/// Whether the stored ``document`` is too large for a library record to hold
/// (``db::k_largest_record``), so that no library could import it.
[[nodiscard]] bool too_large(const nlohmann::json& document);

struct Adapted {
    std::optional<freeform::Document> document;
    /// Why it was not, for people; empty when it was.
    std::string refusal;
};

/// In: ``doc`` as it lands. Each deck goes to its output's target in
/// ``mapping`` and is fitted to that output's canvas; a deck whose output
/// has none, or that is for an output the file does not list, goes. Each
/// file it names becomes ``files[entry]``, and a reference to anything not
/// in ``files`` is emptied. Refused when no deck is left, or when the
/// document is larger than a library record may be.
[[nodiscard]] Adapted adapt_document(freeform::Document doc, const std::vector<BundleOutput>& file,
                                     const std::vector<LibraryOutput>& outputs,
                                     const OutputMapping& mapping,
                                     const std::map<std::string, std::string, std::less<>>& files);

/// Out: each reference in ``doc`` that ``files`` has becomes its entry, and
/// any other is emptied (a file the library did not have).
void point_at_entries(freeform::Document& doc,
                      const std::map<std::string, std::string, std::less<>>& files);

/// Take the paths of the text files ``doc``'s boxes are linked to out of it:
/// they name files of the computer it was made on. The boxes stay linked to
/// a file, still to be chosen.
void forget_linked_files(freeform::Document& doc);

}  // namespace seventhslide::exchange
