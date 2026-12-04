# 云栈 · Deko3D 播放对照版 0.4.1-wili.6

将 Switch.zip 中的 `switch` 目录合并到 SD 根目录，再从 Homebrew Menu 打开「云栈 · Deko3D 播放对照版」。独立目录 `sdmc:/switch/QuarkDriveNX-Borealis-WiliFramePace/`，无需删除 0.4.1-wili.5 或 OpenGL 版。不需要电脑桥接。

## 与 wiliwili 的源码对照

本版针对原画持续播放，不更换下载器，不增加视频预取或帧缓存。参考版本固定在 wiliwili 提交 `88e5876bea9502d06f46a8656e3530684d3aaf7d`。

| 对照项 | 0.4.1-wili.6 的做法 |
| --- | --- |
| [设置默认值](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/utils/config_helper.cpp#L194-L199) | 与上游一样默认开启低画质解码、优先硬解。可在播放设置关闭低画质解码；这不是夸克的清晰度切换。 |
| [MPVCore 初始化](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L315-L369) | 当前 Switch libmpv 0.36 的 client API 是 2.1。开启低画质解码时按上游旧 API 分支逐项设置双线性缩放、抖动、HDR 亮度峰值计算等选项，而非请求不存在的 fast 预设。同时设置快速解码和跳过环路滤波。源分辨率与码率不变，缩放、滤波和 HDR 的外观可能不同。2.2 以上的库才走 profile=fast。 |
| [Deko3D 绘制](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L823-L845) | 直接画到 Borealis 当次取得的交换链图像：发出就绪栅栏并刷新队列 → libmpv 绘制 → GPU 等待完成栅栏 → report_swap → 控件。每个屏幕刷新都重绘，不复制上一帧，不把 OpenGL 离屏纹理路径套到 Deko3D 上。 |
| [事件订阅](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L398-L414) | 上游不持续订阅完整 demuxer-cache-state。云栈也取消常驻订阅；为了保留原有缓存进度条与 SD 统计，只在对应界面可见时异步取快照，每秒最多两次。此改动不影响 mpv 何时读数据。 |

夸克扫码、账号授权、网盘原画和 HLS 读取仍属云栈；没有将 B 站接口替换进来。保留全屏、倍速、授权清晰度切换、下载、媒体及文档预览。继续使用 mpv 原生缓存：默认 10 MiB 档和 SD 临时文件（`sdmc:/config/quarkdrivenx/cache/media/`），与 .5 一致。已有 `mpv.conf` 中的 `cache-on-disk=no` 等选择仍受尊重。

## 怎么验收

- 同一台 Switch，打开原先卡的同一个文件和时间段，两版都选**原画、1×**。看画面是否持续推进；声音有、画面停，不算通过。不需要改网络、缓存或降低档位。
- 按 **−** 打开诊断。**片源 / 新画面提交帧率** 前者来自容器，后者只计 Deko3D 提交的不同视频帧，按最近 2 秒统计，不把界面刷新或 mpv 的重复帧、重绘计入。它不是面板的物理扫描率。**最长无新画面**越大，画面停住的时间越长。手动暂停、跳转时重置观察窗口；数据不足显示「—」。
- 同时可见实际解码器（如 nvtegra 或软件解码）、渲染后端、解码／输出丢帧。24 fps 的片源应对照约 24 个新画面每秒，而不是追求界面显示 60 fps。返回、暂停仍应响应。

离线回归 `qdnx_local_hevc_distinct_frame_presentation` 从本地读一段移动的 3840×2160 / 24 fps HEVC Main10，前后两组使用同一桌面 libmpv 和 Mesa、同样的直接绘制，逐次读回像素检查新画面与空白帧。它可验证配置、帧计数和本机出画；不等同于 Switch 的 NVDEC、Deko3D 或用户原片实测。

本次运行：输入 6 秒 / 144 帧，输出采样为 640×360，软件解码，首帧出现后统一暂停 250 ms 再开始计时。A 是 .5 默认参数，B 是本版参数；另以相反顺序重跑，排除只看单次首帧预热造成的误判。

| 顺序 | 逐像素采样发现的新画面 | 新画面/秒 | mpv 输出丢帧 | 最长无新画面（ms） |
| --- | ---: | ---: | ---: | ---: |
| A → B：A | 144 | 23.75 | 2 | 101.5 |
| A → B：B | 144 | 23.76 | 0 | 102.6 |
| B → A：B | 144 | 23.75 | 0 | 99.2 |
| B → A：A | 144 | 23.76 | 0 | 134.1 |

四次都没有检测到首帧之后的空白画面。像素统计与 mpv 输出丢帧是不同计数。**这台电脑上两组的持续帧率几乎相同**，不是在 Switch 上已复现或修复原画卡顿的证据。复现入口：运行 CTest 中的 `qdnx_local_hevc_distinct_frame_presentation`，然后对同一测试程序和样片加 `--reverse`。
