#pragma once

// QVariant <-> nlohmann::json, and a JSON object's fields by their QML names.

#include <nlohmann/json.hpp>

#include <QVariant>

#include <span>
#include <string_view>

namespace seventhslide::app {

/// Recursive QVariant -> JSON. QML hands JS objects and arrays over as wrapper
/// types (QJSValue and friends), so anything convertible to a map or a list is
/// walked as one; whatever is left degrades to its string form.
[[nodiscard]] nlohmann::json to_json(const QVariant& value);

/// Recursive JSON -> QVariant (objects become QVariantMap, arrays QVariantList).
[[nodiscard]] QVariant to_qvariant(const nlohmann::json& value);

/// A field QML reads and writes as ``qml``, stored in the JSON object under ``key``.
struct QmlField {
    const char* qml;
    std::string_view key;
};

/// ``fields`` of ``object`` as a QML map. The model's own JSON stays the one
/// description of its fields; QML only sees them under its names.
[[nodiscard]] QVariantMap to_qml_fields(const nlohmann::json& object,
                                        std::span<const QmlField> fields);

/// Overwrite the ``fields`` of ``object`` that ``patch`` names, so the model's
/// ``from_json`` reads and normalises them. Fields it leaves out keep their value.
void apply_qml_fields(nlohmann::json& object,
                      const QVariantMap& patch,
                      std::span<const QmlField> fields);

} // namespace seventhslide::app
