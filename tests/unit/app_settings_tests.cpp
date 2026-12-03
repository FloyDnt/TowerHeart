#include <th/export/export_preset.hpp>

#include <algorithm>
#include <app_settings.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <set>
#include <string>

using namespace th;
using app::AppSettings;
using app::SettingsField;
using app::SettingsStore;
using app::SettingsUpdate;
using app::StoredSettings;
using exporter::ExportLayout;
using log::Level;

namespace {

/// The store of the tests: a map instead of the registry, which is the whole
/// point of putting the interface in the Qt free half.
class MemoryStore : public SettingsStore
{
public:
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const override
    {
        const auto it = m_values.find(std::string(key));
        return it == m_values.end() ? std::nullopt : std::optional<std::string>(it->second);
    }

    void set(std::string_view key, std::string_view value) override { m_values[std::string(key)] = std::string(value); }

    [[nodiscard]] std::size_t size() const { return m_values.size(); }

private:
    std::map<std::string, std::string> m_values;
};

[[nodiscard]] bool mentions(const std::vector<std::string>& lines, SettingsField field)
{
    const std::string key = app::settingsKey(field);
    return std::any_of(lines.begin(), lines.end(), [&key](const std::string& line) { return line.rfind(key, 0) == 0; });
}

} // namespace

TEST_CASE("the defaults are the ones the application starts with", "[app][settings]")
{
    const AppSettings defaults = app::settingsDefaults();

    CHECK(defaults.gridVisible);
    CHECK(defaults.msaaSamples == 4);
    CHECK(defaults.background == "#1f2129");
    CHECK(defaults.flySpeed == Catch::Approx(15.0f));
    CHECK_FALSE(defaults.flyInvertHorizontal);
    CHECK_FALSE(defaults.flyInvertVertical);
    CHECK(defaults.soundVolume == 70);
    CHECK(defaults.exportPreset == "Custom");
    CHECK(defaults.exportLayout == ExportLayout::Mirror);
    CHECK(defaults.exportOverwrite);
    CHECK(defaults.logLevel == Level::Info);

    // the defaults have to survive their own clamp, or a first run would
    // report itself corrected
    AppSettings copy = defaults;
    CHECK(app::clampSettings(copy).empty());
}

TEST_CASE("every field has a key of its own", "[app][settings]")
{
    std::set<std::string> keys;
    for (const SettingsField field : app::settingsFields()) {
        const std::string key = app::settingsKey(field);
        CHECK_FALSE(key.empty());
        CHECK(keys.insert(key).second);
    }
    CHECK(keys.size() == app::settingsFields().size());
}

TEST_CASE("the two keys that existed before the table keep their names", "[app][settings]")
{
    CHECK(std::string(app::settingsKey(SettingsField::SoundVolume)) == "sound/volume");
    CHECK(std::string(app::settingsKey(SettingsField::ExportPreset)) == "export/preset");
}

TEST_CASE("the volume is clamped into 0..100", "[app][settings]")
{
    AppSettings settings;
    settings.soundVolume = 200;
    CHECK(mentions(app::clampSettings(settings), SettingsField::SoundVolume));
    CHECK(settings.soundVolume == 100);

    settings.soundVolume = -5;
    CHECK(mentions(app::clampSettings(settings), SettingsField::SoundVolume));
    CHECK(settings.soundVolume == 0);

    for (const int edge : {0, 100}) {
        settings.soundVolume = edge;
        CHECK_FALSE(mentions(app::clampSettings(settings), SettingsField::SoundVolume));
        CHECK(settings.soundVolume == edge);
    }
}

TEST_CASE("the sample count settles on the nearest step", "[app][settings]")
{
    AppSettings settings;
    for (const int step : app::msaaSampleCounts()) {
        settings.msaaSamples = step;
        CHECK_FALSE(mentions(app::clampSettings(settings), SettingsField::MsaaSamples));
        CHECK(settings.msaaSamples == step);
    }

    settings.msaaSamples = 3; // between 2 and 4: the cheaper of the two wins
    CHECK(mentions(app::clampSettings(settings), SettingsField::MsaaSamples));
    CHECK(settings.msaaSamples == 2);

    settings.msaaSamples = 7;
    CHECK(mentions(app::clampSettings(settings), SettingsField::MsaaSamples));
    CHECK(settings.msaaSamples == 8);

    settings.msaaSamples = 64;
    CHECK(mentions(app::clampSettings(settings), SettingsField::MsaaSamples));
    CHECK(settings.msaaSamples == 8);

    settings.msaaSamples = -1;
    CHECK(mentions(app::clampSettings(settings), SettingsField::MsaaSamples));
    CHECK(settings.msaaSamples == 0);
}

TEST_CASE("the fly speed is held to the range the wheel steps through", "[app][settings]")
{
    AppSettings settings;
    settings.flySpeed = 0.0f;
    CHECK(mentions(app::clampSettings(settings), SettingsField::FlySpeed));
    CHECK(settings.flySpeed == Catch::Approx(app::kFlySpeedMin));

    settings.flySpeed = 10000.0f;
    CHECK(mentions(app::clampSettings(settings), SettingsField::FlySpeed));
    CHECK(settings.flySpeed == Catch::Approx(app::kFlySpeedMax));

    for (const float edge : {app::kFlySpeedMin, app::kFlySpeedMax}) {
        settings.flySpeed = edge;
        CHECK_FALSE(mentions(app::clampSettings(settings), SettingsField::FlySpeed));
        CHECK(settings.flySpeed == Catch::Approx(edge));
    }
}

TEST_CASE("a colour that is not #rrggbb falls back to the default", "[app][settings]")
{
    AppSettings settings;
    settings.background = "red";
    CHECK(mentions(app::clampSettings(settings), SettingsField::Background));
    CHECK(settings.background == app::settingsDefaults().background);

    settings.background = "#12345";
    CHECK(mentions(app::clampSettings(settings), SettingsField::Background));

    settings.background = "#AABBCC"; // valid, and stored in one spelling
    CHECK_FALSE(mentions(app::clampSettings(settings), SettingsField::Background));
    CHECK(settings.background == "#aabbcc");

    CHECK(app::isColorHex("#404040"));
    CHECK_FALSE(app::isColorHex("404040"));
    CHECK_FALSE(app::isColorHex("#40404"));
    CHECK_FALSE(app::isColorHex("#4040400"));
    CHECK_FALSE(app::isColorHex("#gggggg"));
}

TEST_CASE("an export preset no exporter knows falls back to Custom", "[app][settings]")
{
    AppSettings settings;
    settings.exportPreset = "Maya";
    CHECK(mentions(app::clampSettings(settings), SettingsField::ExportPreset));
    CHECK(settings.exportPreset == "Custom");

    for (const std::string& name : exporter::exportPresetNames()) {
        settings.exportPreset = name;
        CHECK_FALSE(mentions(app::clampSettings(settings), SettingsField::ExportPreset));
        CHECK(settings.exportPreset == name);
    }
}

TEST_CASE("every field survives the trip through a store", "[app][settings]")
{
    AppSettings written;
    written.gridVisible = false;
    written.msaaSamples = 8;
    written.background = "#404040";
    written.flySpeed = 37.5f;
    written.flyInvertHorizontal = true;
    written.flyInvertVertical = true;
    written.soundVolume = 40;
    written.exportPreset = "Unity";
    written.exportLayout = ExportLayout::Flat;
    written.exportOverwrite = false;
    written.logLevel = Level::Debug;

    MemoryStore store;
    app::toStore(written, store);
    CHECK(store.size() == app::settingsFields().size());

    const StoredSettings read = app::fromStore(store);
    CHECK(read.problems.empty());
    CHECK(read.settings.gridVisible == written.gridVisible);
    CHECK(read.settings.msaaSamples == written.msaaSamples);
    CHECK(read.settings.background == written.background);
    CHECK(read.settings.flySpeed == Catch::Approx(written.flySpeed));
    CHECK(read.settings.flyInvertHorizontal);
    CHECK(read.settings.flyInvertVertical);
    CHECK(read.settings.soundVolume == written.soundVolume);
    CHECK(read.settings.exportPreset == written.exportPreset);
    CHECK(read.settings.exportLayout == written.exportLayout);
    CHECK(read.settings.exportOverwrite == written.exportOverwrite);
    CHECK(read.settings.logLevel == written.logLevel);
}

TEST_CASE("every log level survives the trip through a store", "[app][settings]")
{
    for (const Level level : {Level::Trace, Level::Debug, Level::Info, Level::Warning, Level::Error}) {
        AppSettings written;
        written.logLevel = level;
        MemoryStore store;
        app::toStore(written, store);
        const StoredSettings read = app::fromStore(store);
        CHECK(read.problems.empty());
        CHECK(read.settings.logLevel == level);
    }
}

TEST_CASE("an empty store reads as the defaults", "[app][settings]")
{
    const MemoryStore store;
    const StoredSettings read = app::fromStore(store);
    const AppSettings defaults = app::settingsDefaults();

    CHECK(read.problems.empty());
    CHECK(read.settings.gridVisible == defaults.gridVisible);
    CHECK(read.settings.msaaSamples == defaults.msaaSamples);
    CHECK(read.settings.background == defaults.background);
    CHECK(read.settings.flySpeed == Catch::Approx(defaults.flySpeed));
    CHECK(read.settings.flyInvertHorizontal == defaults.flyInvertHorizontal);
    CHECK(read.settings.flyInvertVertical == defaults.flyInvertVertical);
    CHECK(read.settings.soundVolume == defaults.soundVolume);
    CHECK(read.settings.exportPreset == defaults.exportPreset);
    CHECK(read.settings.exportLayout == defaults.exportLayout);
    CHECK(read.settings.exportOverwrite == defaults.exportOverwrite);
    CHECK(read.settings.logLevel == defaults.logLevel);
}

TEST_CASE("a stored value that cannot be read is reported and left at the default", "[app][settings]")
{
    const AppSettings defaults = app::settingsDefaults();

    MemoryStore store;
    store.set(app::settingsKey(SettingsField::MsaaSamples), "three");
    store.set(app::settingsKey(SettingsField::Background), "red");
    store.set(app::settingsKey(SettingsField::LogLevel), "loud");
    store.set(app::settingsKey(SettingsField::GridVisible), "maybe");
    store.set(app::settingsKey(SettingsField::FlySpeed), "fast");
    store.set(app::settingsKey(SettingsField::FlyInvertHorizontal), "sideways");
    store.set(app::settingsKey(SettingsField::FlyInvertVertical), "2");
    store.set(app::settingsKey(SettingsField::SoundVolume), "");
    store.set(app::settingsKey(SettingsField::ExportPreset), "Maya");
    store.set(app::settingsKey(SettingsField::ExportLayout), "nested");
    store.set(app::settingsKey(SettingsField::ExportOverwrite), "sometimes");

    const StoredSettings read = app::fromStore(store);
    CHECK(read.problems.size() == app::settingsFields().size());
    for (const SettingsField field : app::settingsFields()) {
        CHECK(mentions(read.problems, field));
    }
    CHECK(read.settings.msaaSamples == defaults.msaaSamples);
    CHECK(read.settings.background == defaults.background);
    CHECK(read.settings.logLevel == defaults.logLevel);
    CHECK(read.settings.gridVisible == defaults.gridVisible);
    CHECK(read.settings.flySpeed == Catch::Approx(defaults.flySpeed));
    CHECK(read.settings.soundVolume == defaults.soundVolume);
    CHECK(read.settings.exportPreset == defaults.exportPreset);
    CHECK(read.settings.exportLayout == defaults.exportLayout);
    CHECK(read.settings.exportOverwrite == defaults.exportOverwrite);
}

TEST_CASE("a stored number outside its range is reported and pulled back", "[app][settings]")
{
    MemoryStore store;
    store.set(app::settingsKey(SettingsField::SoundVolume), "200");

    const StoredSettings read = app::fromStore(store);
    CHECK(mentions(read.problems, SettingsField::SoundVolume));
    CHECK(read.settings.soundVolume == 100);
}

TEST_CASE("the switch reads every field it spells", "[app][settings]")
{
    const Result<SettingsUpdate> update =
        app::parseSettingsSwitch("grid=off,msaa=8,volume=40,fly-speed=30,background=#404040,log-level=debug,"
                                 "export-preset=Unity,export-layout=flat,export-overwrite=on,"
                                 "fly-invert-horizontal=on,fly-invert-vertical=yes");
    REQUIRE(update);
    CHECK_FALSE(update->empty());

    AppSettings settings;
    update->applyTo(settings);
    CHECK_FALSE(settings.gridVisible);
    CHECK(settings.msaaSamples == 8);
    CHECK(settings.soundVolume == 40);
    CHECK(settings.flySpeed == Catch::Approx(30.0f));
    CHECK(settings.flyInvertHorizontal);
    CHECK(settings.flyInvertVertical);
    CHECK(settings.background == "#404040");
    CHECK(settings.logLevel == Level::Debug);
    CHECK(settings.exportPreset == "Unity");
    CHECK(settings.exportLayout == ExportLayout::Flat);
    CHECK(settings.exportOverwrite);
}

TEST_CASE("the switch changes only what it names", "[app][settings]")
{
    const Result<SettingsUpdate> update = app::parseSettingsSwitch("volume=25");
    REQUIRE(update);

    AppSettings settings = app::settingsDefaults();
    settings.msaaSamples = 2;
    update->applyTo(settings);
    CHECK(settings.soundVolume == 25);
    CHECK(settings.msaaSamples == 2);
    CHECK(settings.gridVisible == app::settingsDefaults().gridVisible);
}

TEST_CASE("show is a key of the switch and carries no field", "[app][settings]")
{
    const Result<SettingsUpdate> update = app::parseSettingsSwitch("show");
    REQUIRE(update);
    CHECK(update->empty());

    const Result<SettingsUpdate> beside = app::parseSettingsSwitch("show,volume=10");
    REQUIRE(beside);
    CHECK(beside->soundVolume == 10);
}

TEST_CASE("an empty switch is an empty update", "[app][settings]")
{
    const Result<SettingsUpdate> update = app::parseSettingsSwitch("");
    REQUIRE(update);
    CHECK(update->empty());

    AppSettings settings = app::settingsDefaults();
    const AppSettings before = settings;
    update->applyTo(settings);
    CHECK(settings.soundVolume == before.soundVolume);
    CHECK(settings.background == before.background);
}

TEST_CASE("an unknown key of the switch is an error", "[app][settings]")
{
    CHECK_FALSE(app::parseSettingsSwitch("theme=light"));
    CHECK_FALSE(app::parseSettingsSwitch("cache-path=D:/temp"));
    CHECK_FALSE(app::parseSettingsSwitch("volume"));
}

TEST_CASE("a value the switch cannot use is an error", "[app][settings]")
{
    CHECK_FALSE(app::parseSettingsSwitch("msaa=3"));
    CHECK_FALSE(app::parseSettingsSwitch("volume=200"));
    CHECK_FALSE(app::parseSettingsSwitch("background=red"));
    CHECK_FALSE(app::parseSettingsSwitch("log-level=loud"));
    CHECK_FALSE(app::parseSettingsSwitch("grid=maybe"));
    CHECK_FALSE(app::parseSettingsSwitch("fly-speed=0"));
    CHECK_FALSE(app::parseSettingsSwitch("fly-speed=10000"));
    CHECK_FALSE(app::parseSettingsSwitch("export-preset=Maya"));
    CHECK_FALSE(app::parseSettingsSwitch("export-layout=nested"));
    CHECK_FALSE(app::parseSettingsSwitch("export-overwrite=sometimes"));
}

TEST_CASE("the two look settings of the fly camera are keys of the switch, on or off", "[app][settings]")
{
    const Result<SettingsUpdate> both = app::parseSettingsSwitch("fly-invert-horizontal=on,fly-invert-vertical=off");
    REQUIRE(both);
    CHECK(both->flyInvertHorizontal == true);
    CHECK(both->flyInvertVertical == false);
    AppSettings settings = app::settingsDefaults();
    settings.flyInvertVertical = true;
    both->applyTo(settings);
    CHECK(settings.flyInvertHorizontal);
    CHECK_FALSE(settings.flyInvertVertical);

    // one alone changes that one alone
    const Result<SettingsUpdate> one = app::parseSettingsSwitch("fly-invert-vertical=on");
    REQUIRE(one);
    CHECK_FALSE(one->flyInvertHorizontal);
    CHECK_FALSE(one->empty());

    // a value that is neither on nor off is refused the way grid refuses it
    const Result<SettingsUpdate> grid = app::parseSettingsSwitch("grid=maybe");
    REQUIRE_FALSE(grid);
    CHECK(grid.error().message == "grid is neither on nor off: maybe");
    const Result<SettingsUpdate> horizontal = app::parseSettingsSwitch("fly-invert-horizontal=maybe");
    REQUIRE_FALSE(horizontal);
    CHECK(horizontal.error().message == "fly-invert-horizontal is neither on nor off: maybe");
    const Result<SettingsUpdate> vertical = app::parseSettingsSwitch("fly-invert-vertical=2");
    REQUIRE_FALSE(vertical);
    CHECK(vertical.error().message == "fly-invert-vertical is neither on nor off: 2");
}

TEST_CASE("a bad field leaves the whole switch unused", "[app][settings]")
{
    // the caller applies nothing on an Error, so a run either takes the switch
    // whole or takes none of it
    CHECK_FALSE(app::parseSettingsSwitch("volume=40,msaa=3"));
}
