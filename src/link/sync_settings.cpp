#include "seventhslide/link/sync_settings.hpp"

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <stdexcept>

namespace seventhslide::link {
namespace {

using nlohmann::json;

constexpr int k_file_format = 1;
constexpr const char* k_filename = "sync_settings.json";
constexpr std::string_view k_what = "The file that keeps this computer's sync settings";
constexpr std::string_view k_moved_aside = "they start afresh";

/// ``j`` as settings; none when one of them is of the wrong kind. A port out of
/// range is none, and so is a cap that is not one: a cap of a few bits a second
/// would stop syncing.
std::optional<SyncSettings> settings_in(const json& j)
{
    SyncSettings out;
    const auto number = [&](const char* name, std::int64_t least, std::int64_t most) -> std::optional<std::int64_t> {
        const auto it = j.find(name);
        if (it == j.end() || !it->is_number_integer() || it->get<std::int64_t>() < least
            || it->get<std::int64_t>() > most) {
            return std::nullopt;
        }
        return it->get<std::int64_t>();
    };
    try {
        out.computer_name = j.value("computer_name", out.computer_name);
        out.addresses = j.value("addresses", out.addresses);
        out.discovery = j.value("discovery", out.discovery);
        out.sync_automatically = j.value("sync_automatically", out.sync_automatically);
        out.share_address = j.value("share_address", out.share_address);
    } catch (const json::exception&) {
        return std::nullopt;
    }
    if (const auto it = j.find("picture"); it != j.end()) {
        out.picture = sync::picture_from_json(*it);
        if (out.picture.empty()) {
            return std::nullopt;
        }
    }
    if (const auto it = j.find("port"); it != j.end() && !it->is_number_integer()) {
        return std::nullopt;
    }
    if (const auto port = number("port", 0, 65535)) {
        out.port = static_cast<std::uint16_t>(*port);
    }
    out.upload_cap_kbit = number("upload_cap_kbit", k_least_upload_cap_kbit, k_most_upload_cap_kbit).value_or(0);
    return out;
}

}  // namespace

std::optional<std::int64_t> read_upload_cap(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    if (text.empty() || text == "none") {
        return 0;
    }
    // Megabits, to a thousandth: kilobits exactly, with no floating point.
    std::int64_t kbit = 0;
    std::size_t i = 0;
    bool digits = false;
    for (; i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); ++i) {
        kbit = kbit * 10 + (text[i] - '0');
        digits = true;
        if (kbit > k_most_upload_cap_kbit) {
            return std::nullopt;
        }
    }
    kbit *= 1000;
    if (i < text.size() && (text[i] == '.' || text[i] == ',')) {
        ++i;
        std::int64_t place = 100;
        for (; i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); ++i) {
            if (place == 0 && text[i] != '0') {
                return std::nullopt;  // finer than a kilobit
            }
            kbit += (text[i] - '0') * place;
            place /= 10;
            digits = true;
        }
    }
    if (!digits || i != text.size()) {
        return std::nullopt;
    }
    // Nought, however written, is none.
    if (kbit != 0 && (kbit < k_least_upload_cap_kbit || kbit > k_most_upload_cap_kbit)) {
        return std::nullopt;
    }
    return kbit;
}

std::string upload_cap_text(std::int64_t kbit)
{
    if (kbit <= 0) {
        return {};
    }
    auto out = std::to_string(kbit / 1000);
    if (const auto rest = kbit % 1000; rest != 0) {
        auto decimals = std::to_string(1000 + rest).substr(1);
        while (decimals.back() == '0') {
            decimals.pop_back();
        }
        out += "." + decimals;
    }
    return out;
}

SyncSettings SyncSettings::load(const std::filesystem::path& data)
{
    const library::JsonStoreFile file(data / k_filename);
    const auto got = file.read();
    if (got.state == library::StoreFileRead::State::Missing) {
        return {};
    }
    const auto format = got.doc.find("format");
    if (format != got.doc.end() && format->is_number_integer() && *format > k_file_format) {
        throw std::runtime_error(library::store_file_refusal(k_what, file.path(), *format));
    }
    auto out = format != got.doc.end() && *format == k_file_format ? settings_in(got.doc) : std::nullopt;
    if (!out) {
        throw std::runtime_error(library::store_file_refusal(k_what, file.path(), got, k_moved_aside));
    }
    return *std::move(out);
}

bool SyncSettings::save(const std::filesystem::path& data) const
{
    json j{{"format", k_file_format},
           {"computer_name", computer_name},
           {"addresses", addresses},
           {"discovery", discovery},
           {"sync_automatically", sync_automatically},
           {"share_address", share_address},
           {"upload_cap_kbit", upload_cap_kbit}};
    if (port) {
        j["port"] = *port;
    }
    if (!picture.empty()) {
        j["picture"] = sync::picture_to_json(picture);
    }
    try {
        (void)load(data);
    } catch (const std::runtime_error&) {
        return false;
    }
    const library::JsonStoreFile file(data / k_filename);
    (void)file.read();
    return file.write(j);
}

}  // namespace seventhslide::link
