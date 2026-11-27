#include <th/core/json.hpp>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <string>

using namespace th;

TEST_CASE("json round trips objects, arrays and escapes", "[core]")
{
    json::Value doc = json::Value::object();
    doc.set("name", "Tower \"Heart\"");
    doc.set("version", 3);
    doc.set("ratio", 0.5);
    doc.set("enabled", true);
    json::Value list = json::Value::array();
    list.push("a");
    list.push(2);
    list.push(nullptr);
    doc.set("items", std::move(list));

    const std::string text = json::stringify(doc);
    Result<json::Value> parsed = json::parse(text);
    REQUIRE(parsed);
    CHECK(parsed->get("name").asString() == "Tower \"Heart\"");
    CHECK(parsed->get("version").asInt() == 3);
    CHECK(parsed->get("ratio").asNumber() == 0.5);
    CHECK(parsed->get("enabled").asBool());
    REQUIRE(parsed->get("items").size() == 3);
    CHECK(parsed->get("items").asArray()[0].asString() == "a");
    CHECK(parsed->get("items").asArray()[2].isNull());
    CHECK(parsed->get("missing").isNull());
}

TEST_CASE("json rejects malformed text", "[core]")
{
    CHECK_FALSE(json::parse("{\"a\": }"));
    CHECK_FALSE(json::parse("[1, 2"));
    CHECK_FALSE(json::parse("{\"a\": 1} x"));
    CHECK(json::parse("  {\"unicode\": \"\\u0041\"}  ")->get("unicode").asString() == "A");
}

TEST_CASE("json joins the two halves of a \\u pair into one character and refuses a half alone", "[core]")
{
    // U+1F600 as the pair many writers escape it as, and as UTF-8 bytes
    const auto parsed = json::parse(R"(["\ud83d\ude00", "\uD83D\uDE00x", "\u00e9\u20ac"])");
    REQUIRE(parsed);
    CHECK(parsed->asArray()[0].asString() == "\xF0\x9F\x98\x80");
    CHECK(parsed->asArray()[1].asString() == "\xF0\x9F\x98\x80x");
    CHECK(parsed->asArray()[2].asString() == "\xC3\xA9\xE2\x82\xAC");
    for (const char* text : {R"("\ud83d")", R"("\ud83dx")", R"("\ude00")", R"("\ud83d\u0041")", R"("\ud83d\ud83d")",
                             R"("\uZZZZ")", R"("\u12")", R"("\u12G4")", R"("\ud83d\u")"}) {
        INFO(text);
        CHECK_FALSE(json::parse(text));
    }
}

TEST_CASE("json takes one byte order mark at the very start of a text and nowhere else", "[core]")
{
    const std::string mark = "\xEF\xBB\xBF";
    const Result<json::Value> marked = json::parse(mark + "{\"name\": \"Overlord\"}");
    REQUIRE(marked);
    CHECK(marked->get("name").asString() == "Overlord");
    // inside a text, behind a blank, or twice it is a character like any other
    CHECK_FALSE(json::parse("[1, " + mark + "2]"));
    CHECK_FALSE(json::parse(" " + mark + "{}"));
    CHECK_FALSE(json::parse(mark + mark + "{}"));
    // and the offset of a fault still counts the bytes of the text
    const Result<json::Value> broken = json::parse(mark + "{\"a\": }");
    REQUIRE_FALSE(broken);
    CHECK(broken.error().message == "json: unexpected character at offset 9");
    // a mark inside a string is kept as its bytes
    CHECK(json::parse("[\"" + mark + "x\"]")->asArray()[0].asString() == mark + "x");
}

TEST_CASE("json refuses text nested deeper than 256 levels instead of running out of stack", "[core]")
{
    const auto nested = [](size_t levels) { return std::string(levels, '[') + std::string(levels, ']'); };
    CHECK(json::parse(nested(256)));
    CHECK_FALSE(json::parse(nested(257)));
    CHECK_FALSE(json::parse(std::string(200'000, '[')));
    std::string objects;
    for (int i = 0; i < 100'000; ++i) {
        objects += "{\"a\":";
    }
    CHECK_FALSE(json::parse(objects));
}

TEST_CASE("json parses a large document in linear time", "[core]")
{
    std::string text = "[";
    for (int i = 0; i < 10000; ++i) {
        if (i != 0) {
            text += ',';
        }
        text += "{\"id\":" + std::to_string(i) + ",\"name\":\"item" + std::to_string(i) +
                "\",\"value\":" + std::to_string(i * 0.5) + "}";
    }
    text += ']';

    const auto start = std::chrono::steady_clock::now();
    Result<json::Value> parsed = json::parse(text);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    REQUIRE(parsed);
    REQUIRE(parsed->size() == 10000);
    CHECK(parsed->asArray()[0].get("id").asInt() == 0);
    CHECK(parsed->asArray()[9999].get("id").asInt() == 9999);
    CHECK(parsed->asArray()[9999].get("name").asString() == "item9999");
    // A quadratic parser (e.g. repeated linear scans per element) would take
    // seconds here; a linear one finishes well under this bound.
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() < 1000);
}
