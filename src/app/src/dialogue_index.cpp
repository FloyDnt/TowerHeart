#include "dialogue_index.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace th::app {
namespace {

/// Scene tags disagree between the folder and the .8ld file only in spaces
/// (see D1_SD4_CastleSpree / "D1_SD4_Castle Spree"); case matches everywhere
/// observed, but folded anyway so the match does not depend on that holding.
std::string normalizeSceneTag(const std::string& tag)
{
    std::string out;
    out.reserve(tag.size());
    for (const char c : tag) {
        if (c != ' ') {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return out;
}

/// True when `text` is a non-empty run of digits, i.e. safe to compare as a
/// number rather than lexicographically.
bool isDecimal(const std::string& text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(),
                                        [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
}

/// Orders line/take fields the way a person reads them: numerically when both
/// sides are plain numbers ("2" before "10"), lexicographically otherwise (the
/// take of Tower_Titles is a tag, not a number).
bool naturalLess(const std::string& a, const std::string& b)
{
    if (isDecimal(a) && isDecimal(b)) {
        if (a.size() != b.size()) {
            return a.size() < b.size();
        }
    }
    return a < b;
}

} // namespace

DialogueName parseDialogueName(const std::string& fileName)
{
    DialogueName result;
    std::string stem = fileName;
    if (str::endsWith(str::toLower(stem), ".mp3")) {
        stem.resize(stem.size() - 4);
    }
    const std::vector<std::string> parts = str::split(stem, '@');
    if (parts.size() == 3 && !parts[0].empty() && !parts[1].empty() && !parts[2].empty()) {
        result.scene = parts[0];
        result.line = parts[1];
        result.take = parts[2];
        result.matched = true;
    }
    return result;
}

std::vector<DialogueLanguage> buildDialogueTree(const std::vector<const project::AssetEntry*>& speechFiles,
                                                const std::vector<std::filesystem::path>& lightScripts)
{
    // scene tag -> normalized, once, since every entry of a scene folder tests
    // against the same set of light scripts
    std::vector<std::string> normalizedScripts;
    normalizedScripts.reserve(lightScripts.size());
    for (const std::filesystem::path& script : lightScripts) {
        normalizedScripts.push_back(normalizeSceneTag(script.stem().generic_string()));
    }

    struct Key
    {
        std::string language;
        std::string scene;
        bool operator==(const Key& other) const { return language == other.language && scene == other.scene; }
    };
    struct KeyHash
    {
        size_t operator()(const Key& key) const
        {
            return std::hash<std::string>()(key.language) ^ (std::hash<std::string>()(key.scene) << 1);
        }
    };

    std::unordered_map<Key, std::vector<DialogueLine>, KeyHash> grouped;
    for (const project::AssetEntry* entry : speechFiles) {
        if (entry == nullptr) {
            continue;
        }
        const std::filesystem::path& file = entry->file;
        const std::string scene = file.parent_path().filename().generic_string();
        const std::string language = file.parent_path().parent_path().filename().generic_string();
        DialogueLine line;
        line.asset = entry;
        line.fileName = entry->name;
        line.name = parseDialogueName(entry->name);
        line.size = entry->size;
        grouped[Key{language, scene}].push_back(std::move(line));
    }

    std::unordered_map<std::string, std::vector<Key>> byLanguage;
    for (const auto& [key, lines] : grouped) {
        byLanguage[key.language].push_back(key);
    }

    std::vector<DialogueLanguage> result;
    for (auto& [languageName, keys] : byLanguage) {
        std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.scene < b.scene; });
        DialogueLanguage language;
        language.name = languageName;
        for (const Key& key : keys) {
            DialogueScene scene;
            scene.name = key.scene;
            const std::string normalizedScene = normalizeSceneTag(key.scene);
            scene.hasLightingScript = std::find(normalizedScripts.begin(), normalizedScripts.end(), normalizedScene) !=
                                      normalizedScripts.end();
            scene.lines = grouped.at(key);
            std::stable_sort(scene.lines.begin(), scene.lines.end(), [](const DialogueLine& a, const DialogueLine& b) {
                if (a.name.matched != b.name.matched) {
                    return a.name.matched; // matched lines first, unmatched kept at the end as found
                }
                if (!a.name.matched) {
                    return false; // preserve encounter order among the unmatched
                }
                if (a.name.line != b.name.line) {
                    return naturalLess(a.name.line, b.name.line);
                }
                return naturalLess(a.name.take, b.name.take);
            });
            language.scenes.push_back(std::move(scene));
        }
        result.push_back(std::move(language));
    }
    std::sort(result.begin(), result.end(),
              [](const DialogueLanguage& a, const DialogueLanguage& b) { return a.name < b.name; });
    return result;
}

} // namespace th::app
