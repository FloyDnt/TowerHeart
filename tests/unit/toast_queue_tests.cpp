#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <toast_queue.hpp>

using namespace th;
using app::ExportSwitch;
using app::Toast;
using app::ToastKind;
using app::ToastQueue;
using app::ToastTime;
using exporter::ExportLayout;

namespace {

Toast toast(ToastKind kind, std::string title, std::string text)
{
    Toast built;
    built.kind = kind;
    built.title = std::move(title);
    built.text = std::move(text);
    return built;
}

// a fixed origin every test measures from, rather than the real clock
const ToastTime kStart = ToastTime{};

ToastTime at(int seconds)
{
    return kStart + std::chrono::seconds(seconds);
}

} // namespace

TEST_CASE("the newest kMaxVisible show, the older ones wait in order", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t a = queue.push(toast(ToastKind::Error, "a", "1"), at(0));
    const std::uint64_t b = queue.push(toast(ToastKind::Error, "b", "1"), at(0));
    const std::uint64_t c = queue.push(toast(ToastKind::Error, "c", "1"), at(0));
    const std::uint64_t d = queue.push(toast(ToastKind::Error, "d", "1"), at(0));

    REQUIRE(queue.all().size() == 4);
    const std::vector<Toast> visible = queue.visible();
    REQUIRE(visible.size() == 3);
    CHECK(visible[0].id == b);
    CHECK(visible[1].id == c);
    CHECK(visible[2].id == d);
    (void)a;
}

TEST_CASE("dismiss removes one and the newest waiting one comes back into view", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t a = queue.push(toast(ToastKind::Error, "a", "1"), at(0));
    queue.push(toast(ToastKind::Error, "b", "1"), at(0));
    queue.push(toast(ToastKind::Error, "c", "1"), at(0));
    const std::uint64_t d = queue.push(toast(ToastKind::Error, "d", "1"), at(0));

    queue.dismiss(d, at(1));
    REQUIRE(queue.all().size() == 3);
    const std::vector<Toast> visible = queue.visible();
    REQUIRE(visible.size() == 3);
    CHECK(visible.front().id == a);
}

TEST_CASE("an Info pushed behind three errors is in view at once and lives its 8 s there", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t first = queue.push(toast(ToastKind::Error, "refused", "1"), at(0));
    queue.push(toast(ToastKind::Error, "refused", "2"), at(0));
    queue.push(toast(ToastKind::Error, "refused", "3"), at(0));
    const std::uint64_t saved = queue.push(toast(ToastKind::Info, "saved", "mod"), at(1));

    REQUIRE(queue.visible().size() == 3);
    CHECK(queue.visible().back().id == saved);
    queue.tick(at(8));
    CHECK(queue.visible().back().id == saved);
    // gone 8 s after it came into view; the oldest refusal comes back
    queue.tick(at(9));
    REQUIRE(queue.all().size() == 3);
    CHECK(queue.visible().front().id == first);
}

TEST_CASE("an Info pushed out of view keeps the life it had left until it is back", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t info = queue.push(toast(ToastKind::Info, "saved", "mod"), at(0));
    queue.push(toast(ToastKind::Error, "refused", "1"), at(3));
    queue.push(toast(ToastKind::Error, "refused", "2"), at(3));
    const std::uint64_t third = queue.push(toast(ToastKind::Error, "refused", "3"), at(3));

    // out of view since 3 with 5 s left: waiting, it never runs out
    queue.tick(at(100));
    REQUIRE(queue.all().size() == 4);
    CHECK(queue.visible().front().id != info);

    queue.dismiss(third, at(100));
    CHECK(queue.visible().front().id == info);
    queue.tick(at(104));
    CHECK(queue.all().size() == 3);
    queue.tick(at(105));
    CHECK(queue.all().size() == 2);
}

TEST_CASE("an Info toast expires on tick after its lifetime", "[app][toast]")
{
    ToastQueue queue;
    queue.push(toast(ToastKind::Info, "done", "ok"), at(0));

    queue.tick(at(7));
    CHECK(queue.all().size() == 1);

    queue.tick(at(9));
    CHECK(queue.all().empty());
}

TEST_CASE("an Error toast never expires on tick", "[app][toast]")
{
    ToastQueue queue;
    queue.push(toast(ToastKind::Error, "broke", "why"), at(0));

    queue.tick(at(1000));
    CHECK(queue.all().size() == 1);
}

TEST_CASE("holding a toast pauses its deadline and extends it by the hold", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t id = queue.push(toast(ToastKind::Info, "done", "ok"), at(0)); // expires at 8

    queue.hold(id, true, at(5));
    queue.tick(at(10)); // past the original deadline, but held since 5
    REQUIRE(queue.all().size() == 1);

    queue.hold(id, false, at(12)); // held for 7s: new deadline is 8 + 7 = 15
    queue.tick(at(14));
    CHECK(queue.all().size() == 1);
    queue.tick(at(16));
    CHECK(queue.all().empty());
}

TEST_CASE("three identical pushes in a row fold into one with count 3", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t first = queue.push(toast(ToastKind::Error, "same", "text"), at(0));
    const std::uint64_t second = queue.push(toast(ToastKind::Error, "same", "text"), at(1));
    const std::uint64_t third = queue.push(toast(ToastKind::Error, "same", "text"), at(2));

    CHECK(first == second);
    CHECK(second == third);
    REQUIRE(queue.all().size() == 1);
    CHECK(queue.all().front().count == 3);
}

TEST_CASE("a different kind, title or text does not fold in", "[app][toast]")
{
    ToastQueue queue;
    queue.push(toast(ToastKind::Error, "same", "text"), at(0));
    queue.push(toast(ToastKind::Info, "same", "text"), at(0));
    queue.push(toast(ToastKind::Error, "different", "text"), at(0));
    queue.push(toast(ToastKind::Error, "same", "different text"), at(0));

    REQUIRE(queue.all().size() == 4);
    for (const Toast& one : queue.all()) {
        CHECK(one.count == 1);
    }
}

TEST_CASE("merging an Info restarts its deadline from the last push", "[app][toast]")
{
    ToastQueue queue;
    const std::uint64_t id = queue.push(toast(ToastKind::Info, "done", "ok"), at(0));
    queue.push(toast(ToastKind::Info, "done", "ok"), at(5)); // merges, deadline now 13

    queue.tick(at(9)); // past the first deadline (8), not the restarted one
    REQUIRE(queue.all().size() == 1);
    CHECK(queue.all().front().id == id);
    CHECK(queue.all().front().count == 2);

    queue.tick(at(14));
    CHECK(queue.all().empty());
}

TEST_CASE("targets ride along with actions and survive a merge", "[app][toast]")
{
    ToastQueue queue;
    Toast built = toast(ToastKind::Info, "done", "ok");
    built.actions = {"Open folder", "Report"};
    built.targets = {"C:/out", "C:/out/report.json"};
    const std::uint64_t id = queue.push(built, at(0));
    REQUIRE(queue.all().size() == 1);
    CHECK(queue.all().front().targets == std::vector<std::string>{"C:/out", "C:/out/report.json"});

    // the same push again merges into the one toast (same kind/title/text);
    // the targets it already carries are not touched by the merge
    const std::uint64_t merged = queue.push(built, at(1));
    CHECK(merged == id);
    REQUIRE(queue.all().size() == 1);
    CHECK(queue.all().front().count == 2);
    CHECK(queue.all().front().targets == std::vector<std::string>{"C:/out", "C:/out/report.json"});
}

TEST_CASE("parseExportSwitch reads folder, preset and layout", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("folder=D:/out,preset=Unity,layout=flat");
    REQUIRE(parsed.ok());
    CHECK(parsed->folder == "D:/out");
    REQUIRE(parsed->preset.has_value());
    CHECK(*parsed->preset == "Unity");
    REQUIRE(parsed->layout.has_value());
    CHECK(*parsed->layout == ExportLayout::Flat);
}

TEST_CASE("parseExportSwitch with only folder leaves preset and layout unset", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("folder=D:/out");
    REQUIRE(parsed.ok());
    CHECK(parsed->folder == "D:/out");
    CHECK_FALSE(parsed->preset.has_value());
    CHECK_FALSE(parsed->layout.has_value());
}

TEST_CASE("parseExportSwitch rejects an unknown key", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("folder=D:/out,scale=2");
    CHECK_FALSE(parsed.ok());
}

TEST_CASE("parseExportSwitch rejects an unknown preset", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("folder=D:/out,preset=Nonsense");
    CHECK_FALSE(parsed.ok());
}

TEST_CASE("parseExportSwitch rejects an unknown layout", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("folder=D:/out,layout=diagonal");
    CHECK_FALSE(parsed.ok());
}

TEST_CASE("parseExportSwitch rejects an empty string: folder is required", "[app][toast][export]")
{
    const Result<ExportSwitch> parsed = app::parseExportSwitch("");
    CHECK_FALSE(parsed.ok());
}
