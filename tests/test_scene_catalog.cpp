#include "compare/scene_catalog.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
vcs::SceneFile file(const std::string& key, const std::string& path) { return {key, path}; }
}

int main()
{
    using namespace vcs;
    std::vector<std::string> names = {"scene10", "scene2", "scene1", "scene01", "scene0000000000000000000000000000000000000000000000000001", "scene99999999999999999999999999999999999999999999999999"};
    std::sort(names.begin(), names.end(), naturalLess);
    require(names[0] == "scene1" && names[1] == "scene01" && names[3] == "scene2" && names[4] == "scene10", "natural order and distinct leading zeros");
    // Four model directories, intentionally out of order, missing and duplicate keys.
    std::vector<std::vector<SceneFile>> folders(4);
    for (int slot = 0; slot < 4; ++slot) {
        const auto prefix = "model" + std::to_string(slot) + "/";
        folders[slot] = {file("day/scene10", prefix + "day/scene10.mp4"), file("day/scene2", prefix + "day/scene2.mov"), file("day/scene1", prefix + "day/scene1.mp4"), file("night/scene1", prefix + "night/scene1.mp4")};
    }
    folders[1].erase(folders[1].begin() + 1); // day/scene2 missing
    folders[2].push_back(file("night/scene1", "duplicate.mov"));
    auto multi = matchFolderScenes(folders);
    require(multi.error.empty() && multi.initialIndex == 0 && multi.scenes.size() == 4, "folder union sorted by relative key");
    require(multi.scenes[0].paths[3] == "model3/day/scene1.mp4", "slot order");
    require(!multi.scenes[1].complete() && multi.scenes[1].paths[1].empty(), "missing file is not substituted");
    require(multi.scenes[2].complete() && multi.scenes[2].paths[0] == "model0/day/scene10.mp4", "scene10 match");
    require(!multi.scenes[3].complete() && multi.scenes[3].paths[2].empty(), "duplicate keys are ambiguous");
    require(multi.nextComplete(0, 1) == 2 && multi.nextComplete(2, -1) == 0, "navigation skips incomplete scenes in both directions");
    require(multi.nextComplete(0, -1) == -1 && multi.nextComplete(2, 1) == -1, "navigation does not wrap");
    require(matchFolderScenes({{}, {file("s", "x")}}).initialIndex == -1, "empty model folder");
    require(!matchFolderScenes({}).error.empty(), "no folders rejected");

    auto numbered = matchModelFolders({
        {file("day/00_luna", "luna/00.mp4"), file("day/02_luna", "luna/02.mp4"),
         file("day/07_luna", "luna/07.mp4"), file("night/00_luna", "luna/night/00.mp4")},
        {file("day/00_pocket", "pocket/00.mp4"), file("day/05_pocket", "pocket/05.mp4"),
         file("day/07_pocket", "pocket/07.mp4")}});
    require(numbered.scenes.size() == 5 && numbered.scenes[0].name == "day/00", "numbered fallback keeps subfolders");
    require(numbered.nextComplete(0, 1) == 3 && numbered.scenes[3].paths[1] == "pocket/07.mp4",
            "numbered fallback skips missing scenes rather than shifting slots");
    const auto exact = matchModelFolders({{file("00_same", "a.mp4"), file("00_other", "x.mp4")},
                                          {file("00_same", "b.mp4")}});
    require(exact.scenes[exact.initialIndex].name == "00_same", "complete exact matches take precedence");

    // Five files per scene, four selected from the second group in noncontinuous order.
    std::vector<SceneFile> files;
    for (int scene = 0; scene < 4; ++scene) {
        for (int model = 0; model < (scene == 3 ? 3 : 5); ++model) {
            const auto name = "scene" + std::to_string(scene) + "_model" + std::to_string(model);
            files.push_back(file(name, name + ".mp4"));
        }
    }
    auto stride = makeStrideScenes(files, {9, 5, 7, 8}, 5);
    require(stride.initialIndex == 1 && stride.scenes.size() == 4 && stride.error.empty(), "selected second group");
    require(stride.scenes[1].paths == std::vector<std::string>{"scene1_model0.mp4", "scene1_model2.mp4", "scene1_model3.mp4", "scene1_model4.mp4"}, "noncontinuous model offsets");
    require(stride.scenes[0].paths[1] == "scene0_model2.mp4" && stride.scenes[2].paths[3] == "scene2_model4.mp4", "fixed stride in both directions");
    require(!stride.scenes[3].complete() && stride.nextComplete(2, 1) == -1, "incomplete last group disabled");
    require(stride.nextComplete(1, -1) == 0, "can navigate earlier than selected seed");
    require(!makeStrideScenes(files, {4, 5}, 5).error.empty(), "cross-group selection rejected");
    require(!makeStrideScenes(files, {15, 16}, 5).error.empty(), "incomplete seed rejected");
    require(!makeStrideScenes(files, {0, 0}, 5).error.empty(), "duplicate index rejected");
    require(!makeStrideScenes(files, {-1}, 5).error.empty(), "negative index rejected");
    require(!makeStrideScenes(files, {18}, 5).error.empty(), "out of range index rejected");
    require(!makeStrideScenes(files, {0}, 0).error.empty(), "zero stride rejected");
    require(!makeStrideScenes(files, {}, 5).error.empty(), "empty selection rejected");
    require(makeStrideScenes(files, {0, 1, 2, 3, 4, 5, 6, 7}, 8).scenes[0].paths.size() == 8, "up to eight models");
    require(!makeStrideScenes(files, {0, 1, 2, 3, 4, 5, 6, 7, 8}, 10).error.empty(), "more than eight rejected");

    auto single = matchSingleFolderScenes({
        file("00_Pocket4P_clip", "00_Pocket4P_clip.mp4"),
        file("00_Pocket4_clip", "00_Pocket4_clip.mp4"),
        file("00_Pocket3_clip", "00_Pocket3_clip.mp4"),
        file("00_Luna_clip", "00_Luna_clip.mp4"),
        file("01_Pocket4P_clip", "01_Pocket4P_clip.mp4"),
        file("01_Luna_clip", "01_Luna_clip.mp4"),
        file("10_Pocket4_clip", "10_Pocket4_clip.mp4"),
        file("10_Luna_clip", "10_Luna_clip.mp4"),
        file("02_A_clip", "02_A_clip.mp4"),
        file("02_B_clip", "02_B_clip.mp4"),
        file("02_C_clip", "02_C_clip.mp4"),
        file("02_D_clip", "02_D_clip.mp4")});
    require(single.error.empty() && single.initialIndex == 0 && single.scenes.size() == 4,
            "single folder auto groups by numeric prefix");
    require(single.scenes[0].name == "00" && single.scenes[1].name == "01"
        && single.scenes[2].name == "02" && single.scenes[3].name == "10", "numeric group order");
    require(single.scenes[0].paths == std::vector<std::string>{
                "00_Luna_clip.mp4", "00_Pocket3_clip.mp4", "00_Pocket4_clip.mp4", "00_Pocket4P_clip.mp4"},
            "model token natural order and equal slot width");
    require(single.scenes[1].paths.size() == 2 && single.scenes[2].paths.size() == 4,
            "single-folder scenes may have different participant counts");
    require(single.nextComplete(0, 1) == 1 && single.nextComplete(2, 1) == 3,
            "single-folder complete scenes navigate forwards");
    require(single.nextComplete(3, 1) == -1 && single.nextComplete(3, -1) == 2,
            "single-folder navigation stops at the end and steps backwards");
    auto unnumbered = matchSingleFolderScenes({file("B_take", "b.mp4"), file("A_take", "a.mp4")});
    require(unnumbered.scenes.size() == 1 && unnumbered.scenes[0].name == "All videos"
        && unnumbered.initialIndex == 0 && unnumbered.scenes[0].paths[0] == "a.mp4",
        "un-numbered folder becomes one naturally ordered comparison");
    std::vector<SceneFile> tooMany;
    for (int i = 0; i < 9; ++i) tooMany.push_back(file("03_model" + std::to_string(i), "m" + std::to_string(i) + ".mp4"));
    require(matchSingleFolderScenes(tooMany).initialIndex == -1, "single-folder group over eight slots is not loaded");
    require(!matchSingleFolderScenes({}).error.empty(), "empty single folder rejected");
    std::cout << "PASS: natural order, 4-folder matching, missing/duplicate handling, 5-stride/4-model selection, boundary and invalid cases\n";
}
