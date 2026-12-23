# 导出当前画面（2/3/4…路，原始分辨率）

## 什么时候导出什么

- **Grid（默认网格）**：点顶部 **导出…** 会导出“现在屏幕上的画面”：
  所有可见路数一起进入输出（2 路→1×2，3 路→1×3，4 路→2×2，5–6 路→2×3，
  7–8 路→2×4），每一路使用自己当前的放大/平移，**裁切填满** 开关也按当前状态
  生效。导出范围是所有活动视频在当前对齐下共同覆盖的时长。
- **Split / Wipe / Overlay / Blink / Difference**：仍导出选中的参考/对比两路，
  使用当前比较模式、擦除位置、叠加透明度、交替状态和两路各自的视图。
- 普通窗口和 CLI 的 `--export-mode` 双路导出，窗口 UI 现在都请求原始源分辨率；
  双路 CLI 的旧默认仍是 1280 长边（可传 `--export-max-dimension 0`）。

## 输出规格

- **分辨率**：取活动视频中最大的源宽高。实测 4 路 3840×2160 输入，输出就是
  3840×2160；两路/三路也仍是 3840×2160 画布，并按预览的 Fit 规则居中：
  两路内容约 3840×1080（上下黑边），三路约 3840×720（上下黑边），
  四路完整填满 2×2 网格。源宽高比不同或打开 **裁切填满** 时按预览规则处理。
- **帧率**：Grid 视图取活动视频中的最高源帧率，限制在 1–60 fps（实测 29.9697）。
- **颜色**：SDR BT.709 输出；HDR 源仍先经过原有的 SDR BT.709 色调映射。
  仍没有音轨，也不输出 HDR。
- **编码**：只要活动源里有一路是 HEVC 10-bit（Main10），输出就选 HEVC Main10
  10-bit 4:2:0（`yuv420p10le`）。在本机 RTX 4060 Ti 上优先使用
  **GPU `hevc_nvenc`**（内部 P010LE）；打不开时回退 **CPU `libx265`**，再回退
  `libx264` 8-bit。不是 10-bit HEVC 的素材走 libx264（CRF 20）；最后的
  兜底是 MPEG-4 Part 2。完成对话框会显示实际编码器、位深和 GPU/CPU。
  **解码仍是 CPU 软件解码**。
- 编码质量：NVENC 用 `preset=p5`、`rc=vbr`、`cq=22`；libx265 用 `preset=fast`、
  CRF 20；libx264 用 `veryfast`、CRF 20。编码器不复制源文件码率；码率会随画面
  内容变化，源码率 50–80 Mbps 并不等于导出一定也是这个码率。
- **10-bit 流与 8-bit 合成**：导出流是 10-bit，但导出合成用的 QImage 仍是
  8-bit RGB（软件解码→QImage），所以这不是保留 10-bit 源精度的 HDR 分析级
  导出。

## 放大是什么算法，损失大吗

导出在 CPU 上用 **swscale Lanczos**（`SWS_LANCZOS | SWS_ACCURATE_RND`）把
当前视图的源裁剪区域重采样到目标格子；这和硬件预览的 libplacebo Lanczos
属于同一质量等级。它不是 AI 超分，不会创造源画面里没有的细节：

- 4 路网格在 3840×2160 画布下每路 1920×1080，相比 4K 源实际是 2× 缩小，
  信息仍然足够，损失主要是重采样和编码损失。
- 4 路时 1.44× 放大的源 ROI 约 2667×1500，输出仍为 1920×1080；相对原始源
  仍是缩小，只是比不放大更接近原始像素。
- 放到 6.92× 时 ROI 约 555×312，要插值到 1920×1080（约 3.46× 放大），
  清晰度上限就是这 555×312 的采样信息，插值只能让它看起来平滑，不能恢复
  真实细节；放大倍数越高越软，这是放大本身的损失，不是导出独有的。

## 无界面验证与可重复步骤

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export_view.ps1
```

脚本使用真实 4K 素材（默认自动找 `G:\tmp` 下含
`00_Luna_VID_20260627_154323_339.mp4` 的目录），输出到
`out\verify-1219\export-view\`，共 **84 项检查**：

1. 用 `--export-view` 导出 2、3、4 路（每路 0.3 s）。
2. 每次都用 ffprobe 确认 3840×2160、HEVC Main10、`yuv420p10le`、
   29.97 fps、预期帧数、BT.709 标签，且 stdout 报告 `hevc_nvenc`/GPU
   （无 GPU 时允许 `libx265`/CPU）。
3. 用 ffmpeg `cropdetect` 确认 2 路/3 路/4 路 Fit 布局的黑边与预览一致，
   并确认每一格都不同（不是只重复第一路）。
4. 额外导出 1.44× 四路视图，确认它改变画面，且与从原始源中心裁剪后
   Lanczos 缩放的参考图一致（实测 PSNR 39.09 dB）。
5. 额外导出 2 路 **裁切填满**，确认输出铺满整张 2160 行画布。

窗口 UI 路径：打开 2/3/4 路（或场景）→ 按当前需要的放大/平移 →
**导出…** → 选择 MP4 路径 → 等待状态栏进度结束。会弹出完成对话框，里面
显示分辨率、帧率、帧数、编码器和位深。保存对话框的标题仍是
`Export comparison as MP4`，但 Grid 模式生成的是上述全部路数的当前画面。

## CLI

```powershell
VideoCompareStudio.exe --export-out out\grid.mp4 --export-view `
  --export-start 0 --export-end 2 --export-view-scale 1.44 `
  --export-input clip1.mp4 --export-input clip2.mp4 `
  --export-input clip3.mp4 --export-input clip4.mp4
```

- `--export-input` 可重复 1–8 次；`--export-view` 走 Grid 多路路径。
- `--export-view-scale` 是无界面测试用的统一缩放；窗口 UI 使用每一路自己的
  zoom/pan。
- `--export-view-fill` 对应 **裁切填满**。
- Grid 视图路径始终使用源分辨率和源最高帧率，不理会旧的
  `--export-max-dimension` 默认 1280。

## 实测记录（2026-12-23）

- `scripts\validate_export_view.ps1`：**84/84 passed**，exit 0；
  输出日志 `out\verify-1219\export-view-validation.txt`。
- 2/3/4 路和 1.44×、2 路 Fill 全部是 3840×2160、HEVC Main10、
  `yuv420p10le`、29.97 fps；实际编码器 `hevc_nvenc` GPU。
- CTest **37/37**；`scripts\validate_scene_workflow.ps1` 重跑
  **280 checks, 0 failures**。
- 四路 4K60 Dolby Vision gate 重跑通过：4 个 run、每路 60.00 fps，
  `out\verify-1219\dv-gate-export-view-validation.txt`。
- 最终 exe SHA-256：
  `7F25CFAFFAAABD0F7A0DEF1F9307139D3659F3DAEB135D3157D3C423DBF5A44B`。
