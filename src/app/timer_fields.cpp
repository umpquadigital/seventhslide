#include "timer_fields.hpp"

#include <QCoreApplication>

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

model::Timer timer_from_fields(const QVariantMap& fields)
{
    model::Timer timer;
    const auto said = [&](const char* key) { return fields.value(QLatin1StringView(key)).toString().toStdString(); };
    const auto number = [&](const char* key, int otherwise) {
        bool ok = false;
        const int n = fields.value(QLatin1StringView(key)).toInt(&ok);
        return ok ? n : otherwise;
    };
    timer.uid = said("uid");
    timer.name = said("name");
    timer.kind = model::timer_kind_from_string(said("kind"));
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
