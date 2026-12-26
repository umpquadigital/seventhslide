#pragma once

// Ids and list positions crossing to and from QML, where -1 means none, and
// lists of strings between the core, whose text is UTF-8, and Qt.

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtTypes>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::app {

/// A record id handed over from QML, which passes -1 (any negative) for none.
[[nodiscard]] constexpr std::optional<std::int64_t> optional_id(qint64 id) noexcept
{
    return id < 0 ? std::nullopt : std::optional<std::int64_t>(id);
}

/// A list position handed over from QML, which passes -1 (any negative) for
/// none, meaning the end of the list.
[[nodiscard]] constexpr std::optional<int> optional_index(int index) noexcept
{
    return index < 0 ? std::nullopt : std::optional<int>(index);
}

/// A record id for QML: -1 for none.
[[nodiscard]] constexpr qint64 qml_id(std::optional<std::int64_t> id) noexcept
{
    return id ? static_cast<qint64>(*id) : qint64(-1);
}

/// Any list of strings handed over from QML (object ids, stack ids, tags,
/// file names), in order. Nothing is dropped: an empty one stays for the
/// callee to refuse.
[[nodiscard]] inline std::vector<std::string> ids_from_list(const QStringList& ids)
{
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(ids.size()));
    for (const auto& id : ids) {
        out.push_back(id.toStdString());
    }
    return out;
}

/// The other way: a range of strings (``std::string`` or
/// ``std::string_view``) as Qt holds them, in order.
template <class Range>
[[nodiscard]] QStringList to_qt_list(const Range& strings)
{
    QStringList out;
    for (const auto& s : strings) {
        out.push_back(QString::fromUtf8(std::string_view(s)));
    }
    return out;
}

/// Record ids handed over from QML, in order; null when any entry is not a
/// non-negative integer.
[[nodiscard]] inline std::optional<std::vector<std::int64_t>> parse_id_list(const QVariantList& raw)
{
    std::vector<std::int64_t> ids;
    ids.reserve(static_cast<std::size_t>(raw.size()));
    for (const auto& v : raw) {
        bool ok = false;
        const auto id = v.toLongLong(&ok);
        if (!ok || id < 0) {
            return std::nullopt;
        }
        ids.push_back(id);
    }
    return ids;
}

}  // namespace seventhslide::app
