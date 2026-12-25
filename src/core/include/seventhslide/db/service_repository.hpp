#pragma once

// Services (tagged) and their items, each a copy of what it plays, and the
// tags in use.
// Seam: Qt SQL via Database; domain types from model::*.

#include "seventhslide/db/database.hpp"
#include "seventhslide/model/content.hpp"

#include <QDateTime>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// ``service_at``, as a service is held at (``model::Service::service_at``),
/// in local time; invalid for no date.
[[nodiscard]] QDateTime service_date(std::string_view service_at);

/// ``text`` as a service is held at (local ``yyyy-MM-ddTHH:mm:ss``), read as
/// that, as ISO 8601 (one with a time zone becomes this computer's local
/// time) or as ``yyyy-MM-dd HH:mm:ss``, spaces round it aside: "" for none,
/// nullopt when it is no date and time.
[[nodiscard]] std::optional<std::string> service_at_from_text(std::string_view text);

/// A tag and how many services carry it.
struct TagCount {
    std::string name;
    int count = 0;

    [[nodiscard]] bool operator==(const TagCount&) const = default;
};

/// The tags ``services`` use, in name order (``name_collator``), each once in
/// the first spelling met: tags that differ only in the case of ASCII letters
/// are one.
[[nodiscard]] std::vector<TagCount> service_tag_counts(const std::vector<model::Service>& services);

class ServiceRepository {
public:
    explicit ServiceRepository(Database& db) : db_(db) {}

    // --- Services ---
    /// A new, empty service dated now.
    [[nodiscard]] std::int64_t create_service(std::string_view name);
    /// A copy of service ``id`` called ``name``, dated now: its tags, theme
    /// picks, audio fades and timers, and each item in order, its actions
    /// playing the copy's own rows. None when there is no such service.
    [[nodiscard]] std::optional<std::int64_t> duplicate_service(std::int64_t id,
                                                                std::string_view name);
    void rename_service(std::int64_t id, std::string_view name);
    void set_service_theme_map(std::int64_t id, const nlohmann::json& theme_map);
    /// The audio fades service ``id`` sets for its audio, by output id (only
    /// the fields ``fades`` sets on each, ``model::set_service_audio_fades``);
    /// an empty object sets none, leaving each output's own.
    void set_service_audio_fades(std::int64_t id, const nlohmann::json& fades);
    /// ``iso`` is local ``yyyy-MM-ddTHH:mm:ss``; empty for no date. Throws if
    /// unparseable.
    void set_service_at(std::int64_t id, std::string_view iso);
    /// Replace the service's tags (normalize_service_tags).
    void set_service_tags(std::int64_t id, const std::vector<std::string>& tags);
    /// Its items and its own timers go with it (their foreign keys cascade).
    bool delete_service(std::int64_t id);
    [[nodiscard]] std::optional<model::Service> get_service(std::int64_t id);
    /// Newest first by date, then the services with no date.
    [[nodiscard]] std::vector<model::Service> list_services();

    // --- Items ---
    /// Add an item of ``item_type`` (a song's copy, a Bible passage, a
    /// divider, ...), ``data`` stored as given: a copy of its own, tied to
    /// nothing in the library. ``at_index`` nullopt appends.
    [[nodiscard]] std::int64_t add_item(std::int64_t service_id,
                                        std::string_view item_type,
                                        const nlohmann::json& data,
                                        std::optional<int> at_index = std::nullopt);

    /// Remove these items of one service, and from the rows that stay the
    /// actions that play them. False, with nothing changed, when one is not
    /// there.
    bool remove_items(const std::vector<std::int64_t>& item_ids);
    bool remove_item(std::int64_t item_id) { return remove_items({item_id}); }
    /// Put the service's items in the order of ``ordered_item_ids``, which
    /// lists every one. Only the items that move get new numbers
    /// (``list_order.hpp``).
    void reorder_items(std::int64_t service_id, const std::vector<std::int64_t>& ordered_item_ids);

    /// Replace the entire ``data`` JSON (no merge). Caller owns merge/reset logic.
    void replace_item_data(std::int64_t item_id, const nlohmann::json& data);

    [[nodiscard]] std::optional<model::ServiceItem> get_item(std::int64_t item_id);
    /// In order; items with the same number by uid, so every computer that
    /// has the service lists them alike.
    [[nodiscard]] std::vector<model::ServiceItem> list_items(std::int64_t service_id);
    /// The first ``count`` items of a kind ``wanted`` takes, in order (fewer
    /// when there are no more): no other item is read whole.
    [[nodiscard]] std::vector<model::ServiceItem> first_items(
        std::int64_t service_id, std::size_t count, const std::function<bool(model::ContentKind)>& wanted);
    /// How many items the service holds, as the operator's list numbers
    /// them: its dividers are headings, not items, and do not count.
    [[nodiscard]] int item_count(std::int64_t service_id);

private:
    Database& db_;
};

}  // namespace seventhslide::db
