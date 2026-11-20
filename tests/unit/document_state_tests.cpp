// The state of a document as a value per kind, free of Qt: the switches that
// put state on a document once it has opened are read into the same values a
// tab put aside keeps, and the viewer of every kind of the catalog.

#include <catch2/catch_test_macros.hpp>
#include <document_state.hpp>
#include <string>
#include <vector>

using namespace th;
using app::PlaybackState;
using app::readScriptSwitch;
using app::readSoundSwitch;
using app::readTextureSwitch;
using app::readVideoSwitch;
using app::readWindowSwitch;
using app::readXmlSwitch;
using app::ScriptApply;
using app::scriptApplyOf;
using app::TextureChannels;
using app::Viewer;
using app::viewerOf;
using app::WindowState;

TEST_CASE("the --texture switch reads into the state of a picture", "[app][state]")
{
    const auto read = readTextureSwitch("channel=A, face=3,mip=2,zoom=800");
    CHECK(read.problems.empty());
    CHECK(read.state.channel == TextureChannels::Alpha);
    CHECK(read.state.face == 3);
    CHECK(read.state.mip == 2);
    REQUIRE(read.state.zoom);
    CHECK(*read.state.zoom == 8.0f);
    CHECK_FALSE(read.state.origin);
    // fit is what an opened picture does: the zoom asked before is dropped
    CHECK_FALSE(readTextureSwitch("zoom=400,zoom=fit").state.zoom);
    const auto wrong = readTextureSwitch("channel=x,face=two,shine");
    CHECK(wrong.problems == std::vector<std::string>{"unknown channel: x", "unknown texture view setting: face=two",
                                                     "unknown texture view setting: shine"});
    CHECK_FALSE(wrong.state.channel);
    CHECK_FALSE(wrong.state.face);
    CHECK(readTextureSwitch("").problems.empty());
}

TEST_CASE("the --texture switch names a picture to replace the texture with", "[app][state]")
{
    const auto file = readTextureSwitch("replace=@D:/Pictures/Brick.PNG,confirm=1");
    CHECK(file.problems.empty());
    CHECK(file.state.replace == "@D:/Pictures/Brick.PNG"); // a path keeps its case
    CHECK(file.state.confirm);
    const auto game = readTextureSwitch("mip=1,replace=Resources/Props Elf.prp|[ELF_PROPS]TX\\0");
    CHECK(game.problems.empty());
    CHECK(game.state.replace == "Resources/Props Elf.prp|[ELF_PROPS]TX\\0");
    CHECK_FALSE(game.state.confirm);
    CHECK(readTextureSwitch("replace=").problems == std::vector<std::string>{"unknown texture view setting: replace="});
}

TEST_CASE("the --sound and --video switches read into the state of a transport", "[app][state]")
{
    const auto sound = readSoundSwitch("play,loop=on,volume=40,seek=1.5,variant");
    CHECK(sound.problems.empty());
    CHECK(sound.state.play == true);
    CHECK(sound.state.loop == true);
    CHECK(sound.state.volume == 40);
    CHECK(sound.state.seekSeconds == 1.5);
    CHECK(sound.state.plan == "variant");
    CHECK(readSoundSwitch("play,stop").state.play == false);
    const auto badSound = readSoundSwitch("loop=maybe,volume=loud,seek=soon,step=2");
    CHECK(badSound.problems ==
          std::vector<std::string>{"unknown sound setting: loop=maybe", "volume is not a number: loud",
                                   "seek is not a number of seconds: soon", "unknown sound setting: step=2"});
    CHECK_FALSE(badSound.state.loop);
    CHECK_FALSE(badSound.state.volume);

    const auto video = readVideoSwitch("pause,seek=20,volume=40,step=2");
    CHECK(video.problems.empty());
    CHECK(video.state.play == false);
    CHECK(video.state.seekSeconds == 20.0);
    CHECK(video.state.steps == 2);
    CHECK(readVideoSwitch("step=-3").state.steps == 0);
    CHECK(readVideoSwitch("loop=on,step=x").problems ==
          std::vector<std::string>{"unknown video setting: loop=on", "step is not a number of pictures: x"});
    // a state with nothing named leaves the transport as it is
    const PlaybackState none;
    CHECK_FALSE(none.play);
    CHECK_FALSE(none.seekSeconds);
}

TEST_CASE("the --script and --xml switches read into the state of a text", "[app][state]")
{
    const auto script = readScriptSwitch("Main_Script, view=listing,find=SetTeam,mention=Bob_01");
    CHECK(script.problems.empty());
    CHECK(script.state.view == "listing");
    // the text of a search and a name keep their case
    CHECK(script.state.find == std::string("SetTeam"));
    CHECK(script.state.mention == "Bob_01");
    CHECK_FALSE(script.state.scroll);
    CHECK_FALSE(script.state.line);
    // a line of the text, from 1
    CHECK(readScriptSwitch("Main_Script,line=24").state.line == 24);
    CHECK(readScriptSwitch("Main_Script,line=0").problems ==
          std::vector<std::string>{"unknown script setting: line=0"});
    CHECK(readScriptSwitch("7,colour=red").problems == std::vector<std::string>{"unknown script setting: colour=red"});
    // the editor of a script: the text it starts from or the text of a file, then Apply
    const auto edited = readScriptSwitch("c_open_gate,edit=@D:/scripts/Gate.lua,apply=1");
    CHECK(edited.problems.empty());
    CHECK(edited.state.edit == "@D:/scripts/Gate.lua");
    CHECK(edited.state.apply);
    CHECK_FALSE(edited.state.draft);
    CHECK(readScriptSwitch("c_open_gate,edit=start").state.edit == "start");
    CHECK(readScriptSwitch("c_open_gate,edit=all").problems ==
          std::vector<std::string>{"unknown script setting: edit=all"});
    CHECK(readScriptSwitch("c_open_gate,apply=yes").problems ==
          std::vector<std::string>{"unknown script setting: apply=yes"});
    const auto xml = readXmlSwitch("view=stored,find=<Item a=1>");
    CHECK(xml.problems.empty());
    CHECK(xml.state.view == "stored");
    CHECK(xml.state.find == std::string("<Item a=1>"));
    CHECK(readXmlSwitch("listing").problems == std::vector<std::string>{"unknown xml setting: listing"});
}

TEST_CASE("the window switch selects a control and sets the language, the hidden controls and the zoom", "[app][state]")
{
    const app::ReadState<WindowState> read =
        readWindowSwitch("select=OptionsPnl, language=French, hidden=on, zoom=150");
    CHECK(read.problems.empty());
    CHECK(read.state.select == std::string("OptionsPnl"));
    CHECK(read.state.language == 1);
    CHECK(read.state.hidden == true);
    REQUIRE(read.state.zoom);
    CHECK(*read.state.zoom == 1.5f);
    CHECK(readWindowSwitch("hidden=off,zoom=fit").state.hidden == false);
    // a picture behind the window, its path as written
    CHECK(readWindowSwitch("backdrop=D:/Shots/Options Gate10.jpg").state.backdrop ==
          std::string("D:/Shots/Options Gate10.jpg"));
    CHECK_FALSE(readWindowSwitch("zoom=fit").state.backdrop);
    CHECK_FALSE(readWindowSwitch("zoom=fit").state.zoom);
    CHECK(readWindowSwitch("language=klingon,frame").problems ==
          std::vector<std::string>{"unknown window view setting: language=klingon",
                                   "unknown window view setting: frame"});
}

TEST_CASE("the --window switch reads the edits it makes in order", "[app][state]")
{
    const app::ReadState<WindowState> read = readWindowSwitch(
        "select=OptionsPnl,move=40:0,select=DisplayBtn,move=0:636,picture=51:Text_Red35%.TIF,key=SYSTEM_RPK@A@B,"
        "field=27:0,undo,redo,save=D:/Mods/Gate");
    CHECK(read.problems.empty());
    CHECK(read.state.select == std::string("OptionsPnl"));
    REQUIRE(read.state.steps.size() == 9);
    CHECK(read.state.steps[0].name == "move");
    CHECK(read.state.steps[0].value == "40:0");
    CHECK(read.state.steps[1].name == "select");
    CHECK(read.state.steps[1].value == "DisplayBtn");
    CHECK(read.state.steps[3].value == "51:Text_Red35%.TIF");
    CHECK(read.state.steps[4].value == "SYSTEM_RPK@A@B");
    CHECK(read.state.steps[6].name == "undo");
    CHECK(read.state.steps[8].value == "D:/Mods/Gate");
    CHECK(readWindowSwitch("undo=1,move=").problems ==
          std::vector<std::string>{"unknown window view setting: undo=1", "unknown window view setting: move="});
}

TEST_CASE("every kind a document reads has its viewer", "[app][state]")
{
    CHECK(viewerOf(AssetKind::Model) == Viewer::Viewport);
    CHECK(viewerOf(AssetKind::Map) == Viewer::Viewport);
    CHECK(viewerOf(AssetKind::Texture) == Viewer::Texture);
    CHECK(viewerOf(AssetKind::Sound) == Viewer::Sound);
    CHECK(viewerOf(AssetKind::Voice) == Viewer::Sound);
    CHECK(viewerOf(AssetKind::Speech) == Viewer::Sound);
    CHECK(viewerOf(AssetKind::Action) == Viewer::Sound);
    CHECK(viewerOf(AssetKind::Video) == Viewer::Video);
    CHECK(viewerOf(AssetKind::Layout) == Viewer::Window);
    CHECK_FALSE(viewerOf(AssetKind::Material));
    CHECK_FALSE(viewerOf(AssetKind::Unknown));
}

TEST_CASE("Apply of a script does nothing with the text the editor started from", "[app][state]")
{
    const std::string started = "-- open the gate\nSetMetaBool(\"D1_SUB1_C_GATE\", true)";
    CHECK(scriptApplyOf(started, started) == ScriptApply::Nothing);
    // a changed comment, a space, a line more: each is a change and applies
    CHECK(scriptApplyOf(started, "-- open the gates\nSetMetaBool(\"D1_SUB1_C_GATE\", true)") == ScriptApply::Request);
    CHECK(scriptApplyOf(started, started + " ") == ScriptApply::Request);
    CHECK(scriptApplyOf(started, started + "\nOpenGate(\"GATE_01\")") == ScriptApply::Request);
    CHECK(scriptApplyOf("", "") == ScriptApply::Nothing);
}
