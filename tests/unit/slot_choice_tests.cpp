// What the slot question of the Inspector offers: the textures of the pack of
// the material and of the system packs, cube maps for a reflection alone, and
// the --material and --texture switches that drive the questions of
// textures-2.

#include "document_state.hpp"
#include "slot_choice.hpp"
#include "texture_builders.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

using namespace th;
using namespace th::app;
using namespace th::test;

namespace {

container::Pack packOf(const Bytes& bytes)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes));
    REQUIRE(pack);
    return std::move(*pack);
}

} // namespace

TEST_CASE("a slot offers the textures of its pack and of the system packs, cube maps to a reflection", "[state]")
{
    const container::Pack own = packOf(formsPack());
    const container::Pack system = packOf(formsPack());
    const std::vector<SlotChoice> choices =
        slotChoices(own, {{"Resources/System.psp", &system}, {"Resources/Env Elf.prp", &system}});
    REQUIRE(choices.size() == 8); // four records of each, the pack that is no system pack left out
    CHECK(choices.front().texture.pack.empty());
    CHECK(choices.back().texture.pack == "Resources/System.psp");
    CHECK(choices.back().label.find("(System.psp)") != std::string::npos);

    const lab::MaterialSlot colour{30, lab::TextureUse::Colour, "colour map"};
    const lab::MaterialSlot reflection{43, lab::TextureUse::Reflection, "reflection"};
    CHECK(choicesOf(choices, colour, {}).size() == 6);
    CHECK(choicesOf(choices, reflection, {}).size() == 8);
    CHECK(choicesOf(choices, colour, "PLAIN.TGA").size() == 2);

    const SlotChoice* named = choiceNamed(choices, "Resources/System.psp|[TEST]TX\\2");
    REQUIRE(named != nullptr);
    CHECK(named->texture.pack == "Resources/System.psp");
    CHECK(choiceNamed(choices, "[TEST]TX\\2")->texture.pack.empty());
    CHECK(choiceNamed(choices, "[TEST]TX\\9") == nullptr);
}

TEST_CASE("the --material switch names a slot and a texture", "[state]")
{
    Result<MaterialSwitch> read =
        readMaterialSwitch("slot=normal,texture=Resources/System.psp|[SYSTEM]TX\\1,confirm=1");
    REQUIRE(read);
    CHECK(read->slot == "normal");
    CHECK(read->texture == "Resources/System.psp|[SYSTEM]TX\\1");
    CHECK(read->confirm);
    CHECK_FALSE(readMaterialSwitch("slot=30"));
    CHECK_FALSE(readMaterialSwitch("slot=30,texture=[A]TX\\1,colour=red"));
}

TEST_CASE("the --texture switch asks a form and a texture added", "[state]")
{
    const ReadState<TextureState> read =
        readTextureSwitch("replace=@C:/Pics/Brick.png,size=picture,format=DXT5,levels=top,normal=turn,add=Brick Added,"
                          "confirm=1");
    CHECK(read.problems.empty());
    REQUIRE(read.state.replace);
    CHECK(*read.state.replace == "@C:/Pics/Brick.png");
    CHECK(read.state.form.words() ==
          std::vector<std::string>{"size=picture", "format=dxt5", "levels=top", "normal=turn"});
    REQUIRE(read.state.add);
    CHECK(*read.state.add == "Brick Added");
    CHECK(read.state.confirm);
    CHECK(readTextureSwitch("format=bc7").problems.size() == 1);
}
