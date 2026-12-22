#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace vcs {

// Keys are normalized by the filesystem adapter; paths are opaque UTF-8.
struct SceneFile {
    std::string key;
    std::string path;
};
struct ComparisonScene {
    std::string name;
    std::vector<std::string> paths; // fixed slot order; empty for missing/ambiguous
    std::string issue;
    bool complete() const;
};
struct SceneCatalog {
    std::vector<ComparisonScene> scenes;
    int initialIndex = -1;
    std::string error;
    int nextComplete(int from, int delta) const;
};

// Numeric runs are compared without integer conversion (arbitrarily long runs).
bool naturalLess(const std::string& a, const std::string& b);
SceneCatalog matchFolderScenes(const std::vector<std::vector<SceneFile>>& folders);
// If exact names yield no complete scene, try the numeric prefix in
// <scene>_<suffix> filenames. Preserve relative subfolder names in the key.
SceneCatalog matchModelFolders(const std::vector<std::vector<SceneFile>>& folders);
// Match <numeric scene>_<model>[_suffix] within a single folder.
SceneCatalog matchNamedScenes(const std::vector<SceneFile>& files, std::vector<int> selected);
// Group a single folder by the leading scene number in <scene>_<rest> names.
// Every file sharing a number is compared together, in natural order of the
// part after the number. Files without a numbered prefix form one unnumbered
// scene (up to the eight-slot limit).
SceneCatalog matchSingleFolderScenes(const std::vector<SceneFile>& files);
// File list is already in visible natural order. Groups are anchored at index 0.
// Selected indices establish the model offsets and the initial group.
SceneCatalog makeStrideScenes(const std::vector<SceneFile>& files,
                              std::vector<int> selected, int stride);

} // namespace vcs
