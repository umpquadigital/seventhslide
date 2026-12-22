// Finding the screen a display destination was on (device_catalog_internal.hpp),
// from screens described by hand: two monitors reporting one serial are two
// screens, each found again by where it is.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/render/destination.hpp>

#include "../src/render/device_catalog_internal.hpp"

#include <QHash>
#include <QString>
#include <QVector>

#include <vector>

using seventhslide::render::adopt_identity_keys;
using seventhslide::render::Destination;
using seventhslide::render::DestinationKind;
using seventhslide::render::follow_key_moves;
using seventhslide::render::identity_key;
using seventhslide::render::key_bounds;
using seventhslide::render::key_identity;
using seventhslide::render::KeyMove;
using seventhslide::render::match_screen_index;
using seventhslide::render::same_monitor;
using seventhslide::render::ScreenFacts;

namespace {

/// A screen with a serial: ``key`` as the catalog gives it now.
ScreenFacts serial_screen(const QString& key, const QString& serial, const QString& name,
                          const QString& bounds)
{
    return {.key = key,
            .identity = QStringLiteral("serial:") + serial,
            .model = QStringLiteral("Dell U2720Q"),
            .name = name,
            .bounds = bounds};
}

/// A screen with no serial, keyed by its model where it is.
ScreenFacts model_screen(const QString& model, const QString& name, const QString& bounds)
{
    return {.key = QStringLiteral("model:%1@%2").arg(model, bounds),
            .identity = {},
            .model = model,
            .name = name,
            .bounds = bounds};
}

/// A display destination as it was left: its key, the screen's name and bounds then.
Destination display(const QString& key, const QString& label = {}, const QString& bounds = {})
{
    Destination d;
    d.kind = DestinationKind::Display;
    d.target_key = key;
    d.label = label;
    d.bounds = bounds;
    return d;
}

const QString k_left = QStringLiteral("0,0,1920,1080");
const QString k_mid = QStringLiteral("1920,0,1920,1080");
const QString k_right = QStringLiteral("3840,0,1920,1080");

/// Twins reporting serial SN at left and right, a unique screen between them.
std::vector<ScreenFacts> twins()
{
    return {
        serial_screen(QStringLiteral("serial:SN@") + k_left, QStringLiteral("SN"),
                      QStringLiteral("DP-1"), k_left),
        serial_screen(QStringLiteral("serial:OTHER"), QStringLiteral("OTHER"),
                      QStringLiteral("DP-2"), k_mid),
        serial_screen(QStringLiteral("serial:SN@") + k_right, QStringLiteral("SN"),
                      QStringLiteral("DP-3"), k_right),
    };
}

}  // namespace

TEST_CASE("A screen's key is its identity, with where it is when another shares it",
          "[render][screens]")
{
    CHECK(identity_key(QStringLiteral("serial:SN"), k_left, false) == QStringLiteral("serial:SN"));
    CHECK(identity_key(QStringLiteral("serial:SN"), k_left, true)
          == QStringLiteral("serial:SN@0,0,1920,1080"));
    CHECK(identity_key(QStringLiteral("display:1234-ABCD"), k_mid, true)
          == QStringLiteral("display:1234-ABCD@1920,0,1920,1080"));
}

TEST_CASE("A key gives back its identity and bounds, and only an identity key has them",
          "[render][screens]")
{
    // Plain and qualified.
    CHECK(key_identity(QStringLiteral("serial:SN")) == QStringLiteral("serial:SN"));
    CHECK(key_bounds(QStringLiteral("serial:SN")).isEmpty());
    CHECK(key_identity(QStringLiteral("serial:SN@0,0,1920,1080")) == QStringLiteral("serial:SN"));
    CHECK(key_bounds(QStringLiteral("serial:SN@0,0,1920,1080")) == k_left);
    CHECK(key_identity(QStringLiteral("display:1234-ABCD")) == QStringLiteral("display:1234-ABCD"));
    CHECK(key_identity(QStringLiteral("display:1234-ABCD@1920,0,1920,1080"))
          == QStringLiteral("display:1234-ABCD"));
    CHECK(key_bounds(QStringLiteral("display:1234-ABCD@1920,0,1920,1080")) == k_mid);

    // A screen left of or above the primary.
    CHECK(key_identity(QStringLiteral("serial:SN@-1920,-200,1920,1080")) == QStringLiteral("serial:SN"));
    CHECK(key_bounds(QStringLiteral("serial:SN@-1920,-200,1920,1080"))
          == QStringLiteral("-1920,-200,1920,1080"));

    // An '@' in the serial is the serial's, unless four integers follow the last.
    CHECK(key_identity(QStringLiteral("serial:AB@CD")) == QStringLiteral("serial:AB@CD"));
    CHECK(key_bounds(QStringLiteral("serial:AB@CD")).isEmpty());
    CHECK(key_identity(QStringLiteral("serial:AB@CD@0,0,1920,1080")) == QStringLiteral("serial:AB@CD"));
    CHECK(key_bounds(QStringLiteral("serial:AB@CD@0,0,1920,1080")) == k_left);
    CHECK(key_identity(QStringLiteral("serial:AB@1,2,3")) == QStringLiteral("serial:AB@1,2,3"));

    // Other keys name no identity.
    for (const QString& key : {QStringLiteral("model:Dell U2720Q@0,0,1920,1080"),
                               QStringLiteral("name:HDMI-1@0,0,1920,1080"),
                               QStringLiteral("geom:0,0,1920,1080"), QString()}) {
        INFO(key.toStdString());
        CHECK(key_identity(key).isEmpty());
        CHECK(key_bounds(key).isEmpty());
    }
}

TEST_CASE("A screen with the destination's own key wins over every other clue",
          "[render][screens]")
{
    const auto screens = twins();
    // Name and bounds point at the left twin; the key names the right one.
    const auto d = display(QStringLiteral("serial:SN@") + k_right, QStringLiteral("DP-1"), k_left);
    CHECK(match_screen_index(d, screens) == 2);
    CHECK(match_screen_index(display(QStringLiteral("serial:OTHER"), QStringLiteral("DP-3"), k_right),
                             screens)
          == 1);
}

TEST_CASE("Two screens with one serial are each found by their own key", "[render][screens]")
{
    const auto screens = twins();
    CHECK(match_screen_index(display(QStringLiteral("serial:SN@") + k_left), screens) == 0);
    CHECK(match_screen_index(display(QStringLiteral("serial:SN@") + k_right), screens) == 2);
}

TEST_CASE("A key from before twins were told apart finds the twin where it was, or none",
          "[render][screens]")
{
    const auto screens = twins();
    const QString plain = QStringLiteral("serial:SN");
    CHECK(match_screen_index(display(plain, {}, k_left), screens) == 0);
    CHECK(match_screen_index(display(plain, {}, k_right), screens) == 2);
    // Neither twin's bounds: not the first twin, and not the other screen
    // there, though its bounds and name match.
    CHECK(match_screen_index(display(plain, QStringLiteral("DP-2"), k_mid), screens) == -1);
    CHECK(match_screen_index(display(plain, {}, QStringLiteral("0,0,800,600")), screens) == -1);
}

TEST_CASE("A plain key with no bounds takes the first of the twins", "[render][screens]")
{
    // As signage records are: a key alone.
    CHECK(match_screen_index(display(QStringLiteral("serial:SN")), twins()) == 0);
}

TEST_CASE("A twin's key finds the other twin only where it was", "[render][screens]")
{
    // The left twin unplugged: the one left is the only SN, its key plain.
    const QString key = QStringLiteral("serial:SN@") + k_left;
    std::vector<ScreenFacts> screens{
        serial_screen(QStringLiteral("serial:SN"), QStringLiteral("SN"), QStringLiteral("DP-3"), k_right),
        serial_screen(QStringLiteral("serial:OTHER"), QStringLiteral("OTHER"), QStringLiteral("DP-1"),
                      k_left),
    };
    // Not the right twin, and not the other screen now at the key's bounds.
    CHECK(match_screen_index(display(key, QStringLiteral("DP-1"), k_left), screens) == -1);

    // Moved to the key's bounds, it is the one.
    screens[0].bounds = k_left;
    screens[1].bounds = k_right;
    CHECK(match_screen_index(display(key, {}, k_right), screens) == 0);
}

TEST_CASE("A serial no longer connected is found by its name, then by its bounds",
          "[render][screens]")
{
    const auto screens = twins();
    CHECK(match_screen_index(display(QStringLiteral("serial:GONE"), QStringLiteral("DP-3"), k_left),
                             screens)
          == 2);
    CHECK(match_screen_index(display(QStringLiteral("serial:GONE@") + k_left, {}, k_mid), screens) == 1);
    CHECK(match_screen_index(display(QStringLiteral("display:GONE"), QStringLiteral("HDMI-9"), k_right),
                             screens)
          == 2);
    CHECK(match_screen_index(display(QStringLiteral("serial:GONE"), QStringLiteral("HDMI-9"),
                                     QStringLiteral("0,0,800,600")),
                             screens)
          == -1);
}

TEST_CASE("A name two screens share decides nothing; bounds do", "[render][screens]")
{
    // Wayland and some drivers give screens names that say nothing.
    std::vector<ScreenFacts> screens{
        model_screen(QStringLiteral("LG 27UL850"), QStringLiteral("0x40a0"), k_left),
        model_screen(QStringLiteral("BenQ GW2480"), QStringLiteral("0x40a0"), k_mid),
        model_screen(QStringLiteral("AOC 24B2"), QStringLiteral("HDMI-2"), k_right),
    };
    const QString gone = QStringLiteral("geom:0,0,640,480");
    CHECK(match_screen_index(display(gone, QStringLiteral("0x40a0"), k_mid), screens) == 1);
    CHECK(match_screen_index(display(gone, QStringLiteral("0x40a0")), screens) == -1);
    // A name only one screen has finds it before bounds.
    CHECK(match_screen_index(display(gone, QStringLiteral("HDMI-2"), k_left), screens) == 2);
}

TEST_CASE("A model key finds the one screen of that model without a serial, wherever it moved",
          "[render][screens]")
{
    const QString key = QStringLiteral("model:LG 27UL850@0,0,1920,1080");
    std::vector<ScreenFacts> screens{
        serial_screen(QStringLiteral("serial:OTHER"), QStringLiteral("OTHER"), QStringLiteral("DP-1"),
                      k_left),
        model_screen(QStringLiteral("LG 27UL850"), QStringLiteral("DP-2"), k_right),
    };
    // A screen with a serial is never taken for one of that model.
    screens[0].model = QStringLiteral("LG 27UL850");
    CHECK(match_screen_index(display(key, QStringLiteral("HDMI-9"), k_mid), screens) == 1);

    // Two of that model: the model says nothing, and later clues decide.
    screens.push_back(model_screen(QStringLiteral("LG 27UL850"), QStringLiteral("DP-3"), k_mid));
    CHECK(match_screen_index(display(key, QStringLiteral("HDMI-9"), k_mid), screens) == 2);
    CHECK(match_screen_index(display(key, QStringLiteral("DP-2"), k_mid), screens) == 1);
    CHECK(match_screen_index(display(key, QStringLiteral("HDMI-9"), QStringLiteral("0,0,800,600")),
                             screens)
          == -1);
}

TEST_CASE("Display destinations follow their screens' new keys in one pass", "[render][screens]")
{
    const QString a = QStringLiteral("serial:SN");
    const QString b = QStringLiteral("serial:SN@") + k_left;
    const auto with_id = [](Destination d, const char* id, bool enabled) {
        d.id = QString::fromLatin1(id);
        d.enabled = enabled;
        return d;
    };
    QVector<Destination> dests{
        with_id(display(a, {}, k_mid), "on", true),
        with_id(display(a, {}, k_mid), "off", false),
        with_id(display(b, {}, k_left), "other", true),
        with_id(display(QStringLiteral("serial:OTHER"), {}, k_right), "still", true),
    };
    Destination ndi;
    ndi.id = QStringLiteral("ndi");
    ndi.kind = DestinationKind::Ndi;
    ndi.target_key = a;
    dests.push_back(ndi);

    SECTION("Nothing moved")
    {
        const auto before = dests;
        CHECK_FALSE(follow_key_moves(dests, {}));
        CHECK_FALSE(follow_key_moves(dests, {{QStringLiteral("serial:NOPE"), {b, k_left}}}));
        for (qsizetype i = 0; i < dests.size(); ++i) {
            CHECK(dests[i].target_key == before[i].target_key);
            CHECK(dests[i].bounds == before[i].bounds);
        }
    }

    SECTION("Enabled and disabled alike take the new key and bounds")
    {
        const QString c = QStringLiteral("serial:SN@") + k_right;
        REQUIRE(follow_key_moves(dests, {{a, {c, k_right}}}));
        CHECK(dests[0].target_key == c);
        CHECK(dests[0].bounds == k_right);
        CHECK(dests[1].target_key == c);
        CHECK(dests[1].bounds == k_right);
        CHECK(dests[2].target_key == b);
        CHECK(dests[3].target_key == QStringLiteral("serial:OTHER"));
        // Not a screen: its name only looks like one.
        CHECK(dests[4].target_key == a);
        CHECK(dests[4].bounds.isEmpty());
    }

    SECTION("Two keys trading places trade cleanly")
    {
        REQUIRE(follow_key_moves(dests, {{a, {b, k_left}}, {b, {a, k_mid}}}));
        CHECK(dests[0].target_key == b);
        CHECK(dests[0].bounds == k_left);
        CHECK(dests[1].target_key == b);
        CHECK(dests[2].target_key == a);
        CHECK(dests[2].bounds == k_mid);
        CHECK(dests[4].target_key == a);
    }
}

TEST_CASE("A key saved before twins were told apart takes its twin's key as it loads",
          "[render][screens]")
{
    // As reported: two ASUS monitors with one serial, a Dell between them, and
    // the one destination saved with the serial alone.
    const QString sn = QStringLiteral("serial:96LMTF082985");
    const std::vector<ScreenFacts> screens{
        serial_screen(sn + QStringLiteral("@") + k_left, QStringLiteral("96LMTF082985"),
                      QStringLiteral("ASUS VH242H"), k_left),
        serial_screen(QStringLiteral("serial:KPY950BO1KFL"), QStringLiteral("KPY950BO1KFL"),
                      QStringLiteral("DELL E2311H"), k_mid),
        serial_screen(sn + QStringLiteral("@") + k_right, QStringLiteral("96LMTF082985"),
                      QStringLiteral("ASUS VH242H"), k_right),
    };
    QVector<Destination> dests{display(sn, QStringLiteral("ASUS VH242H"), k_left)};
    REQUIRE(adopt_identity_keys(dests, screens));
    CHECK(dests[0].target_key == sn + QStringLiteral("@") + k_left);
    CHECK(dests[0].bounds == k_left);
    // Its key is a screen's now: nothing more to take.
    CHECK_FALSE(adopt_identity_keys(dests, screens));
}

TEST_CASE("Only a key that finds a screen of its own serial is rewritten as it loads",
          "[render][screens]")
{
    QVector<Destination> dests{
        // Its monitor gone; another screen is where it was.
        display(QStringLiteral("serial:GONE"), {}, k_mid),
        // Twins present, neither where it was.
        display(QStringLiteral("serial:SN"), {}, QStringLiteral("0,0,800,600")),
        // A screen's own key.
        display(QStringLiteral("serial:OTHER"), {}, k_mid),
        // Not a serial key.
        display(QStringLiteral("model:LG 27UL850@0,0,1920,1080"), QStringLiteral("DP-1"), k_left),
    };
    Destination ndi;
    ndi.kind = DestinationKind::Ndi;
    ndi.target_key = QStringLiteral("serial:SN");
    dests.push_back(ndi);
    const auto before = dests;
    CHECK_FALSE(adopt_identity_keys(dests, twins()));
    for (qsizetype i = 0; i < dests.size(); ++i) {
        CHECK(dests[i].target_key == before[i].target_key);
    }
}

TEST_CASE("A screen whose key changes is the same monitor only if what names it is the same",
          "[render][screens]")
{
    CHECK(same_monitor(QStringLiteral("serial:SN"), QStringLiteral("serial:SN@") + k_left));
    CHECK(same_monitor(QStringLiteral("serial:SN@") + k_left, QStringLiteral("serial:SN@") + k_right));
    CHECK(same_monitor(QStringLiteral("model:LG 27UL850@") + k_left,
                       QStringLiteral("model:LG 27UL850@") + k_mid));
    CHECK(same_monitor(QStringLiteral("geom:") + k_left, QStringLiteral("geom:") + k_mid));
    // Another monitor on the same connector.
    CHECK_FALSE(same_monitor(QStringLiteral("serial:SN"), QStringLiteral("serial:OTHER")));
    CHECK_FALSE(same_monitor(QStringLiteral("model:LG 27UL850@") + k_left,
                             QStringLiteral("model:BenQ GW2480@") + k_left));
    CHECK_FALSE(same_monitor(QStringLiteral("serial:SN"), QStringLiteral("model:LG 27UL850@") + k_left));
}
