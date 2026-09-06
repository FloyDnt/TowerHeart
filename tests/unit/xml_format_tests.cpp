// The XML viewer's block reader and pretty printer. formatXml() indents by
// nesting depth and collapses a text only element onto its own line, without
// touching attributes, self closing tags or comments; XML it cannot follow
// (a mismatched or unterminated tag) comes back unchanged rather than guessed
// at. The [game] case reads item 28 of every pack plus System.psp's five
// extra text items the way th_text's LocalizationIndex does, but independent
// of it, so the block count of the format note stays pinned on its own.

#include "xml_block.hpp"
#include "xml_format.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

using namespace th;
using namespace th::app;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The text of a block without the NUL field 11 counts along with it.
std::string_view xmlOf(const XmlBlock& block)
{
    return std::string_view(block.text).substr(0, block.text.size() - 1);
}

} // namespace

TEST_CASE("formatXml indents nested elements", "[xml]")
{
    const FormattedXml out = formatXml("<a><b><c/></b></a>");
    CHECK(out.wellFormed);
    CHECK(out.text == "<a>\r\n  <b>\r\n    <c/>\r\n  </b>\r\n</a>\r\n");
}

TEST_CASE("formatXml keeps attributes and collapses a text only element", "[xml]")
{
    const FormattedXml out = formatXml(R"(<Row><Cell ss:Index="3"><Data ss:Type="String">Gold</Data></Cell></Row>)");
    CHECK(out.wellFormed);
    CHECK(out.text == "<Row>\r\n  <Cell ss:Index=\"3\">\r\n    <Data ss:Type=\"String\">Gold</Data>\r\n"
                      "  </Cell>\r\n</Row>\r\n");
}

TEST_CASE("formatXml keeps declarations and comments, and drops blank runs between tags", "[xml]")
{
    const FormattedXml out = formatXml("<?xml version=\"1.0\"?>\r\n<!-- note -->\r\n<a>\r\n  <b/>\r\n</a>");
    CHECK(out.wellFormed);
    CHECK(out.text == "<?xml version=\"1.0\"?>\r\n<!-- note -->\r\n<a>\r\n  <b/>\r\n</a>\r\n");
}

TEST_CASE("formatXml shows invalid XML unchanged rather than guessing", "[xml]")
{
    const std::string bad = GENERATE(std::string("<a><b></a>"),  // mismatched close tag
                                     std::string("<a><b>"),      // never closed
                                     std::string("<a>text</b>"), // wrong close tag name
                                     std::string("</a>"),        // close with nothing open
                                     std::string("<a"),          // tag never ends
                                     std::string("<!-- unterminated"));
    INFO(bad);
    const FormattedXml out = formatXml(bad);
    CHECK_FALSE(out.wellFormed);
    CHECK(out.text == bad);
}

TEST_CASE("every XML block of the installation formats without falling back", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t packBlocks = 0;
    size_t emptyTemplates = 0;
    size_t systemBlocks = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        INFO(file::toUtf8(f.path.filename()));

        const XmlBlock block = readXmlBlock(*pack, container::packItem::kEditorXml);
        REQUIRE(block.present); // every pack carries item 28, shaped or empty
        if (block.text.empty()) {
            ++emptyTemplates;
        } else {
            CHECK(block.declaredSize == static_cast<i32>(block.text.size()));
            const FormattedXml formatted = formatXml(xmlOf(block));
            CHECK(formatted.wellFormed);
            ++packBlocks;
        }

        if (file::toUtf8(f.path.filename()) == "System.psp") {
            for (const u32 item : {82u, 83u, 84u, 85u, 90u}) {
                const XmlBlock sys = readXmlBlock(*pack, item);
                REQUIRE(sys.present);
                REQUIRE_FALSE(sys.text.empty());
                CHECK(sys.declaredSize == static_cast<i32>(sys.text.size()));
                const FormattedXml formatted = formatXml(xmlOf(sys));
                CHECK(formatted.wellFormed);
                ++systemBlocks;
            }
        }
    }
    CHECK(packBlocks == 118);
    CHECK(emptyTemplates == 74);
    CHECK(systemBlocks == 5);
}
