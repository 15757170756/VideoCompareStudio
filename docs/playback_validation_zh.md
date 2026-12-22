# 四路启动与 HDR Vivid 验证（2026-12-19）

同一份 Windows x64 Release 的 SHA-256 为 `F4602D9D546F072BFDD1E29EE86E6C20922D14AA8B3BE3166B18E8AE93DC71BB`。日志路径相对本地构建目录，原片和日志不随源码分发。下文 FPS 统计应用向 DXGI 成功提交的不同有效 PTS，无法证明显示面板逐帧扫描的结果。每路独立解码同一文件。未验证不同硬盘、不同片源混播、UHD 770 或 AMD。

## RTX 4060 Ti，四路 DJI 4K60 Dolby Vision P8.4

- 冷启动有两部分开销。`src/render/d3d11_context.cpp:84–211` 的 `renderNativeHdrPreview` 在共享锁内初始化桥接并调用 libplacebo。全屏两轮冷阶段最慢的 HDR CPU 调用分别为 225.2 和 227.2 ms，其他路最长等锁 219.9 和 221.5 ms。桥接创建本身不到 0.5 ms。稳态每路提交 P95 不到 0.33 ms。首次着色器编译和驱动准备可能占用大部分时间，尚未分离。CPU 调用时间不能当作 GPU 时间。记录见 `out/nv-full/{plain,borders}/gpu-*.jsonl`。
- 旧版按槽位分批启动，首帧期间还改变布局。`src/main.cpp:386–401` 合并从 1 起连续指定的槽位。`src/app/main_window.cpp:1548–1606,1847–1876` 的 `onMediaProbeFinished` 与 `beginPlaybackWhenReady` 先等各路真实起始 PTS，再给统一网格最多 200 ms 准备两帧。等待由 UI 定时器轮询，未增加三帧队列上限。这段上限不包含探测、解码和首次着色器准备。
- 稳态也有独立的呈现瓶颈。`out/gate-vivid1/validation.txt` 第三轮仅 46.91 fps。`out/nv-pace1/a2` 稳态 A 路映射并取出 1,019 帧，但只提交了 821 个不同 PTS，就绪检查延迟 2,286 次（含重复检查）。单加缓冲区的 b1 仍只有 49.63 fps。`src/render/unified_grid_view.cpp:509–547` 的 `ensureSwapChain` 在 10DE:2803 上改为 3 个缓冲区、最多 2 个待呈现帧。`out/nv-pace2` 五轮 20 秒为 59.98–60.01 fps。代价是多一张 BGRA 缓冲区（3840×2160 约 31.6 MiB）和最多多排一帧。启动前设 `VCS_GRID_BUFFERS=2` 可恢复原配置。保留垂直同步、非阻塞 Present 和共享锁。
- `scripts/validate_portable_release.ps1` 核对构建及便携目录 exe 后，35/35 功能测试通过。最大化普通、A/C 红框交替各 30 秒，稳态四轮各路 60.00、60.00、59.93、60.00 fps，最长间隔 32.9 ms，无回退。四画面齐全后首次 PTS 变化用时 61–93 ms。从齐全开始首秒 55–57 个不同 PTS，从首次变化开始一秒 59–61 个。后者受采样边界影响。见 `out/gate-vivid2/validation.txt`。另测 3840×2160 全屏，普通 60.00 fps、红框 59.99 fps，最长间隔 24.4 和 28.0 ms。两轮稳态每路都有 RPU 记录，无队列丢弃、额外输入复制或 CPU 下载。

## Intel N150，华为 VID_20250101_095359.MP4

1920×1200 桌面全屏，HUD 开启，自动输出到 SDR。原片 3840×2160 HEVC，约 29.96 fps，长 13.48 秒。远程交互计划任务默认的低优先级会引入调度干扰，测试将播放器进程调回普通优先级。程序自身不修改优先级。每次启动约 11 秒，取关闭前最后完整统计，去掉启动 3 秒后有效窗口约 7 秒。以下结果来自 `out/n150/release1/summary.csv`。

|路数|默认两轮每路 FPS|带 GPU 查询每路 FPS|HDR GPU 中位数|预览纹理|
|---|---|---|---|---|
|1|30.07、29.92|29.87|4.72 ms|1920×1080|
|2|29.93、29.91|29.95|1.77 ms|960×540|
|4|29.97、29.91|29.84|1.51–1.70 ms|960×540|

所有优化轮稳态队列丢弃、软解、CPU 下载、额外 GPU 输入复制和回退均为 0。四路查询轮最大相邻提交间隔 65.3 ms。短片复测不能排除偶发长帧。仅关掉视口优化的单路对照为 3.42 fps，GPU 映射中位数 35.65 ms，超过每帧约 33.4 ms 的预算。两台机器实测 P010 BindFlags 都为 520，可直接采样。其他设备继续依据实际纹理标志决定是否复制。

`src/render/d3d11_context.cpp:337–343` 默认只为 8086:46D4 启用快速视口。`src/render/placebo_d3d11_input.c` 的 `render_frame` 只在使用有效 CUVA 统计且输出宽高均小于源帧时直接双线性采样。保留同一色调映射、色域处理和 CUVA 亮度统计，未实现完整创作曲线。缩小时边缘与高频细节可能不同。设 `VCS_VIVID_VIEWPORT=0` 关闭，设为 `1` 可在其他设备对照。原始硬解尺寸不变。`src/app/main_window.cpp` 的 `updateFullResolutionRoi` 在放大时把 Vivid 的可见源 ROI 直接映射到显示尺寸目标（勾选 Full-resolution ROI 时仍保留源尺寸目标），并在目标或裁剪变化时于暂停状态下按当前 PTS 刷新一次。2.49× 的 N150 复测见下文。

新增 `native_vivid_viewport` 检查发现首次解码和跳回 PTS 0 时 FFmpeg 元数据标志从 19 变为 3。`src/media/decoder_session.cpp:925–948` 的 `processDecodedFrame` 只保留首帧 CUVA 缓冲区，同源同起点且缺失时才补回。修复后两次均为 19。N150 的首帧 1080p 预览相对原缩放滤镜 RGB 平均绝对差为 2.04/255，恢复 4K 后逐像素一致。见 `out/n150/release1/roi.txt`。读回仅用于测试，不进入常规播放。

## 最终回归与补充验证（2026-12-20）

缩放修复轮的 Windows x64 Release 的 SHA-256 为 `E333ED4301DFA327157CD6DEEBEFB60F29EF77D9BAB15E2B5D69AF1A889E17F1`。加入暂停像素探针后的 Release 为 `1E4531EE8530017BEE90F162E1456A5A32640DB3ADF7194CFE27741DE31B6F69`。Fit 居中零间隙 Release `B7366124AD0A965CC67DF6080C476816A2CA2F80A2E843B67422929D0FB08E3F`：37/37 CTest，四轮 4K60 Dolby Vision 60.00/60.01/60.00/60.00 fps，回退 0（`dv-gate-fitlayout/`）。当前最终 Release `CDB0063EDA2BAAEF13F764C0B41E0EE500890F4F516C4E758DA4555C84AAFF0D`（Lanczos 上采样 / Hermite 下采样；D3D11VA SDR 与 HDR 共用 libplacebo 缩放；N150 low-power 用 bilinear fallback）37/37 CTest 通过；四轮 4K60 Dolby Vision 每路 60.00、60.00、60.00、60.00 fps，P95 18.8、19.0、20.9、19.4 ms，最长间隔 24.6、24.2、28.7、22.8 ms，回退 0，日志在 `out/verify-1219/dv-gate-upscale-final/`。`out/VideoCompareStudio-4K-HDR/VideoCompareStudio.exe` 与 `out/hdr-gpu/VideoCompareStudio.exe` 一致。下面的 FPS 仍是应用成功提交的不同有效 PTS，不是显示面板的扫描结果。

### 四路 4K60 Dolby Vision 与 36 项 CTest

- `scripts/validate_portable_release.ps1` 核对便携目录与构建目录的可执行文件后，36/36 CTest 通过，其中包含新增的 `native_pq422_upload` 和扩展后的 `native_vivid_viewport`。四轮 30 秒测试依次为无选择、选中 1/3、无选择、选中 1/3；每路 59.60、59.96、59.99、59.67 个不同帧/s，P95 间隔 20.4、20.0、20.3、20.5 ms，最长间隔 37.1、33.1、30.1、35.0 ms，0 次回退提交。日志见 `out/verify-1219/dv-gate-final/` 与 `out/verify-1219/dv-gate-final-validation.txt`。
- 这是 25 ms 静默帧延迟等待回退后的结果：先前同一台 RTX 4060 Ti 的四路原生 Dolby Vision 预览因每次孤立成功都重置等待计时，稳定在 19 fps 附近；关闭 waitable 或加入回退后才恢复到 58–60 fps。`b5960a1` 仅把这个回退条件改为 25 ms。

### 高帧率 SDR 与 10-bit 4:2:2 PQ

- `DJI_20260823151323_0041_D.MP4` 是 3840×2160、59.94 fps、10-bit BT.709 SDR。自动选路（不强制 `VCS_UNIFIED_GRID`）下，单路 20 秒为 59.88 个不同帧/s（P95 20.2 ms，最长 48.1 ms），四路 20 秒每路 59.95（P95 20.0 ms，最长 22.9 ms），回退 0。现在 `highRatePreview` 让单路高帧率 10-bit SDR / 4:2:2 PQ 也使用带节奏的统一网格。日志在 `out/verify-1219/sdr0041-1-final` 和 `sdr0041-4-final`。
- `3E2A3729.MP4` 是 3840×2160、59.94 fps、HEVC Rext 10-bit 4:2:2 PQ，仍需软件解码。新的原生预览把 CPU 解出的原始 YUV422P10LE 平面上传一次到共享 D3D11 设备，再在 GPU 上做 BT.2390 和显示尺寸输出，保持完整 4K 源栅格（不因 960×540 视口提示缩小）。单路 12 秒默认路径为 46.05 个不同帧/s，`VCS_SOFTWARE_422_GPU=0` 的旧滤镜路径为 28.85；仍低于 60 fps，不能称为实时。`VCS_TRACE_HDR_DECISION=1` 的 616/616 帧均为 `path=d3d11-sdr ... operator=bt.2390 cpu_transfer=1 fallback=0`。见 `out/verify-1219/pq422-1-final` 与 `pq422-off-1-final`。
- `native_pq422_upload` 用固定 BT.2390（`VCS_HDR_FIXED_SDR=1`，两边都关闭自适应峰值检测）对照旧软件 libplacebo 滤镜：完整 3840×2160 输出的 RGB MAE 0.108/255，最大单通道差 4；同时检查视口提示没有缩小源栅格、没有 CPU 预览，裁剪关闭后仍走原生路径。默认 PQ 自动路径与滤镜的差异包含滤镜开启、原生预览不保留的峰值检测历史，不属于上传路径差异。

### N150：Vivid 缩放 ROI 直采样

- 用 5 次滚轮把 4 路 4K30 `VID_20250101_095359.MP4` 的联动视图放大到 2.49×（可见区域 1543×868）。旧路径在放大后要求源尺寸的 3840×2160 原生预览，N150 掉到 HUD 的 2.7–5.7 fps；`b5960a1` 的 `zoom5` 仍为 3840×2160，最终 JSONL 的整段平均仅 12.37 fps（其中含启动空窗）。见 `out/n150/lab-1219-remote/zoom5/`。
- 现在未勾选 Full-resolution ROI 时，缩放后的 Vivid 只把视图的归一化 ROI 直接渲染到正常的 960×540 目标，保留源采样细节且不再生成 4K 中间纹理。`MainWindow::updateFullResolutionRoi` 计算裁剪，`DecoderSession` 以 16 位原子量传到原生 D3D11 桥，写入 libplacebo `pl_frame.crop`；`DecodedFrame::nativeSdrPreviewCropped` 让统一网格对该帧使用单位视图，避免二次裁剪。勾选 Full-resolution ROI 时保留原来的源尺寸路径。
- 最终构建的 N150 实测见 `out/n150/lab-1219-remote/zoom7/`：放大前 2 秒快照的映射增量为 29.80 fps；放大后 140.71→152.74 秒（12.03 秒）每路 `mapped` 30.09、`presented` 30.01 个不同 PTS/s，最终目标为 960×540。截图 HUD 的 >=500 ms 窗口受启动长停顿后的突发影响会显示 32–45，连续快照差分更能代表稳态。该次测试的 `zoom.txt` 记录窗口在启动约 26 秒后才可用、置前耗时约 90 秒；`summary.csv` 的 `fps` 字段包含启动空窗（27.92），因此这里使用原始 JSONL 的连续增量。
- `native_vivid_viewport` 新增缩放裁剪检查：3840×2160 源的中心 50% 区域渲染到 1920×1080 目标，与源尺寸参考的同一中心区域相比 RGB MAE 0.54/255；清除裁剪后读回的图像与初始整幅视口逐像素一致。

### 暂停源像素读数（像素探针）与缩放目标

- 暂停时把鼠标移到视频上会显示一个靠近指针的读数框：`Pixel (x, y)`，源格式/位深/范围/矩阵，原始 `Y U V` 码值，以及由源码值按矩阵和范围换算的 `RGB`。8-bit 显示 0–255，10-bit 的 YUV 和 RGB 都保持 0–1023 的源编码尺度。多路、统一网格、逐格布局、缩放/平移、裁剪填满下都使用同一份指针到源像素的映射；指针落在黑边、正在播放、离开视频或非 Grid 对比模式时隐藏。
- 读数来自原始解码帧：SDR 使用 `DecodedFrame::nativeFrame` 的原始平面；HDR 的 tone-mapped 路径在暂停首次命中时通过 `DecoderSession::setSourceProbeHold(true)` 保留同 PTS 的原始帧（必要时一次同 PTS seek）。D3D11VA 的原始 NV12/P010 用 `av_hwframe_transfer_data` 复制到 CPU 后按 FFmpeg 像素描述符取码值，不经过 swscale、软件预览、`nativeSdrPreview` 或屏幕截图。HDR 行只报告源编码的 YUV 和源编码 RGB（如 `source BT.2020 NCL/HLG`），并明确标注 `Source codes only; not tone-mapped`，不把 Tone Mapping 或显示色彩转换后的预览值当成原始值。
- 已用 `source_pixel` CTest 覆盖 YUV420P、YUV422P（水平两像素共享色度）、YUV444P、10-bit YUV420P、NV12、P010LE 和 RGB24，含 10-bit 原码不缩放为 8-bit、BT.601/709/2020 与 Limited/Full 转换、RGB 分量顺序及指针映射的 letterbox/fill/缩放。`unified_grid_widget` 另检查了四个格子各自使用不同源尺寸时的槽位与中心坐标映射。RTX 4060 Ti 上对 2 格逐格布局和强制统一网格（`VCS_UNIFIED_GRID=1`）做过暂停后悬停、滚轮缩放再悬停的截图验证；截图和日志在 `out/verify-1219/probe-vivid-*`。N150 上的暂停悬停和不同宽高比源的同时读数尚未人工复核。这轮没有把 Tone Mapping 后的 RGB 数值加入读数框。
- 960×540 不是固定目标：`previewContentSize` 按当前网格内容格子的物理宽高（整块 Fit 内容矩形 ÷ 列/行；例 1920×1200 桌面的 2×2、16:9 直通格 960×540）、源宽高比与 Fill/Fit 计算；换成 4K 屏、全屏或单路时目标随实际显示尺寸和 DPR 变化。
- 缩放滤波器按 mpv 默认：**上采样 `pl_filter_lanczos`、下采样 `pl_filter_hermite`**，anti-alias 保持开启（下采样时卷积核按倍率加宽）。`bicubic` 是 B=1/C=0、半径 2 的可选 cubic（可用 `VCS_VIVID_SCALER=bicubic` 测，速度更慢），`hermite` 是 B=0、半径 1 的快速 cubic。原先只改了 HDR；现在 **D3D11VA 硬解 SDR 在 Grid 中也进入同一 libplacebo 原生预览路径**（`!previewRequired`、`hdrOutputTarget==0` 且 hint 与源尺寸不同）：NV12/P010 原始解码表面 → 同一 RGBA 目标，缩放滤波器完全相同。`previewContentSize`/`contentSizeHint` 不再把目标封顶在源尺寸，源小于格子的放大也交给 libplacebo 的 Lanczos，而不是只靠 compositor 的线性 sampler；放大倍率与 SDR/HDR 统一。ROI 裁剪也从 Vivid 扩到所有 native HDR。RTX 4060 Ti 四路 4K60 SDR `DJI_20260823151323_0041_D.MP4` 实拍（`out/verify-1219/sdrsmoke-2/screen.png`）每格 60.2 fps；软件解码/对比预览的 swscale 路径以及 native path 不可用时 VideoProcessor fallback 不走这组 filter，是剩余的专用路径。
- N150 的 low-power 快速档（默认 `VCS_VIVID_VIEWPORT` 为 8086:46D4 开启）现在对 **所有 native libplacebo 预览（SDR 和 HDR）**在 target≠source 时默认 **bilinear**；否则之前的 4K30 会掉到几帧。`VCS_VIVID_SCALER=mpv`（或 `quality`）强制质量档；`bilinear`（默认）/`hermite`/`bicubic` 是快速档，后两者 `skip_anti_aliasing=true` 用于测量。N150 数据：scaler2 四路 Vivid 的 `quality`（当时=hermite 下采样）presented 6.36/s；scaler3 的 lanczos/bicubic 为 1路3.55、2路1.48、4路每路5.84，同轮 bilinear 为 29.95/—/26.01。原始 JSONL 在 `out/n150/scaler2/` 与 `scaler3/`。
- 默认 `Crop to fill` **关闭**（完整画面、不裁切），但仍要“画与画之间零间隙”：`gridContentRect` 现在用源宽高比求整块 `columns × rows` 的内容矩形并居中，黑边只留在整块网格外侧；`composeGrid` 的 origin、HUD、对比边框、`tileRect`、像素探针和 `previewContentSize` 都跟随同一 content rect。`unified_grid_widget` 增加 2.4:1 源在 16:9 目标中的断言：上下两行在 y 接缝处连续、黑边只在 grid 外侧。3840×2160 桌面四路 HDR 的默认 Fit 实拍为 `out/verify-1219/fit-gapless-4vivid/screen.png`。宽高比不同的源仍会在不匹配的 cell 内留边（不裁切/不拉伸下的几何限制）；Crop to fill 仍可手动打开。缩放和 HDR 开销的完整参考（mpv 手册结论与建议策略）见 [scaling_hdr_strategy.md](scaling_hdr_strategy.md)。

### 2026-12-21：8K 30fps HDR 与 Canon 10-bit 4:2:2 软解

- 样片 `E:\HuaWei\dji_pocket4p\已加速- 影石luna对比大疆Pocket4第1集沙滩风景8kHDR视频by李毛衣.mov`：ffprobe 为 HEVC Main 10、`yuv420p10le`、7680×4320、29.97 fps、约 106 Mbps、PQ/limited；**primaries=SMPTE432 (Display P3)、matrix=BT.709**（`VCS_HDR_FRAME ... primaries=12 transfer=16 matrix=1 range=1`），带 mastering display / content light metadata。D3D11VA 硬解是通的：steady `hwFrames=838`（28.3 秒，约 29.7/秒），不是解码失败。
- 修复前：`render_frame` 只接受 `BT.2020 primaries + BT.2020_NCL matrix` 的 HDR，这个 P3/BT.709 样片被 native libplacebo 路径拒绝，走 CPU `av_hwframe_transfer_data` + FFmpeg libplacebo filter（`path=filter-sdr fallback=1 cpu_transfer=1`）。steady 28.3 秒只有 204 个 presented（约 **7.0 fps**），`transferAttempts=205`，`swScaleCpu` p50 22 ms、tileHold p50 14.7 ms。
- 修复：`placebo_d3d11_input.c` 改用 libplacebo 映射出的实际 primaries/matrix（只要 `pl_primaries_from_av`/`pl_system_from_av` 可识别，不再要求 BT.2020 组合；未标记时仍回退原默认）。现在同一 8K 样片走 `path=d3d11-sdr`、无 fallback/CPU 传输，直接 D3D11VA P010 → libplacebo tone map 到 1522×856。默认 per-tile 路径 20 秒 steady：**25.3 presented/s**（463/18.3 秒），`hwFrames=537`，`hdrGpu` p50 15.7 ms，`tileGpu` p50 86 µs；仍有 `presentBusy=73`。
- 同时把 per-tile swapchain 的 `BufferCount` 从 2 改为 5：同一路径从 12.5 提升到 25.3 presented/s。强制 `VCS_UNIFIED_GRID=1` 时 8K：waitable 默认约 20.6 fps；`VCS_GRID_WAITABLE=0` 约 25 fps。当时还没到 30 fps，剩下的是呈现节拍（`DXGI_ERROR_WAS_STILL_DRAWING` 丢帧），见下一条。
- **2026-12-22 已把 8K HDR 单路默认 per-tile 稳定到 30 fps**：① `MainWindow` 现在对 per-tile 帧延后 decoder 唤醒——先 `D3D11VideoWidget::presentImmediately()`（同步 `repaint()` → Present），再 `notifyFrameConsumed()`。以前取到帧就唤醒 worker，下一帧的 tone map 会在共享 immediate context 上排到 tile 的 draw/Present 前面，Present 立刻返回 `WAS_STILL_DRAWING`。② `<45 fps` 的低帧率源 busy 时 2 ms 后 repaint 重试（60 Hz 源不重试，避免抢下一帧的 vblank；实测 60 内容开重试 30→24 fps）。③ 8K（像素数 ≥7680×4320）缩到更小 target 时用 libplacebo 内建 bilinear 采样代替 Hermite+AA：`hdrGpu` p50 从 15.7 降到 6.29 ms，`VCS_8K_SCALER=hermite` 可恢复质量档；4K/DV 仍走原 Hermite。最终 30 秒默认 per-tile：`presented=838 / taken=839 / hwFrames=839`，`busy=14` 全部被重试救回；每个完整 2 秒窗口 59–61 帧，完整窗口合计 **779/26.016 秒 = 29.94 fps**（`profile-8k-28-final30`）；`hdrGpu` p50 6.29 ms p95 7.6 ms，`tileGpu` p50 0.31 ms，`ptsGap` p50 32.5 ms p95 41.9 ms。此前 25.3 fps、`busy=73`。单路 4K60 DV 的 per-tile 对照也由约 30 提升到 35.8 fps。日志：`out/verify-1219/profile-8k-28-final30/`、`out/verify-1219/profile-4k60-11-final/`。
- Canon 文件（`E:\HuaWei\CanonR6\videos\3E2A3729.MP4`、`3E2A3697.MP4` 等）实际是 **HEVC Rext `yuv422p10le` 3840×2160 59.94 fps**（PQ/BT.2020 或 SDR/bt709），不是 8-bit 4:2:2。`VCS-SDR-YUV-Grid-013619f6.patch` 已应用、构建并跑过 38/38 CTest，但它的 `describeGridYuv` 只接受 `AV_PIX_FMT_YUV420P`/`AV_PIX_FMT_YUV444P` 且明确拒绝 PQ/HLG，所以 Canon 4:2:2 **完全不会进入**新路径：`swYuvUploads=0`、`swBgraUploads=0`；4 路 `3E2A3729.MP4` 开关关/开每路约 10.2–11.1 vs 9.85 fps（slot 1），没有改善。Canon HDR 422 本来就已用 libplacebo 三平面上传（`mapped=352`，target 3840×2160）。把策略扩展到 10-bit 4:2:2 或把 SDR 422 也包进来是另一项工作；测试后已把该实验补丁从工作树还原，未随本次提交。
- 环境提醒：本次运行在 1920×1080 的 USB Mobile Monitor 虚拟主屏上（4K 显示器此前变为 inactive）。`out/verify-1219/dv-gate-8kfix/` 的 4 路 4K60 DV gate 在该环境为 21.5/20.9/21.6/21.8 fps 失败，不能与 013619f 在 4K 主屏上的 60 fps gate 直接比较；需要 4K 显示恢复后重跑最终 release gate。`out/verify-1219/ctest-8k-final.txt` 37/37 通过。

### 2026-12-22：4K 显示恢复；硬解/软解局部放大一致性

- 4K 显示器恢复（3840×2160，NVIDIA 驱动 59 Hz）。重跑 `scripts/validate_portable_release.ps1` 四路 4K60 DV gate（`out/verify-1219/dv-gate-4k-restored/`）：四路 59.93–60.01 distinct frames/s，P95 gap 20.0–21.5 ms，最长 24.0–28.7 ms，fallback 0；CTest 37/37。8K HDR 单路 per-tile 在 4K 桌面 target 3044×1712 下复测 30 秒：每个完整 2 秒 59–61 帧，`busy=0`，`hdrGpu` p50 5.24 ms（`profile-8k-29-4kdisplay/`）。
- 新增测试用环境变量 `VCS_FORCE_DECODE`（slot 从 1 开始），例如 `VCS_FORCE_DECODE=1=hardware,2=software`；`workerMain` 用它覆盖 `DecodePlan.mode`，正常播放不设置。测试片 `02_Pocket4P_DJI_20260627165039_0013_D.MP4`（3840×2160 HEVC Main10 10-bit 4:2:0，29.97 fps，bt709 limited）放两路；`diagnostics.log` 分别为 `VCS_DECODER d3d11va_requested` 和 `VCS_DECODER software`，HUD 分别 `GPU 硬解 · D3D11VA · native libplacebo` / `CPU 软件解码`。
- 测试步骤（真实 UI 操作，暂停在第 1 帧）：在左 tile 上滚轮 5 格（联动缩放开启，两路都变为 2.01×，可见区域 1909×1074）→ 依次点击左右 tile（选中对比对，红框）→ 按住左 Shift（A/B Flicker，参考 tile 临时显示候选/软解帧）→ 松开。
- **发现的真实 bug**：缩放后硬解 tile 和软解 tile 显示的不是同一个 ROI（硬解 tile 是约 4× 的二次裁剪，只看到绿植；软解是正确的 2.01×、1909×1074 ROI，带路牌）。左右像素差 mean abs=41.43/255，83% 像素 >8（`hard-soft-1/step1_zoom5.png`）。原因：zoom >1 时 decoder 已按 `nativePreviewCrop_` 把可见 ROI 渲染进 `nativeSdrPreview`（`nativeSdrPreviewCropped=true`），`UnifiedGridView` 有已裁剪检查，但 per-tile 的 `D3D11VideoWidget::renderNativeSdrPreview()` 又用 `viewTransform_` 算 source 再裁一次。按住 Shift 时参考 tile 换成候选帧，左右完全相等（mean 0）；松开又是 41.29，确认是呈现路径问题，不是源帧解码差异。
- 修复：`renderNativeSdrPreview()` 在 `nativeSdrPreviewCropped` 时不再应用 view transform（`videoGeometry(..., !alreadyCropped, ...)`）；全帧 native 预览照旧。`sourcePixelAt()` 也做对应反向映射（texture UV → `normalizedCrop` → 源坐标），避免 zoom 后像素探针坐标错。
- 修复后同流程（`hard-soft-3/`）：2.01× 两路几何一致。左右像素差 mean abs 1.904/255（max 102，p95 7，5.3% 像素 >8）；空闲 20 秒后仍为 1.904。同一屏幕位置 hover 像素探针，左/右都显示 `Pixel (1782, 1137)`、`Y 311 U 520 V 486`、`RGB (BT.709) 242,301,305`。点选对比对后按住 Shift：左右像素差 **0.000**；松开恢复 1.897——A/B swap 本身正确。
- **仍不完全一致**：1.00× 时左右 mean abs 3.876/255（max 88，p95 19，15.3% 像素 >8）；2.01× 也有 1.904。差异主要在细边缘（滤影像素），不是 YUV/RGB 数值不同。硬解走 libplacebo Hermite+AA 下采样；软解是 swscale 转完整 3840×2160 BGRA，再由 tile 的 linear sampler 缩到 1626×914。两者不是同一 scaler，即 `BUGS.md` 的“software/comparison preview 未用共享 scaler” known gap，本次未统一。
- **全自动复现**：`scripts/validate_hard_soft_zoom.ps1` 用程序完成整条链路（不给人工操作留步骤）：启动 `out\VideoCompareStudio-4K-HDR\VideoCompareStudio.exe`，设 `VCS_FORCE_DECODE=1=hardware,2=software` 和 `VCS_TRACE_VIEW=1`；UIA 取两个 tile 的矩形并确认 `GPU …D3D11VA` 与 `CPU …` 两种模式；在左 tile 上用程序发 5 个 `mouse_event(WHEEL, +120)`（联动缩放开启）；快照 → 程序点击两 tile → `keybd_event(VK_SHIFT)` 按住/松开；每步用 C# `LockBits` 直接对屏幕截图 1600×900 中心区域做像素统计。结果 **8/8 checks passed**：HUD 读数 `2.01× · visible 1909×1074`，`VCS_VIEW` 日志最后是 `A 2.011357` 与 `B 2.011357`（等于 1.15^5，精确相等）；1.00× mean abs 3.926/255，2.01× 1.885/255，按住 Shift 0.000，松开回到 1.885。截图在 `out/verify-1219/hard-soft-auto/`（`step0_1x.png`、`step1_zoom.png`、`step2_selected.png`、`step3_shift_held.png`、`step4_shift_released.png`），完整输出 `hard-soft-auto-run.txt`。之前那次手动驱动的 `hard-soft-3/` 用 1626×915 整内容区得出 1.904，两者差异只是取样范围。
- 注意：23 号已发布的 `github-release-v0.3.1-preview.4` 里仍是旧 exe（`CDB0063E…`，没有这次 zoom 修复）。本次验证过的最新构建是 `out/VideoCompareStudio-4K-HDR/VideoCompareStudio.exe`（`E541A6F8ADAD8B3E2A3565A2B40BD50EAFF49594186B4DD2434A1766E61AF34A`，含 `VCS_TRACE_VIEW` 日志）。
- `VCS_FORCE_DECODE` 只是脚本进程内设置的测试开关，User/Machine 环境变量均为空，测试脚本退出时也会清理；普通启动的 decode planner 没改，仍是“能用硬解就用硬解”。用同片默认启动复验：两个 slot 的日志都是 `VCS_DECODER d3d11va_requested hevc 3840 2160 29.97`，UIA 有 2 个 `GPU …D3D11VA` 标签、0 个 `CPU` 软件标签（`out/verify-1219/hardware-default-check/`）。
