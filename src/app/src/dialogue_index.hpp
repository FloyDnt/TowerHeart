#pragma once

#include <th/project/catalog.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::app {

/// Fields of a dialogue file name of the form "<scene>@<line>@<take>.mp3".
/// `matched` is false when the name does not split into exactly three
/// non-empty '@' separated fields; the three strings are then left empty and
/// the caller shows the file name as it is instead.
struct DialogueName
{
    std::string scene;
    std::string line;
    std::string take;
    bool matched = false;
};

/// Splits a bare file name (its extension included) by the naming convention
/// above. Only the ".mp3" extension is recognised, case insensitively; the
/// three fields themselves are taken byte for byte, whatever they hold (the
/// take of a handful of files is a tag such as "JES", not a number).
[[nodiscard]] DialogueName parseDialogueName(const std::string& fileName);

/// One dialogue line under a scene, ready for a tree row.
struct DialogueLine
{
    const project::AssetEntry* asset = nullptr;
    std::string fileName; // asset->name, carried along for display
    DialogueName name;
    u64 size = 0;
};

/// One scene folder under Language/<LANG>/.
struct DialogueScene
{
    std::string name;                // the folder name
    bool hasLightingScript = false;  // a Language/<name>.8ld file matches, spaces ignored
    std::vector<DialogueLine> lines; // parsed lines first (by line, then take), then the rest as found
};

/// One language folder under Language/.
struct DialogueLanguage
{
    std::string name;
    std::vector<DialogueScene> scenes; // sorted by name
};

/// Groups the free dialogue files of the catalog (AssetKind::Speech) into
/// Language/<LANG>/<scene>/ the way the installation lays them out: the scene
/// and language of an entry are its parent and grandparent folder, not the
/// name parsed out of the file, since the two disagree in case on one scene
/// (Tower_Titles vs. TOWER_TITLES@...). `lightScripts` is the Language/*.8ld
/// files that sit directly under Language/ (Language/Apps/*.8ld are not
/// scenes and must be left out by the caller); only their stem is read.
[[nodiscard]] std::vector<DialogueLanguage>
buildDialogueTree(const std::vector<const project::AssetEntry*>& speechFiles,
                  const std::vector<std::filesystem::path>& lightScripts);

} // namespace th::app
