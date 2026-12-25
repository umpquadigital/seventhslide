#include <seventhslide/fonts/font_registry.hpp>

#include "seventhslide/util/hash.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace seventhslide::fonts {

const FontFaceEntry* index_match(const FontIndex& index,
                                 std::string_view family,
                                 bool want_bold,
                                 bool want_italic)
{
    const auto it = index.find(util::to_lower(family));
    if (it == index.end() || it->second.empty()) {
        return nullptr;
    }
    return &*std::ranges::max_element(it->second, {}, [&](const FontFaceEntry& face) {
        return int{face.bold == want_bold} + int{face.italic == want_italic};
    });
}

void FontRegistry::set_library_fonts(FontIndex fonts)
{
    // Looked at here, as text is laid out again with these, so what a
    // picture is named by follows what its text was laid out in.
    std::set<std::filesystem::path> absent;
    for (const auto& [family, faces] : fonts) {
        for (const auto& face : faces) {
            std::error_code ec;
            if (!std::filesystem::exists(face.path, ec)) {
                absent.insert(face.path);
            }
        }
    }
    const std::lock_guard lock(mu_);
    library_ = std::move(fonts);
    absent_ = std::move(absent);
    failed_.clear();
    ++library_revision_;
}

void FontRegistry::files_arrived()
{
    std::set<std::filesystem::path> here;
    {
        const std::lock_guard lock(mu_);
        here = absent_;
    }
    std::erase_if(here, [](const std::filesystem::path& path) {
        std::error_code ec;
        return !std::filesystem::exists(path, ec);
    });
    const std::lock_guard lock(mu_);
    for (const auto& path : here) {
        absent_.erase(path);
    }
}

FontsDrawn FontRegistry::drawn_with(const std::set<std::string>& families) const
{
    std::set<std::string> lower;
    for (const auto& family : families) {
        lower.insert(util::to_lower(family));
    }
    FontsDrawn out;
    std::string text;
    // Each face by its file's name, which is the same on every computer.
    const auto add_faces = [&](const std::vector<FontFaceEntry>& faces) {
        std::vector<const FontFaceEntry*> sorted;
        sorted.reserve(faces.size());
        for (const auto& face : faces) {
            sorted.push_back(&face);
        }
        std::ranges::sort(sorted, {}, [](const FontFaceEntry* entry) { return entry->path.filename(); });
        for (const auto* face : sorted) {
            const bool here = !absent_.contains(face->path) && !failed_.contains(face->path);
            out.files_here = out.files_here && here;
            text += '\t';
            text += face->path.filename().string();
            text += face->bold ? "\tbold" : "";
            text += face->italic ? "\titalic" : "";
            text += face->variable ? "\tvariable" : "";
            text += here ? "\n" : "\tabsent\n";
        }
    };
    const std::lock_guard lock(mu_);
    for (const auto& family : lower) {
        text += family;
        text += '\n';
        if (const auto it = library_.find(family); it != library_.end()) {
            add_faces(it->second);
            continue;
        }
        // None of its own: the stand-in's, as ``stand_in_unlocked`` finds them.
        text += "stand-in\n";
        for (const auto* index : {&shipped_, &library_}) {
            if (const auto it = index->find(util::to_lower(stand_in_family_)); it != index->end()) {
                add_faces(it->second);
                break;
            }
        }
    }
    out.key = util::fnv1a64_hex(text);
    return out;
}

std::uint64_t FontRegistry::library_revision() const
{
    const std::lock_guard lock(mu_);
    return library_revision_;
}

FontIndex FontRegistry::library_fonts() const
{
    const std::lock_guard lock(mu_);
    return library_;
}

void FontRegistry::set_shipped_fonts(FontIndex fonts)
{
    const std::lock_guard lock(mu_);
    shipped_ = std::move(fonts);
}

void FontRegistry::set_stand_in_family(std::string family)
{
    const std::lock_guard lock(mu_);
    stand_in_family_ = std::move(family);
}

void FontRegistry::set_listener(Listener listener)
{
    const std::lock_guard lock(mu_);
    listener_ = std::move(listener);
}

std::optional<FontMatch> FontRegistry::stand_in_unlocked(bool bold, bool italic) const
{
    for (const auto* index : {&shipped_, &library_}) {
        if (const auto* face = index_match(*index, stand_in_family_, bold, italic)) {
            return FontMatch{face->path, FontSource::StandIn, face->variable};
        }
    }
    return std::nullopt;
}

std::optional<FontMatch> FontRegistry::find(std::string_view family, bool bold, bool italic) const
{
    const std::lock_guard lock(mu_);
    if (const auto* face = index_match(library_, family, bold, italic)) {
        return FontMatch{face->path, FontSource::Library, face->variable};
    }
    // No family at all is the stand-in's to show, and nothing to tell anyone.
    if (!family.empty() && listener_) {
        listener_(std::string(family), library_revision_);
    }
    return stand_in_unlocked(bold, italic);
}

std::optional<FontMatch> FontRegistry::stand_in_for(std::string_view family, bool bold,
                                                    bool italic) const
{
    const std::lock_guard lock(mu_);
    // Its face is drawn in the stand-in until the fonts are set again.
    if (const auto* face = index_match(library_, family, bold, italic)) {
        failed_.insert(face->path);
    }
    if (listener_) {
        listener_(std::string(family), library_revision_);
    }
    return stand_in_unlocked(bold, italic);
}

}  // namespace seventhslide::fonts
