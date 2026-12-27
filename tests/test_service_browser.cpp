#include <catch2/catch_test_macros.hpp>

#include "row_signals.hpp"
#include "service_browser.hpp"
#include "service_list_model.hpp"

#include <QDate>
#include <QSignalSpy>
#include <QLocale>
#include <QStringList>
#include <QTime>
#include <QVariantMap>

#include <string>
#include <vector>

using seventhslide::app::ServiceBrowser;
using seventhslide::app::ServiceListModel;
using seventhslide::model::Service;
using seventhslide::test::cell;
using seventhslide::test::role_values;

namespace {

Service service(std::int64_t id, const char* name, const char* at,
                std::vector<std::string> tags = {})
{
    return {.id = id, .name = name, .tags = std::move(tags), .service_at = at};
}

QStringList names(const ServiceBrowser& b)
{
    return role_values(b, ServiceBrowser::NameRole);
}

struct Fixture {
    ServiceListModel list;
    ServiceBrowser browser;

    Fixture()
    {
        list.set_services({
            service(1, "Vespers", "2026-03-07T17:30:00", {"Youth"}),
            service(2, "Divine Worship", "2026-03-07T11:00:00"),
            service(3, "Sabbath School", "2026-03-07T09:30:00"),
            service(4, "Baptism Sabbath", "2026-03-21T11:00:00", {"Baptism"}),
            service(5, "Song Service", "", {"youth"}),
            service(6, "Prayer Meeting", "2026-03-04T19:00:00"),
        });
        list.set_open_service_id(2);
        browser.setServices(&list);
    }
};

}  // namespace

TEST_CASE("Service browser lists services by date, with each one's day and time", "[app][services]")
{
    Fixture f;
    // Newest day first; within a day, by time; no date last.
    REQUIRE(names(f.browser) == QStringList{"Baptism Sabbath", "Sabbath School", "Divine Worship",
                                            "Vespers", "Prayer Meeting", "Song Service"});
    using R = ServiceBrowser;
    const auto& b = f.browser;
    CHECK(cell(b, 1, R::DateLabelRole).toString()
          == QLocale().toString(QDate(2026, 3, 7), QStringLiteral("ddd, MMM d, yyyy")));
    CHECK(cell(b, 5, R::DateLabelRole).toString().isEmpty());
    CHECK(cell(b, 5, R::TimeLabelRole).toString().isEmpty());

    CHECK(cell(b, 2, R::TimeLabelRole).toString() == QLocale().toString(QTime(11, 0), QLocale::ShortFormat));
    CHECK(cell(b, 2, R::IsOpenRole).toBool());
    CHECK_FALSE(cell(b, 1, R::IsOpenRole).toBool());
}

TEST_CASE("Service browser sorts by name or by date, either way", "[app][services]")
{
    Fixture f;
    // By name, A to Z, case aside.
    f.browser.setProperty("sortKey", QStringLiteral("name"));
    f.browser.setProperty("sortAscending", true);
    CHECK(names(f.browser) == QStringList{"Baptism Sabbath", "Divine Worship", "Prayer Meeting",
                                          "Sabbath School", "Song Service", "Vespers"});
    f.browser.setProperty("sortAscending", false);
    CHECK(names(f.browser) == QStringList{"Vespers", "Song Service", "Sabbath School",
                                          "Prayer Meeting", "Divine Worship", "Baptism Sabbath"});

    // Oldest day first, by time within it; no date still last.
    f.browser.setProperty("sortKey", QStringLiteral("date"));
    f.browser.setProperty("sortAscending", true);
    CHECK(names(f.browser) == QStringList{"Prayer Meeting", "Sabbath School", "Divine Worship",
                                          "Vespers", "Baptism Sabbath", "Song Service"});
    CHECK(f.browser.shownIds().front().toLongLong() == 6);

    // Anything else is by date.
    f.browser.setProperty("sortKey", QStringLiteral("size"));
    CHECK(names(f.browser) == QStringList{"Prayer Meeting", "Sabbath School", "Divine Worship",
                                          "Vespers", "Baptism Sabbath", "Song Service"});

    // Numbers by value; one name's services newest first, either way.
    f.list.set_services({
        service(1, "Week 10", "2026-03-14T11:00:00"),
        service(2, "Week 2", "2026-01-10T11:00:00"),
        service(3, "Communion", "2026-01-03T11:00:00"),
        service(4, "communion", "2026-02-07T11:00:00"),
    });
    f.browser.setProperty("sortKey", QStringLiteral("name"));
    CHECK(names(f.browser) == QStringList{"communion", "Communion", "Week 2", "Week 10"});
    CHECK(f.browser.shownIds().front().toLongLong() == 4);
    f.browser.setProperty("sortAscending", false);
    CHECK(names(f.browser) == QStringList{"Week 10", "Week 2", "communion", "Communion"});
}

TEST_CASE("Service browser changes rows in place while the order holds", "[app][services]")
{
    Fixture f;
    QSignalSpy resets(&f.browser, &QAbstractItemModel::modelReset);
    QSignalSpy updates(&f.browser, &QAbstractItemModel::dataChanged);
    auto services = f.list.services();
    services[1].name = "Divine Worship Hour";  // a rename keeps every place
    f.list.set_services(services);
    CHECK(resets.isEmpty());
    CHECK(updates.size() == 1);
    CHECK(names(f.browser).contains(QStringLiteral("Divine Worship Hour")));

    services[1].service_at = "2026-03-22T11:00:00";  // a new date moves it
    f.list.set_services(services);
    CHECK(resets.isEmpty());
    CHECK(names(f.browser).front() == QStringLiteral("Divine Worship Hour"));

    // A service gone is that row, and the view kept.
    QSignalSpy removed(&f.browser, &QAbstractItemModel::rowsRemoved);
    const auto shown = f.browser.rowCount();
    services.pop_back();
    f.list.set_services(services);
    CHECK(resets.isEmpty());
    CHECK(removed.size() == 1);
    CHECK(f.browser.rowCount() == shown - 1);
    f.browser.setProperty("search", QStringLiteral(" "));
    CHECK(resets.isEmpty());

    // How they are shown is another view: from the top.
    f.browser.setProperty("search", QStringLiteral("Divine"));
    CHECK(resets.size() == 1);
}

TEST_CASE("Service browser counts tags and narrows to those picked, or to a search", "[app][services]")
{
    Fixture f;
    // One entry per tag whatever its case, by name.
    const auto tags = f.browser.tags();
    REQUIRE(tags.size() == 2);
    CHECK(tags[0].toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Baptism"));
    CHECK(tags[1].toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Youth"));
    CHECK(tags[1].toMap().value(QStringLiteral("count")).toInt() == 2);

    f.browser.setProperty("filterTags", QStringList{QStringLiteral("YOUTH")});
    CHECK(f.browser.shownIds() == QVariantList{qint64(1), qint64(5)});
    // The counts stay those of the whole library.
    CHECK(f.browser.tags().size() == 2);

    f.browser.setProperty("filterTags", QStringList());
    f.browser.setProperty("search", QStringLiteral("sabbath"));
    CHECK(f.browser.shownIds() == QVariantList{qint64(4), qint64(3)});
    f.browser.setProperty("search", QStringLiteral("bapt"));  // a tag matches too
    CHECK(f.browser.shownIds() == QVariantList{qint64(4)});

    // It follows the list.
    f.list.set_services({service(9, "New", "2026-03-08T10:00:00")});
    f.browser.setProperty("search", QString());
    CHECK(f.browser.shownIds() == QVariantList{qint64(9)});
    CHECK(f.browser.tags().isEmpty());
}

TEST_CASE("Service browser's search takes a character beyond the basic plane into account", "[app][services]")
{
    // The first character of the name searched for is U+20BB7.
    Fixture f;
    f.list.set_services({service(1, "\U00020BB7野", ""), service(2, "中野", "")});
    f.browser.setProperty("search", QStringLiteral("\U00020BB7野"));
    CHECK(f.browser.shownIds() == QVariantList{qint64(1)});
}

TEST_CASE("Service browser lists the services a tag's count counted", "[app][services]")
{
    Fixture f;
    // Tags are told apart as core tells them apart: letters outside ASCII by
    // their case too.
    f.list.set_services({service(1, "One", "2026-03-07T11:00:00", {"Église"}),
                         service(2, "Two", "2026-03-07T12:00:00", {"église"})});
    REQUIRE(f.browser.tags().size() == 2);
    f.browser.setProperty("filterTags", QStringList{QStringLiteral("Église")});
    CHECK(f.browser.shownIds() == QVariantList{qint64(1)});
}

TEST_CASE("Service browser narrowed to several tags lists the services with every one",
          "[app][services]")
{
    Fixture f;
    f.list.set_services({service(1, "One", "2026-03-07T11:00:00", {"Youth", "Communion"}),
                         service(2, "Two", "2026-03-07T12:00:00", {"Youth"}),
                         service(3, "Three", "2026-03-07T13:00:00", {"communion"})});
    f.browser.setProperty("filterTags", QStringList{QStringLiteral("youth"), QStringLiteral("Communion")});
    CHECK(f.browser.shownIds() == QVariantList{qint64(1)});
    // With a search as well, both narrow.
    f.browser.setProperty("search", QStringLiteral("two"));
    CHECK(f.browser.shownIds().isEmpty());
    f.browser.setProperty("search", QString());
    f.browser.setProperty("filterTags", QStringList{QStringLiteral("Communion")});
    CHECK(f.browser.shownIds() == QVariantList{qint64(1), qint64(3)});
    // A tag no service has: none.
    f.browser.setProperty("filterTags", QStringList{QStringLiteral("Easter")});
    CHECK(f.browser.shownIds().isEmpty());
    f.browser.setProperty("filterTags", QStringList());
    CHECK(f.browser.rowCount() == 3);
}
