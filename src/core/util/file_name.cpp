#include "seventhslide/util/file_name.hpp"

#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <array>
#include <system_error>

namespace seventhslide::util {

namespace {

/// Names Windows keeps for devices, whatever extension follows them.
[[nodiscard]] bool is_reserved_device_name(std::string_view name)
{
    const auto dot = name.find('.');
    const std::string_view base = trim_view(name.substr(0, dot));
    constexpr std::array<std::string_view, 4> plain{"con", "prn", "aux", "nul"};
    if (std::ranges::any_of(plain, [&](std::string_view word) { return iequals(base, word); })) {
        return true;
    }
    return base.size() == 4 && (starts_with_ci(base, "com") || starts_with_ci(base, "lpt"))
           && base[3] >= '1' && base[3] <= '9';
}

[[nodiscard]] std::string trim_name_ends(std::string_view s)
{
    s.remove_prefix(std::min(s.find_first_not_of(" ."), s.size()));
    return std::string(s.substr(0, s.find_last_not_of(" .") + 1));
}

}  // namespace

std::string portable_file_name(std::string_view title, std::string_view fallback)
{
    std::string out;
    out.reserve(title.size());
    for (const char ch : title) {
        const auto byte = static_cast<unsigned char>(ch);
        char put = ch;
        switch (ch) {
        case ':':
            put = '.';
            break;
        case '/':
        case '\\':
        case '|':
            put = '-';
            break;
        case '"':
            put = '\'';
            break;
        case '*':
        case '?':
        case '<':
        case '>':
            continue;
        default:
            if (byte < 0x20 || byte == 0x7F) {
                put = ' ';
            }
            break;
        }
        if (put == ' ' && (out.empty() || out.back() == ' ')) {
            continue;
        }
        out.push_back(put);
    }
    out = trim_name_ends(utf8_prefix(trim_name_ends(out), k_portable_name_max_bytes));
    if (!out.empty() && is_reserved_device_name(out)) {
        out += '_';
    }
    return out.empty() ? std::string(fallback) : out;
}

std::string unique_file_name(std::string_view stem,
                             std::string_view extension,
                             const std::unordered_set<std::string>& taken)
{
    std::string candidate = std::string(stem) + std::string(extension);
    for (int n = 2; taken.contains(to_lower(candidate)); ++n) {
        candidate = std::string(stem) + " " + std::to_string(n) + std::string(extension);
    }
    return candidate;
}

std::unordered_set<std::string> names_in_folder(const std::filesystem::path& dir)
{
    std::unordered_set<std::string> taken;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(dir, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        try {
            taken.insert(to_lower(it->path().filename().string()));
        } catch (const std::filesystem::filesystem_error&) {
            // On Windows, a name that is not Unicode: none this app gives.
        }
    }
    return taken;
}

std::optional<std::string> place_at_free_name(
    std::unordered_set<std::string>& taken,
    std::string_view stem,
    std::string_view extension,
    const std::function<NewFile(const std::string& name)>& place)
{
    // Far past any folder people keep: a file system that says every name is
    // taken stops here.
    constexpr int k_tries = 1000;
    for (int tried = 0; tried < k_tries; ++tried) {
        auto name = unique_file_name(stem, extension, taken);
        const auto placed = place(name);
        if (placed == NewFile::Failed) {
            return std::nullopt;
        }
        taken.insert(to_lower(name));
        if (placed == NewFile::Written) {
            return name;
        }
    }
    return std::nullopt;
}

}  // namespace seventhslide::util
