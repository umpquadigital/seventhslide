// SeventhSlide's own updates: versions, GitHub's list of releases, which
// release is offered, the links that are trusted, release notes as plain
// text, and the signed checksums a download is held to.
// fixtures/updates/releases.json is a reply as GitHub writes it.

#include <catch2/catch_test_macros.hpp>

#include "signed_release.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/update/release_key.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/util/read_file.hpp>
#include <seventhslide/version.hpp>

#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace seventhslide::update;

namespace {

const Repository k_repo{"umpquadigital", "seventhslide"};

Version v(std::string_view text)
{
    const auto parsed = parse_version(text);
    REQUIRE(parsed);
    return *parsed;
}

std::vector<Release> fixture_releases()
{
    const auto text = seventhslide::util::read_file(std::filesystem::path(SEVENTHSLIDE_FIXTURES_DIR)
                                                    / "updates" / "releases.json");
    REQUIRE(text);
    auto releases = parse_releases(*text, k_repo);
    REQUIRE(releases);
    return *releases;
}

Release release(std::string_view version, bool beta = false)
{
    Release r;
    r.version = v(version);
    r.tag = "v" + std::string(version);
    r.beta = beta || r.version.is_beta();
    return r;
}

} // namespace

TEST_CASE("A version reads with or without its v, and with a label", "[update]")
{
    CHECK(v("1.3.0") == Version{1, 3, 0, {}});
    CHECK(v("v1.3.0") == Version{1, 3, 0, {}});
    CHECK(v("V0.0.12") == Version{0, 0, 12, {}});
    CHECK(v("v1.3.0-beta.2") == Version{1, 3, 0, {"beta", "2"}});
    CHECK(v("1.3.0-rc-1") == Version{1, 3, 0, {"rc-1"}});
    CHECK(v("1.3.0+build.7") == Version{1, 3, 0, {}});
    CHECK(v("1.3.0-beta.2+20261127") == Version{1, 3, 0, {"beta", "2"}});

    CHECK(v("v1.3.0-beta.2").text() == "1.3.0-beta.2");
    CHECK(v("v1.3.0").text() == "1.3.0");
    CHECK(v("1.3.0").is_beta() == false);
    CHECK(v("1.3.0-beta.1").is_beta());
}

TEST_CASE("The app's own version is one the updater reads", "[update]")
{
    const auto own = parse_version(seventhslide::version_string());
    REQUIRE(own);
    CHECK(own->text() == seventhslide::version_string());
}

TEST_CASE("Anything else is not a version", "[update]")
{
    for (const char* text : {"", "v", "1", "1.3", "1.3.0.1", "01.3.0", "1.03.0", "1.3.00",
                             "1.3.0-", "1.3.0-beta..1", "1.3.0-beta.01", "1.3.0-beta_1",
                             "1.3.0+", "1.3.0+a..b", " 1.3.0", "1.3.0 ", "nightly", "1.-3.0",
                             "1.3.x", "99999999999.0.0", "vv1.3.0"}) {
        INFO(text);
        CHECK_FALSE(parse_version(text));
    }
}

TEST_CASE("Versions are ordered as Semantic Versioning orders them", "[update]")
{
    // Each one before the next, from the example in the specification.
    const std::vector<Version> ordered = {
        v("1.0.0-alpha"),      v("1.0.0-alpha.1"), v("1.0.0-alpha.beta"), v("1.0.0-beta"),
        v("1.0.0-beta.2"),     v("1.0.0-beta.11"), v("1.0.0-rc.1"),       v("1.0.0"),
        v("1.0.1"),            v("1.2.0-beta.1"),  v("1.2.0"),            v("1.10.0"),
        v("2.0.0-beta.99999999999999999999"),      v("2.0.0"),
    };
    for (std::size_t i = 0; i + 1 < ordered.size(); ++i) {
        INFO(ordered[i].text() << " < " << ordered[i + 1].text());
        CHECK(ordered[i] < ordered[i + 1]);
        CHECK(ordered[i + 1] > ordered[i]);
        CHECK(ordered[i] != ordered[i + 1]);
    }
    CHECK((v("v1.3.0") <=> v("1.3.0+build.5")) == std::strong_ordering::equal);
}

TEST_CASE("GitHub's list of releases reads newest first, without drafts and stray tags",
          "[update]")
{
    const auto releases = fixture_releases();
    // The draft 1.5.0, the "nightly" tag, and 1.2.0, whose page is in
    // another repository, are left out.
    REQUIRE(releases.size() == 3);
    CHECK(releases[0].tag == "v1.4.0-beta.1");
    CHECK(releases[1].tag == "v1.3.1");
    CHECK(releases[2].tag == "v1.3.0");

    const Release& beta = releases[0];
    CHECK(beta.beta);
    CHECK(beta.version == v("1.4.0-beta.1"));
    CHECK(beta.title == "v1.4.0-beta.1");  // It has no title of its own.

    const Release& r = releases[1];
    CHECK_FALSE(r.beta);
    CHECK(r.title == "SeventhSlide 1.3.1");
    CHECK(r.page_url == "https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1");
    CHECK(r.published_at == "2026-11-20T18:00:00Z");
    CHECK(r.notes.starts_with("<!-- Release notes"));

    // The six files the release workflow makes, and the checksums' signature.
    // The file linked from another site, and the one whose upload did not
    // finish, are left out.
    REQUIRE(r.files.size() == 7);
    CHECK(r.file("SHA2-256SUMS.sig") != nullptr);
    const ReleaseFile* deb = r.file("seventhslide-ubuntu-24.04-amd64.deb");
    REQUIRE(deb != nullptr);
    CHECK(deb->url
          == "https://github.com/umpquadigital/seventhslide/releases/download/v1.3.1/"
             "seventhslide-ubuntu-24.04-amd64.deb");
    CHECK(deb->size == 91234567);
    CHECK(r.file("seventhslide-extra.zip") == nullptr);
    CHECK(r.file("SeventhSlide-Linux-arm64.deb") == nullptr);
    CHECK(r.file("seventhslide") == nullptr);
}

TEST_CASE("A reply that is not a list of releases is refused", "[update]")
{
    CHECK_FALSE(parse_releases("", k_repo));
    CHECK_FALSE(parse_releases("{\"message\": \"API rate limit exceeded\"}", k_repo));
    CHECK_FALSE(parse_releases("[{\"tag_name\": \"v1.0.0\"", k_repo));
    CHECK_FALSE(parse_releases("<html>Unicorn!</html>", k_repo));

    const auto empty = parse_releases("[]", k_repo);
    REQUIRE(empty);
    CHECK(empty->empty());
    const auto junk = parse_releases(R"([1, "two", null, {"tag_name": 3}])", k_repo);
    REQUIRE(junk);
    CHECK(junk->empty());
}

TEST_CASE("One release is read by its tag, as the list reads it", "[update]")
{
    const auto release = parse_release(R"({"tag_name": "v2.0.0", "body": "New",
        "html_url": "https://github.com/umpquadigital/seventhslide/releases/tag/v2.0.0"})",
                                       k_repo);
    REQUIRE(release);
    CHECK(release->version.text() == "2.0.0");
    CHECK(release->notes == "New");
    CHECK(release_page_url(k_repo, release->version) == release->page_url);
    for (const char* other : {"", "[]", R"({"message": "Not Found"})",
                              R"({"tag_name": "v2.0.0", "html_url": "https://example.com/"})",
                              R"({"tag_name": "v2.0.0", "draft": true,
                                  "html_url": "https://github.com/umpquadigital/seventhslide/releases/tag/v2.0.0"})"}) {
        INFO(other);
        CHECK_FALSE(parse_release(other, k_repo));
    }
}

TEST_CASE("A file must be named as its link names it", "[update]")
{
    const auto releases = parse_releases(R"([{
        "tag_name": "v2.0.0",
        "html_url": "https://github.com/UmpquaDigital/SeventhSlide/releases/tag/v2.0.0",
        "assets": [
            {"name": "SeventhSlide-macOS-arm64.dmg", "size": 10, "digest": "sha256:short",
             "browser_download_url": "https://github.com/umpquadigital/seventhslide/releases/download/v2.0.0/SeventhSlide-macOS-arm64.dmg"},
            {"name": "SeventhSlide-Windows-x64-Setup.exe", "size": -4,
             "digest": "sha256:ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789",
             "browser_download_url": "https://github.com/umpquadigital/seventhslide/releases/download/v2.0.0/SeventhSlide-Windows-x64-Setup.exe"},
            {"name": "seventhslide-fedora-x86_64.rpm", "size": 10,
             "browser_download_url": "https://github.com/umpquadigital/seventhslide/releases/download/v2.0.0/other.rpm"},
            {"name": "", "size": 10,
             "browser_download_url": "https://github.com/umpquadigital/seventhslide/releases/download/v2.0.0/"}
        ]}])",
                                         k_repo);
    REQUIRE(releases);
    REQUIRE(releases->size() == 1);
    const Release& r = releases->front();
    REQUIRE(r.files.size() == 2);
    CHECK(r.files[0].name == "SeventhSlide-macOS-arm64.dmg");
    CHECK(r.files[1].size == 0);
}

TEST_CASE("Only links under the repository's releases on github.com are trusted", "[update]")
{
    for (const char* url : {
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://github.com/umpquadigital/seventhslide/releases/download/v1.3.1/"
             "SeventhSlide-Windows-x64-Setup.exe",
             "https://github.com/UmpquaDigital/SeventhSlide/releases/tag/v1.4.0-beta.1",
             "https://github.com/umpquadigital/seventhslide/releases/latest",
         }) {
        INFO(url);
        CHECK(is_release_url(url, k_repo));
    }
    for (const char* url : {
             "",
             "http://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://github.com.evil.example/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://evil.example/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://user@github.com/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://github.com:8443/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "HTTPS://GITHUB.COM/umpquadigital/seventhslide/releases/tag/v1.3.1",
             "https://github.com/someone-else/seventhslide/releases/tag/v1.3.1",
             "https://github.com/umpquadigital/seventhslide-fork/releases/tag/v1.3.1",
             "https://github.com/umpquadigital/seventhslide/releases",
             "https://github.com/umpquadigital/seventhslide/releases/",
             "https://github.com/umpquadigital/seventhslide/archive/v1.3.1.zip",
             "https://github.com/umpquadigital/seventhslide/releases/../../other/releases/x",
             "https://github.com/umpquadigital/seventhslide/releases/tag/./v1",
             "https://github.com/umpquadigital/seventhslide/releases//tag",
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1?x=1",
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1#notes",
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1%2F..",
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1\\..",
             "https://github.com/umpquadigital/seventhslide/releases/tag/v1 3",
             "javascript:alert(1)//https://github.com/umpquadigital/seventhslide/releases/x",
         }) {
        INFO(url);
        CHECK_FALSE(is_release_url(url, k_repo));
    }
    CHECK_FALSE(is_release_url("https://github.com/umpquadigital/seventhslide/releases/latest",
                               Repository{}));
}

TEST_CASE("The stable channel offers final versions, the beta channel betas too", "[update]")
{
    const auto releases = fixture_releases();
    const Release* stable = newest_release(releases, Channel::stable);
    REQUIRE(stable != nullptr);
    CHECK(stable->tag == "v1.3.1");
    const Release* beta = newest_release(releases, Channel::beta);
    REQUIRE(beta != nullptr);
    CHECK(beta->tag == "v1.4.0-beta.1");

    // A release GitHub marks as a prerelease is a beta, whatever its tag.
    const std::vector<Release> marked = {release("2.0.0", true), release("1.9.0")};
    CHECK(newest_release(marked, Channel::stable)->tag == "v1.9.0");
    CHECK(newest_release(marked, Channel::beta)->tag == "v2.0.0");

    CHECK(newest_release({}, Channel::beta) == nullptr);
    CHECK(newest_release({release("2.0.0-beta.1")}, Channel::stable) == nullptr);

    CHECK(default_channel(v("1.3.0")) == Channel::stable);
    CHECK(default_channel(v("1.4.0-beta.1")) == Channel::beta);
}

TEST_CASE("A channel is kept by its name, written alone one way", "[update]")
{
    for (const Channel channel : {Channel::stable, Channel::beta}) {
        CHECK(parse_channel(channel_name(channel)) == channel);
    }
    CHECK(channel_name(Channel::stable) == "stable");
    CHECK(channel_name(Channel::beta) == "beta");
    for (const auto* other : {"", "Beta", "STABLE", " beta", "nightly"}) {
        INFO(other);
        CHECK_FALSE(parse_channel(other).has_value());
    }
}

TEST_CASE("Only a newer release is offered", "[update]")
{
    const auto releases = fixture_releases();
    const auto offered = [&](Channel channel, std::string_view running) {
        const Release* r = release_to_offer(releases, channel, v(running));
        return r == nullptr ? std::string{} : r->tag;
    };

    CHECK(offered(Channel::stable, "1.3.0") == "v1.3.1");
    CHECK(offered(Channel::stable, "1.3.1").empty());
    CHECK(offered(Channel::stable, "1.4.0").empty());
    CHECK(offered(Channel::beta, "1.3.1") == "v1.4.0-beta.1");
    CHECK(offered(Channel::beta, "1.4.0-beta.1").empty());
    CHECK(offered(Channel::beta, "1.4.0").empty());

    // A beta tester who moves to stable hears of nothing until a final
    // version passes the beta they have.
    CHECK(offered(Channel::stable, "1.4.0-beta.1").empty());
    CHECK(offered(Channel::stable, "1.3.1-beta.3") == "v1.3.1");
}

namespace {

using Kind = NotesBlock::Kind;

NotesBlock heading(std::string text)
{
    return {Kind::heading, std::move(text), {}, 0};
}

NotesBlock item(std::string text, int depth = 0, std::string marker = "\u2022")
{
    return {Kind::item, std::move(text), std::move(marker), depth};
}

NotesBlock paragraph(std::string text)
{
    return {Kind::paragraph, std::move(text), {}, 0};
}

std::vector<NotesBlock> blocks(std::string_view markdown)
{
    return notes_blocks(markdown, k_repo);
}

} // namespace

TEST_CASE("Release notes come apart into headings, list items and paragraphs", "[update]")
{
    const auto releases = fixture_releases();
    // GitHub's own notes: the repository's links shortened.
    CHECK(blocks(releases[1].notes)
          == std::vector<NotesBlock>{
              heading("What's Changed"),
              heading("Fixes"),
              item("Outputs: A window keeps its screen after sleep by @UmpquaRiver in #41"),
              item("Fix --server start on Fedora by @UmpquaRiver in #43"),
              paragraph("Full Changelog: v1.3.0...v1.3.1"),
          });

    CHECK(blocks("").empty());
    CHECK(blocks("\n\n  \n").empty());
    CHECK(blocks("###").empty());
    CHECK(blocks("# Title\n\n\n\nBody") == std::vector{heading("Title"), paragraph("Body")});
    CHECK(blocks("####### seven") == std::vector{paragraph("####### seven")});

    // Lines that follow one another are one paragraph, or one item.
    CHECK(blocks("One line\nand the next.\n\nAnother.")
          == std::vector{paragraph("One line and the next."), paragraph("Another.")});
    CHECK(blocks("- An item\n  wrapped\n- Two")
          == std::vector{item("An item wrapped"), item("Two")});
    CHECK(blocks("Intro:\n- one\n  * nested\n      * deeper\n+ three")
          == std::vector{paragraph("Intro:"), item("one"), item("nested", 1), item("deeper", 2),
                         item("three")});
    // However far each level is indented.
    CHECK(blocks("- one\n    - four in\n        - eight in\n    - four again\n- two")
          == std::vector{item("one"), item("four in", 1), item("eight in", 2), item("four again", 1),
                         item("two")});
    CHECK(blocks("1. First\n2) Second\n10. Tenth\n1.5 is not")
          == std::vector{item("First", 0, "1."), item("Second", 0, "2."),
                         item("Tenth 1.5 is not", 0, "10.")});
    CHECK(blocks("> Quoted\n> on.") == std::vector{paragraph("Quoted on.")});
    CHECK(blocks("Above\n\n---\n\nBelow") == std::vector{paragraph("Above"), paragraph("Below")});
    CHECK(blocks("Run:\n```bash\nsudo apt install ./**x**.deb\n  indented\n```\nDone")
          == std::vector<NotesBlock>{paragraph("Run:"),
                                     {Kind::code, "sudo apt install ./**x**.deb\n  indented", {}, 0},
                                     paragraph("Done")});
    CHECK(blocks("```\n```").empty());
    CHECK(blocks("~~~\nkept ``` inside\n~~~\nAfter")
          == std::vector<NotesBlock>{{Kind::code, "kept ``` inside", {}, 0}, paragraph("After")});
    // Headings underlined, as well as marked with #.
    CHECK(blocks("Big\n===\nSmall title\n---\nText")
          == std::vector{heading("Big"), heading("Small title"), paragraph("Text")});
    CHECK(blocks("Text\n\n---") == std::vector{paragraph("Text")});
}

TEST_CASE("Release notes keep no Markdown, and the repository's links read short", "[update]")
{
    const auto text = [](std::string_view markdown) {
        const auto b = blocks(markdown);
        return b.size() == 1 ? b.front().text : std::string("<") + std::to_string(b.size()) + " blocks>";
    };
    CHECK(text("See [the guide](https://example.com/guide) and ![a picture](x.png).")
          == "See the guide and .");
    CHECK(text("[**Bold** link](u)") == "Bold link");
    CHECK(text("Built [![CI](https://x/badge.svg)](https://x/actions) today") == "Built  today");
    CHECK(text("[a link](https://example.com/a_(b)) after") == "a link after");
    CHECK(text("An [unclosed link and a ] lone bracket") == "An [unclosed link and a ] lone bracket");
    CHECK(text("Visit <https://seventhslide.org>.") == "Visit https://seventhslide.org.");
    CHECK(text("A \\*star\\* and a file_name and 2 * 3") == "A *star* and a file_name and 2 * 3");
    CHECK(text("~~gone~~ and __under__") == "gone and under");
    CHECK(text("Before <!-- hidden\nacross lines --> after") == "Before  after");
    CHECK(text("Kept <!-- never closed") == "Kept");
    CHECK(text("<b>Not HTML</b>") == "<b>Not HTML</b>");

    CHECK(text("Fixed in https://github.com/umpquadigital/seventhslide/pull/41.") == "Fixed in #41.");
    CHECK(text("See https://github.com/UmpquaDigital/SeventhSlide/issues/7, and (https://github.com/umpquadigital/seventhslide/pull/8)")
          == "See #7, and (#8)");
    CHECK(text("<https://github.com/umpquadigital/seventhslide/compare/v1.3.0...v1.4.0-beta.1>")
          == "v1.3.0...v1.4.0-beta.1");
    // Anything else stays as it is.
    for (const char* url : {"https://github.com/someone/else/pull/41",
                            "https://github.com/umpquadigital/seventhslide/pull/41/files",
                            "https://github.com/umpquadigital/seventhslide/pull/abc",
                            "https://github.com/umpquadigital/seventhslide/compare/main",
                            "https://github.com/umpquadigital/seventhslide",
                            "https://github.com/"}) {
        INFO(url);
        CHECK(text(url) == url);
    }
}

TEST_CASE("A link's text in release notes is read as a line of its own, however deep", "[update]")
{
    const auto text = [](std::string_view markdown) {
        const auto b = blocks(markdown);
        return b.size() == 1 ? b.front().text : std::string("<") + std::to_string(b.size()) + " blocks>";
    };
    CHECK(text("[a [b [c](x) d](y) e](z) f") == "a b c d e f");
    CHECK(text("[see <https://a.b> and **c**](u) done") == "see https://a.b and c done");
    // Nothing in a link's text reaches past it.
    CHECK(text("[a <https://x](u)> b") == "a <https://x> b");
    CHECK(text("[a [b](c](u)) d") == "a [b](c) d");
    CHECK(text("[a \\](u) b") == "a \\ b");
    CHECK(text("![a [b](c)](u) d") == "d");

    std::string nested;
    for (int i = 0; i < 1000; ++i) {
        nested += "[";
    }
    nested += "deep";
    for (int i = 0; i < 1000; ++i) {
        nested += "](u)";
    }
    CHECK(text(nested) == "deep");
}

TEST_CASE("Each package is installed its own way", "[update]")
{
    CHECK(installer_for("SeventhSlide-Windows-x64-Setup.exe") == Installer::windows_setup);
    CHECK(installer_for("SeventhSlide-macOS-arm64.dmg") == Installer::disk_image);
    CHECK(installer_for("seventhslide-ubuntu-24.04-amd64.deb") == Installer::deb);
    CHECK(installer_for("seventhslide-fedora-x86_64.rpm") == Installer::rpm);
    CHECK(installer_for("SETUP.EXE") == Installer::windows_setup);
    CHECK(installer_for("SHA2-256SUMS") == Installer::none);
    CHECK(installer_for(".deb") == Installer::none);
    CHECK(installer_for("") == Installer::none);

    // Root checks its own copy of the package, never the user's file, which
    // could be swapped while the password is asked for.
    const std::string digest(64, 'a');
    CHECK(install_command(Installer::deb, "/home/me/.cache/SeventhSlide/updates/s.deb", digest)
          == std::vector<std::string>{"/usr/bin/pkexec", "/usr/libexec/seventhslide/install-update",
                                      "/home/me/.cache/SeventhSlide/updates/s.deb", digest, "deb"});
    CHECK(install_command(Installer::rpm, "/tmp/s.rpm", digest)
          == std::vector<std::string>{"/usr/bin/pkexec", "/usr/libexec/seventhslide/install-update",
                                      "/tmp/s.rpm", digest, "rpm"});
    // A relative path could read as an option.
    CHECK(install_command(Installer::deb, "-oAPT::x=1", digest).empty());
    CHECK(install_command(Installer::deb, "s.deb", digest).empty());
    // A digest that is not one.
    CHECK(install_command(Installer::deb, "/x/s.deb", std::string(64, 'A')).empty());
    CHECK(install_command(Installer::deb, "/x/s.deb", std::string(63, 'a')).empty());
    CHECK(install_command(Installer::deb, "/x/s.deb", "").empty());
    CHECK(install_command(Installer::windows_setup, "/x/Setup.exe", digest).empty());
    CHECK(install_command(Installer::disk_image, "/x/s.dmg", digest).empty());
    CHECK(install_command(Installer::none, "/x/s", digest).empty());
}

TEST_CASE("A release's checksums are taken only with the release key's signature for its version",
          "[update]")
{
    const seventhslide::test::TestReleaseKey release_key;
    const seventhslide::test::TestReleaseKey other_key;
    const std::string deb_digest(64, 'a');
    const std::string sums = deb_digest + "  seventhslide-ubuntu-24.04-amd64.deb\n"
                             + std::string(64, 'b') + "  SeventhSlide-macOS-arm64.dmg\n";
    const Version version = v("1.3.1");
    CHECK(release_signature_comment(version) == "SeventhSlide 1.3.1");
    CHECK(release_signature_comment(v("1.4.0-beta.1")) == "SeventhSlide 1.4.0-beta.1");

    // Signed as tools/sign_release.py signs.
    const std::string signature = release_key.sign(sums, "SeventhSlide 1.3.1");
    const auto checksums = signed_checksums(sums, signature, release_key.key(), version);
    REQUIRE(checksums);
    CHECK(checksums->at("seventhslide-ubuntu-24.04-amd64.deb") == deb_digest);
    CHECK(checksums->size() == 2);

    // One byte of the checksums changed.
    std::string altered = sums;
    altered[0] = 'c';
    CHECK_FALSE(signed_checksums(altered, signature, release_key.key(), version));
    // No signature, or not one.
    CHECK_FALSE(signed_checksums(sums, "", release_key.key(), version));
    CHECK_FALSE(signed_checksums(sums, "<html>Not Found</html>", release_key.key(), version));
    // Another key's.
    CHECK_FALSE(signed_checksums(sums, other_key.sign(sums, "SeventhSlide 1.3.1"),
                                 release_key.key(), version));
    // An older release's checksums, published again as a newer version.
    CHECK_FALSE(signed_checksums(sums, release_key.sign(sums, "SeventhSlide 1.3.0"),
                                 release_key.key(), version));
    // minisign's own comment, which names no version.
    CHECK_FALSE(signed_checksums(sums, release_key.sign(sums, "timestamp:1 file:SHA2-256SUMS"),
                                 release_key.key(), version));
}

TEST_CASE("The release key, once set, is a minisign public key", "[update]")
{
    // Empty until the owner makes it: a build without one does not check.
    if (k_release_key.empty()) {
        CHECK_FALSE(release_key());
    } else {
        CHECK(release_key());
    }
}

TEST_CASE("Checksums signed by tools/sign_release.py are taken with its key", "[update]")
{
#if defined(_WIN32)
    SKIP("releases are signed on Linux or macOS");
#else
    seventhslide::test::ensure_qt_application();
    const QString python = QStandardPaths::findExecutable(QStringLiteral("python3"));
    const QString openssl = QStandardPaths::findExecutable(QStringLiteral("openssl"));
    if (python.isEmpty() || openssl.isEmpty()) {
        SKIP("no python3 or openssl to sign with");
    }
    const seventhslide::test::TempDir tmp;
    const auto path = [&tmp](const char* name) {
        return QString::fromStdString((tmp.path / name).string());
    };
    const auto run = [](const QString& program, const QStringList& args, QByteArray* out = nullptr) {
        QProcess process;
        process.start(program, args);
        const bool done = process.waitForFinished(60000);
        if (out != nullptr) {
            *out = process.readAllStandardOutput();
        }
        return done && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    };
    // A throwaway key, where this openssl can make and use one (OpenSSL 3).
    {
        std::ofstream{tmp.path / "probe"} << "x";
    }
    if (!run(openssl, {QStringLiteral("genpkey"), QStringLiteral("-algorithm"),
                       QStringLiteral("ed25519"), QStringLiteral("-out"), path("key.pem")})
        || !run(openssl, {QStringLiteral("pkeyutl"), QStringLiteral("-sign"), QStringLiteral("-rawin"),
                          QStringLiteral("-inkey"), path("key.pem"), QStringLiteral("-in"),
                          path("probe"), QStringLiteral("-out"), path("probe.sig")})) {
        SKIP("this openssl cannot sign with an Ed25519 key");
    }
    const QString script = QString::fromStdString(
        (std::filesystem::path(SEVENTHSLIDE_FIXTURES_DIR) / ".." / "tools" / "sign_release.py")
            .string());
    QByteArray shown;
    REQUIRE(run(python, {script, QStringLiteral("public-key"), path("key.pem")}, &shown));
    const QList<QByteArray> lines = shown.split('\n');
    REQUIRE(lines.size() > 1);
    const auto key = seventhslide::crypto::MinisignKey::from_base64(lines[1].toStdString());
    REQUIRE(key);

    const std::string sums = std::string(64, 'a') + "  seventhslide-ubuntu-24.04-amd64.deb\n";
    {
        std::ofstream{tmp.path / "SHA2-256SUMS", std::ios::binary} << sums;
    }
    REQUIRE(run(python, {script, QStringLiteral("sign-file"), path("key.pem"),
                         QStringLiteral("1.3.1"), path("SHA2-256SUMS")}));
    const auto signature = seventhslide::util::read_file(tmp.path / "SHA2-256SUMS.sig");
    REQUIRE(signature);
    const auto checksums = signed_checksums(sums, *signature, *key, v("1.3.1"));
    REQUIRE(checksums);
    CHECK(checksums->at("seventhslide-ubuntu-24.04-amd64.deb") == std::string(64, 'a'));
    CHECK_FALSE(signed_checksums(sums, *signature, *key, v("1.3.2")));
#endif
}
