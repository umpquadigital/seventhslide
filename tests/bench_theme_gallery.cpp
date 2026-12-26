// What a theme gallery costs to fill the first time it is opened: with its
// thumbnails never painted, and after a restart, when they are on the disk.
// Hidden from the default run, and meant to run alone:
//   ./seventhslide_tests_dev "[.bench][gallery]"
// Prints the times from opening the page; asserts nothing about them.

#include <catch2/catch_test_macros.hpp>

#include "operator_ui.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/render/output_window_host.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QTimer>

#include <filesystem>
#include <iostream>

namespace {

constexpr int k_themes = 36;

/// A photograph's worth of picture: 4K, with detail enough not to pack small.
void save_photo(const std::filesystem::path& file, int n)
{
    QImage img(3840, 2160, QImage::Format_RGB32);
    QPainter p(&img);
    QLinearGradient fill(0, 0, 3840, 2160);
    fill.setColorAt(0, QColor::fromHsv(n * 10 % 360, 200, 200));
    fill.setColorAt(1, QColor::fromHsv((n * 10 + 120) % 360, 200, 60));
    p.fillRect(img.rect(), fill);
    for (int i = 0; i < 4000; ++i) {
        p.fillRect((i * 977 + n * 31) % 3840, (i * 613 + n * 17) % 2160, 24, 24,
                   QColor::fromHsv((i * 7 + n) % 360, 120, 180, 90));
    }
    p.end();
    REQUIRE(img.save(QString::fromStdString(file.string()), "JPG", 90));
}

struct Filled {
    qint64 first = -1;
    qint64 all = -1;
    qsizetype asked = 0;
};

/// The cards' pictures shown under ``root``, by the visual tree: a card is no
/// QObject child of the page.
void thumbs_under(QQuickItem* root, QList<QQuickItem*>& out)
{
    for (QQuickItem* item : root->childItems()) {
        if (!item->isVisible()) {
            continue;
        }
        if (item->objectName() == QLatin1String("themeThumb")) {
            out.push_back(item);
        }
        thumbs_under(item, out);
    }
}

/// Open Main's ``kind`` page and wait for every picture it asks for.
Filled fill_gallery(seventhslide::test::OperatorUi& ui, const QString& kind)
{
    Filled out;
    QElapsedTimer timer;
    timer.start();
    QObject* dialog = ui.open_output(QStringLiteral("Main"), kind);
    const auto ready = [&] {
        qsizetype asked = 0;
        qsizetype loaded = 0;
        QList<QQuickItem*> thumbs;
        thumbs_under(qobject_cast<QQuickItem*>(dialog), thumbs);
        for (const auto* image : thumbs) {
            const auto source = image->property("source").toString();
            // The page shown before's cards may not be gone yet.
            if (!source.contains(QLatin1Char('/') + kind + QLatin1Char('/'))) {
                continue;
            }
            ++asked;
            loaded += image->property("status").toInt() == 1 ? 1 : 0;
        }
        if (loaded > 0 && out.first < 0) {
            out.first = timer.elapsed();
        }
        out.asked = asked;
        return asked > 0 && loaded == asked;
    };
    // An event loop as the app runs: qWaitFor sleeps between its looks, which
    // every picture prepared on this thread would wait out.
    QEventLoop loop;
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, [&] {
        if (ready() || timer.hasExpired(120000)) {
            loop.quit();
        }
    });
    look.start(2);
    loop.exec();
    REQUIRE(ready());
    out.all = timer.elapsed();
    return out;
}

void run(const std::filesystem::path& db, const char* name, bool warmed)
{
    seventhslide::render::OutputWindowHost host;
    host.set_live(false);
    seventhslide::app::SessionFacade facade;
    facade.set_output_host(&host);
    REQUIRE(facade.open_database(db));
    seventhslide::test::OperatorUi ui(facade);
    REQUIRE(ui.window() != nullptr);
    ui.window()->resize(1500, 950);
    ui.window()->show();
    facade.warm_galleries();  // as main() does
    if (warmed) {
        // As when the operator takes a moment to get to a gallery.
        const auto& themes = *facade.library_show().themes();
        REQUIRE(QTest::qWaitFor([&] { return !themes.warming(); }, 60000));
    }
    for (const auto* kind : {"bg", "song"}) {
        const auto t = fill_gallery(ui, QString::fromLatin1(kind));
        std::cout << "gallery " << name << ' ' << kind << ": " << t.asked << " thumbs, first "
                  << t.first << " ms, all " << t.all << " ms\n";
    }
}

}  // namespace

TEST_CASE("bench: theme gallery", "[.bench][gallery]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto db = dir.path / "library.db";
    {
        seventhslide::app::SessionFacade facade;
        REQUIRE(facade.open_database(db));
        auto& themes = *facade.library_show().themes();
        const auto pictures = facade.open_library().media_root() / "theme_backgrounds";
        std::filesystem::create_directories(pictures);
        for (int i = 0; i < k_themes; ++i) {
            const auto file = "photo" + std::to_string(i) + ".jpg";
            save_photo(pictures / file, i);
            QVariantMap bg{{QStringLiteral("background_type"), QStringLiteral("image")},
                           {QStringLiteral("background_image"),
                            QString::fromStdString("/static/theme_backgrounds/" + file)}};
            const auto name = QStringLiteral("Theme %1").arg(i);
            REQUIRE_FALSE(themes.create(QStringLiteral("Main"), QStringLiteral("bg"), name, bg)
                              .contains(QStringLiteral("error")));
            REQUIRE_FALSE(themes.create(QStringLiteral("Main"), QStringLiteral("song"), name)
                              .contains(QStringLiteral("error")));
        }
    }
    run(db, "never painted", false);
    run(db, "restarted, opened at once", false);
    run(db, "restarted, thumbs made ahead", true);
}
