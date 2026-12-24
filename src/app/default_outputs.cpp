#include "default_outputs.hpp"

#include <seventhslide/model/output_library.hpp>
#include <seventhslide/theme/theme_kind.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <nlohmann/json.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace seventhslide::app {

namespace {

/// The files, in the order the outputs are listed.
constexpr const char* k_files[] = {"main.json", "foldback.json", "lower_thirds.json"};

[[nodiscard]] QByteArray read(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("cannot read " + path.toStdString() + ": "
                                 + file.errorString().toStdString());
    }
    return file.readAll();
}

/// Copy the picture ``theme`` names in ``dir``, if any, into ``media_root``
/// as its own, and add the copy to ``written``.
void own_background(model::ThemeEntry& theme, const QDir& dir,
                    const std::filesystem::path& media_root,
                    std::vector<std::filesystem::path>& written)
{
    const auto picture = QString::fromStdString(theme::theme_asset_url(theme, "bg"));
    if (picture.isEmpty()) {
        return;
    }
    const auto bytes = read(dir.filePath(picture));
    const auto name = theme::new_owned_asset_name(
        theme.id, "bg", "." + QFileInfo(picture).suffix().toStdString());
    const auto folder = theme::theme_assets_dir(media_root);
    std::filesystem::create_directories(folder);
    if (!util::write_file_atomically(folder / name,
                                     std::string_view(bytes.constData(), bytes.size()))) {
        throw std::runtime_error("cannot write " + (folder / name).string());
    }
    written.push_back(folder / name);
    if (const auto set = theme::set_owned_theme_asset(theme, "bg", name); !set.ok) {
        throw std::runtime_error(set.message);
    }
}

}  // namespace

std::vector<model::OutputConfig> take_default_outputs(const QString& dir,
                                                      const std::filesystem::path& media_root)
{
    const QDir shipped(dir);
    std::vector<model::OutputConfig> outputs;
    if (!shipped.exists()) {
        return outputs;
    }
    std::vector<std::filesystem::path> written;
    try {
        for (const auto* file : k_files) {
            auto oc = model::OutputConfig::from_dict(
                nlohmann::json::parse(read(shipped.filePath(QLatin1String(file))).toStdString()));
            oc.id = model::new_output_id();
            for (const auto kind : theme::k_theme_kinds) {
                for (auto& entry : theme::theme_list(oc, kind)) {
                    entry.id = theme::new_theme_id();
                }
            }
            for (auto& entry : oc.bg_themes) {
                own_background(entry, shipped, media_root, written);
            }
            oc.category_defaults = theme::first_category_defaults(oc);
            outputs.push_back(std::move(oc));
        }
    } catch (...) {
        for (const auto& path : written) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
        throw;
    }
    return outputs;
}

}  // namespace seventhslide::app
