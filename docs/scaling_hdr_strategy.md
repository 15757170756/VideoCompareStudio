# 缩放与多路 HDR 渲染策略（2026-12-20）

## 零间隙的 Fit 布局（2026-12-20）

间隙来自 `3f7fb93` 默认改成 Fit 后仍把整个可用区域直接切成 cells：当窗口/带侧栏区域的宽高比和视频不同，每个格子也变了比例，画面在各自格子内留黑边，于是相邻画面之间出现缝隙。全屏 2×2 在整屏恰为 16:9 时格子也是 16:9，所以没有缝隙。Crop to fill 能盖掉缝隙，但它会裁掉内容，不适合作为默认。

现在的做法是 **完整画面、不裁切、内部零间隙**：

- `UnifiedGridView::gridContentRect` 用源宽高比（多路时以首个有 HUD 的源为基准）求整块网格的目标矩形：先用 `cellW = target.width / columns` 求 `cellH = round(cellW / aspect)`，若超过行高则用 `cellH = target.height / rows` 反求 `cellW`，整块按 `columns × rows` 精确居中。多出的空间留在整块网格的外侧，不再出现在画与画之间。
- `D3D11Compositor::composeGrid` 增加 origin 参数，所有 cell viewport 加同一个 origin；HUD、对比覆盖层、边框、`tileRect` 命中测试和 `sourcePixelAt` 的坐标映射都用同一个 content rect，避免画面与鼠标/像素面板错位。`previewContentSize` 也改用实际 content cell 大小而不是整块 widget / columns。
- 默认 `Crop to fill` 关闭并保持原样可用：开启后仍按格子等比裁边铺满。宽高比不同的源无法同时满足“不裁切”和“全部边到边”：其他格子仍按自身比例在 cell 内留边（基准按首个源），这是几何约束。
- 新 `unified_grid_widget` 检查：四张 2.4:1 图在 16:9 目标中 Fit 后，两行在 y 接缝处相邻颜色连续，top/bottom 的黑边只出现在 grid 外侧。3840×2160 桌面上四路 HDR 的窗口最大化实拍在 `out/verify-1219/fit-gapless-4vivid/screen.png`。最终 Release SHA-256 和 gate 数字见 [playback_validation_zh.md](playback_validation_zh.md)。

## mpv 的做法（本地源码 F:\GitHub_Repository\video_cmp\mpv）

`DOCS/man/options.rst` 的 GPU renderer 选项与源码一致：

- `vo=gpu` / `vo=gpu-next` 用 GPU shader 渲染；`vo=gpu-next` 建立在 libplacebo 上。
- 默认 upscaler 是 `lanczos`；默认 downscaler 是 `hermite`。`--scale`/`--dscale` 可单独改成 `bicubic`、`catmull_rom`、`mitchell`、`ewa_lanczos` 等。
- `--correct-downscaling` 默认开启：使用卷积核下采样时按缩小比例加宽核，减少锯齿/漏采样，代价是更多采样。`--linear-downscaling` 默认开启（需要至少 16-bit FBO）；`--sigmoid-upscaling` 默认开启以减轻上采样振铃。`--fast` profile 才会把 upscaling 降到 bilinear，文档明确称其质量很低。
- 文档中 `bicubic` 对应 B=1/C=0 的 cubic；`hermite` 是半径 1 的 cubic，更快但可能 blocky；`ewa_lanczos`（Jinc）较慢但质量很好。下采样不应只把 bilinear 的采样点减少。
- `--tone-mapping=auto` 在 `vo=gpu` 映射为 BT.2390、在 `vo=gpu-next` 映射为 spline；`--hdr-compute-peak=auto` 在 compute shader/SSBO 可用时才逐帧计算 HDR peak（动态 tone mapping），低端设备可以关闭以省算力。`--target-peak`、`--target-prim`、`--target-trc` 与 `--target-colorspace-hint` 决定输出目标。
- mpv 是按**输出帧尺寸**做 GPU 滤镜链（同时做缩放、色域/亮度映射、dither），而不是先生成 3840×2160 的 RGB 再缩到屏幕。多路 HDR 的总着色像素数因此由窗口/屏幕的可见格子的总像素决定。

VLC 的本地源码这次没有（没有下载），没有核对它的默认 scaler；不把网上的版本差异说法当成确定结论。libplacebo 也提供 VLC 可选的 Vulkan 视频输出路径（外部资料）。本项目的直接参照以本地 mpv 源码/手册和 FFmpeg libplacebo 滤镜为准。

## 本项目的渲染策略

1. **始终按实际显示尺寸渲染。** 每个 tile 的目标 = 当前格子物理宽高按 Fit/Fill 和 DPR 得到的视频区域，而不是源分辨率。1920×1080 全屏单路 16:9 的目标就是 1920×1080；四路 2×2 就是每格 960×540；8 路时更小。总着色像素约等于整屏可见像素（约 2.1 M @1080p、3.7 M @1440p、8.3 M @4K，减去 UI 占用），不随源是 4K 而乘 source 像素数。
2. **一次 GPU pass 完成 YUV→RGB、矩阵/范围、tone map/gamut、缩放、dither。** 解码器保持 D3D11VA P010/NV12，libplacebo 直接采样原始平面，不生成源尺寸 RGB 中间帧、不下载到 CPU。D3D11VA 的 SDR 与 HDR 在 Grid 的 native preview 现在都走这条结构（前提是没有 comparison preview 请求、输出为 SDR、target hint 与源尺寸不同）；N150 的 bilinear 是 low-power 性能妥协，不是质量目标。
3. **缩放分级：**
   - 高画质：mpv 默认同类的 Lanczos/EWA-Lanczos 上采样 + 正确加宽卷积核的下采样、linear-light 下采样与 anti-ringing；仅在有 GPU 预算/静止放大查看时使用。
   - 平衡：Catmull-Rom/Bicubic 或 Hermite，`correct_downscaling` 仍应有；4 路 4K60 HDR 这类场景优先保留 30/60 帧而不是最高核。
   - 快速：bilinear/内置 bicubic 直接采样。仅在低端 GPU 必须实时时使用，并在 UI/文档说明画质降级。
   下采样倍数是 `源宽/显示区域宽` 和 `源高/显示区域高`，不是一律 2 倍：4K 单路→1080p 是 2×，四格 4K→960×540 是 4×。
4. **HDR 多路：**
   - 使用静态 HDR metadata 的 tone map 作为默认；关闭逐帧 peak 计算（compute shader 成本在 4–8 路叠加很重），必要时为单路/暂停查看提供高质量模式。
   - 能输出 HDR（HDR10/scRGB）且显示器支持时优先 pass-through/显示端 tone map，避免每路都做 HDR→SDR；混合 SDR/HDR 时不能为了省事共享错误的色彩空间。
   - 一个共享 D3D11 context + 一个统一网格 swapchain/呈现（已有）。每路独立解码，但按格子总像素预算；不逐格创建 4K RGB 中间层。
   - 质量/帧率自动分级：以 1–2 秒 GPU/呈现间隔为依据，先降低 scaler 核与内部目标，再考虑降帧；界面可显式选画质档。
   - 8 路 4K60 HDR 的解码/带宽本身对 13700 核显、8700 UHD 630 都很重；不能先承诺 4 路 4K60 HDR 实时。13700 与 8700 必须实测解码、内存带宽、tone-map 三者的瓶颈后再写门槛。
5. **已采用的默认与 N150 例外：** libplacebo D3D11 预览显式使用上采样 Lanczos、下采样 Hermite（mpv 默认，anti-alias 保持开启，按倍率加宽卷积核）；Hermite 是 B=0、半径 1 的快速 cubic，B=1、半径 2 的 Bicubic 作为可选但更慢。这个默认现在同时覆盖 D3D11VA 的 SDR 与 HDR、HLG/PQ/DV/4:2:2；source target 不再封顶在源尺寸，放大时也用 libplacebo Lanczos。`UnifiedGridView::previewContentSize` 与 `D3D11VideoWidget::contentSizeHint` 都按显示 target 返回；`D3D11Compositor` 的最终整图绘制和无法走 native path 的 Software/VideoProcessor fallback 仍是各自路径。**N150 的 low-power fast profile 默认 bilinear**（所有 native preview，target≠source）：bicubic 质量档的 scaler3 presented/s 为 1 路 3.55、2 路 1.48、4 路每路 5.84；bilinear 1 路 29.95、4 路 26.01；早先 scaler2 的 `quality`（=Hermite 下采样）四路 presented 6.36。设 `VCS_VIVID_SCALER=mpv` 可强制质量档；`bilinear`/`hermite`/`bicubic` 是快速测量档。RTX 四路 4K60 SDR 实拍 60.2 fps/格；RTX 四路 4K60 DV gate 60.00 fps。

下一步实现优先：把 software decode / comparison preview 的 swscale 路径也接到同一缩放策略；13700/8700 必须上机测，不以“支持硬解 API”代替 P010/422 的实测。
