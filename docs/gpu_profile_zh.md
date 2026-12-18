# 四路 HDR 性能排查与实验计划

## 取证范围

2026-12-17，基线为 origin/main ed8bbf66dd12cea0ea044940c77125103d5541e8。下文行号均以此提交为准，可用 git show ed8bbf6:src/路径复核。工作区未提交的日志版、红框优化版都未混入。AGENTS.md 的三帧上限与 DECISIONS.md D-003、006、009、010 继续适用。TASKS.md P4.2 和 BUGS.md LIM-013 中描述的旧 CPU 路径早于 PROJECT_STATUS.md 顶部原生预览记录。BUGS.md 早期在 RTX 上排除的因素不能直接套到 Intel。

- U1 为用户提供的摘要。UHD 770 四路 HDR 7–8 fps，3D 接近满载，Decode 约 7%，SDR 约 50 fps。首次 call_us 97000–182000，之后常见 200–500，lock_us 20000–100000，另有 VCS_CONTEXT_WAIT、decode_lock 和 VCS_QUEUE_DROP。样本缺时间顺序、实际设备描述、稳态输出尺寸、各事件总数和分母。无法证明它们在同一时间窗发生。
- U2 为用户路径记录 path=d3d11-sdr used=dolby-vision fallback=0 cpu_transfer=0。只覆盖已记录的帧。
- N1 为本机干净基线 out/baseline/result.txt 和 tiles-ac0a014b-93fd-4a4e-843e-3ec83448b5fe.log。RTX 4060 Ti 32.0.16.1088，3840×2160 桌面，最大化，四路重复 DJI P8.4 60/1，18 秒，脚本排除前 2 秒，四路均 59.97 个不同 PTS/s，P95 间隔 19.0 ms，最大 22.2 ms，无 fallback present。第 1–24 行可见 3840×2176 ×26 P010、3840×2160 初始目标、临时独立 A/B、数次尺寸变化和 1630×916 目标。29 次分配为累计次数。一次成功不能排除间歇卡顿。

## 调用链和证据

|阶段|源码、函数与行号（src/ 下）|能确定的事实和边界|
|---|---|---|
|设备、硬解|render/d3d11_context.cpp initialize 214–333，media/decode_planner.cpp makePlan 30–87，media/decoder_session.cpp workerMain 1389–1499、openDecoder 484–550、chooseHardwarePixelFormat 633–643|按 DXGI 高性能顺序选设备，共用一个 immediate context。请求 DECODER，默认仅 NVIDIA 且原生可用时追加 SRV，环境变量可覆盖。实际输出取决于协商与纹理 GetDesc。FFmpeg 额外请求 3+3 个表面，N1 看到总计 26，不能推断其他样片。|
|解码与选路|media/decoder_session.cpp decodeNextFrame/receiveAvailableFrames 1143–1257、processDecodedFrame 922–1055、makeDecodedFrame 644–728|send/receive 后逐帧读取侧数据。P8.4 Auto SDR 选择 BT.2446A 和动态元数据。满足硬解、输出 SDR、无 CPU 对比要求等条件才走原生。CPU 预览和滤镜回退分别有 transfer 调用。U2 与原生支路一致，不能证明所有源从未下载。|
|目标、复制|render/d3d11_context.cpp renderNativeHdrPreview 67–171，media/decoder_session.cpp processDecodedFrame 995–1036、closeDecoder 553–561|独立池锁内按尺寸和引用计数复用或置换 RGBA8，最多 56 个。共享锁内检查真实 BindFlags，无 SRV 或强制复制时每解码器复用一个完整单片纹理，逐帧 CopySubresourceRegion 后保留侧数据。原生成功即解除预览帧对解码 AVFrame 的引用。单片重复读写有依赖，是否造成驱动等待待测。|
|HDR|render/placebo_d3d11_input.c create/release 31–69、render_frame 71–217、render_cached 220–281|共用一个 renderer。按纹理和 slice 缓存 Y/UV 包装，按目标缓存输出；挂入静态及选定动态数据，禁跨源 peak history，执行 pl_render_image。未见应用逐帧 Flush。首次调用含初始化、包装和潜在编译。外部 libplacebo/src/d3d11/gpu_pass.c 473–479、556–570 有 D3DCompile 和缓存查询，未证明编译耗时占比。U1 的 call_us 计时在目标池后重启，再减去锁等待，含 CPU 代码和可能的驱动阻塞。|
|时序|media/decoder_session.cpp makeDecodedFrame 666–705、pushFrame 1310–1349、tryTakeFrameForTime 257–279，media/decoder_session.h 160，app/main_window.cpp updateTimeline 2392–2514|显示序 best_effort_timestamp/PTS 映射到微秒，缺失时标记合成。三帧队列之前已做映射。播放按源起点、偏移、主时钟取帧，符合条件的网格按锚帧半周期聚合。队中多个到期时淘汰旧帧，U1 证实有丢弃，数量和代价未知。呈现前被替换、定位预滚、DXGI 忙和队列丢弃是不同事件。|
|路径切换、ROI|app/main_window.cpp updateGridRenderer 2139–2199、startDecoderForSlot 1717–1738、updateFullResolutionRoi 1956–1989、updateTimeline 2529–2533，render/unified_grid_view.cpp previewContentSize 125–135|自动统一要求至少四路 UHD 且各自 ≥29 fps、无实际 HDR 输出。分批打开时可能先独立再统一，N1 已发生。未给目标尺寸时先按原图映射。放大恢复源尺寸受 fullResolutionRoi_ 控制（app/main_window.h 141 默认 false），暂停原生帧会跳过刷新，不能把现有 ROI 当作无条件保真。|
|独立瓦片|render/d3d11_video_widget.cpp paintEvent 350–401、renderNativeSdrPreview 1226–1254、present 1269–1310、renderHardwareFrame 1490–1622|阻塞锁贯穿交换链、视频处理或 RGB 绘制、HUD、红框、Present(DO_NOT_WAIT) 和部分日志。忙时播放中靠后续帧，暂停时定时再画。VCS_CONTEXT_WAIT 只在此路径且原生预览详细日志启用时打印；U1 不能单凭这一行判定四路稳定走独立链。|
|统一网格|render/unified_grid_view.cpp presentGrid 592–854、setP010Planes 857–896、setTileHardwareFrame 95–111，render/hardware_frame_converter.cpp convert 94–199|try_lock 失败调度 2 ms 重试（35–46）。锁内组合所有格、HUD、边框和一次 Present(1,DO_NOT_WAIT)，随后解锁。HDR 直接采样已映射 SRV。SDR 满足标签和 SRV 等条件时直采 P010，否则 VideoProcessorBlt，帧和尺寸不变可复用。重试会重画，未见对同一已缓存 HDR 预览重新做映射。|
|HUD、UI 和追踪|render/d3d11_video_widget.cpp drawOverlay 880–976，render/unified_grid_view.cpp 827–851、prepareHudLabels/requestHudImage/drawHudLabels 898–998，app/main_window.cpp 2187–2190、2231–2269、2277–2325、2515–2556|独立 HUD 在 Present 前计绘制次数，锁内可能光栅化。网格成功后按新 PTS 计数，异步生成文字、锁内上传和混合。两者约 500 ms 更新帧率。主轮询 4/8 ms，网格播放位置约 80 ms 更新，独立更频繁。详细追踪含锁内打印；旧 decode_lock 仅报 ≥3 ms，不能据此算全体 P95。|
|锁和归因|render/d3d11_context.cpp ffmpegLockImmediateContext/ffmpegUnlockImmediateContext 35–55、renderNativeHdrPreview 122–168、releaseNativeHdrInput/releaseHardwareDeviceContext 185–211，另见两条呈现路径|FFmpeg 最外层回调、HDR 提交、呈现、资源释放互斥。等待者可能先后排过多个持有者；持有时间包含抢占、驱动回压和 CPU 工作。U1 说明存在严重竞争。Present 在锁内已证实，占主导尚无证据。|

## 资源量级

N1 的 P010 按 3 字节/像素估算，单片 23.91 MiB，104 片合计约 2.43 GiB。假设四路都复制，另约 95.6 MiB，每秒 240 片读写合计约 11.2 GiB/s 的逻辑流量。RGBA8 1630×916 每张约 5.7 MiB，原图约 31.6 MiB。未计 pitch、压缩、驱动、交换链、libplacebo 中间资源，不能当作物理带宽或显存实测，UMA 也不能简单相加。

## 假设优先级与分阶段决策

1. **较大可能，潜在收益高**。U1 的 HDR/SDR 差和 3D 忙符合 HDR 工作负载或内存压力导致 GPU 排队，驱动在某次提交阻塞，持锁拖住解码和显示。先量 GPU 区间、各持锁分布、实际目标和复制次数。若只有 CPU 等待增长，检查持锁者及调度，不能仅用引擎百分比下结论。
2. **待验证，潜在收益高**。无 SRV 时整片复制和同一临时纹理复用形成依赖。先在同一设备对照实际路径，核验协商、画面、CPU transfer 和回退。仅确认存在依赖后再试受限双缓冲或经验证的直采，风险中等，成本中等。不能强制所有 GPU 开 SRV。
3. **已发现放大因素，收益取决于发生率**。N1 的启动尺寸变化和 U1 的队列丢弃。若目标多次重建，优先提前传入已稳定的视口尺寸，低风险低成本。若丢弃占比高，再研究延迟到选帧后映射，涉及解码面寿命和定位步进，风险及成本高。绝不以跳解、改 PTS 或缩源伪造帧率。
4. **待验证，中等收益**。独立链锁内 HUD 和多次 Present，统一链抢锁重试、合成及日志。若仅独立链慢，先外移纯 CPU 字形准备、减少重复控件更新，成本低至中等。若 Present 尾延迟高，再评估串行提交线程，风险和成本高。禁止裸解锁后并发使用同一 context。
5. **冷启动专项**。区分初始化、首个 render 和稳态。只有首次慢时考虑预热和尺寸合并，避免以冷启动解释持续 7 fps。跨运行 shader 缓存需作驱动版本隔离，后置。

阶段 0 只加可关闭的聚合诊断，固定同一桌面和片源，在 1/2/4 路、SDR/P8.4 转 SDR、HUD 开关和两种交换链组合下采样，同时记录目标尺寸和源格式。阶段 1 依据同机对照选一个低风险改动。阶段 2 以数字、颜色/ROI、PTS、步进、切组和多厂商回归决定是否保留。Intel、AMD 和真实 HDR 输出未验收。

## 实测补充与结论更新

### 统计方式和复核位置

以下行号指 codex/gpu-profile 工作树的诊断版。测试平台是 Windows 11 build 26300，驱动、适配器和桌面模式见 final-matrix/display.csv，主屏 3840×2160，系统报告 59 Hz。每路独立打开同一文件，保持播放速度 1×，固定输出 SDR，默认色调映射，未指定 VCS_FIXED 等覆盖。样片文件名和命令见 [诊断版使用说明](gpu_profile_usage_zh.md)。MOV 为 HEVC Main 10，3840×2160 60/1，HLG、Dolby Vision P8.4，有 RPU，无增强层。MP4 为 3840×2160，BT.709 10 位，60000/1001。两段片的编码和内容也有差异，HDR 对 SDR 不能单独隔离映射成本。

- scripts/profile_gpu.ps1 Measure-Playback 21–87 和模式循环 89 至末尾清除继承的 VCS_*，固定片源、位置和 HUD。每次独立进程，前 3 秒归 cold。CSV 的 Case 为目录名，LogLine 指该目录下 gpu-进程号.jsonl 的行，计数取该行 steady，对应之前预热取同一行 cold。分位数是分桶近似。表内 FPS 为每秒成功 Present 的不同相邻有效 PTS 数，未观测到桌面合成器最终显示的帧。短窗的起止边界可差一帧。
- src/render/playback_profile.cpp Histogram、Stats 34–101，Report::writeLoop、Session 102–169，surface、accepted、presentResult 和持锁者快照约 174–222。固定容量计数，独立线程每 2 秒写累计快照，不逐帧打印。UI 停顿用 updateTimeline 心跳间隔和函数耗时分开统计。ownerSlot 只覆盖已插桩的临界区，未捕获调用栈。主界面启动参数、PTS 关联和 UI 测量见 src/app/main_window.cpp 200–205、2118–2126、2282–2284、2525 起。
- src/render/d3d11_context.cpp ffmpegLockImmediateContext/Unlock 35–66，renderNativeHdrPreview 97–196。src/media/decoder_session.cpp tryTakeFrameForTime 264–279、makeDecodedFrame 719 附近、processDecodedFrame 934–1060、pushFrame 1338–1342。分别记录 FFmpeg 最外层回调、目标池、原生映射、真实 GetDesc、复制和源下载尝试、队列。FFmpeg 内部若在非该解码工作线程回调则归公共统计。queueWait 含等队列空位，不能解读成 GPU 执行。
- src/render/playback_queries.cpp Queries::poll/begin/copied/end 5–81。原互斥锁内按路约每 16 次抽一次，16 组环形查询，分开复制、HDR 和最终绘制。每次最多检查头部一组，未就绪即返回，不持有视频纹理，不强制提交，不等待尾部。按 [D3D11 查询类型](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_query) 校验时钟和频率，用 [DONOTFLUSH](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_async_getdata_flag) 读取。时间戳区间含资源依赖、GPU 调度及两次提交之间的供给空洞，不能作为纯 shader 成本，更不能把 CPU 时间与它相加。
- src/render/d3d11_video_widget.cpp paintEvent 355–427、drawOverlay 919 起、present 1286–1326。src/render/unified_grid_view.cpp ensureSwapChain 476–517、presentGrid 592–854。时间戳终点在 Present 前。独立瓦片计各自结果，网格只做一次 Present，CSV 各路的 Busy 是同一计数。保留互斥及原线程约束，参见 [微软的 D3D11 与 DXGI 多线程说明](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-render-multi-thread-intro)。

### 24 组全屏对照

N2 为 final-matrix/summary.csv，最终 exe SHA-256 为 C4EC57D9CC3E3D5E4A2ECEE2DD9F14CDC2B31A55056F2D271A4E505AC05C77CE。每组约 9 秒稳态，开启异步 GPU 采样。各格按 A/B/C/D 排列，单位 fps。两种呈现均强制选择，用以隔离路径，不代表相应路数的自动选择。单路及双路 HDR 的映射目标均为 3840×2160，四路为每路 1920×1080，源解码尺寸不变。
|源|路数|网格 HUD 开|网格 HUD 关|独立 HUD 开|独立 HUD 关|
|---|---:|---|---|---|---|
|HDR|1|60.05|59.95|59.96|60.01|
|HDR|2|60.04/60.04|60.06/60.06|58.43/36.59|60.00/29.94|
|HDR|4|60.05/60.05/60.05/60.05|60.01/60.01/60.01/60.01|51.70/44.71/32.40/1.33|44.28/45.61/46.27/9.54|
|SDR|1|59.95|59.96|59.90|59.91|
|SDR|2|59.98/59.98|59.94/59.94|59.91/40.72|59.86/53.42|
|SDR|4|59.96/59.96/59.96/59.96|60.00/60.00/60.00/60.00|49.60/53.37/51.60/9.43|49.61/52.16/48.50/7.10|

N2 的 56 条逐路记录均符合选路检查，稳态软件帧、应用播放下载尝试、HDR 显式复制、队列丢弃均为 0。检查通过不代表流畅。以下 Case 名省略尾部 -gpu1-copy0 时均为第 6 行。

1. **已证实，RTX 有呈现阶段丢失**。HDR-4-grid0-hud1 的 D 取帧 541、原生映射 541、RPU 541，Present 忙 529、成功 12，最长有效 PTS 更新间隔 1598 ms。D 的 tileWait P95 0.754 ms，tileHold P95 0.328 ms，Present CPU P95 0.172 ms。独立链播放期间忙后等下一帧，各路成功率失衡，提交很快也可能没有新画面。SDR 同样发生。早期插桩版本 full/summary.csv（SHA 前缀 5FE5159C，另计）甚至有 HDR-2-grid0-hud0 的 B 路 540 次忙、零更新，Valid=False。关 HUD 无法保证恢复。
2. **已证实，冷启动和稳态相差很大**。HDR-4-grid1-hud1 的 cold.1 中 bridgeInit 0.481 ms，hdrCpu 最大 212.17 ms，hdrHold 最大 212.84 ms，cold.2 的 decodeWait 最大 211.34 ms。首段长临界区可阻塞解码，但聚合最大值不能一一配对。耗时集中在渲染调用，未进一步拆出驱动编译、libplacebo 包装与资源创建的占比。稳态 A 的 HDR CPU/GPU P50 各 0.131/1.442 ms，锁等待/持有 P95 各 0.950/0.377 ms，解码锁等待/持有 P95 各 0.721/0.426 ms。网格绘制 GPU P50 0.344 ms，UI 间隔 P50/P95/P99 各 4.06/5.77/7.08 ms。1701 次 Busy 仍有 541 次成功。仅统计 Busy 会误判。
3. **已证实，RTX 本次可以直接采样**。HUD 开四路 HDR 的 GetDesc 是 3840×2176，26 片，DXGI 104 P010，BindFlags=520 (0x208，DECODER | SHADER_RESOURCE)。四路 SDR 网格 A 在 SDR-4-grid1-hud1 有 585 次 directP010，含重复合成。final-control/summary.csv 中强制复制的 HDR-4-grid1-hud1-gpu1-copy1 仍报告 520，每路复制 1742 次，GPU P50 0.172–0.188 ms。进程专用显存末次采样约 3170 MiB，直采对照约 3098 MiB。该实验只说明 RTX 额外复制成本，不能代表 Intel 实际纹理、UMA 流量、资源驻留和驱动内部复制。
4. **待验证，统计、HUD 与控制栏的净影响**。final-control 同一顺序四组为关时间戳 59.98、开时间戳 56.46、开时间戳强制复制 60.01、关时间戳且关 HUD 51.12 fps。历史对照 control、control2 也有波动。不同进程波动大，不能据此说复制更快、查询无开销或 HUD 是主因。未做逐帧文本日志与聚合统计的配对试验。测试期间关闭了原有逐帧追踪。

### 统一网格间歇卡顿与可回滚实验

N3 见 buffers/summary.csv。保持 N2 exe 和四路 P8.4 全屏网格、开 HUD，关闭 GPU 时间戳，按 2/3/3/2/2/3/3/2 顺序改变交换链 BufferCount，各约 29 秒稳态。未扩大解码队列，未改颜色、同步、锁或源分辨率。

|缓冲数|四轮每路 FPS|四轮最长 PTS 更新间隔|工作集末次采样|专用显存末次采样|共享显存末次采样|
|---|---|---|---|---|---|
|2|59.54、59.97、60.01、45.00|40.40 ms|699–783 MiB|3074–3098 MiB|179–261 MiB|
|3|60.00、60.00、59.98、60.00|28.37 ms|604–674 MiB|3106–3130 MiB|80–155 MiB|

- r8-b2-HDR-4-grid1-hud1-gpu0-copy0 第 16 行为关键慢样本。A 硬解、映射、RPU 均 1742，取出 1741，队列丢弃 0，成功的新 PTS 只有 1306。网格 6574 次提交，5268 次 WAS_STILL_DRAWING，1306 次成功。A 的解码锁等待/持有 P95 为 0.786/0.492 ms，HDR 锁为 0.950/0.393 ms。网格重试延迟 P95 4.46 ms，持锁 P95 0.238 ms，最大 12.71 ms。Present CPU P95 0.205 ms，最大 0.920 ms。HUD CPU P95 0.005 ms，最大 12.63 ms。控件 CPU P95 0.057 ms。UI 间隔 P50/P95/P99 为 4.06/5.24/6.55 ms，最大 16.09 ms。未观察到长时间阻塞在 Present 内。
- r5-b2 有 5698 次忙仍达 60.01 fps。**已经定位到交付缺口发生在取帧到成功 Present 之间**。较大可能是非阻塞呈现、重画重试与新帧替换的节奏叠加。网格即使没有新 HDR 映射也可反复提交合成。底层为何忙、是否为 DWM 队列和扫描节奏导致，仍需外部显示事件跟踪，不能据此把责任归给驱动。N3 未开时间戳，不能拿 N2 的 GPU 时间代替该次数据。
- 三缓冲多一张 4K BGRA8 表面约 31.6 MiB，实际端到端延迟、帧龄、长期内存趋势、切组和多屏影响未测。内存表为每轮末次采样范围，不能从中推断无泄漏或三缓冲节约内存。试验入口 Manual-3Buffers.cmd 只影响诊断会话的网格，直接启动 exe 不启用。四轮不足以证明彻底修复。

### 优化优先级与验收

|优先级与对象|下一步和判据|潜在收益|风险|成本|
|---|---|---|---|---|
|P0 Intel 先定位|同版 Quick、Matrix、Control。先核实 adapter、Bind、目标、CPU 下载、映射与每路 PTS 数。如果映射不足先查 HDR GPU、复制和持锁。如果取帧充足但交付不足转呈现。|高|低|低|
|P0 RTX 呈现|保留显式三缓冲选项，增加长时、换组、红框、Shift、实际显示间隔及输入延迟对照。再试减少无新画面的重复合成，保护暂停、重绘、ROI、HUD 和最后一帧的重试。|高|中|中|
|P1 启动与大图|合并启动时的中间目标尺寸，保证放大、暂停和逐帧使用所需原始细节。先看 targetAlloc、hdrHold 冷启动分布和 ROI 像素测试。|中|低至中|低至中|
|P1 Intel 有复制时|验证同设备 SRV 协商和回退，必要时仅对确有依赖的临时纹理试有界复用，检测逐帧颜色和显存增量。|依实测|中|中|
|P2 映射后大量淘汰时|若 mappedDrops 持续显著再研究延后映射，重验解码面占用、定位、步进、混合帧率。当前 RTX 数字不支持优先重写。|依实测|高|高|

回归记录见 test.log，32/32 通过，含原生 DV ROI、定位、复制、RPU、HDR10+、Vivid、比较组件和新增统计测试。baseline/final-off.txt 是关闭新统计后最大化 32 秒的四路 P8.4 复测，原有计帧脚本每路 60.00 fps，P95 间隔 20.1 ms。解压后的 Quick 29 秒每路 60.00 fps，Manual 和 Manual-3Buffers 空载启动关闭均写出 final 记录。没有实测 Intel、AMD、Windows 10、真实 HDR 显示、全部 5–8 路组合、全部动态格式的颜色一致性或本轮红框交互时的性能。未改 main 或发布版本。
## 2026-12-18 · 共享上下文调度与呈现预检

用户确认 Intel N150 的原始日志 profile-20261217-234037 使用 4K30 HDR Vivid。原始程序 20ad610，steady 第 12 至 13 行差分显示 2.001 秒中四路共取出 77 帧，队列丢弃 0，网格抢锁失败 934 次，成功提交 0 帧。整段稳态 29.04 秒有 9633 次抢锁失败，DXGI 仅 1 次忙，各路有效更新 1.62–1.72 fps。无 Dolby Vision RPU 属预期情况，原统计未记录是否采用 CUVA。以上结果不代表 UHD 770。

本次保留三帧上限、原始解码尺寸、PTS、ROI、色调映射、原有共享递归锁和 DXGI 同步间隔。改动可独立关闭。

- src/render/grid_handoff.h 及 d3d11_context.cpp 36–71、144–148。网格连续约 8 ms 未获得锁时提出请求。外层解码或原生映射提交在取锁后、触碰上下文之前用 condition_variable_any 暂时释放锁，给 GUI 一次取锁机会。嵌套 FFmpeg 回调直接递归加锁。网格取得锁或释放交换链时唤醒工作线程。让行超时 6 ms 后取消请求，后续重新取锁仍可能受驱动和调度影响。VCS_GRID_HANDOFF=0 关闭。
- src/render/unified_grid_view.cpp 485–540、614–676、856–885。通过 [DXGI 帧延迟等待对象](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getframelatencywaitableobject) 零超时检查，播放时没有空位就推迟合成，不在锁内等信号。保留首次信号和未成功提交时的许可。暂停编辑可立即重画后缓冲区。创建失败重试普通交换链，持续无信号超 250 ms 回退原有非阻塞提交。VCS_GRID_WAITABLE=0 关闭。
- 沿用开发目录已有的双红框绘制与自动验证入口，启动时将可用的目标尺寸提示传给解码器。未把主目录的常驻日志等其余改动合入。scripts/Test-Vivid.cmd 对应用户 13.48 秒短片，记录实际文件名、采用 Vivid 场景统计的帧数和各调度计数。操作说明见 gpu_profile_usage_zh.md。

### 本地测试结果

最终 Release 文件 SHA-256 为 B9F5EBD8F4240CE51F13F004DCBB249FFD2332C4422351EAF0064A6F777DD81F。以下路径在诊断工作树的 out 目录，未将二进制、素材或完整日志加入源码仓库。

- check-083517/validation.txt。RTX 4060 Ti 连接实体 3840×2160 主屏，scripts/validate_portable_release.ps1 比对构建及便携目录 exe 后，33/33 功能测试通过。四路 4K60 P8.4，最大化各 30 秒，普通、A/C 红框、普通、A/C 红框的每路新 PTS/s 分别为 59.96、59.92、59.92、59.89，最长间隔分别为 27.0、33.3、31.4、24.4 ms，0 回退。grid-dv-final/summary.csv 另测全屏带时间戳抽样 29 秒，每路 59.93 fps，每路 1742 次 RPU、1740 个新 PTS。Busy、队列丢弃和 CPU 下载均为 0。4864 次暂缓检查未触发重复合成。
- vivid-profile-20261218-083936/summary.csv。解压测试包运行 Test-Vivid.cmd，实体 4K 屏，七轮共 25 条逐路记录，均通过选路检查，0 下载及队列丢弃。第 1、4 轮旧策略 29.96、29.92 fps，第 2、3 轮新策略 30.06、30.05 fps，第 5 轮仅让行 29.96，第 6 轮加 GPU 采样 29.93，第 7 轮单路 29.96。约 7 秒窗口的帧边界会带来小幅差异。实体 RTX 此轮无持续抢锁失败，不据此判断 N150 上的帧率收益。
- 失败记录保留。check-082814/validation.txt 同一 exe 使用 1920×1080 虚拟屏且显卡报告显示输出未激活，功能通过但四路仅 12.83–12.85 fps，未达到 59 fps。vivid-profile-20261218-083246 前四轮虚拟屏旧策略 Busy 1781、1791 次，网格抢锁失败 158、148 次。新策略 Busy 均为 0，抢锁失败 1、2 次。新策略更新率仍是 12.82 fps。第 6 轮起屏幕改变，排除该次跨屏对比。check-081316 为开发中暂停编辑延迟绘制导致的统一网格测试失败，已修复并重跑。check-075432 为启用预检之前的虚拟屏性能失败。
- 以上 FPS 统计为应用成功提交的相邻不同有效 PTS。没有把 DXGI 接受帧等同于显示器扫描输出。未使用远程 N150 实测此版，不能保证 N150 具备四路实时 HDR 转换能力。下一步需要原机使用 Test-Vivid.cmd 取得对照。

## 软解原始尺寸和完整构图回归（6c79de9、3f7fb93）

- src/media/decoder_session.cpp 的 makeDecodedFrame 约 735–810 行用实际帧宽高生成 BGRA 和按需生成的 RGBA64，src/render/d3d11_video_widget.cpp 的 paintEvent 约 423–464 行也移除了回退缩图。每帧 3840×2160 BGRA 约 31.6 MiB，RGBA64 约 63.3 MiB，未扩大队列。独立的离线导出仍使用导出尺寸。
- src/app/main_window.cpp 的 buildUi 约 256–267 行只响应手动裁切开关，不再在载入多个素材后切为填满。独立瓦片和统一网格仍按各自的显示区域缩放。
- 最终本地测试版 D43C325AE6C0392B958FCBFA68294D5C912324F737236C2B25782491040A74BA。日志位于工作树 out。check-native-000342/LastTest.log 中 34/34 通过，含佳能 4K PQ 4:2:2 10-bit 强制软解同 PTS 检查和竖屏、超宽画面边缘像素检查。另测 software-sdr.txt 竖屏 1350×2160 及选中硬解比较对的 4K 回读。fitFinal/uitest.txt 实际便携目录双路启动后裁切按钮为关闭、开启、关闭。
- 本轮未过性能发布门槛。RTX 4060 Ti 使用 1920×1080 虚拟显示环境，check-native-225940 和 check-native-230841 中同源代码首次构建四路 P8.4 每路 51.90–59.85 fps。fitBuffers 记录部分慢轮 UI 间隔中位数 15.73 ms。fitClock 和 ab-234845 记录高精度计时器实验，后者开关各两轮均约 12.8 fps，撤回该实验。最终重编 check-native-000342/validation.txt 四轮各 30 秒，普通与 A/C 红框交替，每路 12.83–12.84 fps，无回退。同环境上一版 B9F5EBD8 也为 12.82 fps，见 fitFinal/previous.txt。
- fitFinal/summary.csv 另测四路 15 秒，每路映射 59.99 fps，RPU 901 次，CPU 下载 0，队列仅丢 1 帧，取帧 900，实际提交 193 个不同 PTS。统一网格就绪检查推迟 6032 次（含重复检查），抢锁失败 4 次。fitNoWait 关闭就绪检查后约 11.84–12.17 fps。该次瓶颈在取帧至呈现之间，尚未确定驱动或桌面合成端的具体原因。实体 4K 屏和 N150 尚未验证这次构建。
