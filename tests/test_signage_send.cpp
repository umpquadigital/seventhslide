// A signage program sent from an editor to a signage machine on its network,
// over real connections: the machine takes it only from whom it may, fetches
// what it lacks (and nothing it has), goes on where a transfer was cut off,
// takes it while the sender's sync is paused, and plays it on its screens.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "output_host_test_helpers.hpp"
#include "signage_machine_test_helpers.hpp"
#include "test_qt_app.hpp"

#include "preview_resources.hpp"
#include "show_engine.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/editions_in.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/machine/player.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/signage/copy.hpp>
#include <seventhslide/signage/edition.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/signage/send.hpp>
#include <seventhslide/sync/media_pieces.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QBuffer>
#include <QCursor>
#include <QDateTime>
#include <QImage>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::link::Peer;
using seventhslide::link::SyncNode;
using seventhslide::crypto::SigningKey;
using seventhslide::signage::Edition;
using seventhslide::signage::Send;
using seventhslide::sync::Role;
using namespace seventhslide::test::link_fixture;
using namespace seventhslide::test::server_fixture;
using namespace seventhslide::test::signage_machine;

namespace {

/// What plays the machine's programs, as on its screens.
struct Screens {
    seventhslide::app::PreviewResources previews;
    seventhslide::audio::AudioEngine audio{seventhslide::audio::AudioEngine::Backend::Null};
    seventhslide::render::OutputWindowHost host{seventhslide::render::OutputWindowHost::Kind::Unattended};
    seventhslide::machine::Player player{previews, audio, host, {}};
};

/// The server's media folder of ``net``'s library.
std::filesystem::path media_of(OnNetwork& net)
{
    return seventhslide::library::media_root(net.host.root(net.uid()));
}

/// Put ``bytes`` at ``path`` under the server's media folder.
void put(OnNetwork& net, const std::string& path, const std::string& bytes)
{
    const auto file = media_of(net) / path;
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

/// A red picture, as a PNG.
std::string red_png()
{
    QImage image(64, 36, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes.toStdString();
}

/// ``made``, made on the server and shown on ``display`` of ``machine``: its
/// row and its first output's id.
std::pair<seventhslide::model::SignageProgram, std::string> program_of(OnNetwork& net, const std::string& machine,
                                                                       const seventhslide::model::SignageProgram& made,
                                                                       const QString& display)
{
    auto db = net.host.database(net.uid());
    seventhslide::db::SignageRepository repo(db);
    auto program = repo.create_program(made);
    const auto output = program.outputs.front().id;
    repo.save_machine_destination(machine, {{"id", "d1"},
                                            {"type", "display"},
                                            {"enabled", true},
                                            {"key", display.toStdString()},
                                            {"name", "Screen"},
                                            {"label", "Screen"}});
    repo.set_routes(program.id, machine, {{"d1", output}});
    return {*repo.get_program(program.id), output};
}

/// A program of one entry, ``entry``, as ``program_of`` makes it.
std::pair<seventhslide::model::SignageProgram, std::string> program_of(OnNetwork& net, const std::string& machine,
                                                                       const seventhslide::model::SignageEntry& entry,
                                                                       const QString& display)
{
    auto made = seventhslide::signage::new_program("Lobby", "UTC");
    made.entries = {entry};
    return program_of(net, machine, made, display);
}

/// A program of one entry, ``item_type`` of ``filename``, as ``program_of``
/// makes it.
std::pair<seventhslide::model::SignageProgram, std::string> program_of(OnNetwork& net, const std::string& machine,
                                                                       const std::string& item_type,
                                                                       const std::string& filename,
                                                                       const QString& display)
{
    const seventhslide::model::SignageEntry entry{.item_type = item_type,
                                                  .data = {{"filename", filename}, {"title", filename}},
                                                  .speed_ms = item_type == "image" ? 10000 : 0};
    return program_of(net, machine, entry, display);
}

/// The edition of ``program_id`` for ``machine`` the server would send.
std::shared_ptr<const Edition> edition_for(OnNetwork& net, std::int64_t program_id, const std::string& machine)
{
    auto db = net.host.database(net.uid());
    const auto content = seventhslide::signage::read_edition_content(db, program_id, machine);
    REQUIRE(content.has_value());
    const auto media = media_of(net);
    return std::make_shared<const Edition>(seventhslide::signage::make_edition(
        *content, net.uid(), machine, [&](const std::string& path) -> std::optional<seventhslide::db::MediaDigest> {
            const auto hashes = seventhslide::sync::hash_media_file(media / path);
            if (!hashes) {
                return std::nullopt;
            }
            return seventhslide::db::MediaDigest{path,
                                                 static_cast<std::int64_t>(std::filesystem::file_size(media / path)),
                                                 seventhslide::sync::media_root(*hashes), std::nullopt};
        }));
}

/// Send ``edition`` from ``node`` (the server's, unless another), and wait
/// for the machine to play it or say why not: why not, empty when it plays.
std::string send_and_wait(OnNetwork& net, const std::shared_ptr<const Edition>& edition, SyncNode* node = nullptr)
{
    std::optional<std::string> refused;
    (node != nullptr ? *node : net.host->node())
        .send(net.uid(), net.id(), edition->index.program, edition, [&](std::string why) { refused = std::move(why); });
    REQUIRE(seventhslide::test::wait_until([&] { return refused.has_value(); }, 20000));
    REQUIRE(refused->empty());
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            return (net.machine->playing() && net.machine->playing()->edition == edition->hash)
                   || !net.machine->problem().empty();
        },
        30000));
    return net.machine->problem();
}

/// A Send of ``edition`` (none: a Stop) to the machine, from ``sender``, made
/// at ``sent_at``.
Send send_of(OnNetwork& net, const Edition* edition, const std::string& sender,
             std::string sent_at = seventhslide::signage::send_time_now())
{
    Send send;
    send.uid = seventhslide::signage::new_send_uid();
    send.library = net.uid();
    send.machine = net.id();
    if (edition != nullptr) {
        send.program = edition->index.program;
        send.edition = edition->hash;
    }
    send.sent_at = std::move(sent_at);
    send.sender = sender;
    return send;
}

/// Offer ``send``, sealed with ``key``, over ``peer``, as a computer of the
/// library hands it on, with ``edition`` and every file of it.
void offer(Peer& peer, const std::string& uid, const Send& send, const SigningKey& key,
           std::shared_ptr<const Edition> edition)
{
    auto sent = std::make_shared<seventhslide::link::SentSend>();
    sent->send = seventhslide::signage::unseal_send(seventhslide::signage::seal_send(send, key));
    if (edition) {
        for (const auto& file : edition->index.files) {
            sent->files.insert(file.path);
        }
    }
    sent->edition = std::move(edition);
    peer.offer_send(uid, std::move(sent));
}

/// The connection from ``from``'s link to the machine, once made.
Peer* connection_to(seventhslide::link::Link& from, const std::string& uid, const std::string& machine)
{
    Peer* out = nullptr;
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            for (auto* peer : from.peers()) {
                if (peer->ready() && peer->machine_in(uid) == machine) {
                    out = peer;
                }
            }
            return out != nullptr;
        },
        20000));
    return out;
}


}  // namespace

TEST_CASE("A computer of the library sends a machine a program, and it plays it on its screens",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    Screens screens;
    OnNetwork net(&screens.player);
    const auto display = seventhslide::test::first_display_key(screens.host);
    put(net, "images/red.png", red_png());
    const auto made = program_of(net, net.id(), "image", "red.png", display);
    const auto& program = made.first;
    const auto output = made.second;

    const auto edition = edition_for(net, program.id, net.id());
    CHECK(send_and_wait(net, edition).empty());

    // It plays it, and says so: which program, which version, sent by whom.
    REQUIRE(net.machine->playing().has_value());
    CHECK(net.machine->playing()->program == program.uid);
    CHECK(net.machine->playing()->edition == edition->hash);
    CHECK(net.machine->playing()->name == "Lobby");
    // The Send it plays is the newest the library has for it.
    const auto newest = net.host->node().newest_send(net.uid(), net.id());
    REQUIRE(newest != nullptr);
    CHECK(net.machine->playing()->send == newest->send.send.uid);
    CHECK(net.machine->playing()->from == net.host->node().identity(net.uid()).machine);
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = net.host->node().found_machines(net.uid());
            if (!found.contains(net.id())) {
                return false;
            }
            const auto playing = found.at(net.id()).status.value("playing", nlohmann::json());
            return playing.is_object() && playing.value("edition", std::string()) == edition->hash;
        },
        20000));
    // On its screen: the picture, over the whole output.
    REQUIRE(screens.player.engine() != nullptr);
    CHECK(screens.player.engine()->anything_live());
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto* window = screens.host.window(QString::fromStdString(output));
            if (window == nullptr) {
                return false;
            }
            const auto image = window->snapshot();
            if (image.isNull()) {
                return false;
            }
            // The output's frame, 16:9, fitted in its window: its middle and
            // each of its corners.
            const QSize frame = QSize(16, 9).scaled(image.size(), Qt::KeepAspectRatio);
            const QRect in(QPoint((image.width() - frame.width()) / 2, (image.height() - frame.height()) / 2), frame);
            const QRect inset = in.adjusted(2, 2, -2, -2);
            return std::ranges::all_of(std::vector<QPoint>{inset.center(), inset.topLeft(), inset.topRight(),
                                                           inset.bottomLeft(), inset.bottomRight()},
                                       [&](const QPoint& at) {
                                           const auto px = image.pixel(at);
                                           return qRed(px) > 200 && qGreen(px) < 60 && qBlue(px) < 60;
                                       });
        },
        20000));
    // Nobody at the machine opens a window again: Esc and the system's close
    // leave it open.
    {
        auto* window = screens.host.window(QString::fromStdString(output));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(window->close());
        QTest::qWait(50);
        CHECK(screens.host.window(QString::fromStdString(output)) == window);
        CHECK(window->isVisible());
        CHECK_FALSE(screens.host.is_closed(QStringLiteral("d1")));
        // Nor is a pointer shown over it.
        CHECK(window->cursor().shape() == Qt::BlankCursor);
    }

    SECTION("started again, it plays what it played, laid out under its own version")
    {
        const auto folder = net.dir.path / "machine";
        CHECK(std::filesystem::is_regular_file(folder / "editions" / edition->hash / "index.json"));
        net.machine.reset();
        auto options = options_in(folder, &net.hardware);
        options.player = &screens.player;
        net.machine = std::make_unique<seventhslide::machine::Machine>(std::move(options));
        REQUIRE(seventhslide::test::wait_until(
            [&] {
                return (net.machine->playing() && net.machine->playing()->edition == edition->hash)
                       || !net.machine->problem().empty();
            },
            30000));
        CHECK(net.machine->problem().empty());
        CHECK(net.machine->playing()->name == "Lobby");
        REQUIRE(screens.player.engine() != nullptr);
        CHECK(screens.player.engine()->anything_live());
    }
    SECTION("an edit sends the part it is in alone, and no file the machine has")
    {
        auto db = net.host.database(net.uid());
        seventhslide::db::SignageRepository(db).rename_program(program.id, "Front lobby");
        const auto edited = edition_for(net, program.id, net.id());
        REQUIRE(edited->hash != edition->hash);
        // Each part it lacks, once; not the picture, which it had.
        std::set<std::string> lacked;
        for (const auto& part : edited->index.parts) {
            if (std::ranges::none_of(edition->index.parts,
                                     [&](const auto& had) { return had.sha256 == part.sha256; })) {
                lacked.insert(part.sha256);
            }
        }
        REQUIRE_FALSE(lacked.empty());
        REQUIRE(edited->index.files == edition->index.files);
        std::vector<std::string> came;
        QObject here;
        for (auto* peer : net.machine->node().link().peers()) {
            QObject::connect(peer, &Peer::edition_part, &here,
                             [&](const std::string&, const std::string&, const std::string& sha256) {
                                 came.push_back(sha256);
                             });
            QObject::connect(peer, &Peer::edition_file, &here, [&](const std::string&, const std::string&,
                                                                  const std::string& path) { came.push_back(path); });
        }
        CHECK(send_and_wait(net, edited).empty());
        CHECK(net.machine->playing()->name == "Front lobby");
        std::ranges::sort(came);
        CHECK(std::ranges::equal(came, lacked));
    }
    SECTION("while the sender's sync is paused, as in a service, it goes, with a file the machine lacks")
    {
        net.host->node().set_paused(true);
        QImage blue(64, 36, QImage::Format_RGB32);
        blue.fill(Qt::blue);
        REQUIRE(blue.save(QString::fromStdString((media_of(net) / "images/blue.png").string()), "PNG"));
        auto db = net.host.database(net.uid());
        seventhslide::db::SignageRepository repo(db);
        repo.rename_program(program.id, "During the service");
        repo.replace_entry_data(program.entries.front().id, {{"filename", "blue.png"}, {"title", "blue.png"}});
        CHECK(send_and_wait(net, edition_for(net, program.id, net.id())).empty());
        CHECK(net.machine->playing()->name == "During the service");
        REQUIRE(seventhslide::test::wait_until(
            [&] {
                auto* window = screens.host.window(QString::fromStdString(output));
                const auto image = window != nullptr ? window->snapshot() : QImage();
                if (image.isNull()) {
                    return false;
                }
                const auto px = image.pixel(image.width() / 2, image.height() / 2);
                return qBlue(px) > 200 && qRed(px) < 60 && qGreen(px) < 60;
            },
            20000));
    }
    SECTION("sent a Stop, it plays nothing")
    {
        std::optional<std::string> refused;
        net.host->node().send(net.uid(), net.id(), {}, nullptr, [&](std::string why) { refused = std::move(why); });
        REQUIRE(seventhslide::test::wait_until([&] { return refused.has_value(); }, 20000));
        CHECK(refused->empty());
        REQUIRE(seventhslide::test::wait_until([&] { return !net.machine->playing().has_value(); }, 20000));
        CHECK(screens.player.engine() == nullptr);
    }
}

TEST_CASE("A machine shows each step of what it plays on its screens: a song's lines, one after another",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    Screens screens;
    OnNetwork net(&screens.player);
    const auto display = seventhslide::test::first_display_key(screens.host);
    const seventhslide::model::SignageEntry song{
        .item_type = std::string(seventhslide::model::k_item_type_song),
        .data = {{"title", "Notices"},
                 {"lyrics", "---[Verse:1]---\nLine 1\n[---][---]\nLine 2\n[---][---]\nLine 3\n"},
                 {"verse_order", "v1"}},
        .speed_ms = 2000};
    const auto made = program_of(net, net.id(), song, display);
    CHECK(send_and_wait(net, edition_for(net, made.first.id, net.id())).empty());

    // What its window paints: the first line of the frame it shows.
    const auto shown = [&]() -> std::string {
        auto* window = screens.host.window(QString::fromStdString(made.second));
        const auto* presenter = window != nullptr ? window->presenter() : nullptr;
        const auto* frame = presenter != nullptr ? presenter->current_frame() : nullptr;
        if (frame == nullptr || !frame->text || frame->text->lines.empty()) {
            return {};
        }
        return seventhslide::model::plain_text(frame->text->lines.front().runs);
    };
    REQUIRE(seventhslide::test::wait_until([&] { return shown() == "Line 1"; }, 20000));
    // Each step painted as the song takes it; the last runs the song out,
    // and its turn begins again.
    CHECK(seventhslide::test::wait_until([&] { return shown() == "Line 2"; }, 20000));
    CHECK(seventhslide::test::wait_until([&] { return shown() == "Line 3"; }, 20000));
    CHECK(seventhslide::test::wait_until([&] { return shown() == "Line 1"; }, 20000));
}

TEST_CASE("A clock that follows a timer shows nothing on a machine, which has none", "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    Screens screens;
    OnNetwork net(&screens.player);
    const auto display = seventhslide::test::first_display_key(screens.host);
    auto program = seventhslide::signage::new_program("Lobby", "UTC");
    auto slide = seventhslide::freeform::make_document("Doors", {program.outputs.front().id});
    seventhslide::freeform::Object clock;
    clock.type = seventhslide::freeform::ObjectType::Clock;
    clock.w = 400;
    clock.h = 100;
    clock.clock_mode = seventhslide::canvas::ClockMode::Timer;
    clock.clock_timer = {.follows = seventhslide::canvas::ClockFollows::Library, .name = "Doors"};
    clock.font_family.clear();  // the tests ship no font, and a named one would keep it off
    slide.decks[0].slides[0].objects.push_back(clock);
    const seventhslide::model::SignageEntry entry{.item_type = "freeform",
                                                  .data = {{"title", "Doors"}, {"document", slide.to_json()}},
                                                  .speed_ms = 10000};
    program.entries = {entry};
    const auto made = program_of(net, net.id(), program, display);
    CHECK(send_and_wait(net, edition_for(net, made.first.id, net.id())).empty());

    const seventhslide::scene::SceneFrame* frame = nullptr;
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto* window = screens.host.window(QString::fromStdString(made.second));
            frame = window != nullptr ? window->presenter()->current_frame() : nullptr;
            return frame != nullptr && !frame->objects.empty();
        },
        20000));
    REQUIRE(frame->objects.front().object);
    CHECK_FALSE(seventhslide::render::clock_face(*frame->objects.front().object,
                                                 {.clock_timers = frame->clock_timers.get()}));
}

TEST_CASE("A song copied into a program plays on a machine with the program's theme its chip names",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    Screens screens;
    OnNetwork net(&screens.player);
    const auto display = seventhslide::test::first_display_key(screens.host);

    // The library's Main picks its Dusk; the program has a Dusk of its own.
    const seventhslide::model::OutputConfig library_main{
        .id = "main", .name = "Main",
        .bg_themes = {{"lib-dusk", "Dusk", {{"background_type", "color"}, {"background_color", "#ff0000"}}}}};
    auto made = seventhslide::signage::new_program("Lobby", "UTC");
    auto created = seventhslide::theme::create_theme(
        made.outputs.front(), seventhslide::theme::ThemeKind::Bg, "Dusk",
        {{"background_type", "color"}, {"background_color", "#303030"}});
    REQUIRE(created.ok);

    const seventhslide::model::Song song{
        .title = "Notices", .lyrics = "---[Verse:1]---\nLine 1\n",
        .verse_order = "TH1 v1",
        .theme_map = {
            {"active", "a1"},
            {"arrangements",
             nlohmann::json::array({{{"id", "a1"},
                                     {"name", "Default"},
                                     {"order", "TH1 v1"},
                                     {"chips", {{"TH1", {{"main", {{"song", {{"bg", "lib-dusk"}}}}}}}}}}})}}};
    auto copy = seventhslide::signage::copy_for_program(
        seventhslide::model::k_item_type_song, song.to_json(),
        {library_main}, made.outputs);
    REQUIRE(copy.data);
    const seventhslide::model::SignageEntry entry{
        .item_type = std::string(seventhslide::model::k_item_type_song),
        .data = std::move(*copy.data), .speed_ms = 60000};
    made.entries = {entry};
    const auto sent = program_of(net, net.id(), made, display);
    CHECK(send_and_wait(net, edition_for(net, sent.first.id, net.id())).empty());

    // What its window paints: the program's Dusk behind the song's line.
    const auto painted = [&]() -> std::string {
        auto* window = screens.host.window(QString::fromStdString(sent.second));
        const auto* presenter = window != nullptr ? window->presenter() : nullptr;
        const auto* frame = presenter != nullptr ? presenter->current_frame() : nullptr;
        if (frame == nullptr || !frame->text || frame->text->lines.empty()) {
            return {};
        }
        return frame->background.color;
    };
    CHECK(seventhslide::test::wait_until([&] { return painted() == "#303030"; }, 20000));
}

TEST_CASE("A signage machine takes only the newest Send, sealed by an editor of its library, for itself",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    put(net, "images/red.png", red_png());
    const auto made = program_of(net, net.id(), "image", "red.png", QStringLiteral("serial:1"));
    const auto& program = made.first;
    const auto mine = edition_for(net, program.id, net.id());
    const auto server = net.host->node().identity(net.uid()).machine;
    auto* from_server = connection_to(net.host->node().link(), net.uid(), net.id());
    const auto taken_nothing = [&] {
        seventhslide::test::run_events_for(1500);
        return !net.machine->playing().has_value() && !net.machine->node().editions()->taken(net.uid());
    };

    // Made for another machine: the sender's node will not write it.
    const auto elsewhere = edition_for(net, program.id, "hall");
    std::optional<std::string> refused;
    net.host->node().send(net.uid(), net.id(), program.uid, elsewhere, [&](std::string why) { refused = why; });
    REQUIRE(refused.has_value());
    CHECK_THAT(*refused, ContainsSubstring("not made for this signage machine"));

    // Handed on as for another machine, it is not taken.
    auto other = send_of(net, mine.get(), server);
    other.machine = "hall";
    offer(*from_server, net.uid(), other, net.host->identity().key, mine);
    CHECK(taken_nothing());

    // Sealed by a key that is not its sender's.
    offer(*from_server, net.uid(), send_of(net, mine.get(), net.church.me.machine), net.host->identity().key, mine);
    CHECK(taken_nothing());

    // Sealed by a viewer.
    Computer viewer{"viewer", "Viewer"};
    join_through(viewer, net.uid(), net.church.members().invite(Role::Viewer, k_expires, net.founded.admin),
                 net.host.key(), net.host->port());
    REQUIRE(settle_all({&net.church, &viewer}, net.host));
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto* lib = net.machine->node().library(net.uid());
            return lib != nullptr && seventhslide::sync::read_members(lib->store(), net.uid()).find("viewer") != nullptr;
        },
        20000));
    offer(*from_server, net.uid(), send_of(net, mine.get(), "viewer"), viewer.me.key, mine);
    CHECK(taken_nothing());

    // Sealed by an editor, and handed on by the server, which made none of it.
    const auto first = send_of(net, mine.get(), net.church.me.machine);
    offer(*from_server, net.uid(), first, net.church.me.key, mine);
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->send == first.uid; }, 30000));
    CHECK(net.machine->playing()->from == net.church.me.machine);

    // An older one, offered after: nothing changes.
    auto older = send_of(net, nullptr, net.church.me.machine, "2020-01-01T00:00:00.000Z");
    offer(*from_server, net.uid(), older, net.church.me.key, nullptr);
    seventhslide::test::run_events_for(1500);
    REQUIRE(net.machine->playing().has_value());
    CHECK(net.machine->playing()->send == first.uid);

    // One dated hours ahead of the machine's clock waits: no computer with a
    // wrong clock holds it to its Send.
    const QDateTime in_three_hours = QDateTime::currentDateTimeUtc().addSecs(3LL * 60 * 60);
    const auto ahead = send_of(net, nullptr, net.church.me.machine,
                               in_three_hours.toString(Qt::ISODateWithMs).toStdString());
    offer(*from_server, net.uid(), ahead, net.church.me.key, nullptr);
    seventhslide::test::run_events_for(1500);
    CHECK(net.machine->playing().has_value());
    CHECK(net.machine->node().editions()->progress(net.uid()).value("waits", std::string()) == ahead.sent_at);

    // A newer one now: a Stop.
    offer(*from_server, net.uid(), send_of(net, nullptr, net.church.me.machine), net.church.me.key, nullptr);
    REQUIRE(seventhslide::test::wait_until([&] { return !net.machine->playing().has_value(); }, 20000));
}

TEST_CASE("A Send made on a computer the machine never reaches comes to it through the server, and plays",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    put(net, "images/red.png", red_png());
    const auto made = program_of(net, net.id(), "image", "red.png", QStringLiteral("serial:1"));
    const auto edition = edition_for(net, made.first.id, net.id());
    REQUIRE(settle_all({&net.church}, net.host));

    // Kept in the church's library, as its own Send.
    const auto send = send_of(net, edition.get(), net.church.me.machine);
    seventhslide::db::SignageRepository(net.church.db)
        .add_send(seventhslide::signage::send_row(send, net.church.me.key, edition.get()));
    net.church.sync();
    REQUIRE(settle_all({&net.church}, net.host));

    // The server has it, and hands it on.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto newest = net.host->node().newest_send(net.uid(), net.id());
            return newest && newest->send.send.uid == send.uid;
        },
        20000));
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->send == send.uid; }, 30000));
    CHECK(net.machine->playing()->from == net.church.me.machine);
    // It was never connected to the church.
    CHECK(std::ranges::none_of(net.machine->node().link().peers(),
                               [&](const Peer* peer) { return peer->key() == net.church.key(); }));
}

TEST_CASE("A Send sealed by a computer the machine's list does not name yet is taken once it does",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    put(net, "images/red.png", red_png());
    const auto made = program_of(net, net.id(), "image", "red.png", QStringLiteral("serial:1"));
    const auto edition = edition_for(net, made.first.id, net.id());
    auto* from_server = connection_to(net.host->node().link(), net.uid(), net.id());
    Computer late{"late", "Late PC"};
    const auto send = send_of(net, edition.get(), "late");
    offer(*from_server, net.uid(), send, late.me.key, edition);
    seventhslide::test::run_events_for(150);
    CHECK_FALSE(net.machine->node().editions()->taken(net.uid()));
    CHECK_FALSE(net.machine->playing().has_value());

    join_through(late, net.uid(), net.church.members().invite(Role::Editor, k_expires, net.founded.admin),
                 net.host.key(), net.host->port());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->send == send.uid; }, 30000));
    CHECK(net.machine->playing()->from == "late");
}

TEST_CASE("What one computer has not got of an edition comes from another that offers it",
          "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    put(net, "images/red.png", red_png());
    const auto made = program_of(net, net.id(), "image", "red.png", QStringLiteral("serial:1"));
    const auto edition = edition_for(net, made.first.id, net.id());
    auto* from_server = connection_to(net.host->node().link(), net.uid(), net.id());
    net.church.link.connect_to("127.0.0.1", net.machine->port(), std::nullopt);
    auto* from_church = connection_to(net.church.link, net.uid(), net.id());

    // The server's copy of the picture is gone; the church has one.
    std::filesystem::remove(media_of(net) / "images/red.png");
    net.church.put_file("images/red.png", red_png());
    const auto send = send_of(net, edition.get(), net.church.me.machine);
    offer(*from_server, net.uid(), send, net.church.me.key, edition);
    const auto progress = [&] { return net.machine->node().editions()->progress(net.uid()); };
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto now = progress();
            return now.is_object() && now.value("parts", -1) == 0 && now.value("files", -1) == 1
                   && !now.value("source", true);
        },
        20000));
    CHECK_FALSE(net.machine->playing().has_value());

    offer(*from_church, net.uid(), send, net.church.me.key, edition);
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->send == send.uid; }, 30000));
    CHECK(progress().is_null());
}

TEST_CASE("A program's transfer cut off goes on from where it stopped", "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    // Three pieces' worth.
    std::string video(static_cast<std::size_t>(2 * seventhslide::sync::k_media_piece_bytes + 1000), '\0');
    std::mt19937 random(7);
    for (auto& c : video) {
        c = static_cast<char>(random());
    }
    put(net, "videos/long.mp4", video);
    const auto made = program_of(net, net.id(), "video", "long.mp4", QStringLiteral("serial:1"));
    const auto& program = made.first;
    const auto edition = edition_for(net, program.id, net.id());

    // The first piece written, the connection is cut.
    auto& link = net.machine->node().link();
    auto* first = connection_to(link, net.uid(), net.host->node().identity(net.uid()).machine);
    std::vector<std::int64_t> before;
    QObject::connect(first, &Peer::media_progress, first,
                     [&](const std::string&, const std::string&, std::int64_t bytes) {
                         if (before.empty()) {
                             before.push_back(bytes);
                             first->close("the network cable came out");
                         }
                     });
    std::vector<std::int64_t> after;
    QObject::connect(&link, &seventhslide::link::Link::peer_ready, &link, [&](Peer* peer) {
        QObject::connect(peer, &Peer::media_progress, peer,
                         [&](const std::string&, const std::string&, std::int64_t bytes) { after.push_back(bytes); });
    });
    std::optional<std::string> refused;
    net.host->node().send(net.uid(), net.id(), program.uid, edition, [&](std::string why) { refused = why; });
    REQUIRE(seventhslide::test::wait_until([&] { return !before.empty(); }, 20000));
    REQUIRE(refused.has_value());
    CHECK(refused->empty());
    CHECK(before.front() == seventhslide::sync::k_media_piece_bytes);

    // Connected again, the server offers it again, and the machine goes on
    // from the piece after the one it had.
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->edition == edition->hash; }, 60000));
    REQUIRE_FALSE(after.empty());
    CHECK(after.front() == 2 * seventhslide::sync::k_media_piece_bytes);
    CHECK(net.machine->playing().has_value());
}

TEST_CASE("A program's transfer goes on when the sender's sync pauses part way", "[signage][machine][send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    // Six pieces' worth: more than is on its way at once.
    std::string video(static_cast<std::size_t>(5 * seventhslide::sync::k_media_piece_bytes + 1000), '\0');
    std::mt19937 random(11);
    for (auto& c : video) {
        c = static_cast<char>(random());
    }
    put(net, "videos/long.mp4", video);
    const auto made = program_of(net, net.id(), "video", "long.mp4", QStringLiteral("serial:1"));
    const auto edition = edition_for(net, made.first.id, net.id());

    // The first piece written, the sender pauses, as for a service: the
    // connection halts at both ends, and the edition goes on all the same.
    auto& link = net.machine->node().link();
    auto* peer = connection_to(link, net.uid(), net.host->node().identity(net.uid()).machine);
    std::vector<std::int64_t> pieces;
    QObject::connect(peer, &Peer::media_progress, peer,
                     [&](const std::string&, const std::string&, std::int64_t bytes) {
                         pieces.push_back(bytes);
                         if (pieces.size() == 1) {
                             QMetaObject::invokeMethod(
                                 &link, [&] { net.host->node().set_paused(true); }, Qt::QueuedConnection);
                         }
                     });
    std::optional<std::string> refused;
    net.host->node().send(net.uid(), net.id(), made.first.uid, edition, [&](std::string why) { refused = why; });
    REQUIRE(seventhslide::test::wait_until([&] { return net.host->node().paused(); }, 20000));
    REQUIRE(refused.has_value());
    CHECK(refused->empty());
    // Halted there before the rest came.
    REQUIRE(seventhslide::test::wait_until([&] { return peer->paused_there(); }, 20000));
    CHECK(pieces.size() < 6);

    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->edition == edition->hash; }, 60000));
    CHECK(peer->paused_there());
    CHECK(pieces.size() == 6);
    CHECK(pieces.back() == static_cast<std::int64_t>(video.size()));
}

TEST_CASE("A machine plays a live source as the source set for it, or one named on any network as itself",
          "[signage][machine]")
{
    using seventhslide::machine::as_played_here;
    using seventhslide::model::LiveSource;
    const auto live = [](const LiveSource& source) {
        seventhslide::model::SignageEntry e{.item_type = std::string(seventhslide::model::k_item_type_live),
                                            .data = seventhslide::model::live_item_data(source)};
        e.data["stack_id"] = "main";
        return e;
    };
    const LiveSource camera{"device", "/dev/video0", {}};
    const LiveSource studio{"ndi", "STUDIO (Camera 1)", {}};
    const LiveSource deck{"decklink", "deck-0", {}};
    const std::map<std::string, nlohmann::json> sources{
        {seventhslide::model::live_source_key(camera),
         seventhslide::model::live_item_data({"decklink", "deck-1", {}})}};

    // Set here: that source, on its stack as before.
    const auto set = as_played_here(live(camera), sources);
    REQUIRE(set.has_value());
    CHECK(seventhslide::model::live_source_from_item_data(set->data).name == "deck-1");
    CHECK(set->data.value("stack_id", std::string()) == "main");
    // Named on the network: itself.
    const auto itself = as_played_here(live(studio), sources);
    REQUIRE(itself.has_value());
    CHECK(seventhslide::model::live_source_from_item_data(itself->data).name == "STUDIO (Camera 1)");
    // A device of another computer, set to nothing here: not ready.
    CHECK_FALSE(as_played_here(live(deck), sources).has_value());
    // Anything else as it is.
    const seventhslide::model::SignageEntry picture{.item_type = "image"};
    CHECK(as_played_here(picture, sources).has_value());
}
