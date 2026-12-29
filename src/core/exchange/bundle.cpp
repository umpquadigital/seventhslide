#include "seventhslide/exchange/bundle.hpp"

#include "seventhslide/media/audio_levels.hpp"
#include "seventhslide/model/audio_fades.hpp"
#include "seventhslide/model/stack.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include "exchange_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace seventhslide::exchange {

namespace {

using nlohmann::json;

constexpr std::string_view k_damaged =
    "The file cannot be read: it is damaged, or was not made by SeventhSlide.";

[[nodiscard]] std::string_view to_string(canvas::MediaRefKind kind) noexcept
{
    return kind == canvas::MediaRefKind::Video ? "video" : "picture";
}

/// Reads the fields of one object, noting the first that is missing or of
/// another type. Every read is checked; nothing throws.
class Fields {
public:
    explicit Fields(const json& j) : j_(j), ok_(j.is_object()) {}

    [[nodiscard]] bool ok() const noexcept { return ok_; }

    std::string text(const char* key, bool required = true, std::size_t max = 4096)
    {
        const std::string* v = string_at(key, required);
        if (v != nullptr && v->size() > max) {
            ok_ = false;
            return {};
        }
        return v != nullptr ? *v : std::string();
    }

    /// A name or title: cut at ``max`` bytes (between characters) rather
    /// than refused, so what a library let someone type always reads back.
    std::string label(const char* key, bool required = true, std::size_t max = 400)
    {
        const std::string* v = string_at(key, required);
        return v != nullptr ? std::string(util::utf8_prefix(*v, max)) : std::string();
    }

    std::vector<std::string> labels(const char* key, std::size_t max = 200)
    {
        auto out = texts(key, std::string::npos);
        for (auto& v : out) {
            v.resize(util::utf8_prefix(v, max).size());
        }
        return out;
    }

    int number(const char* key, int lo, int hi)
    {
        const json* v = find(key);
        if (v == nullptr || !v->is_number_integer() || v->get<std::int64_t>() < lo
            || v->get<std::int64_t>() > hi) {
            ok_ = false;
            return lo;
        }
        return v->get<int>();
    }

    double decimal(const char* key, double lo, double hi)
    {
        const json* v = find(key);
        const double value = v != nullptr && v->is_number() ? v->get<double>() : hi + 1.0;
        if (!(value >= lo && value <= hi)) {
            ok_ = false;
            return lo;
        }
        return value;
    }

    std::uint64_t size(const char* key)
    {
        const json* v = find(key);
        if (v == nullptr || !v->is_number_unsigned()) {
            ok_ = false;
            return 0;
        }
        return v->get<std::uint64_t>();
    }

    bool flag(const char* key)
    {
        const json* v = find(key);
        if (v == nullptr) {
            return false;
        }
        if (!v->is_boolean()) {
            ok_ = false;
            return false;
        }
        return v->get<bool>();
    }

    /// The array at ``key`` (empty when absent), at most ``k_max_listed`` long.
    const json& list(const char* key)
    {
        static const json empty = json::array();
        const json* v = find(key);
        if (v == nullptr) {
            return empty;
        }
        if (!v->is_array() || v->size() > k_max_listed) {
            ok_ = false;
            return empty;
        }
        return *v;
    }

    std::vector<std::string> texts(const char* key, std::size_t max)
    {
        std::vector<std::string> out;
        for (const auto& v : list(key)) {
            if (!v.is_string() || v.get_ref<const std::string&>().size() > max) {
                ok_ = false;
                return {};
            }
            out.push_back(v.get<std::string>());
        }
        return out;
    }

    const json* object(const char* key)
    {
        const json* v = find(key);
        if (v != nullptr && !v->is_object()) {
            ok_ = false;
            return nullptr;
        }
        return v;
    }

    void fail() noexcept { ok_ = false; }

private:
    [[nodiscard]] const json* find(const char* key) const
    {
        const auto it = j_.find(key);
        return it == j_.end() || it->is_null() ? nullptr : &*it;
    }

    /// The string at ``key``, or null. A missing one that is ``required``, or a
    /// value of another type, is noted.
    const std::string* string_at(const char* key, bool required)
    {
        const json* v = find(key);
        if (v == nullptr) {
            ok_ = ok_ && !required;
            return nullptr;
        }
        if (!v->is_string()) {
            ok_ = false;
            return nullptr;
        }
        return v->get_ptr<const std::string*>();
    }

    const json& j_;
    bool ok_;
};

/// ``ext`` lower-cased when it is one an entry name may end in: a dot and one
/// to ten letters or digits. Anything else is left off, so every name written
/// is one ``is_entry_in`` takes.
[[nodiscard]] std::string entry_extension(std::string_view ext)
{
    if (ext.size() < 2 || ext.size() > 11 || ext.front() != '.'
        || !std::all_of(ext.begin() + 1, ext.end(), util::is_alnum)) {
        return {};
    }
    return util::to_lower(ext);
}

[[nodiscard]] std::string numbered(std::string_view dir, std::size_t n, std::string_view ext)
{
    char digits[24];
    std::snprintf(digits, sizeof digits, "%04zu", n);
    return std::string(dir) + digits + std::string(ext);
}

}  // namespace

// ---- names ------------------------------------------------------------------

std::string item_entry(std::size_t n)
{
    return numbered(k_items_dir, n, ".json");
}

std::string preview_entry(std::size_t n)
{
    return numbered(k_previews_dir, n, ".png");
}

std::string media_entry(std::string_view sha256, std::string_view ext)
{
    return std::string(k_media_dir) + std::string(sha256) + entry_extension(ext);
}

std::string font_entry(std::string_view sha256, std::string_view ext)
{
    return std::string(k_fonts_dir) + std::string(sha256) + entry_extension(ext);
}

bool is_entry_in(std::string_view name, std::string_view dir)
{
    if (!name.starts_with(dir) || name.size() == dir.size() || name.size() > dir.size() + 128) {
        return false;
    }
    const auto leaf = name.substr(dir.size());
    if (leaf.front() == '.') {
        return false;
    }
    return std::all_of(leaf.begin(), leaf.end(), [](char c) {
        return util::is_alnum(c) || c == '.' || c == '-' || c == '_';
    });
}

bool is_package_file(std::string_view name)
{
    if (!name.starts_with(k_package_media_dir) || name.size() > 1024) {
        return false;
    }
    if (name.find('\\') != std::string_view::npos || name.find('\0') != std::string_view::npos) {
        return false;
    }
    return std::ranges::none_of(util::split(name, "/"), [](std::string_view part) {
        return part.empty() || part == "." || part == "..";
    });
}

std::string_view bundle_extension_for(std::size_t items, bool any_folder) noexcept
{
    return items == 1 && !any_folder ? k_single_extension : k_bundle_extension;
}

// ---- manifest ---------------------------------------------------------------

json to_json(const Manifest& m)
{
    json outputs = json::array();
    for (const auto& o : m.outputs) {
        outputs.push_back({{"id", o.id}, {"name", o.name}, {"width", o.canvas.width}, {"height", o.canvas.height}});
    }
    json folders = json::array();
    for (const auto& f : m.folders) {
        json j{{"key", f.key}, {"name", f.name}};
        j["parent"] = f.parent.empty() ? json(nullptr) : json(f.parent);
        folders.push_back(std::move(j));
    }
    json items = json::array();
    for (const auto& i : m.items) {
        json j{{"entry", i.entry}, {"name", i.name}, {"tags", i.tags}};
        if (!i.preview.empty()) {
            j["preview"] = i.preview;
        }
        j["folder"] = i.folder.empty() ? json(nullptr) : json(i.folder);
        items.push_back(std::move(j));
    }
    json media = json::array();
    for (const auto& f : m.media) {
        media.push_back({{"entry", f.entry},
                         {"kind", to_string(f.kind)},
                         {"title", f.title},
                         {"size", f.size},
                         {"sha256", f.sha256}});
    }
    json fonts = json::array();
    for (const auto& f : m.fonts) {
        fonts.push_back({{"entry", f.entry},
                         {"family", f.family},
                         {"style", f.style},
                         {"bold", f.bold},
                         {"italic", f.italic},
                         {"size", f.size},
                         {"sha256", f.sha256}});
    }
    json j{{"format", k_bundle_format},
           {"format_version", m.format_version},
           {"freeform_schema_version", m.freeform_schema_version},
           {"made_by", m.made_by},
           {"made_at", m.made_at},
           {"source_library", m.source_library},
           {"outputs", std::move(outputs)},
           {"folders", std::move(folders)},
           {"items", std::move(items)},
           {"media", std::move(media)},
           {"fonts", std::move(fonts)},
           {"not_included", {{"media", m.media_not_included}, {"fonts", m.fonts_not_included}}},
           {"has_rundown", m.has_rundown}};
    return j;
}

std::optional<Manifest> read_manifest(const json& j, std::string& refusal)
{
    const auto damaged = [&refusal] { return refuse(refusal, k_damaged); };
    if (!j.is_object() || !j.contains("format") || j["format"] != k_bundle_format) {
        return damaged();
    }
    Fields top(j);
    Manifest m;
    m.format_version = top.number("format_version", 1, 1'000'000);
    if (!top.ok()) {
        return damaged();
    }
    if (m.format_version > k_bundle_format_version) {
        return refuse(refusal, "The file was made by a newer SeventhSlide. Update SeventhSlide to import it.");
    }
    m.freeform_schema_version = top.number("freeform_schema_version", 1, 1'000'000);
    m.made_by = top.label("made_by", false, 200);
    m.made_at = top.text("made_at", false, 64);
    m.source_library = top.text("source_library", false, 200);
    m.has_rundown = top.flag("has_rundown");

    std::set<std::string> entries;
    const auto entry_ok = [&entries](const std::string& e, std::string_view dir) {
        return is_entry_in(e, dir) && entries.insert(e).second;
    };

    std::set<std::string> output_ids;
    for (const auto& o : top.list("outputs")) {
        Fields f(o);
        BundleOutput out;
        out.id = f.text("id", true, 200);
        out.name = f.label("name", false, 200);
        out.canvas.width = f.number("width", 1, 100000);
        out.canvas.height = f.number("height", 1, 100000);
        if (!f.ok() || out.id.empty() || !output_ids.insert(out.id).second) {
            return damaged();
        }
        m.outputs.push_back(std::move(out));
    }

    std::map<std::string, std::string> parents;
    for (const auto& o : top.list("folders")) {
        Fields f(o);
        BundleFolder folder;
        folder.key = f.text("key", true, 64);
        folder.name = f.label("name", true, 400);
        folder.parent = f.text("parent", false, 64);
        if (!f.ok() || folder.key.empty() || parents.contains(folder.key)) {
            return damaged();
        }
        parents[folder.key] = folder.parent;
        m.folders.push_back(std::move(folder));
    }
    // Every parent is a folder of the file, and the top is no further up than
    // the limit: past it, too deep, or going round.
    for (const auto& folder : m.folders) {
        int depth = 1;
        for (std::string at = folder.parent; !at.empty(); at = parents.at(at)) {
            if (++depth > k_max_folder_depth || !parents.contains(at)) {
                return damaged();
            }
        }
    }

    for (const auto& o : top.list("items")) {
        Fields f(o);
        BundleItem item;
        item.entry = f.text("entry");
        item.preview = f.text("preview", false);
        item.name = f.label("name", true, 400);
        item.folder = f.text("folder", false, 64);
        item.tags = f.labels("tags", 200);
        if (!f.ok() || !entry_ok(item.entry, k_items_dir)
            || (!item.preview.empty() && !entry_ok(item.preview, k_previews_dir))
            || (!item.folder.empty() && !parents.contains(item.folder))) {
            return damaged();
        }
        m.items.push_back(std::move(item));
    }

    for (const auto& o : top.list("media")) {
        Fields f(o);
        BundleMedia media;
        media.entry = f.text("entry");
        const auto kind = f.text("kind", true, 16);
        media.title = f.label("title", false, 400);
        media.size = f.size("size");
        media.sha256 = f.text("sha256", true, 64);
        if (kind == "video") {
            media.kind = canvas::MediaRefKind::Video;
        } else if (kind != "picture") {
            f.fail();
        }
        if (!f.ok() || !entry_ok(media.entry, k_media_dir) || !util::is_lower_hex(media.sha256, 64)) {
            return damaged();
        }
        m.media.push_back(std::move(media));
    }

    for (const auto& o : top.list("fonts")) {
        Fields f(o);
        BundleFont font;
        font.entry = f.text("entry");
        font.family = f.label("family", true, 200);
        font.style = f.label("style", false, 200);
        font.bold = f.flag("bold");
        font.italic = f.flag("italic");
        font.size = f.size("size");
        font.sha256 = f.text("sha256", true, 64);
        if (!f.ok() || font.family.empty() || !entry_ok(font.entry, k_fonts_dir)
            || !util::is_lower_hex(font.sha256, 64)) {
            return damaged();
        }
        m.fonts.push_back(std::move(font));
    }

    if (const json* missing = top.object("not_included")) {
        Fields f(*missing);
        m.media_not_included = f.labels("media", 400);
        m.fonts_not_included = f.labels("fonts", 200);
        if (!f.ok()) {
            return damaged();
        }
    }
    if (!top.ok()) {
        return damaged();
    }
    if (m.items.empty() && !m.has_rundown) {
        return refuse(refusal, "The file holds nothing to import.");
    }
    return m;
}

// ---- rundown ----------------------------------------------------------------

json to_json(const Rundown& r)
{
    json rows = json::array();
    for (const auto& row : r.rows) {
        json j{{"kind", model::to_string(row.kind)}, {"title", row.title}};
        if (!row.item.empty()) {
            j["item"] = row.item;
        }
        if (!row.file.empty()) {
            j["files"] = json::array({row.file});
        }
        if (row.data.is_object() && !row.data.empty()) {
            j["data"] = row.data;
        }
        if (!row.stack_id.empty() || !row.stack_name.empty()) {
            j["stack"] = {{"id", row.stack_id}, {"name", row.stack_name}};
        }
        for (const auto& action : row.actions) {
            json out;
            if (const auto* play = std::get_if<RowPlay>(&action)) {
                out["play"] = play->row;
            } else if (const auto* clear = std::get_if<RowClear>(&action)) {
                out["clear"] = {{"id", clear->stack_id}, {"name", clear->stack_name}};
            } else if (const auto* timer = std::get_if<RowTimer>(&action)) {
                out[std::string(util::name_of(model::k_timer_works, timer->work))] = {{"name", timer->name},
                                                                                     {"service", timer->of_service}};
            } else if (const auto* display = std::get_if<RowDisplay>(&action)) {
                using Of = model::DisplayAction::Of;
                out[std::string(util::name_of(model::k_displays, display->action.what))] = display->action.on;
                if (display->action.of == Of::Output) {
                    out["output"] = display->action.id;
                } else if (display->action.of == Of::Stack) {
                    out["stack"] = {{"id", display->action.id}, {"name", display->stack_name}};
                }
            } else if (const auto* message = std::get_if<model::MessageAction>(&action)) {
                out["message"] = message->text;
            } else if (const auto* media = std::get_if<RowMedia>(&action)) {
                const auto& [work, stack_id, seconds] = media->action;
                out[std::string(util::name_of(model::k_media_works, work))] = {{"id", stack_id},
                                                                               {"name", media->stack_name}};
                if (model::takes_seconds(work)) {
                    out["seconds"] = seconds;
                }
            } else if (const auto* mixer = std::get_if<RowMixer>(&action)) {
                const auto& [work, of, id, gain_db] = mixer->action;
                if (work == model::MixerAction::Work::Level) {
                    out["level"] = gain_db;
                } else {
                    out["mute"] = work == model::MixerAction::Work::Mute;
                }
                if (of == model::MixerAction::Of::Output) {
                    out["output"] = id;
                } else {
                    out["stack"] = {{"id", id}, {"name", mixer->stack_name}};
                }
            } else if (const auto* shows = std::get_if<RowOutput>(&action)) {
                const auto& [work, id, output_id] = shows->action;
                auto& what = out[std::string(util::name_of(model::k_output_works, work))];
                if (model::works_stack(work)) {
                    what = {{"id", id}, {"name", shows->stack_name}};
                } else {
                    what = id;
                }
                out["output"] = output_id;
            }
            if (action.header_only) {
                out["header_only"] = true;
            }
            j["actions"].push_back(std::move(out));
        }
        rows.push_back(std::move(j));
    }
    json timers = json::array();
    for (const auto& timer : r.timers) {
        timers.push_back({{"name", timer.name},
                          {"kind", model::to_string(timer.kind)},
                          {"length_s", timer.length_s},
                          {"limit_s", timer.limit_s},
                          {"time_of_day_s", timer.time_of_day_s}});
    }
    return json{{"name", r.name},
                {"tags", r.tags},
                {"service_at", r.service_at},
                {"audio_fades", r.audio_fades.is_object() ? r.audio_fades : json::object()},
                {"timers", std::move(timers)},
                {"rows", std::move(rows)}};
}

json row_data(model::ContentKind kind, const json& data)
{
    json out = json::object();
    if (!data.is_object()) {
        return out;
    }
    const auto keep = [&](const char* key, auto is_type) {
        const auto it = data.find(key);
        if (it != data.end() && is_type(*it)) {
            out[key] = *it;
        }
    };
    const auto boolean = [](const json& v) { return v.is_boolean(); };
    const auto text = [](const json& v) { return v.is_string() && v.get_ref<const std::string&>().size() <= 4096; };
    const auto whole = [](const json& v) { return v.is_number_integer(); };
    const auto number = [](const json& v) { return v.is_number(); };
    switch (kind) {
    case model::ContentKind::Video:
    case model::ContentKind::Audio:
        keep("autoplay", boolean);
        keep("loop", boolean);
        if (kind == model::ContentKind::Audio) {
            if (const auto it = data.find(model::k_audio_fades_key); it != data.end()) {
                if (auto fades = model::set_audio_fades(*it); !fades.empty()) {
                    out[model::k_audio_fades_key] = std::move(fades);
                }
            }
        }
        break;
    case model::ContentKind::Web:
        keep("name", text);
        keep("url", text);
        keep("width", whole);
        keep("height", whole);
        keep("zoom", number);
        break;
    case model::ContentKind::Live:
        keep("kind", text);
        keep("name", text);
        keep("url", text);
        break;
    case model::ContentKind::Divider:
        keep("advance_ms", whole);
        keep("loop", boolean);
        keep("play_next", boolean);
        break;
    default:
        break;
    }
    return out;
}

std::optional<Rundown> read_rundown(const json& j, const std::vector<BundleItem>& items,
                                    std::string& refusal)
{
    const auto damaged = [&refusal] { return refuse(refusal, k_damaged); };
    std::set<std::string> item_entries;
    for (const auto& i : items) {
        item_entries.insert(i.entry);
    }
    Fields top(j);
    Rundown r;
    r.name = top.label("name", true, 400);
    r.tags = top.labels("tags", 200);
    r.service_at = top.text("service_at", false, 64);
    if (const json* fades = top.object("audio_fades")) {
        r.audio_fades = *fades;
    }
    for (const auto& o : top.list("timers")) {
        Fields f(o);
        model::Timer timer;
        timer.name = f.label("name");
        timer.kind = model::timer_kind_from_string(f.text("kind", true, 32));
        timer.length_s = f.number("length_s", 1, model::k_timer_max_length_s);
        timer.limit_s = f.number("limit_s", 0, model::k_timer_max_length_s);
        timer.time_of_day_s = f.number("time_of_day_s", 0, model::k_seconds_a_day - 1);
        if (!f.ok()) {
            return damaged();
        }
        r.timers.push_back(std::move(timer));
    }
    const auto& rows = top.list("rows");
    for (const auto& o : rows) {
        Fields f(o);
        RundownRow row;
        row.kind = model::content_kind_from_string(f.text("kind", true, 32));
        row.title = f.label("title", false, 400);
        row.item = f.text("item", false);
        const auto files = f.texts("files", 1024);
        if (const json* data = f.object("data")) {
            row.data = row_data(row.kind, *data);
        }
        const auto read_stack = [&f](const json& stack, std::string& id, std::string& name) {
            Fields s(stack);
            id = s.text("id", false, 200);
            name = s.label("name", false, 200);
            if (!s.ok()) {
                f.fail();
            }
        };
        if (const json* stack = f.object("stack")) {
            read_stack(*stack, row.stack_id, row.stack_name);
        }
        for (const auto& v : f.list("actions")) {
            const auto had = row.actions.size();
            // One of a kind not known here is passed over.
            Fields a(v);
            if (const json* stack = a.object("clear")) {
                RowClear clear;
                read_stack(*stack, clear.stack_id, clear.stack_name);
                row.actions.emplace_back(std::move(clear));
            } else if (v.contains("play")) {
                const RowPlay play{static_cast<std::size_t>(a.number("play", 0, static_cast<int>(rows.size()) - 1))};
                if (play.row != r.rows.size()) {
                    row.actions.emplace_back(play);
                }
            } else if (v.contains("message")) {
                // Long enough for any message in bytes.
                if (auto text = a.label("message", true, 4 * model::k_longest_message); model::message_fits(text)) {
                    row.actions.emplace_back(model::MessageAction{std::move(text)});
                }
            } else if (const auto* shown = std::ranges::find_if(
                           model::k_displays, [&v](const auto& known) { return v.contains(known.name); });
                       shown != std::end(model::k_displays)) {
                using Of = model::DisplayAction::Of;
                RowDisplay display{.action = {.what = shown->value, .on = a.flag(std::string(shown->name).c_str())}};
                if (const json* one = a.object("stack")) {
                    display.action.of = Of::Stack;
                    read_stack(*one, display.action.id, display.stack_name);
                } else if (v.contains("output")) {
                    display.action.of = Of::Output;
                    display.action.id = a.text("output", true, 200);
                }
                // One that names something else too is passed over, as where it is stored.
                if (v.at(shown->name).is_boolean()
                    && v.size() - v.count("header_only") == (display.action.of == Of::All ? 1U : 2U)) {
                    row.actions.push_back(std::move(display));
                }
            } else if (const auto* works = std::ranges::find_if(
                           model::k_media_works, [&v](const auto& known) { return v.contains(known.name); });
                       works != std::end(model::k_media_works)) {
                RowMedia media{.action = {.work = works->value}};
                if (const json* on = a.object(std::string(works->name).c_str())) {
                    read_stack(*on, media.action.stack_id, media.stack_name);
                }
                if (model::takes_seconds(works->value)) {
                    media.action.seconds = a.number("seconds", -model::k_longest_seek_s, model::k_longest_seek_s);
                }
                if (model::seconds_fit(works->value, media.action.seconds)) {
                    row.actions.emplace_back(std::move(media));
                }
            } else if (v.contains("level") || v.contains("mute")) {
                using Work = model::MixerAction::Work;
                RowMixer mixer;
                if (v.contains("level")) {
                    mixer.action.gain_db = a.decimal("level", media::k_fader_floor_db, 0.0);
                } else {
                    mixer.action.work = a.flag("mute") ? Work::Mute : Work::Unmute;
                }
                const json* one = a.object("stack");
                if (one != nullptr) {
                    read_stack(*one, mixer.action.id, mixer.stack_name);
                } else {
                    mixer.action.of = model::MixerAction::Of::Output;
                    mixer.action.id = a.text("output", false, 200);
                }
                // One thing, on one strip, as where it is stored.
                if (v.size() - v.count("header_only") == 2 && (one != nullptr || !mixer.action.id.empty())) {
                    row.actions.emplace_back(std::move(mixer));
                }
            } else if (const auto* turns = std::ranges::find_if(
                           model::k_output_works, [&v](const auto& known) { return v.contains(known.name); });
                       turns != std::end(model::k_output_works)) {
                RowOutput shows{.action = {.work = turns->value, .output_id = a.text("output", true, 200)}};
                const std::string name(turns->name);
                if (!model::works_stack(turns->value)) {
                    shows.action.id = a.text(name.c_str(), true, 32);
                } else if (const json* named = a.object(name.c_str())) {
                    read_stack(*named, shows.action.id, shows.stack_name);
                }
                if (model::works_stack(turns->value) || model::is_stack_type(shows.action.id)) {
                    row.actions.emplace_back(std::move(shows));
                }
            } else {
                for (const auto& [work, name] : model::k_timer_works) {
                    if (const json* timer = a.object(std::string(name).c_str())) {
                        Fields t(*timer);
                        row.actions.emplace_back(RowTimer{work, t.label("name"), t.flag("service")});
                        if (!t.ok()) {
                            f.fail();
                        }
                        break;
                    }
                }
            }
            if (const bool header_only = a.flag("header_only"); row.actions.size() > had) {
                row.actions.back().header_only = header_only && row.kind == model::ContentKind::Divider;
            }
            if (!a.ok()) {
                f.fail();
            }
        }
        if (!f.ok()) {
            return damaged();
        }
        switch (row.kind) {
        case model::ContentKind::Song:
        case model::ContentKind::Bible:
        case model::ContentKind::Freeform:
            if (!item_entries.contains(row.item)) {
                return damaged();
            }
            break;
        case model::ContentKind::Image:
        case model::ContentKind::Video:
        case model::ContentKind::Audio:
            if (files.size() > 1 || (!files.empty() && !is_package_file(files.front()))) {
                return damaged();
            }
            row.file = files.empty() ? std::string() : files.front();
            break;
        case model::ContentKind::Web:
        case model::ContentKind::Live:
        case model::ContentKind::Divider:
            break;
        case model::ContentKind::Empty:
            return damaged();
        }
        r.rows.push_back(std::move(row));
    }
    if (!top.ok()) {
        return damaged();
    }
    return r;
}

}  // namespace seventhslide::exchange
