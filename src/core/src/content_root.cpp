#include <th/core/content_root.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <system_error>

namespace th {

namespace {

std::string genericPath(const std::filesystem::path& path)
{
    return file::toUtf8(path);
}

/// Last write time of an already enumerated entry as a plain number. Zero
/// stands for "cannot tell" and never matches a stamp taken earlier.
u64 entryTime(const std::filesystem::directory_entry& entry)
{
    std::error_code ec;
    const std::filesystem::file_time_type time = entry.last_write_time(ec);
    if (ec) {
        return 0;
    }
    const auto ticks = time.time_since_epoch().count();
    return ticks > 0 ? static_cast<u64>(ticks) : 0;
}

std::string topFolder(const std::string& relative)
{
    const size_t slash = relative.find('/');
    return str::toLower(slash == std::string::npos ? relative : relative.substr(0, slash));
}

} // namespace

const char* contentKindName(ContentKind kind)
{
    switch (kind) {
    case ContentKind::ResourcePack: return "resource pack";
    case ContentKind::Map: return "map";
    case ContentKind::Environment: return "environment";
    case ContentKind::Quests: return "quests";
    case ContentKind::Video: return "video";
    case ContentKind::Speech: return "speech";
    case ContentKind::Font: return "font";
    case ContentKind::Localisation: return "localisation";
    case ContentKind::AmbientLight: return "ambient light";
    case ContentKind::LooseTexture: return "texture";
    case ContentKind::Config: return "config";
    case ContentKind::Other: return "other";
    }
    return "?";
}

// a fenced run takes no root outside its folders to read: it would list it
ContentRoot::ContentRoot(std::filesystem::path root)
    : m_root(std::move(root)), m_valid(file::mayRead(m_root) && looksLikeGameRoot(m_root))
{}

bool ContentRoot::looksLikeGameRoot(const std::filesystem::path& path)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(path, ec)) {
        return false;
    }
    const bool hasResources = std::filesystem::is_directory(path / "Resources", ec);
    const bool hasMaps = std::filesystem::is_directory(path / "Maps", ec);
    return hasResources && hasMaps;
}

bool ContentRoot::isForeignFile(const std::filesystem::path& relative)
{
    const std::string ext = file::extension(relative);
    // extraction output of other tools (folders named after a pack, json reports)
    if (ext == "json" || ext == "anim" || ext == "luac" || ext == "txt" || ext == "tif" || ext == "tiff" ||
        ext == "png" || ext == "wav" || ext == "bin" || ext == "obj" || ext == "gltf" || ext == "glb") {
        return true;
    }
    return false;
}

ContentKind ContentRoot::classify(const std::filesystem::path& relative)
{
    const std::string rel = genericPath(relative);
    const std::string ext = file::extension(relative);
    const std::string top = topFolder(rel);

    if (ext == "prp" || ext == "psp" || ext == "pvp" || ext == "rpk" || ext == "debug-vpk") {
        return ContentKind::ResourcePack;
    }
    if (ext == "omp") {
        return ContentKind::Map;
    }
    if (ext == "env") {
        return ContentKind::Environment;
    }
    if (ext == "spf") {
        return ContentKind::Quests;
    }
    if (ext == "bik") {
        return ContentKind::Video;
    }
    if (ext == "mp3") {
        return ContentKind::Speech;
    }
    if (ext == "ttf") {
        return ContentKind::Font;
    }
    if (ext == "dat" && str::iequals(file::toUtf8(relative.filename()), "Language.dat")) {
        return ContentKind::Localisation;
    }
    if (ext == "8ld") {
        return ContentKind::AmbientLight;
    }
    if (ext == "dds") {
        return ContentKind::LooseTexture;
    }
    if (ext == "ini" || ext == "dta" || ext == "clr" || ext == "map" || ext == "dfe" || ext == "vdf") {
        return ContentKind::Config;
    }
    (void)top;
    return ContentKind::Other;
}

std::vector<ContentFile> ContentRoot::scan(const std::function<void(size_t)>& progress) const
{
    std::vector<ContentFile> files;
    if (!m_valid) {
        return files;
    }

    // a root spelled with a trailing separator ends in an empty element, which
    // would shift the element by element comparison in lexically_relative()
    std::filesystem::path base = m_root;
    if (!base.has_filename() && base.has_parent_path()) {
        base = base.parent_path();
    }

    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(m_root, std::filesystem::directory_options::skip_permission_denied,
                                                     ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const std::filesystem::directory_entry& entry = *it;
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        ContentFile cf;
        cf.path = entry.path();
        // lexical, not std::filesystem::relative(): the walk starts at m_root, so
        // every path already begins with it, and resolving both ends on disk
        // would cost more than the rest of the walk together
        cf.relative = entry.path().lexically_relative(base);
        if (cf.relative.empty()) {
            continue;
        }
        if (isForeignFile(cf.relative)) {
            continue;
        }
        cf.kind = classify(cf.relative);
        if (cf.kind == ContentKind::Other) {
            continue;
        }
        cf.size = entry.file_size(ec);
        // both come from the attributes the directory walk already carries, so
        // neither costs an extra query per file
        cf.mtime = entryTime(entry);
        const std::string rel = genericPath(cf.relative);
        cf.expansion = str::startsWith(str::toLower(rel), "expansion/");

        // Language/<LANG>/... and Expansion/.../CONFIG_FILES/<LANG>/...
        const std::vector<std::string> parts = str::split(rel, '/');
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            if (str::iequals(parts[i], "Language") || str::iequals(parts[i], "CONFIG_FILES")) {
                cf.language = parts[i + 1];
                break;
            }
        }
        files.push_back(std::move(cf));
        if (progress && files.size() % 256 == 0) {
            progress(files.size());
        }
    }

    std::sort(files.begin(), files.end(), [](const ContentFile& a, const ContentFile& b) {
        if (a.kind != b.kind) {
            return static_cast<int>(a.kind) < static_cast<int>(b.kind);
        }
        return genericPath(a.relative) < genericPath(b.relative);
    });
    if (progress) {
        progress(files.size());
    }
    return files;
}

} // namespace th
