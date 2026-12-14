# VideoCompare Studio

VideoCompare Studio 是一款 Windows 桌面视频对比工具。它可以在一个窗口里同步对比最多 8 路视频，适合相机横评、不同算法版本的画质检查，以及超分、去噪和 JDD 结果复核。

[中文图解使用手册（Word）](docs/VideoCompareStudio-中文使用手册.docx) · [English documentation](README.en.md) · [开发状态](PROJECT_STATUS.md) · [场景导航细节](docs/scene_navigation.md)

## 快速开始

1. 解压完整便携目录，运行 `VideoCompareStudio.exe`。如需从源码获得可执行文件，见下面的构建步骤。
2. 点 **Add videos**，或把视频拖到格子里。按空格播放或暂停，左右键逐帧查看。
3. 点右侧 **INSPECTOR**，选择并列、分割、擦除、叠加或差异预览。按住 Shift 可以临时在参考格里显示候选画面。
4. 按 F11 进入全屏，F12 保存当前屏幕的 SDR PNG。鼠标移到左上角可关闭 **Link zoom/pan**，分别缩放和平移画面来手动对齐。
5. 点左侧 **Edit name…**，从菜单选择要改名的一路。**Videos** 和 **Folders** 都能用这个入口，也可以在 **Videos** 列表右击视频改名。名称会取代画面左上角的 A、B 等字母，在普通窗口、全屏和换组后都保留。留空可恢复字母。

## 批量对比多个场景

在左侧 **Folders** 顶部粘贴路径并按回车。

| 素材怎么放 | 怎么打开 |
| --- | --- |
| 所有视频在一个文件夹 | 按住 Ctrl 选择需要的文件，右键 **Open selected together**。如果每个场景有 5 个结果、只选择其中 3 个，将 **Files per scene** 设为 5。切换时仍取每组中选定的三个位置。 |
| 每个机型或模型一个文件夹 | 右键各文件夹并选 **Add to comparison (CMP)**。可以依次粘贴不同位置的文件夹路径，加入顺序决定 A、B、C、D。优先按相对文件名配对。没有完整同名组时，尝试按 `00_`、`02_` 这样的场景编号配对。场景列表只显示各路都齐全的组。素材等量且顺序一致时，也可以选择按文件顺序配对。 |
| 文件名带场景号和机型 | 选 **Single folder / by name**。例如 `00_Luna_clip.mp4` 与 `00_Pocket3_clip.mp4` 属于场景 00。缺少任一所选机型的场景会被跳过。 |
| 已有对比配置 | 粘贴 `.vcset.json` 的完整路径并回车，打开保存的对比组。 |

场景导航激活后，**← / →** 切换整组，**Ctrl + ← / →** 逐帧。首次成功打开一套文件夹对比时，程序会把整套场景自动保存为 `.vcset.json`，放在 EXE 同目录的 `video_cmp_json`。用 **Load set** 或粘贴 JSON 路径可以重新打开。JSON 记录路径和分组，分享时对方也需要有素材，路径不同可以重新定位文件夹。

## 播放与色彩

- 兼容的素材使用 FFmpeg D3D11VA 硬解，四路 4K 预览可使用一个 D3D11 交换链。实际帧率取决于编码、显卡、输出模式和素材所在的磁盘，机械盘上首次换组仍可能短暂掉帧。
- **Color → Auto (monitor)** 根据 Windows 的显示输出状态选择 HDR 或 SDR 预览。HDR 经 GPU 色调映射后可在 SDR 显示器上查看。Dolby Vision、HDR10+ 和 HDR Vivid 的元数据使用范围见英文文档。
- 差异预览可用于定位画面差异。HDR 预览的差异指标基于映射后的画面。
- 当前比较导出为 SDR MP4，逐帧导出速度与实时播放速度不同。

## 源码构建

需要 Windows 10/11 x64、Visual Studio 2022 的 C++ 桌面开发工具、CMake 3.24+、Qt 6 MSVC x64（Widgets、Concurrent），以及含头文件、导入库和 DLL 的 FFmpeg x64 发行包。HDR 预览需要 FFmpeg 提供 libplacebo 滤镜。原生 D3D11/libplacebo 为可选构建，配置和便携打包步骤见 [英文文档](README.en.md)。

在 Visual Studio 2022 x64 Developer PowerShell 中运行，将示例路径替换为本机安装位置：

```powershell
$env:Qt6_DIR = "C:\Qt\6.8.3\msvc2022_64\lib\cmake\Qt6"
$env:FFMPEG_ROOT = "D:\SDK\ffmpeg-shared"

cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DQt6_DIR="$env:Qt6_DIR" -DFFMPEG_ROOT="$env:FFMPEG_ROOT" -DBUILD_TESTING=ON
cmake --build build --config Release --parallel

$env:PATH = "$env:FFMPEG_ROOT\bin;C:\Qt\6.8.3\msvc2022_64\bin;$env:PATH"
ctest --test-dir build -C Release --output-on-failure
```

本仓库包含源码、测试和文档。发布便携二进制包前，请检查 Qt、FFmpeg、libplacebo 等依赖各自的分发要求。
