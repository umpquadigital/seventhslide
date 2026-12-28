#include "timer_fields.hpp"

#include <QCoreApplication>

#include <string_view>
#include <utility>

namespace seventhslide::app {

QVariantMap timer_to_fields(const model::Timer& timer)
{
    return {
        {QStringLiteral("uid"), QString::fromUtf8(timer.uid)},
        {QStringLiteral("name"), QString::fromUtf8(timer.name)},
        {QStringLiteral("kind"), QString::fromUtf8(model::to_string(timer.kind))},
        {QStringLiteral("lengthS"), timer.length_s},
        {QStringLiteral("limitS"), timer.limit_s},
        {QStringLiteral("timeOfDayS"), timer.time_of_day_s},
    };
}

model::Timer timer_from_fields(const QVariantMap& fields, model::Timer timer)
{
    const auto text = [&](const char* key, std::string_view otherwise) {
        return fields.value(QLatin1StringView(key), QString::fromUtf8(otherwise)).toString().toStdString();
    };
    const auto number = [&](const char* key, int otherwise) {
        bool ok = false;
        const int n = fields.value(QLatin1StringView(key)).toInt(&ok);
        return ok ? n : otherwise;
    };
    timer.uid = text("uid", timer.uid);
    timer.name = text("name", timer.name);
    timer.kind = model::timer_kind_from_string(text("kind", model::to_string(timer.kind)));
    timer.length_s = number("lengthS", timer.length_s);
    timer.limit_s = number("limitS", timer.limit_s);
    timer.time_of_day_s = number("timeOfDayS", timer.time_of_day_s);
    return model::normalized(std::move(timer));
}

QString timer_name_taken(const QString& name)
{
    return QCoreApplication::translate(
               "Timers", "Another timer here is already called “%1”. A clock finds its timer by "
                         "name, so each needs its own.")
        .arg(name);
}

}  // namespace seventhslide::app
