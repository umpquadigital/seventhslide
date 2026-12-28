#include "seventhslide/sync/shared_log.hpp"

#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

constexpr std::string_view k_what = "A shared log entry";

/// Reads an entry's JSON, refused with one message for whatever is wrong with it.
class JsonRead {
public:
    [[noreturn]] void malformed(const std::string& why) const
    {
        throw std::runtime_error(std::string(k_what) + " could not be read (" + why + ")");
    }

    const nlohmann::json& member(const nlohmann::json& j, const char* name) const
    {
        const auto it = j.find(name);
        if (it == j.end()) {
            malformed(std::string("no ") + name);
        }
        return *it;
    }

    std::string text(const nlohmann::json& j, const char* name) const
    {
        const auto& v = member(j, name);
        if (!v.is_string()) {
            malformed(std::string(name) + " is not text");
        }
        return v.get<std::string>();
    }

    /// ``name`` when it is there; empty when it is not. Anything but text
    /// there is malformed.
    std::string optional_text(const nlohmann::json& j, const char* name) const
    {
        const auto it = j.find(name);
        if (it == j.end()) {
            return {};
        }
        if (!it->is_string()) {
            malformed(std::string(name) + " is not text");
        }
        return it->get<std::string>();
    }

    /// A version counter: a whole number from 0, short of where adding to it
    /// could overflow (no library ever counts that far, so a file that says
    /// so is not one).
    std::int64_t counter(const nlohmann::json& j, const char* name) const
    {
        const auto v = number(j, name);
        if (v < 0 || v >= k_max_counter) {
            malformed(std::string(name) + " is out of range");
        }
        return v;
    }

    /// ``read(j)``, with anything the JSON library throws about a value of
    /// the wrong type reported as the entry being malformed.
    template <typename Read>
    auto whole(const nlohmann::json& j, Read read) const
    {
        try {
            return read(j);
        } catch (const nlohmann::json::exception& ex) {
            malformed(ex.what());
        }
    }

    std::int64_t number(const nlohmann::json& j, const char* name) const
    {
        const auto& v = member(j, name);
        if (!v.is_number_integer()) {
            malformed(std::string(name) + " is not a whole number");
        }
        return v.get<std::int64_t>();
    }
};

json item_to_json(const LogItem& item)
{
    json out{{"kind", item.kind}, {"key", item.key}, {"title", item.title}, {"action", item.action}};
    if (!item.fields.empty()) {
        out["fields"] = item.fields;
    }
    return out;
}

LogItem item_from_json(const JsonRead& r, const json& j)
{
    if (!j.is_object()) {
        r.malformed("an item is not an object");
    }
    LogItem item{r.text(j, "kind"), r.text(j, "key"), r.optional_text(j, "title"), r.text(j, "action"), {}};
    if (const auto fields = j.find("fields"); fields != j.end()) {
        if (!fields->is_array()) {
            r.malformed("fields is not a list");
        }
        for (const auto& f : *fields) {
            if (!f.is_string()) {
                r.malformed("a field is not text");
            }
            item.fields.push_back(f.get<std::string>());
        }
    }
    return item;
}

LogCounts counts_from_json(const JsonRead& r, const json& j)
{
    LogCounts out;
    const auto it = j.find("counts");
    if (it == j.end()) {
        return out;
    }
    if (!it->is_object()) {
        r.malformed("counts is not an object");
    }
    for (const auto& [kind, actions] : it->items()) {
        if (!actions.is_object()) {
            r.malformed("counts is not an object of objects");
        }
        for (const auto& [action, n] : actions.items()) {
            if (!n.is_number_integer() || n.get<std::int64_t>() < 0) {
                r.malformed("a count is not a whole number");
            }
            out[kind][action] = static_cast<int>(std::min<std::int64_t>(n.get<std::int64_t>(), 1 << 30));
        }
    }
    return out;
}

}  // namespace

json log_entry_to_json(const LogEntry& entry, std::string_view library)
{
    json out{{"format", k_log_format},
             {"library", std::string(library)},
             {"machine", entry.machine},
             {"sequence", entry.sequence},
             {"order", entry.order},
             {"time", entry.time},
             {"kind", entry.kind}};
    if (entry.kind == k_log_message) {
        out["text"] = entry.text;
    } else if (entry.kind == k_log_changes) {
        json items = json::array();
        for (const auto& item : entry.items) {
            items.push_back(item_to_json(item));
        }
        out["items"] = std::move(items);
        out["counts"] = entry.counts;
    }
    return out;
}

ReadLogEntry read_log_entry(std::string_view text)
{
    const JsonRead r{};
    if (text.size() > k_largest_log_entry) {
        r.malformed("it is larger than any entry is");
    }
    const auto envelope = unseal(text, k_what);
    const auto* signer = envelope.signed_as(k_signed_as_computer);
    if (signer == nullptr) {
        r.malformed("it is not signed by a computer");
    }
    return r.whole(envelope.body, [&](const json& b) {
        if (!b.is_object()) {
            r.malformed("it is not an object");
        }
        ReadLogEntry out;
        out.signer = *signer;
        out.format = static_cast<int>(r.number(b, "format"));
        out.library = r.text(b, "library");
        auto& e = out.entry;
        e.machine = r.text(b, "machine");
        e.sequence = r.number(b, "sequence");
        e.order = r.counter(b, "order");
        e.time = r.optional_text(b, "time");
        e.kind = r.text(b, "kind");
        if (!is_machine_id(e.machine) || e.sequence < 1) {
            r.malformed("it does not say whose it is");
        }
        if (out.format > k_log_format) {
            return out;  // its label alone: a later SeventhSlide's
        }
        if (e.kind == k_log_message) {
            e.text = r.text(b, "text");
            if (e.text.size() > k_longest_message) {
                r.malformed("its message is longer than any is");
            }
        } else if (e.kind == k_log_changes) {
            if (const auto items = b.find("items"); items != b.end()) {
                if (!items->is_array()) {
                    r.malformed("items is not a list");
                }
                if (items->size() > k_most_log_items) {
                    r.malformed("it names more items than any does");
                }
                for (const auto& item : *items) {
                    e.items.push_back(item_from_json(r, item));
                }
            }
            e.counts = counts_from_json(r, b);
        }
        return out;
    });
}

LogBook::LogBook(SyncStore& store, Identity me, std::string library)
    : store_(store), me_(std::move(me)), library_(std::move(library))
{
}

LogEntry LogBook::post_message(std::string_view text)
{
    auto trimmed = util::trim(text);
    if (trimmed.empty()) {
        throw std::invalid_argument("A message says something.");
    }
    if (trimmed.size() > k_longest_message || !util::is_valid_utf8(trimmed)) {
        throw std::invalid_argument("That message is too long to send.");
    }
    LogEntry entry;
    entry.kind = std::string(k_log_message);
    entry.text = std::move(trimmed);
    return write(std::move(entry));
}

LogEntry LogBook::post_changes(std::vector<LogItem> items, LogCounts counts)
{
    if (items.size() > k_most_log_items) {
        items.resize(k_most_log_items);
    }
    for (auto& item : items) {
        item.title = util::printable(item.title, k_longest_log_title);
    }
    LogEntry entry;
    entry.kind = std::string(k_log_changes);
    entry.items = std::move(items);
    entry.counts = std::move(counts);
    return write(std::move(entry));
}

LogEntry LogBook::write(LogEntry entry)
{
    entry.machine = me_.machine;
    entry.time = now_utc();
    // The last number found taken: the next write takes one past it, though
    // the listing has not caught up.
    std::int64_t taken = 0;
    for (;;) {
        // One past every computer's last: each computer's entries rise in
        // order with their numbers, so its last is its highest.
        std::int64_t order = 0;
        std::int64_t sequence = 0;
        for (const auto& machine : store_.machines(Numbered::Log)) {
            const auto numbers = store_.sequences(Numbered::Log, machine);
            if (numbers.empty()) {
                continue;
            }
            if (machine == me_.machine) {
                sequence = numbers.back();
            }
            try {
                order = std::max(order, read_log_entry(store_.read(Numbered::Log, machine, numbers.back())).entry.order);
            } catch (const std::exception&) {
                // unreadable here: it orders nothing
            }
        }
        entry.sequence = std::max(sequence, taken) + 1;
        entry.order = std::min(order + 1, k_max_counter - 1);
        try {
            store_.write(Numbered::Log, me_.machine, entry.sequence,
                         seal(log_entry_to_json(entry, library_), {{k_signed_as_computer, &me_.key}}));
            return entry;
        } catch (const AlreadyThere&) {
            // Its number taken meanwhile by another write of this computer's
            // (the library's thread noting a change file as a message goes):
            // the next, however often. Any other failure is the caller's.
            taken = entry.sequence;
        }
    }
}

std::vector<LogEntry> LogReader::read_new(SyncStore& store)
{
    std::vector<LogEntry> out;
    try {
        for (const auto& machine : store.machines(Numbered::Log)) {
            for (const auto n : store.sequences(Numbered::Log, machine)) {
                if (!read_.insert({machine, n}).second) {
                    continue;
                }
                std::string text;
                try {
                    text = store.read(Numbered::Log, machine, n);
                } catch (const StoreUnreadable&) {
                    read_.erase({machine, n});  // read at the next look
                    continue;
                }
                try {
                    auto read = read_log_entry(text);
                    if (read.library == library_ && read.entry.machine == machine && read.entry.sequence == n) {
                        out.push_back(std::move(read.entry));
                    }
                } catch (const std::exception&) {
                    // let be: the gate let in only whole entries, so this one was
                    // damaged here
                }
            }
        }
    } catch (const StoreUnreadable&) {
        // The rest at the next look, once the folder can be listed.
    }
    std::ranges::sort(out, log_before);
    return out;
}

bool log_before(const LogEntry& a, const LogEntry& b)
{
    return std::tie(a.order, a.time, a.machine, a.sequence) < std::tie(b.order, b.time, b.machine, b.sequence);
}

}  // namespace seventhslide::sync
