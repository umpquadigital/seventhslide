#include "seventhslide/platform/tools.hpp"

#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace seventhslide::platform {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view k_windows = "windows";

/// ``entry`` names a folder by its whole path on ``platform_id``: from ``/``,
/// or on Windows from a drive's root (``C:\``, ``C:/``) or a share
/// (``\\server\share``). A relative one would be looked in from wherever the
/// app happens to be running.
bool is_absolute_dir(std::string_view entry, std::string_view platform_id)
{
    if (platform_id != k_windows) {
        return entry.starts_with('/');
    }
    const auto is_slash = [](char c) { return c == '\\' || c == '/'; };
    const bool drive = entry.size() >= 3
                       && util::is_alpha(entry[0])
                       && entry[1] == ':' && is_slash(entry[2]);
    const bool share = entry.size() >= 3 && entry[0] == '\\' && entry[1] == '\\'
                       && !is_slash(entry[2]);
    return drive || share;
}

} // namespace

ToolSearch ToolSearch::from(const Paths& paths, fs::path app_dir)
{
    ToolSearch search;
    search.tools_dir = paths.tools_dir();
    search.app_dir = std::move(app_dir);
    search.platform_id = paths.env().platform_id;
    search.path_env = paths.env().get_env("PATH").value_or("");
    search.extra_dirs = default_extra_dirs(search.platform_id, paths.env().home_dir());
    return search;
}

std::optional<fs::path> find_tool(std::string_view name, const ToolSearch& search)
{
    const std::string file = tool_file_name(name, search.platform_id);
    auto dirs = split_path_env(search.path_env, search.platform_id);
    dirs.insert(dirs.begin(), {search.tools_dir, search.app_dir});
    dirs.insert(dirs.end(), search.extra_dirs.begin(), search.extra_dirs.end());
    for (const auto& dir : dirs) {
        if (!dir.empty() && is_executable_file(dir / file, search.platform_id)) {
            return dir / file;
        }
    }
    return std::nullopt;
}

std::string tool_file_name(std::string_view name, std::string_view platform_id)
{
    std::string file{name};
    if (platform_id == k_windows) {
        file += ".exe";
    }
    return file;
}

std::vector<fs::path> split_path_env(std::string_view value, std::string_view platform_id)
{
    std::vector<fs::path> dirs;
    for (const auto entry : util::split(value, platform_id == k_windows ? ";" : ":")) {
        if (is_absolute_dir(entry, platform_id)) {
            dirs.emplace_back(std::string{entry});
        }
    }
    return dirs;
}

std::vector<fs::path> default_extra_dirs(std::string_view platform_id, const fs::path& home)
{
    if (platform_id == k_windows) {
        return {};
    }
    if (platform_id == "macos") {
        return {fs::path{"/opt/homebrew/bin"}, fs::path{"/usr/local/bin"}};
    }
    std::vector<fs::path> dirs;
    if (!home.empty()) {
        dirs.push_back(home / ".local" / "bin");
    }
    dirs.emplace_back("/usr/local/bin");
    return dirs;
}

bool is_executable_file(const fs::path& path, std::string_view platform_id)
{
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (ec || !fs::is_regular_file(status)) {
        return false;
    }
    if (platform_id == k_windows) {
        return true;
    }
    constexpr auto any_exec = fs::perms::owner_exec | fs::perms::group_exec
                              | fs::perms::others_exec;
    return (status.permissions() & any_exec) != fs::perms::none;
}

std::string parse_tool_version(std::string_view first_line)
{
    const auto words = util::split_ws(first_line);
    const auto marker = std::ranges::find(words, std::string_view{"version"});
    const auto word = marker == words.end() ? words.begin() : marker + 1;
    return word == words.end() ? std::string{} : std::string{*word};
}

} // namespace seventhslide::platform
