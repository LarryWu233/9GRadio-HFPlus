# 成熟实现的复用记录

## 0.29.0：AIS 与麦克风 CW

- AIS 复用 [AIS-catcher](https://github.com/jvde-github/AIS-catcher/tree/d5b1e0a50c68f81e8ef59a057899530bf365fc0a)，GPL-3.0-or-later。原始 `Source/`、CMake 和许可证保持不变，文件清单在 `cpp/vendor/ais-catcher/SHA256SUMS`。只构建无界面的 stdin/JSON 解码器；不启用第二套 USB 驱动、外发订阅、Web/API 或数据库。现有 Android 源提供 UInt8/Float32 IQ，设备仍由应用独占管理。
- 麦克风及 WAV 的 CW 复用 [ggmorse](https://github.com/ggerganov/ggmorse/tree/7b4822a8cfdbb1addfe497f3ae8186f142a4ee79)，MIT。原始核心、滤波、FFT/Goertzel、速度分析和解码源码均保持不变，保留 FFT 原始来源注释及许可证；校验见 `cpp/vendor/ggmorse/SHA256SUMS`。接入自动音调检测和速度估计，保留固定 WPM。软件内窄带 CW 仍使用既有 multimon 实现。
- `cw_audio_worker.cpp` 只负责 Float32 PCM、进程与结果帧；上游 stdout 转到私有 stderr，使用 `takeRxData` 输出文本。有限文件的 3 秒解码尾部排空沿用上游示例，仅用于解码器前瞻，不修改监听或录音。
- SSTV 的 Robot36 核心未替换。“保存”通过 Android MediaStore 写入 `Pictures/9GRadio HF+`；未完成写入的记录保持 pending，失败删除该媒体记录并保留应用历史。后台自动历史仍留在应用目录，不自动塞满相册。
- LRPT 应用户要求暂缓；SatDump/VOLK 构建探测不进入本次源码依赖与安装包。

## 架构预览 19：AM 频道选择性

- 复用本项目预览 18 固定提交 `9558a8eb7fcf5b81809542451b64738ba69efdb2` 中的 `PolyphaseResampler` Blackman–Harris FIR 系数设计和 `cpp/include/volk_android.h` 的 VOLK 派生内积内核，GPL-3.0。两个文件保持原样，规范化 LF 的 SHA-256 在 `cpp/vendor/sources.json`。这里固定的是项目已包含的版本，不把现有头文件的上游提取版本说成已核实。
- `channel_filter_jni.cpp` 只适配连续块的历史重叠、系数顺序和通道私有缓冲所有权，直接调用现有 `gnuradio_volk_32f_x2_dot_prod_32f`；未另写卷积、窗函数或滤波器设计。
- 原源速率抽取滤波保留。AM 在降低后的频道采样率再做 96 taps 的 RF 选择，以避免固定短 FIR 在高输入采样率下的宽过渡带让相邻载波进入非线性检波。96 是完整的六组 16-float 内积，避免 ARM 路径的标量尾部；x86_64 使用既有标量内核。
- 核心通过 `ComplexChannelFilter` 串行端口接入，和 `AmProcessor` 检波端口分开。输入为频道私有 IQ，可原地处理；原始 IQ 录制、独立测量和源数据不变。只作用于新 AM 路径，其他模式不启用；未切换重采样器、FFT 或音频后端。
- 代价为 48 kHz 频道率下约 0.99 ms 的固定 FIR 群延迟。针对性混合载波、通带、任意块边界、重置及同源 CPU 对照见[预览 19 验证](validation/architecture-19.md)。

## 架构预览 18：可插拔 AM 检波

- SAM 直接编译 Warren Pratt 的 [WDSP 2.11 amd.c / amd.h](https://github.com/TAPR/OpenHPSDR-wdsp/tree/e69de50d1d702216098019013899ad87534c64e0/wdsp%202.11/Source)，固定提交 `e69de50d1d702216098019013899ad87534c64e0`，GPL-2.0-or-later。原始文件 SHA-256 在 `app/src/main/cpp/vendor/sources.json`；许可随源码与 APK 提供。
- `xamd` 的 PLL、DSB 和 Hilbert 单边带分离内核保持原样。仅适配独立头文件、分配与排除上游 RXA 全局接口。JNI 负责所有权、配置重置、锁定状态观察、失锁时向包络的 20 ms 过渡，以及本项目 IQ 正频率约定与上游边带编号的转换。锁定状态是适配层观察值，不是上游提供的标志。
- 载波 AGC 复用已固定的 [SDR++ AGC 包络跟踪](https://github.com/AlexandreRouma/SDRPlusPlus/blob/f10fb98af8b80de01de94e60c17608e4281e2515/core/src/dsp/loop/agc.h)，GPL-3.0；原文件已在 `vendor/sdrpp/agc-original.h`。设置归一化目标、快/慢时间常数、最大增益和低电平增益保持策略，并平滑增益。未接入 WDSP 的 `wcpAGC`，也未另写 PLL。
- 包络幅度、音频去直流、Butterworth 低通与 tanh 保护沿用项目既有 AM 的数学形式；低通现在由 RF BW、所选边带、实际采样率及用户 Audio BW 限制。保护限幅保留并增加触发比例，未作为本轮主要音质改造。
- 核心通过 `AmProcessor` 串行端口接入，Android 的 `NativeAmProcessor` 管理原生资源；不接触 USB、地图、数据库或播放设备。ACARS 保持原有检波器，仅共享居中载波的 IQ 去直流保护。普通 USB/LSB 不变，SAM USB/LSB 是保留载波锁定的 AM 子模式。
- 默认包络 / Auto Audio BW / Slow AGC / 最大 40 dB。低于 −110 dBFS 时不继续抬升增益，持续 0.5 s 后平滑回到不超过单位增益；这不是额外静噪门。AM 主 AGC 开启时跳过监听响度补偿，原有保存值不改。

## SDR++ 显示重采样

- 项目：[AlexandreRouma/SDRPlusPlus](https://github.com/AlexandreRouma/SDRPlusPlus)
- 固定提交：`f10fb98af8b80de01de94e60c17608e4281e2515`
- 原实现：[core/src/gui/widgets/waterfall.cpp 的 doZoom](https://github.com/AlexandreRouma/SDRPlusPlus/blob/f10fb98af8b80de01de94e60c17608e4281e2515/core/src/gui/widgets/waterfall.cpp)
- 许可证：GPL-3.0；本衍生项目同为 GPL-3.0，复用组件的原始许可文本随 `docs/licenses/SDRPlusPlus-GPL-3.0.txt` 提供。
- 接入位置：`ui/SpectrumRasterizer.kt`、`ui/WaterfallView.kt`。
- 复用方式：将每个显示像素覆盖的 FFT bins 取最大值，保留窄峰；放大时保留原 bin 电平，不在两个 bin 之间混色。Kotlin 适配分数平移坐标、可见范围与越界空白，复用输出行数组。
- 范围：仅显示栅格化；未替换 FFT、滤波、重采样或监听音频算法。
- 验证：窄载波落在旧插值位置之间、放大保持独立 bin 电平、越界不伪造边缘信号的单元测试；实际 Android 位图检查；既有频率定位、历史保持与环绕测试。

## SDR++ 的 HF+ 启动顺序

- 同一固定提交的 [source_modules/airspyhf_source/src/main.cpp](https://github.com/AlexandreRouma/SDRPlusPlus/blob/f10fb98af8b80de01de94e60c17608e4281e2515/source_modules/airspyhf_source/src/main.cpp)。
- 参考其先选择速率、配置硬件、再开始采样的顺序；复用本项目既有接收源关闭/开启流程，使运行中变更 HF+ 采样率也重新建立对应的 DSP 和播放时钟。
- 这是接入与生命周期适配，没有复制或另写音频后端。官方 libairspyhf 仍负责 HF+ 采样、校正与硬件控制，驱动来源见 `app/src/main/cpp/vendor/sources.json`。

## alpha14：readsb ADS-B 与地图呈现

- ADS-B 复用 [wiedehopf/readsb](https://github.com/wiedehopf/readsb) 固定提交 `5d13a0c2b2a6d22949b8b13c5424f28b7f3e1ead`，GPL-3.0-or-later。源码、COPYING、版本和归档 SHA-256 在 `cpp/vendor/readsb/`；链接 zstd v1.5.7，按 BSD-3-Clause 使用，完整许可在 `cpp/vendor/zstd/`。
- 原样编译 `demod_2400.c`、Mode S、CRC、CPR 与跟踪内核，独立进程从 stdin 接收 **2.4 MS/s UC8 原始 IQ**。Android 继续独占 USB；不启用 readsb 的原生 USB 后端，不将监听 NR/NB/SQL 音频送进解码器。
- Android 适配涉及 `readsb.h` 的 `posix_memalign` 兼容分配、`util.c` 的条件唤醒与 POSIX `pthread_join`、CMake/PIE 打包，以及 stdin／进程／最终 JSON 的生命周期管理。架构分支另外修复启动期退出请求、正常 EOF 状态竞态，并移除退出信号处理器中会重入 libc 时间锁的日志调用。具体改动在 `cpp/vendor/readsb/UPSTREAM.json`；未另写或修改 ADS-B 解调及定位算法。
- 地图复用 [MapLibre Native Android 13.7.1](https://maplibre.org/maplibre-native/android/api/) 的 OpenGL 包；原版 APK 使用的 OSM 栅格地址作为默认来源。地图与雷达在接收模块内切换，目标数据由接收服务维护。MapLibre 保留 HTTP 缓存；请求携带应用 User-Agent，按 [OSM 瓦片政策](https://operations.osmfoundation.org/policies/tiles/) 显示署名，不批量下载公共瓦片。
- 指南针由 Android [方向传感器 API](https://developer.android.com/develop/sensors-and-location/sensors/sensors_position) 提供磁北朝向，显示层只绘制刻度，不将手机朝向称为无线电信号方位。距离使用 Android `Location.distanceBetween`，不从信号强度推算距离。

## 未集成的参考

Google Oboe、SDR++ Android AAudio 音频模块本轮仅阅读。实收证据指向启动时的设备速率与处理时钟不同步，本轮没有将它们接入 APK，也不将它们列为已使用的音频依赖。

## alpha11：监听响度补偿与自动陷波

- AGC：复用相同固定提交的 [SDR++ loop/agc.h](https://github.com/AlexandreRouma/SDRPlusPlus/blob/f10fb98af8b80de01de94e60c17608e4281e2515/core/src/dsp/loop/agc.h)。原文件与 GPL-3.0 文本在 `cpp/vendor/sdrpp/`。将包络跟踪、增益计算和限幅前瞻适配为独立处理器，去掉 SDR++ 线程/stream 框架；立体声以左右最大幅度共用增益，并补齐对称补偿上限。监听包络参考设为 0.025（约 −32 dBFS），攻击 5 ms、恢复 400 ms，补偿范围可选 ±3 至 ±18 dB，默认 ±12 dB。
- 自动陷波：直接编译 [Warren Pratt WDSP anf.c](https://github.com/g0orx/wdsp/blob/49084f50c583a73644e03bcb56443fa9deb327de/anf.c)，固定提交 `49084f50c583a73644e03bcb56443fa9deb327de`，GPL-2.0-or-later；选择按 GPL-3.0 与本项目组合分发。原许可声明、完整 `COPYING` 在 `cpp/vendor/wdsp/`。
- WDSP 修改仅为：`comm.h` 换成 Android 独立分配/类型适配头；编译条件排除接收机全局配置接口及 Windows 导出声明。**xanf 内核未改写**。沿用 RXA.c 的 2048 环形缓冲、64 taps、16 samples delay 与变量泄漏参数；使用上游可调参数 `two_mu`，界面跟踪速度 1–10 对应 0.001–0.010，默认 0.005。
- `listening_audio_jni.cpp` 仅负责缓冲、左右声道和启停 20 ms 混合；`ListeningAudioProcessor.kt` 管理线程安全的 native 生命周期。关闭两项时保持样本值；不增加帧、不丢弃帧。切模式/输出速率清理处理历史。CW/CWR/RAW 暂停陷波，保留有意的音调。
- 接入位置在监听音频分支、静噪和音量之前；APRS/ACARS 等解码输入及 `audioFlow` 保持原始解调音频。已解码数字语音仅在进入扬声器前处理。
- 响度补偿不会提升射频信噪比；陷波针对持续窄带音调，可能削弱音乐或语音中的稳定谐波，默认关闭，分别提供开关。

## alpha12：解调前宽带 IQ 脉冲抑制

- 直接编译 WDSP 作者维护的 [TAPR/OpenHPSDR-wdsp 2.11 nobII.c](https://github.com/TAPR/OpenHPSDR-wdsp/blob/e69de50d1d702216098019013899ad87534c64e0/wdsp%202.11/Source/nobII.c)，固定提交 `e69de50d1d702216098019013899ad87534c64e0`。GPL-2.0-or-later，与本项目按 GPL-3.0 组合分发；原文件版权声明和许可在 `cpp/vendor/wdsp-nb/`。
- AM/USB/LSB/DSB 选择插值式 NB2 的 mode 4，复用它的幅度背景估计、脉冲判断、前后样本插值、余弦过渡和持续干扰恢复状态机。`xnob` 内核与该提交逐字符相同，没有另写检测或修复算法。旧 g0orx 副本的持续干扰恢复分支有不同的数组索引，选用作者发布版已有修正。
- 上游文件仅更换 `comm.h` 为独立 Android 类型/分配适配头；Windows 临界区由 Kotlin 对象监视器承担串行处理、配置及销毁。分配容量由当前固定采样率计算，覆盖 RTL 3.2 MS/s；速率变化重建实例，不在原容量上提高采样率。
- 接入参数：前/后过渡各 50 μs、提前 50 μs、保持 100 μs、最大修复序列 2 ms、背景跟踪 10 ms。检测门限为背景幅度的 3–20 倍，默认 8 倍。是实例参数选择，不是内核改写。
- 原始 IQ 先录制、生成频谱并供原始数据消费者使用；复制为处理缓冲后，在通道抽取/滤波及解调前执行 IQ NB。原始输入块保持不可变；FFT/瀑布展示原始接收情况。
- WDSP 分支用匹配的干路延迟及 2 ms 混合衔接开关，保证同一模式下开关前后采样时序一致。912 kS/s 时固定延迟 2061 个复数样本，约 2.26 ms。模式、频率、速率变化清理旧历史。
- FM/WFM/WFM Stereo/NFM 使用同一固定提交的 [SDR++ noise_reduction/noise_blanker.h](https://github.com/AlexandreRouma/SDRPlusPlus/blob/f10fb98af8b80de01de94e60c17608e4281e2515/core/src/dsp/noise_reduction/noise_blanker.h)。保留幅度跟踪、超门限判断、I/Q 同比正增益缩放；仅去除 stream 框架，适配交织样本和 10 ms 跟踪参数。该分支不插值、不改变采样位置与相位、无前瞻延迟，开关的 2 ms 混合同样只改变正增益。
- 广播 FM 补充测试实际发现通用 WDSP 插值参数会加重相位杂声，因此正式版本分开选择算法，而不将 AM 的参数直接套在 FM 上。此处复用的是 SDR++ 已有 IQ 幅度抑制，不是新写 FM 修复算法；原头文件与许可随源码提供。
- 按用户更新的要求，只有 AM/FM/WFM/WFM Stereo/NFM/USB/LSB/DSB 使用降噪处理。数字模式与 CW/CWR/RAW 完整旁路 IQ NB、音频 NR、陷波和响度补偿；界面关闭并禁用相应控件，模拟模式选择仍被记忆。CW 属于音调信号，此次也保留原样。未接入任何神经网络组件。
- 删除接收链路中的单声道及左右声道音频 NB 调用，避免同一脉冲又在音频端置零。`AudioDsp.NoiseBlanker` 仅保留给旧诊断代码，不参与接收。


## alpha23：现有 Views 上的 Material 3

- 复用已经依赖的 **Material Components for Android 1.12.0** 的 Material 3 Dark 主题、MaterialSwitch、Slider、按钮和文本输入样式；Apache-2.0，依赖版本不变。官方源码与对应文档：[material-components-android 1.12.0](https://github.com/material-components/material-components-android/tree/1.12.0)。
- 回中动画使用该依赖链已有的 **AndroidX DynamicAnimation 1.0.0** `SpringAnimation`，Apache-2.0。没有自行实现弹簧积分器；原 `TuningMath.rate` 与硬件命令调度不改。
- AndroidX Preference 继续负责保存、依赖与监听，新布局和开关 widget 只调整显示。没有引入 Compose 或更换 DSP／驱动。
- 用户指定的 [hamen/material-3-skill](https://github.com/hamen/material-3-skill) 为设计参考，MIT；未将其 Compose 示例作为应用实现。映射、所读内容摘要与验证边界见 [Views 设计规范](ui/material3-views.md)。

## RSP1 实验版

- 复用 [libmirisdr-5](https://github.com/ericek111/libmirisdr-5) 提交 `6392af06ba02154765ecb8d1ddc29dbe3c62b402` 的 MSI2500/MSI001 初始化、采样率、频率、增益及 252_S16 IQ 转换代码。选择按 GPL-3.0 与本项目组合分发。版权声明、GPL-2.0 文本及原始文件校验值收录于 `app/src/main/cpp/vendor/libmirisdr-5/`，许可也随 APK 提供。
- 原始归档的 SHA-256 为 `f1cb09a357786e3de0427a6b8c55e33ee6427a507f5fab4cecd92890ab63fbc5`。`UPSTREAM-SHA256SUMS` 记录修改前文件。改动集中于授权 FD 打开时选择前端配置、保留第一个 USB 控制错误、限制控制超时、修复 32 位包地址移位及一处格式说明符。
- `rsp1_driver.c` 用已有的 libusb 进行 USB 传输和取消，调用上游寄存器和数据转换实现。JNI 把上游的左对齐有符号 16 位值归一化成 Float32，送入现有 `IqSource` 契约。解调和录制格式沿用现有接收链路。
