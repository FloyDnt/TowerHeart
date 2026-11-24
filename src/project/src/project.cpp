#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/project/project.hpp>

#include <chrono>
#include <ctime>

namespace th::project {

namespace {

constexpr int kProjectFormatVersion = 1;

std::string nowIso8601()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
}

std::filesystem::path recentFile()
{
    return userDataDir() / "recent.json";
}

} // namespace

ProjectFile ProjectFile::create(std::string name, std::filesystem::path projectFile, std::filesystem::path gameRoot)
{
    ProjectFile p;
    p.name = std::move(name);
    p.path = std::move(projectFile);
    p.gameRoot = std::move(gameRoot);
    const std::filesystem::path dir = p.path.parent_path();
    p.outputDir = dir / "export";
    p.cacheDir = dir / "cache";
    return p;
}

Result<ProjectFile> ProjectFile::load(const std::filesystem::path& projectFile)
{
    Result<Bytes> raw = file::readAll(projectFile);
    if (!raw) {
        return raw.error();
    }
    Result<json::Value> doc = json::parse(asText(*raw));
    if (!doc) {
        return doc.error();
    }
    const json::Value& root = *doc;
    if (!root.isObject() || root.get("format").asString() != "towerheart-project") {
        return Error("not a TowerHeart project file: " + file::toUtf8(projectFile));
    }
    ProjectFile p;
    p.path = projectFile;
    p.name = root.get("name").asString(file::toUtf8(projectFile.stem()));
    const std::filesystem::path base = projectFile.parent_path();
    auto resolve = [&base](const std::string& text) {
        std::filesystem::path path = file::fromUtf8(text);
        return path.is_absolute() ? path : base / path;
    };
    p.gameRoot = resolve(root.get("gameRoot").asString());
    p.outputDir = resolve(root.get("outputDir").asString("export"));
    p.cacheDir = resolve(root.get("cacheDir").asString("cache"));

    const json::Value& settings = root.get("settings");
    const ProjectSettings defaults;
    p.settings.packCacheLimitMb = static_cast<u32>(settings.get("packCacheLimitMb").asInt(defaults.packCacheLimitMb));
    p.settings.useCatalogCache = settings.get("useCatalogCache").asBool(defaults.useCatalogCache);
    p.settings.keptScenesVideoMb =
        static_cast<u32>(settings.get("keptScenesVideoMb").asInt(defaults.keptScenesVideoMb));
    p.settings.keptScenesPrivateMb =
        static_cast<u32>(settings.get("keptScenesPrivateMb").asInt(defaults.keptScenesPrivateMb));

    // kept so save() can round-trip keys this version does not know about
    p.m_raw = root;
    return p;
}

Status ProjectFile::save() const
{
    json::Value doc = m_raw.isObject() ? m_raw : json::Value::object();
    doc.set("format", "towerheart-project");
    doc.set("version", kProjectFormatVersion);
    doc.set("name", name);
    doc.set("gameRoot", file::toUtf8(gameRoot));
    doc.set("outputDir", file::toUtf8(outputDir));
    doc.set("cacheDir", file::toUtf8(cacheDir));

    json::Value settingsDoc = doc.get("settings");
    if (!settingsDoc.isObject()) {
        settingsDoc = json::Value::object();
    }
    settingsDoc.set("packCacheLimitMb", static_cast<long long>(settings.packCacheLimitMb));
    settingsDoc.set("useCatalogCache", settings.useCatalogCache);
    settingsDoc.set("keptScenesVideoMb", static_cast<long long>(settings.keptScenesVideoMb));
    settingsDoc.set("keptScenesPrivateMb", static_cast<long long>(settings.keptScenesPrivateMb));
    doc.set("settings", std::move(settingsDoc));

    if (Status s = file::ensureDirectory(path.parent_path()); !s) {
        return s;
    }
    return file::writeText(path, json::stringify(doc));
}

std::filesystem::path userDataDir()
{
    return file::userDataDir();
}

std::vector<RecentProject> loadRecentProjects()
{
    std::vector<RecentProject> out;
    Result<Bytes> raw = file::readAll(recentFile());
    if (!raw) {
        return out;
    }
    Result<json::Value> doc = json::parse(asText(*raw));
    if (!doc || !doc->isObject()) {
        return out;
    }
    for (const json::Value& item : doc->get("projects").asArray()) {
        RecentProject r;
        r.name = item.get("name").asString();
        r.path = file::fromUtf8(item.get("path").asString());
        r.lastOpened = item.get("lastOpened").asString();
        if (!r.path.empty()) {
            out.push_back(std::move(r));
        }
    }
    return out;
}

Status saveRecentProjects(const std::vector<RecentProject>& projects)
{
    json::Value list = json::Value::array();
    for (const RecentProject& r : projects) {
        json::Value item = json::Value::object();
        item.set("name", r.name);
        item.set("path", file::toUtf8(r.path));
        item.set("lastOpened", r.lastOpened);
        list.push(std::move(item));
    }
    json::Value doc = json::Value::object();
    doc.set("projects", std::move(list));
    if (Status s = file::ensureDirectory(userDataDir()); !s) {
        return s;
    }
    return file::writeText(recentFile(), json::stringify(doc));
}

void touchRecentProject(const ProjectFile& project)
{
    std::vector<RecentProject> recent = loadRecentProjects();
    for (auto it = recent.begin(); it != recent.end();) {
        if (it->path == project.path) {
            it = recent.erase(it);
        } else {
            ++it;
        }
    }
    RecentProject entry;
    entry.name = project.name;
    entry.path = project.path;
    entry.lastOpened = nowIso8601();
    recent.insert(recent.begin(), std::move(entry));
    if (recent.size() > 20) {
        recent.resize(20);
    }
    (void)saveRecentProjects(recent);
}

} // namespace th::project
