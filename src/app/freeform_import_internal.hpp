#pragma once

// What freeform_import_controller.cpp and freeform_import_commit.cpp share:
// an import's plan, which the controller makes on the GUI thread, the
// worker fills (``extract_files``) and the commit takes into the library,
// and the small helpers both use. Private to src/app.

#include "freeform_import_controller.hpp"
#include "utf8_text.hpp"

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/exchange/bundle.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace seventhslide::app {

[[nodiscard]] inline QString stopped_text()
{
    return FreeformImportController::tr("The import was stopped.");
}

/// The media kind a rundown row's files are, or nullopt for a row with none.
[[nodiscard]] inline std::optional<db::MediaKind> kind_of(model::ContentKind kind) noexcept
{
    switch (kind) {
    case model::ContentKind::Image:
        return db::MediaKind::Image;
    case model::ContentKind::Video:
        return db::MediaKind::Video;
    case model::ContentKind::Audio:
        return db::MediaKind::Audio;
    default:
        return std::nullopt;
    }
}

/// The library's stack that a rundown row or its action names, by ``id``,
/// else by ``name``; null when it names none here.
[[nodiscard]] inline const model::StackDef* stack_here(const std::vector<model::StackDef>& stacks,
                                                       const std::string& id,
                                                       const std::string& name)
{
    if (id.empty()) {
        return nullptr;
    }
    if (const auto* by_id = model::find_stack(stacks, id)) {
        return by_id;
    }
    const auto named = std::ranges::find_if(stacks, [&name](const model::StackDef& d) {
        return !name.empty() && util::iequals(d.name, name);
    });
    return named != stacks.end() ? &*named : nullptr;
}

inline void remove_quietly(const std::filesystem::path& path)
{
    if (!path.empty()) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
}

/// One file the import needs: from the bundle (a picture or video an item
/// names) or the package (a row's own).
struct FreeformImportController::Need {
    std::string entry;
    bool loose = false;
    db::MediaKind kind = db::MediaKind::Image;
    std::string title;
    std::uint64_t size = 0;
};

/// What one needed file came to on the worker.
struct FreeformImportController::Got {
    std::filesystem::path staged;
    /// An item's own file that more items than one name: a staged file of its
    /// own for each item after the first, linked to ``staged`` or, where the
    /// file system has no links, copied. The commit only moves them.
    std::vector<std::filesystem::path> copies;
    /// A library file with the same bytes, used in place of ``staged`` if it
    /// is still the library's when the import commits.
    std::string reuse;
    /// An earlier need with the same bytes, whose file this one is.
    std::optional<std::size_t> same_as;
};

/// An import's plan, made on the GUI thread, and what the worker made of it.
struct FreeformImportController::Extracted {
    std::shared_ptr<exchange::OpenedFile> file;
    std::string library;
    std::filesystem::path media_root;

    struct Item {
        std::size_t index = 0;
        freeform::Document document;
    };
    /// The items chosen that land, their files still named by entry.
    std::vector<Item> items;
    std::map<std::string, std::size_t, std::less<>> item_of_entry;
    bool add_items = true;
    bool add_service = false;
    std::string folder_name;
    /// Off only in tests: each further item's file is copied, as on a file
    /// system with no hard links.
    bool link_copies = true;
    /// The service's audio fades, each output's under the library output its
    /// output goes to (``model::rekey_service_audio_fades``).
    nlohmann::json audio_fades = nlohmann::json::object();

    std::vector<Need> needs;
    std::vector<std::size_t> fonts;
    /// The library's files of each kind, to find one with the same bytes.
    std::map<db::MediaKind, std::vector<std::string>> library_files;
    /// Where the fonts are unpacked, kept until the font controller is done
    /// with them, whatever becomes of the import.
    std::shared_ptr<QTemporaryDir> font_dir;
    QStringList notes;

    // The worker's.
    std::vector<Got> got;
    std::vector<std::filesystem::path> font_files;
    /// Why the import failed; empty while it has not, or when it was stopped.
    QString error;

    void discard_staged()
    {
        for (auto& g : got) {
            remove_quietly(g.staged);
            g.staged.clear();
            for (const auto& copy : g.copies) {
                remove_quietly(copy);
            }
            g.copies.clear();
        }
    }
};

/// Worker thread: each needed file out of the file, under a staging name in
/// its kind's media folder, matched to one the library or this import
/// already has with the same bytes; and the fonts into their folder.
void extract_files(FreeformImportController::Extracted& plan, const std::atomic<bool>& cancelled, const std::function<void(double)>& report);

}  // namespace seventhslide::app
