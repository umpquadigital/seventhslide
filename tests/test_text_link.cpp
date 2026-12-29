// The words a text box is linked to: feeds and text files read, and the lines
// a box shows of them.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/text_link.hpp>
#include <seventhslide/parse/feed.hpp>

#include <stdexcept>
#include <string>
#include <vector>

namespace cv = seventhslide::canvas;
using seventhslide::parse::FeedItem;
using seventhslide::parse::parse_feed;
using Items = std::vector<FeedItem>;
using Lines = std::vector<std::string>;

TEST_CASE("RSS and Atom feeds are read as plain text", "[parse][feed]")
{
    const Items expected{{"Soup & bread", "Friday at 6"}, {"Choir", ""}};

    CHECK(parse_feed(R"(<?xml version="1.0"?>
<rss version="2.0" xmlns:dc="http://purl.org/dc/elements/1.1/"
 xmlns:media="http://search.yahoo.com/mrss/"><channel><title>Church</title>
<item><title>Soup &amp;amp; bread</title><dc:date>2026</dc:date>
<media:description>Photo: a bowl</media:description><description><![CDATA[<p>Friday</p><p>at&nbsp;<b>6</b></p><img src="a.png">]]></description></item>
<item><title> <![CDATA[Choir]]> </title></item></channel></rss>)",
                     10)
          == expected);
    CHECK(parse_feed("<rss><channel><item><title>God&amp;rsquo;s&amp;nbsp;house &amp;eacute; &amp;</title>"
                     "</item></channel></rss>",
                     1)
          == Items{{"God\u2019s house &eacute; &", ""}});
    CHECK(parse_feed(R"(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
<channel><title>Church</title></channel>
<item><title>Soup &amp; bread</title><description>Friday
 at 6</description></item><item><title>Choir</title></item></rdf:RDF>)",
                     10)
          == expected);
    CHECK(parse_feed(R"(<feed xmlns="http://www.w3.org/2005/Atom"><title>Church</title>
<entry><title type="html">Soup &amp;amp; bread</title><summary>Friday at 6</summary>
<content>All of it</content></entry>
<entry><title>Choir</title></entry></feed>)",
                     10)
          == expected);
}

TEST_CASE("A feed's items are cut to size, and one with no title has its description", "[parse][feed]")
{
    const std::string many(600, 'x');
    const auto feed = "<rss><channel><item><description>" + many
                      + "</description></item><item><title> </title></item><item><title>Two</title></item>"
                        "<item><title>Three</title></item></channel></rss>";
    CHECK(parse_feed(feed, 2) == Items{{many.substr(0, 500), ""}, {"Two", ""}});
    // An older feed, in the encoding of Windows.
    CHECK(parse_feed("<rss><channel><item><title>Caf\xE9 1 &lt; 2</title></item></channel></rss>", 1)
          == Items{{"Caf\u00E9 1 < 2", ""}});
    CHECK(parse_feed("<rss><channel/></rss>", 5).empty());
    CHECK_THROWS_AS(parse_feed("<html><body>Not found</body></html>", 5), std::runtime_error);
    CHECK_THROWS_AS(parse_feed("<rss><channel><item><title>a < b</title>", 5), std::runtime_error);
    CHECK_THROWS_AS(parse_feed("", 5), std::runtime_error);
}

TEST_CASE("A linked box shows a file's lines, or as many of a feed's items as it asks for", "[canvas][text-link]")
{
    const auto file = cv::text_file_items("\xEF\xBB\xBFOne\r\n\r\nTwo\tmore\r\n\r\n");
    CHECK(file == Items{{"One", ""}, {"", ""}, {"Two more", ""}});

    const cv::LinkedWords read{
        {{cv::LinkSource::File, "/a.txt"}, file},
        {{cv::LinkSource::Feed, "http://a"}, {{"A", "about A"}, {"B", ""}, {"C", "about C"}}}};
    cv::TextLink link{.source = cv::LinkSource::File, .file = "/a.txt", .url = "http://a", .items = 1};
    CHECK(cv::linked_lines(link, read) == Lines{"One", "", "Two more"});
    link.source = cv::LinkSource::Feed;
    CHECK(cv::linked_lines(link, read) == Lines{"A"});
    link.items = 10;
    link.descriptions = true;
    CHECK(cv::linked_lines(link, read) == Lines{"A", "about A", "B", "C", "about C"});
    link.url = "http://b";
    CHECK(cv::linked_lines(link, read).empty());

    // No more than a box is filled with, a character never cut in two.
    link.source = cv::LinkSource::File;
    std::string wide;
    for (std::size_t i = 0; i < cv::k_most_linked_text; ++i) {
        wide += "\u00E9";
    }
    const auto cut = cv::linked_lines(link, {{link.key(), {{"x", ""}, {wide, ""}, {"y", ""}}}});
    REQUIRE(cut.size() == 2);
    CHECK(cut[1].size() == cv::k_most_linked_text - 2);
}
