# VideoCompare Studio 性能诊断版

解压到本机可写目录。保留同级 DLL、platforms、styles 和脚本。主程序默认关闭统计。脚本只对本次启动设置变量，结果留在本机。不要在播放器进程里同时开启原有逐帧日志。

## 在 UHD 770 上复测

1. 保持目标屏幕为主屏，推荐桌面 3840×2160、约 60 Hz，Windows HDR 关闭。测试不要遮挡、最小化、锁屏或同时运行第二个播放器。先核对结果中的 Adapter，双显卡机器可能选到独显。
2. **快速测四路**。将一段至少 40 秒的 4K60 杜比视界 P8.4 MOV 拖到 `profile_gpu.cmd`，或按下面的默认路径放好后双击。自动全屏、硬件解码优先、统一网格、HUD 开、SDR 输出。约半分钟后退出。测量时不移动鼠标，不操作播放控件。
3. **复现手动卡死**。双击 `Manual.cmd`，正常打开原文件或对比集、播放、换组。后台每两秒在 `profile-manual` 内写一行。卡死时等几秒再取最后一个 gpu-进程号.jsonl。主线程停止响应时后台可能继续写，整进程或系统冻结无法保证。需要分析的时间位置可按冷启动与稳态秒数定位。
4. **试用三缓冲**。双击 `Manual-3Buffers.cmd`，照常打开四路素材。只对统一网格改用 3 个交换链缓冲区，保留自动选路和原色彩策略，关闭 GPU 时间戳抽样。日志在 `profile-manual-3buffers`。额外缓冲可能增加显示延迟和显存占用。退出后直接打开 exe 即可还原。
5. **完整对照**。双击 `Matrix.cmd`，依次打开 24 次播放器，单次约 3 秒预热、9 秒统计及少量启动和采集时间。包括刻意强制使用独立瓦片的慢路径。下列测试样片需由本机提供，包内不含素材。

默认素材为 `G:\tmp\dji_export_20260712_105316_1783824796171_compose_0.MOV` 和 `G:\tmp\DJI_20260823151323_0041_D.MP4`。文件放在别处时可在解压目录的 PowerShell 里运行

```powershell
.\profile_gpu.ps1 -Mode Matrix -Seconds 9 -Hdr "D:\素材\P84.MOV" -Sdr "D:\素材\SDR.MP4"
```

从源码目录运行上述脚本需加 `-Player` 指定诊断版 exe 的路径。另有 `-Mode Control -Seconds 29` 检验时间戳查询开关、强制复制、HUD 开关，`-Mode Buffers -Seconds 29` 依次运行 2、3、3、2、2、3、3、2 个交换链缓冲区。加 `-Windowed` 改为最大化窗口，注意独立瓦片和网格的有效绘制尺寸会不同。以上模式维持解码队列上限 3，Buffers 不调整解码表面池。

## 看结果

- 自动测试输出到同级 `profile-日期-时间`。分析时保留完整文件夹里的 summary.csv、display.csv、sha256.txt 和各组 JSONL。进程异常退出时可能没有 CSV，优先保留 JSONL。脚本按 PID 读取 Windows GPU 进程内存计数器，未提供时留空。
- `cold` 为会话开始的前 3 秒，`steady` 为其后至写入时的累计值，不能把各行直接相加。每项用微秒记录 n、mean、max、p50、p95、p99。百分位为分桶上界，最高约 6.25% 量化误差，max 为实测。缺少计数一般表示 0，缺少耗时表示无可用样本。脚本使用关闭前的完整行，CSV 的 LogLine 从 1 开始。最后一行可能含关闭开销。后台无锁读取多项计数，边界可能差一帧。
- 1 到 8 对应画面位置，all 包含网格及 UI 等公共工作。presented 只计成功 Present 后相邻变化的非合成 PTS。fps 按窗口实耗时间计，包含停顿，短窗可能略大于标称值。没有测到 DWM 最终扫描输出。手动暂停、换组和 A/B 切换时计数按位置累计，精确比较用固定片源自动测试。
- hwFrames、swFrames、bindFlags、format、slices 和 pool 来自实际输出。target 为最近一次 HDR 映射尺寸，viewport 为网格全屏或独立瓦片的物理尺寸。transferAttempts 为应用播放路径下载尝试。mapped 为成功原生映射数，rpu 为使用结构化 Dolby Vision 元数据次数。copyCommands 计应用显式 GPU 复制。不会检测驱动内隐式复制。Valid 仅检查选路、HUD 和是否有成功新帧，不能当成流畅性达标。
- queueDropPct = queueDrops / (taken + queueDrops) × 100%，仅统计播放时按 PTS 从三帧队列取出及淘汰的帧。mappedDrops 是其中已完成原生映射的淘汰帧。taken 与 presented 差距还可能来自取帧后替换、绘制合并及 DXGI 忙。网格每路 CSV 重复列出的 Busy 指同一个公共计数，不能求和。
- decodeWait/Hold、hdrWait/Hold、tileWait/Hold 分别表示 FFmpeg 最外层回调、原生 HDR、独立绘制的等待和持锁。gridRetries 为抢锁失败次数，gridRetryDelay 为首次失败到下次取得锁的墙钟时间，包含定时器调度。gridHold 为成功走到 Present 的一次持锁。uiGap 含定时周期，uiTick 含函数体耗时。uiAgeMs 为最近一次心跳距写入的毫秒数，lockOwner、ownerSlot、heldMs 是采样时仍持有主要临界区的线程阶段，不能替代线程栈。
- copyCpu、hdrCpu、gridCpu、tileCpu 与 presentCpu 计 CPU 调用区间，可能含驱动阻塞。copyGpu、hdrGpu、gridGpu、tileGpu 为每路约 1/16 的异步时间戳区间，可能包括依赖、调度和供给空洞。不要把各项相加作为纯着色器时间。gpuInvalid 为创建失败或时间戳无效，gpuSkipped 为环满。采集停止时不等待尾部查询，跨窗口的 GPU 样本归入读取时的窗口。Control 中的 gpu0 仅关闭时间戳，硬解和 GPU 渲染仍保留。

## UHD 770 定位顺序

- 先在 display.csv 和 summary.csv 确认分辨率、驱动和实际 Adapter。核显与独显共存时，以播放器日志记录的 Adapter 为准。
- 查 Bind、Pool、Slices、Target、Copies 和 Transfer。Bind 的 0x8 位表示允许着色器读取，是否执行显式复制看 Copies。没有 CopyGpuP50 数字时，需分清没有复制、没有开查询和查询未取得有效结果。
- 对比 Mapped、Taken、PTS、Drops 和 Busy。若四路每秒各有约 60 次映射和取帧，PTS 却只有个位数，优先分析呈现。若映射本身只有个位数，对照 HdrGpuP50、CopyGpuP50、HdrWait95、HdrHold95 和 DecodeWait95，并查看 JSONL 中的 P99 和最大值。卡住时比较相邻几行 uiAgeMs、lockOwner 和 heldMs，只有等待时间不能判定谁阻塞。
## 2026-12-18 · Intel HDR Vivid 调度对照（内部测试）

优先用这个入口测 4K30 HDR Vivid。在笔记本上解压到可写目录，将原始 VID_20250101_095359.MP4 拖到 Test-Vivid.cmd。也可将该视频放在 Player 目录或它的上一级后双击脚本。该片长约 13.48 秒，测试每轮在启动后约 10.7 秒关闭，取前 3 秒之后约 7 秒的数据。请让本机屏幕保持亮起，关闭其他播放器，保持供电。约 80 秒后查看 Player 下新生成的 profile-日期-时间。保留整个目录，包括有错误时的 error.txt。

|轮次|路数|运行设置|
|---|---:|---|
|1、4|4|旧调度，同一二进制关闭两个新开关|
|2、3|4|开启两项优化，关闭 GPU 时间戳|
|5|4|只开启共享锁让行|
|6|4|开启两项优化和 GPU 时间戳|
|7|1|开启两项优化，测单路上限，同样使用全屏统一网格|

Vivid 列统计实际采用的 CUVA 场景亮度参数。该片的 RPU 为 0 属正常情况。Vivid 统计不代表实现了完整的 CUVA 创作曲线。脚本的 Source 列记录文件名。Valid 只核对处理路径。MapFPS 是每路每秒完成映射的次数，FPS 按成功提交的新 PTS 统计，不能当作显示器实际扫描帧率。

Requests、Claims 为网格请求和取得调度机会的次数，Yields 为各路短暂让出的次数。Retries 为网格未拿到锁的次数。Deferred 是等待 DXGI 接收时暂缓绘制的检查次数。PacingFallback 为等待超时或失败后停止预检的次数。网格计数只看一行即可。重点比较第 1、4 轮和第 2、3 轮各路最小 FPS 及 GapMaxUs，也要对照 MapFPS、GridRetry95 和 Present95 排查上游吞吐和下游阻塞。若退出后没有 summary.csv，仍可使用各轮 JSONL。

普通启动也启用这两项优化。在启动前设置环境变量 VCS_GRID_HANDOFF=0 关闭工作线程让行，VCS_GRID_WAITABLE=0 关闭交换链预检。脚本测试会按每轮定义覆盖变量。该版本已通过 RTX 4060 Ti 连接实体 4K 主屏的四路杜比视界回归。虚拟屏未达到 59 fps，新版尚未在 N150 实测。仅供内部测试，请保留旧版。
