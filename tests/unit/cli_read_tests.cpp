// scan, dump and lab tree with --json answer what their text says: the content
// files by kind and one by one, and the structure tree node by node, cut where
// the text is cut, a node of a pack named as the schema names it.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "edit_builders.hpp"
#include "test_env.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

Bytes i32Of(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

/// A pack whose top list holds items the schema names, a string, a nested
/// list and more entries than --children 4 shows.
Bytes readPack()
{
    RuleList nested;
    nested.add(1, i32Of(7));
    nested.add(2, nulString("nested"));
    RuleList top;
    top.add(19, i32Of(2));
    top.add(20, i32Of(1));
    top.add(22, nulString("Read Pack"));
    top.addList(23, nested);
    for (u32 id = 30; id < 34; ++id) {
        top.add(id, i32Of(static_cast<i32>(id)));
    }
    return packBytes(top, "Read Pack");
}

std::vector<std::string> linesOf(const std::string& text)
{
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string row; std::getline(in, row);) {
        lines.push_back(row);
    }
    return lines;
}

json::Value documentOf(const Ran& run)
{
    INFO(run.error);
    REQUIRE(run.code == 0);
    Result<json::Value> document = json::parse(run.out);
    REQUIRE(document);
    return std::move(*document);
}

/// The lines the text prints for a node of the JSON tree and the nodes below
/// it: the id, the name, the place and a leaf's value; the text of a list
/// ends with its own summary, which `prefix` marks as compared up to there.
void renderBack(const json::Value& node, size_t depth, std::vector<std::pair<std::string, bool>>& lines)
{
    const std::string name = node.get("name").asString();
    std::string line = std::string(depth * 2, ' ') + "[" + std::to_string(node.get("id").asInt()) + "]" +
                       (name.empty() ? "" : " " + name) + " @" + std::to_string(node.get("offset").asInt()) + " +" +
                       std::to_string(node.get("size").asInt()) + "  ";
    const bool leaf = node.has("value");
    lines.emplace_back(leaf ? line + node.get("value").asString() : line, !leaf);
    for (const json::Value& child : node.get("children").asArray()) {
        renderBack(child, depth + 1, lines);
    }
    if (node.get("cut").asBool() && !node.get("children").asArray().empty()) {
        lines.emplace_back(std::string((depth + 1) * 2, ' ') + "...", false);
    }
}

/// The text of a tree against its JSON, line by line.
void checkTree(const std::vector<std::string>& text, const json::Value& tree)
{
    std::vector<std::pair<std::string, bool>> expected;
    renderBack(tree, 0, expected);
    REQUIRE(text.size() == expected.size());
    for (size_t i = 0; i < text.size(); ++i) {
        INFO(text[i]);
        if (expected[i].second) {
            CHECK(text[i].rfind(expected[i].first, 0) == 0);
        } else {
            CHECK(text[i] == expected[i].first);
        }
    }
}

} // namespace

TEST_CASE("dump --json gives the tree the text prints, cut where the text is", "[cli]")
{
    const std::filesystem::path path = scratchFolder("th_cli_read_dump") / "read.prp";
    REQUIRE(file::writeAll(path, readPack()));
    const std::vector<std::string> line{"dump", file::toUtf8(path), "--depth", "1", "--children", "4"};
    const Ran text = dispatched(line);
    std::vector<std::string> withJson = line;
    withJson.push_back("--json");
    const json::Value document = documentOf(dispatched(withJson));
    CHECK(document.get("file").asString() == file::toUtf8(path));
    const json::Value& tree = document.get("tree");
    CHECK(tree.get("type").asString() == "list");
    CHECK(tree.get("entries").asInt() == 8);
    CHECK(tree.get("children").asArray().size() == 4);
    CHECK(tree.get("cut").asBool());
    checkTree(linesOf(text.out), tree);
}

TEST_CASE("lab tree --json gives the target and the tree with the names of the schema", "[cli]")
{
    const std::filesystem::path path = scratchFolder("th_cli_read_tree") / "read.prp";
    REQUIRE(file::writeAll(path, readPack()));
    const Ran text = dispatched({"lab", "tree", file::toUtf8(path), "--depth", "2"});
    const json::Value document = documentOf(dispatched({"lab", "tree", file::toUtf8(path), "--depth", "2", "--json"}));
    std::vector<std::string> lines = linesOf(text.out);
    REQUIRE_FALSE(lines.empty());
    // the first line names the target, as the members in front of the tree do
    CHECK(lines.front().find("@" + std::to_string(document.get("offset").asInt()) + " +" +
                             std::to_string(document.get("size").asInt())) != std::string::npos);
    lines.erase(lines.begin());
    const json::Value& tree = document.get("tree");
    const json::Value::Array& items = tree.get("children").asArray();
    REQUIRE(items.size() == 8);
    CHECK_FALSE(items[0].get("name").asString().empty());
    CHECK(items[3].get("children").asArray().size() == 2);
    CHECK(items[3].get("children").asArray()[1].get("type").asString() == "string");
    checkTree(lines, tree);
}

TEST_CASE("scan --json gives the content files by kind and with --list each one", "[cli]")
{
    const std::filesystem::path root = scratchInstallation("th_cli_read_scan");
    REQUIRE(file::writeAll(root / "Resources" / "a.prp", readPack()));
    REQUIRE(file::writeAll(root / "Resources" / "b.prp", readPack()));
    REQUIRE(file::writeAll(root / "Maps" / "m.omp", Bytes{'O', 'M', 'P', 0}));
    const Ran text = dispatched({"scan", file::toUtf8(root), "--list"});
    const json::Value document = documentOf(dispatched({"scan", file::toUtf8(root), "--list", "--json"}));
    const std::vector<std::string> lines = linesOf(text.out);
    const json::Value::Array& kinds = document.get("kinds").asArray();
    const json::Value::Array& files = document.get("list").asArray();
    REQUIRE(lines.size() == 1 + kinds.size() + files.size());
    CHECK(lines[0] ==
          str::format("{} content files under {}", document.get("files").asInt(), document.get("root").asString()));
    CHECK(document.get("files").asInt() == static_cast<long long>(files.size()));
    for (size_t i = 0; i < kinds.size(); ++i) {
        CHECK(lines[1 + i] == str::format("  {}: {} files, {} bytes", kinds[i].get("kind").asString(),
                                          kinds[i].get("files").asInt(),
                                          str::groupDigits(static_cast<u64>(kinds[i].get("bytes").asInt()))));
    }
    for (size_t i = 0; i < files.size(); ++i) {
        CHECK(lines[1 + kinds.size() + i] ==
              str::format("{}  {}  {}", files[i].get("kind").asString(),
                          str::groupDigits(static_cast<u64>(files[i].get("bytes").asInt())),
                          files[i].get("path").asString()));
    }
    const json::Value plain = documentOf(dispatched({"scan", file::toUtf8(root), "--json"}));
    CHECK_FALSE(plain.has("list"));
    std::filesystem::remove_all(root);
}
