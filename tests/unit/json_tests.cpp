#include <th/core/json.hpp>

#include <catch2/catch_test_macros.hpp>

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
