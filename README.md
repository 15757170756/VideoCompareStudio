# VideoCompare Studio

VideoCompare Studio 是一款 Windows 桌面视频对比工具。它可以在一个窗口里同步对比最多 8 路视频，适合相机横评、不同算法版本的画质检查，以及超分、去噪和 JDD 结果复核。

[v0.3.1-preview.2 图解手册（Word）](docs/VideoCompareStudio-中文使用手册.docx) · [English documentation](README.en.md) · [开发状态](PROJECT_STATUS.md) · [场景导航细节](docs/scene_navigation.md)

## 播放性能与诊断

直接打开程序即可使用自动策略。四路统一网格会在启动主时钟前短暂预缓冲。实测的 RTX 4060 Ti 使用三个交换链缓冲区。实测的 N150 在缩小显示 HDR Vivid 时使用 GPU 双线性采样，放大检查时把可见源 ROI 直接采样到显示尺寸目标（不再生成 4K 中间纹理）。缩小预览与默认滤镜的细节会有差别。做固定画质对比时可在启动前设置 `VCS_VIVID_VIEWPORT=0`。详见[两台机器的实测和回退方法](docs/playback_validation_zh.md)。

[采集说明](docs/gpu_profile_usage_zh.md) · [四路 HDR 排查和复测数据](docs/gpu_profile_zh.md)。普通启动关闭统计，统一网格启用共享上下文调度和 DXGI 就绪检查。将 4K30 HDR Vivid 样片拖到诊断包内的 `Test-Vivid.cmd` 可以自动对照新旧调度。诊断包可用 `profile_gpu.cmd` 测四路 P8.4，或用 `Manual.cmd` 保留手动换组期间的记录。

## 快速开始

1. 解压完整便携目录，运行 `VideoCompareStudio.exe`。如需从源码获得可执行文件，见下面的构建步骤。
2. 点 **添加视频**，或把视频拖到格子里。按空格播放或暂停，左右键逐帧查看。
3. 左击两路画面，细红框会标出对比组合。按住 Shift，先选的窗口会显示后选的画面，松开恢复。再点第三路会替换最早选中的一路。右侧 **检查器** 仍可选择并排、分界擦除、叠加、交替显示或差异预览。
4. 普通窗口模式的顶栏有 **截图 (F12)** 按钮：只保存当前视频网格（各路画面和画面内 HUD，不含工具栏、侧栏、时间轴或桌面）为 PNG；窗口模式按 F12 效果相同。按 F11 进入全屏，F12 仍保存当前屏幕的 SDR PNG。鼠标移到左上角可关闭 **联动缩放与平移**，分别调整画面位置来手动对齐。
5. 点左侧 **窗口助手**，在同一个对话框批量编辑各路备注。画面左上角显示原始文件名，长文件名会自动换行。备注用红字显示在文件名后面，普通窗口、全屏和换组都使用同一份备注。留空可清除该路备注。

界面默认使用简体中文。需要用英文运行自动化脚本时，可在启动前设置 `VCS_UI_LANGUAGE=en`。

## 批量对比多个场景

在左侧 **文件夹** 顶部粘贴路径并按回车。

| 素材怎么放 | 怎么打开 |
| --- | --- |
| 所有视频在一个文件夹 | 选 **单文件夹**，粘贴 `G:\tmp\横评对比` 这样的文件夹路径并回车。程序按文件名开头的编号（如 `00_`、`01_`、`02_`）自动分组，同编号的视频一起对比，并自动加载第一组；每个编号下的机型/路数可以不同。 |
| 每个机型或模型一个文件夹 | 选 **多个文件夹**，依次粘贴或浏览各机型文件夹（例如 `G:\tmp\多文件夹\luna_ultra`、`pocket3`、`pocket4`、`pocket4p`）。输入路径后立即加入并自动加载第一组，不需要右键或手动选文件。文件夹列表用 **−** 删除一个机型，再输入别的机型即可替换并自动重载；**↑ / ↓** 调整槽位。优先按相同文件名匹配，没有完整同名组时按 `00_`、`02_` 这类编号匹配，只显示各路齐全的组。 |
| 已有对比配置 | 粘贴 `.vcset.json` 的完整路径并回车，打开保存的对比组。 |

场景导航激活后，**← / →** 切换整组，**Ctrl + ← / →** 逐帧；到第一组/最后一组停住，不循环。首次成功打开一套文件夹对比时，程序会把整套场景自动保存为 `.vcset.json`，放在 EXE 同目录的 `video_cmp_json`；模型文件夹增删或换序后也会为新配置自动保存。用 **打开清单** 或粘贴 JSON 路径可以重新打开，回到保存的起始场景后可以继续逐组切换、播放和缩放。JSON 记录路径和分组，分享时对方也需要有素材，路径不同可以重新定位文件夹。

## 播放与色彩

- Grid 视图默认完整显示、**不裁切**。宽高比相同的多路会组成一个与源同比例的网格并整体居中，剩余黑边只留在整块网格外侧，因此相邻视频仍然边到边无间隙（窗口比例与视频不同时才在外侧看到黑边）。源宽高比不同时，其他格子只能按自身比例留边。顶部的 **裁切填满** 仍可手动开启，会等比放大并裁掉边缘铺满每个格子。手动放大后，右击画面可重置视图。
- CPU 软解预览按每帧原始宽高生成，放大前也保留原始尺寸。画面信息中的箭头表示源尺寸和显示尺寸。多路 4K 软解会占用更多内存和上传带宽。离线导出仍按导出设置处理。
- 暂停时把鼠标移到视频画面上，会按实际显示/缩放位置显示源像素：坐标、原始 YUV 码值（10-bit 保持 0–1023）以及按源矩阵和 Full/Limited Range 换算的源 RGB。数值取自原始解码帧而非缩小后的预览或屏幕；HDR 只显示未 Tone Mapping 的源编码值。黑边不显示读数。
- 兼容的素材使用 FFmpeg D3D11VA 硬解。显卡按 DXGI 的性能顺序选择。原生 D3D11/libplacebo 构建可直接使用支持着色采样的解码表面，或在 GPU 内复制到可采样纹理后完成 HDR 转 SDR。显卡或素材不支持时会回退。实际帧率取决于编码、驱动、输出模式和磁盘。
- **色彩 → 自动匹配显示器** 根据 Windows 的显示输出状态选择 HDR 或 SDR 预览。Dolby Vision、HDR10+ 和 HDR Vivid 的元数据使用范围见英文文档。
- 差异预览可用于定位画面差异。HDR 预览的差异指标基于映射后的画面。
- **导出…**：默认 Grid 模式会导出当前屏幕画面——所有可见视频、各路当前的放大/平移和 **裁切填满** 状态，2/3/4…路都会一起导出。输出使用最大的源分辨率和最高源帧率（本机素材为 3840×2160、29.97 fps）。HEVC 10-bit 素材输出 HEVC Main10 10-bit 4:2:0，优先用 NVIDIA NVENC GPU，不可用时回退 CPU libx265；其他素材用 libx264。放大使用 swscale Lanczos 重采样，不会凭空增加原素材没有的细节。并排/擦除/叠加等双路比较模式仍按参考/对比两路导出。导出仍无音轨、无 HDR 输出；编码流虽可为 10-bit，合成用的 QImage 仍是 8-bit RGB。逐帧导出速度与实时播放速度不同。

## 记录播放卡顿或卡死

在便携版目录的 PowerShell 中运行 `.\VideoCompareStudio.exe --diagnostics`，然后打开素材复现。日志保存在 `%LOCALAPPDATA%\VideoCompareStudio\logs`，文件名包含启动时间和进程编号。每次诊断最多保留两段日志。

- `VCS_ADAPTER` 记录实际使用的显卡，`VCS_DECODER` 和 `VCS_DECODER_POOL` 记录解码方式和硬解纹理池。
- `VCS_MEMORY` 以字节记录进程内存、GPU 本地和非本地内存的用量与预算。`-1` 表示无法采集。
- `VCS_STAGE` 中的阶段耗时以微秒记录，涵盖解码、共享锁等待、合成和 DXGI 呈现。`VCS_UI_STALL` 记录界面未响应的时长及最后进入的阶段。

## 源码构建

需要 Windows 10/11 x64、Visual Studio 2022 的 C++ 桌面开发工具、CMake 3.24+、Qt 6 MSVC x64（Widgets、Concurrent、LinguistTools），以及含头文件、导入库和 DLL 的 FFmpeg x64 发行包。HDR 预览需要 FFmpeg 提供 libplacebo 滤镜。原生 D3D11/libplacebo 为可选构建，配置和便携打包步骤见 [英文文档](README.en.md)；1.0 Release 已启用原生路径。libplacebo 源码现以固定 commit 作为 `3rdparty/libplacebo` 子模块，构建步骤见 [原生 D3D11/libplacebo 构建](docs/native_libplacebo_build.md)。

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
