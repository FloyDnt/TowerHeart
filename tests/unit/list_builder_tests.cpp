#include <th/container/list.hpp>
#include <th/core/byte_writer.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace th;
using namespace th::container;

TEST_CASE("ListBuilder writes a small header list that parseList reads back", "[container]")
{
    const Bytes data = ListBuilder().add(20, "alpha").add(21, "beta").build();

    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    CHECK(list->type == 2);
    REQUIRE(list->size() == 2);
    CHECK(list->entries[0].id == 20);
    CHECK(list->entries[1].id == 21);
    CHECK(readLengthString(data, list->entries[0]) == "alpha");
    CHECK(readLengthString(data, list->entries[1]) == "beta");
}

TEST_CASE("ListBuilder writes a big header list once entries push it past 255 offsets", "[container]")
{
    ListBuilder builder;
    const std::string filler(300, 'x');
    builder.add(1, filler);
    builder.add(2, "tail");

    const Bytes data = builder.build();
    CHECK(data[0] == 128); // big header, no small pairs

    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    REQUIRE(list->size() == 2);
    CHECK(readLengthString(data, list->entries[1]) == "tail");
}

TEST_CASE("ListBuilder writes a big header list once an id needs more than a byte", "[container]")
{
    ListBuilder builder;
    builder.add(300, "alpha");
    builder.add(21, "beta");

    const Bytes data = builder.build();
    CHECK(data[0] == 128); // big header, offsets alone would have fit the small one

    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    REQUIRE(list->size() == 2);
    CHECK(list->entries[0].id == 300);
    CHECK(readLengthString(data, list->entries[0]) == "alpha");
    CHECK(readLengthString(data, list->entries[1]) == "beta");
}

TEST_CASE("ListBuilder nests lists that parseList follows through an entry", "[container]")
{
    ListBuilder inner;
    inner.add(20, "inner-name");

    const Bytes data = ListBuilder().add(20, "outer-name").addList(21, inner).build();

    std::optional<List> outer = parseList(data, Span{0, data.size()});
    REQUIRE(outer);
    REQUIRE(outer->size() == 2);

    const Entry* nestedEntry = outer->find(21);
    REQUIRE(nestedEntry != nullptr);
    std::optional<List> nested = parseList(data, *nestedEntry);
    REQUIRE(nested);
    REQUIRE(nested->size() == 1);
    CHECK(readLengthString(data, nested->entries[0]) == "inner-name");
}
