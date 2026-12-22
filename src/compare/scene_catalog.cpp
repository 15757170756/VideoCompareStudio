#include "compare/scene_catalog.h"

#include <algorithm>
#include <map>
#include <utility>

namespace vcs {
namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
struct NaturalOrder {
    bool operator()(const std::string& a, const std::string& b) const { return naturalLess(a, b); }
};

std::size_t scenePrefixEnd(const std::string& key)
{
    const auto base = key.find_last_of('/');
    const auto start = base == std::string::npos ? 0 : base + 1;
    const auto separator = key.find('_', start);
    if (separator == std::string::npos || separator == start
        || !std::all_of(key.begin() + start, key.begin() + separator, digit)) return std::string::npos;
    return separator;
}

std::pair<std::string, std::string> namedSceneKey(const std::string& key)
{
    const auto separator = scenePrefixEnd(key);
    if (separator == std::string::npos) return {};
    const auto end = key.find('_', separator + 1);
    return {key.substr(0, separator), key.substr(separator + 1, end - separator - 1)};
}
}

bool naturalLess(const std::string& a, const std::string& b)
{
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            auto ae = i, be = j;
            while (ae < a.size() && digit(a[ae])) ++ae;
            while (be < b.size() && digit(b[be])) ++be;
            auto as = i, bs = j;
            while (as < ae && a[as] == '0') ++as;
            while (bs < be && b[bs] == '0') ++bs;
            if (ae - as != be - bs) return ae - as < be - bs;
            const int cmp = a.compare(as, ae - as, b, bs, be - bs);
            if (cmp != 0) return cmp < 0;
            // Distinct keys such as scene1 and scene01 must never merge.
            if (ae - i != be - j) return ae - i < be - j;
            i = ae; j = be;
        } else {
            const auto ac = static_cast<unsigned char>(a[i]);
            const auto bc = static_cast<unsigned char>(b[j]);
            if (ac != bc) return ac < bc;
            ++i; ++j;
        }
    }
    return i == a.size() && j != b.size();
}

bool ComparisonScene::complete() const
{
    return issue.empty() && !paths.empty() && std::all_of(paths.begin(), paths.end(),
        [](const auto& path) { return !path.empty(); });
}

int SceneCatalog::nextComplete(int from, int delta) const
{
    if (delta != 1 && delta != -1) return -1;
    for (int i = from + delta; i >= 0 && i < static_cast<int>(scenes.size()); i += delta)
        if (scenes[i].complete()) return i;
    return -1;
}

SceneCatalog matchFolderScenes(const std::vector<std::vector<SceneFile>>& folders)
{
    SceneCatalog result;
    if (folders.empty() || folders.size() > 8) {
        result.error = "Add 1-8 model folders."; return result;
    }
    std::map<std::string, std::vector<std::vector<std::string>>, NaturalOrder> groups;
    for (std::size_t slot = 0; slot < folders.size(); ++slot) {
        for (const auto& file : folders[slot]) {
            auto& group = groups[file.key];
            group.resize(folders.size());
            group[slot].push_back(file.path);
        }
    }
    for (const auto& [key, group] : groups) {
        ComparisonScene scene{key, {}, {}};
        for (std::size_t i = 0; i < group.size(); ++i) {
            const auto& candidates = group[i];
            scene.paths.push_back(candidates.size() == 1 ? candidates.front() : std::string{});
            if (candidates.size() != 1) {
                if (!scene.issue.empty()) scene.issue += "; ";
                scene.issue += "Slot " + std::string(1, static_cast<char>('A' + i))
                    + (candidates.empty() ? ": missing" : ": duplicate key");
            }
        }
        result.scenes.push_back(std::move(scene));
    }
    result.initialIndex = result.nextComplete(-1, 1);
    if (result.initialIndex < 0) result.error = "No complete matching scene. Check filenames and folders.";
    return result;
}

SceneCatalog matchModelFolders(const std::vector<std::vector<SceneFile>>& folders)
{
    auto exact = matchFolderScenes(folders);
    if (exact.initialIndex >= 0) return exact;

    auto numbered = folders;
    for (auto& folder : numbered) {
        std::erase_if(folder, [](const auto& file) {
            return scenePrefixEnd(file.key) == std::string::npos;
        });
        for (auto& file : folder) file.key.resize(scenePrefixEnd(file.key));
    }
    auto matchingNumbers = matchFolderScenes(numbered);
    if (matchingNumbers.initialIndex >= 0) return matchingNumbers;
    return exact;
}

SceneCatalog makeStrideScenes(const std::vector<SceneFile>& files,
                              std::vector<int> selected, int stride)
{
    SceneCatalog result;
    if (stride <= 0 || selected.empty() || selected.size() > 8 || selected.size() > static_cast<std::size_t>(stride)) {
        result.error = "Select 1-8 files from one group and set its total file count."; return result;
    }
    std::sort(selected.begin(), selected.end());
    const int count = static_cast<int>(files.size());
    if (selected.front() < 0 || selected.back() >= count ||
        std::adjacent_find(selected.begin(), selected.end()) != selected.end() ||
        selected.front() / stride != selected.back() / stride) {
        result.error = "Select distinct files within a single numbered group."; return result;
    }
    const int seedGroup = selected.front() / stride;
    if (seedGroup >= count / stride) {
        result.error = "The selected group is incomplete."; return result;
    }
    for (int start = 0; start < count;) {
        ComparisonScene scene{files[start].key, {}, {}};
        const int remaining = count - start;
        if (remaining < stride) scene.issue = "Incomplete trailing group";
        for (int index : selected) {
            const int offset = index % stride;
            scene.paths.push_back(offset < remaining ? files[start + offset].path : std::string{});
        }
        result.scenes.push_back(std::move(scene));
        if (remaining <= stride) break;
        start += stride;
    }
    result.initialIndex = seedGroup;
    return result;
}

SceneCatalog matchNamedScenes(const std::vector<SceneFile>& files, std::vector<int> selected)
{
    SceneCatalog result;
    std::sort(selected.begin(), selected.end());
    if (selected.empty() || selected.size() > 8 || selected.front() < 0
        || static_cast<std::size_t>(selected.back()) >= files.size()) {
        result.error = "Select 1-8 model files from the same numbered scene.";
        return result;
    }
    const auto seed = namedSceneKey(files[selected.front()].key).first;
    std::map<std::string, std::size_t> modelSlots;
    for (int index : selected) {
        const auto [scene, model] = namedSceneKey(files[index].key);
        if (scene.empty() || scene != seed || model.empty()
            || !modelSlots.try_emplace(model, modelSlots.size()).second) {
            result.error = "Select distinct models from one scene. Use filenames like 00_Model_clip.mp4.";
            return result;
        }
    }
    std::vector<std::vector<SceneFile>> modelFiles(modelSlots.size());
    for (const auto& file : files) {
        const auto [scene, model] = namedSceneKey(file.key);
        const auto slot = modelSlots.find(model);
        if (!scene.empty() && slot != modelSlots.end()) {
            modelFiles[slot->second].push_back({scene, file.path});
        }
    }
    result = matchFolderScenes(modelFiles);
    result.initialIndex = -1;
    for (int i = 0; i < static_cast<int>(result.scenes.size()); ++i) {
        const auto& scene = result.scenes[i];
        if (scene.name == seed && scene.complete()) {
            result.initialIndex = i;
            break;
        }
    }
    if (result.initialIndex < 0 && result.error.empty()) {
        result.error = "The selected scene has ambiguous model files. Choose another complete scene.";
    }
    return result;
}

SceneCatalog matchSingleFolderScenes(const std::vector<SceneFile>& files)
{
    SceneCatalog result;
    if (files.empty()) {
        result.error = "No videos found in this folder.";
        return result;
    }

    std::map<std::string, std::vector<const SceneFile*>, NaturalOrder> numbered;
    std::vector<const SceneFile*> unnumbered;
    for (const auto& file : files) {
        const auto end = scenePrefixEnd(file.key);
        if (end == std::string::npos) unnumbered.push_back(&file);
        else numbered[file.key.substr(0, end)].push_back(&file);
    }

    auto appendScene = [&result](const std::string& name,
                                 std::vector<const SceneFile*> members) {
        ComparisonScene scene{name, {}, {}};
        if (members.size() > 8) {
            scene.issue = "More than 8 videos in this scene.";
        } else {
            scene.paths.reserve(members.size());
            for (const auto* file : members) scene.paths.push_back(file->path);
        }
        result.scenes.push_back(std::move(scene));
    };

    for (auto& [sceneName, members] : numbered) {
        // Compare the model token between underscores so Pocket4 sorts before
        // Pocket4P (a raw full-name sort puts the '_' after Pocket4 after the
        // 'P' in Pocket4P and would reverse them).
        std::sort(members.begin(), members.end(), [](const SceneFile* a, const SceneFile* b) {
            const auto as = namedSceneKey(a->key).second;
            const auto bs = namedSceneKey(b->key).second;
            if (as != bs) return naturalLess(as, bs);
            return naturalLess(a->key, b->key);
        });
        appendScene(sceneName, std::move(members));
    }
    if (!unnumbered.empty()) {
        std::sort(unnumbered.begin(), unnumbered.end(), [](const SceneFile* a, const SceneFile* b) {
            return naturalLess(a->key, b->key);
        });
        const std::string name = result.scenes.empty() ? "All videos" : "Unnumbered videos";
        appendScene(name, std::move(unnumbered));
    }

    result.initialIndex = result.nextComplete(-1, 1);
    if (result.initialIndex < 0) {
        result.error = "No complete scene. Check the scene numbers and the eight-video limit.";
    }
    return result;
}

} // namespace vcs
