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

`src/render/d3d11_context.cpp:337–343` 默认只为 8086:46D4 启用快速视口。`src/render/placebo_d3d11_input.c:188–222` 的 `render_frame` 只在使用有效 CUVA 统计且宽高均缩小时直接双线性采样。保留同一色调映射、色域处理和 CUVA 亮度统计，未实现完整创作曲线。缩小时边缘与高频细节可能不同。设 `VCS_VIVID_VIEWPORT=0` 关闭，设为 `1` 可在其他设备对照。原始硬解尺寸不变。`src/app/main_window.cpp:1994–2030` 的 `updateFullResolutionRoi` 在放大时恢复原始分辨率，暂停时按当前 PTS 刷新一次。放大时不保证实时帧率。

新增 `native_vivid_viewport` 检查发现首次解码和跳回 PTS 0 时 FFmpeg 元数据标志从 19 变为 3。`src/media/decoder_session.cpp:925–948` 的 `processDecodedFrame` 只保留首帧 CUVA 缓冲区，同源同起点且缺失时才补回。修复后两次均为 19。N150 的首帧 1080p 预览相对原缩放滤镜 RGB 平均绝对差为 2.04/255，恢复 4K 后逐像素一致。见 `out/n150/release1/roi.txt`。读回仅用于测试，不进入常规播放。
