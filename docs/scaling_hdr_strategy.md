# 缩放与多路 HDR 渲染策略（2026-12-20）

## 当前 Gaps（窗口有间隙，全屏没有）

间隙不是新缩放裁剪代码造成的。commit `3f7fb93`（12 月 18 日）移除了多路 Grid 的自动 Fill：视频比例与窗口格子比例不同时，Fit 模式会留下黑边。全屏 2×2 时如果整屏是 16:9，每个格子也恰好是 16:9，所以看起来没问题；窗口最大化或带侧栏时格子不是 16:9，就会露出上/下或左/右黑边。

现在恢复为：Grid 中可见源超过 1 个时默认 **Crop to fill**（保留比例，裁掉伸出格子的边，四路边到边无间隙）；用户点击 **裁切填满** 后的选择在本次会话中保留；单路或非 Grid 对比模式默认完整画面。`unified_grid_widget` 和覆盖率测试仍使用显式 `setFillMode()`，不依赖主窗口默认值。验证截图 `out/verify-1219/fill-fixed-4vivid/screen.png` 为 3840×2160 桌面上四路 HDR 的窗口最大化画面。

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
2. **一次 GPU pass 完成 YUV→RGB、矩阵/范围、tone map/gamut、缩放、dither。** 解码器保持 D3D11VA P010/NV12，libplacebo 直接采样原始平面，不生成源尺寸 RGB 中间帧、不下载到 CPU。当前 HDR native 路径已经是这条结构；Vivid viewport 的 `upscaler/downscaler=NULL`（bilinear）是 N150 性能妥协，不是质量目标。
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
5. **当前可验证结论：** N150 四路 4K30 HDR Vivid 关闭质量核时达到约 30 fps（1/2/4 路均有录像）；替代 `hermite/bicubic/quality` 在 4 路时只有 9.47/13.27/7.74 mapped fps。若要把 N150 的 HDR 质量档做到 30 fps 以下可接受，应继续找便宜的 area/双线性预处理或只在暂停时用高质量核；默认应继续保实时。N150 上 DV 的当前实测需要重新做（之前数字早于 waitable 回退修复）。

下一步实现优先：先把质量核做成可切换的单遍渲染档位（不改变现有 HDR path），在 N150/RTX 上量帧时；13700/8700 必须上机测，不以“支持硬解 API”代替 P010/422 的实测。
