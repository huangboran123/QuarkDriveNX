# wiliwili 源码对照

## 0.4.2-gl.4 · 直接编译上游 MPVCore

与 0.4.2-gl.3 的独立 EGL 线程不同，本版采用默认 OpenGL 分支的单窗口上下文、单 FBO 和 Borealis 换帧后的同步任务。源码导入覆盖 [Switch 解码设置](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L315-L369)、[更新回调](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L204-L234)、纹理与窗口绘制、异步打开媒体；账号和媒体读取权限仍由夸克网盘层管理。固定上游、差异、测试和安装见同目录《README-WILI-CORE.md》。

## 0.4.2-gl.2 · 同源解码 / 显示对照

默认播放器和流控不变。本版不把“自动硬解”或“OpenGL”当成实际硬解，而是同时对照实际 `hwdec-current`、FFmpeg 解出的 NVTEGRA 帧及硬件帧回读。普通版 libmpv 的 GL interop 驱动表是空表，不等于 FFmpeg 没有 Tegra HEVC 硬解。诊断里的 A / B 只选择下次视频输出，不切换 `PlaybackMode` 或缓存。先用一段早期顺播的普通视频做对照，再单测 4K，详见《README-OPENGL-TRACE.md》。

## 0.4.2-gl.1 · 常规 Switch OpenGL 版

对照 [Switch 默认构建脚本](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/scripts/build_switch.sh)，使用普通 `switch-libmpv-0.36.0-3` 和 `switch-ffmpeg-7.1-1`，不使用 Deko3D 专用包。依赖前缀、构建目录、hbmenu 名称和 NRO 路径均与 Deko3D 版分开。

播放参考 [MPVCore::on_update](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L204-L228)、[尺寸适配与绘制](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L741-L780) 和 [OpenGL 纹理合成](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L850-L900)：在 GL 线程消费 libmpv 更新，按可见区域分配 FBO，用 `FLIP_Y=1` 渲染并报告一次 swap。界面刷新只合成最新纹理，不重新解码或上传 CPU 像素。夸克授权、数据源和用户要求保留的 SD 缓存默认值仍由云栈负责，不引入 B 站视频服务。见同目录的《README-WILI-OPENGL.md》。

## 0.4.1-wili.6

本版的 Switch 对照是 [MPVCore::init](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L328-L369) 的旧版 libmpv 分支，以及 [MPVCore::draw](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp#L823-L845) 的 Deko3D 分支；不使用 OpenGL 离屏纹理。默认开启快速解码和缩放，仍然选择用户指定的原画或授权转码。按用户要求延用 .5 的默认 SD 缓存，而不是照搬上游 Switch 的 0 MiB 默认值。当前操作和测量口径见包内《README-上机测试.md》。

## 0.3.8-dk.1

这是与 OpenGL 包分开的 Deko3D 版：两套 libmpv 前缀及构建目录分离。Borealis 接入 Deko3D 和 NanoVG 着色器；视频按 wiliwili 的交换链路径，经 ready/done fence 协调 mpv 与界面队列。实际解码器用 `hwdec-current`，渲染后端另外记录。4K HEVC/Main10 的软件像素护栏有离线测试，Switch 的 NVTEGRA 解码与 Deko3D 画面需要真机检查。

## 0.3.7-set.1

与早期版本不同，本版把主页设置齿轮移到左栏底部；设置是全屏的两栏页面，“播放设置”与“界面设置”独立，沿用云栈的蓝白配色与深色主题。播放参照 wiliwili **Switch 的 OpenGL 版**，使用相同静态媒体包，移植解码选择、FBO 高级控制、线程与同步选项以及镜像的 copy 模式。不引入 wiliwili 的 deko3d 版或 B 站请求代码。可用范围、操作和验证方式见设置版的上机测试说明。

## 早期版本记录

`0.3.3-hw.1` 新增独立的 OpenGL/FBO 实验路径，参考下表的 MPVCore。与 wiliwili 的 `auto` 不同，本应用只请求 H.264/HEVC 的 `nvtegra-copy`，并在诊断里报告实际 `hwdec-current`。没有移植 B 站 DASH、账号、码率选择和播放业务。媒体版 `0.3.3` 仍走软件路径；下文「本次」指早前的界面及格式兼容性改动。

本次核对的 wiliwili 提交是 [88e5876（v1.6.0）](https://github.com/xfangfang/wiliwili/commit/88e5876bea9502d06f46a8656e3530684d3aaf7d)，其中
Borealis 子模块是 [5f08b28](https://github.com/xfangfang/borealis/tree/5f08b286f3df737f3321d2247a6fe633fcead03c)，与本实验版一致。

| 核对的实现 | wiliwili 的做法 | 本次采纳和边界 |
| --- | --- | --- |
| [主界面](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/resources/xml/activity/main.xml)、[设置页](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/resources/xml/activity/setting_activity.xml) | AppletFrame 承载左侧 AutoTabFrame，实际内容独立于侧栏，按键提示集中在底部。 | 网盘和个人信息改为同样的三区布局，用本项目的 Borealis Box/Label 与 NanoVG 绘制；左栏和内容区共享单一焦点模型，不复制 B 站资源。 |
| [VideoView](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/video_view.cpp)、[画质单元](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/resources/xml/views/player_quality_cell.xml) | 在同一套焦点树内注册手柄动作和触控手势；画质单元用可聚焦条目和勾选标记区分焦点与选中。 | 实验版保留原手柄映射和手势，关闭 Borealis 对这批事件的重复分发；宿主视图保留稳定焦点。按钮前景、背景和轮廓由同一主题样式提交，手柄焦点与已应用状态独立。 |
| [Borealis Button](https://github.com/xfangfang/borealis/blob/5f08b286f3df737f3321d2247a6fe633fcead03c/library/lib/views/button.cpp)、[输入模式切换](https://github.com/xfangfang/borealis/blob/5f08b286f3df737f3321d2247a6fe633fcead03c/library/lib/core/application.cpp) | 改按钮文字颜色会重算整个样式；从触屏切回手柄时，所用提交没有检查当前焦点是否为空。 | 上版先改背景再改白字，后者覆盖了背景；同时未给实验视图提供稳定焦点。此次修复这两条路径，不声称消除了所有真机崩溃。 |
| [MPVCore](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp)、[Switch FFmpeg 配方](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/scripts/switch/ffmpeg/PKGBUILD) | 播放由 libmpv 驱动，Switch 的 OpenGL 路线有独立视频纹理和硬解；通过 mpv 属性观察解码状态。 | 使用相同来源的 Switch 静态媒体库，确认含主流容器的解复用器和 H.264 / HEVC 的 NVTEGRA 后端；本次采用实际解码状态和编码诊断，仍保留软件渲染，不假装已经接通硬解。 |
| [PlayerBaseActivity](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/activity/player_base_activity.cpp) | 从 B 站返回的 DASH 清单选择实际视频档位和音轨；非 DASH 则处理 durl 返回的源。 | 只能参考「按真实播放源显示可选档位」。夸克当前授权接口只提供原文件，不套用 B 站 DASH 地址或虚构档位。 |

## 本次格式验证

文件列表按支持的扩展名显示播放入口；播放时在已有的内存首块内识别容器，必要时回退到后缀匹配。
只启用独立媒体容器的解复用器，不允许将伪装成视频的清单转化为外部请求。不改变 HTTP Range 校验、老版本的
缓冲策略、会话保存、下载到 SD 卡等行为。

桌面离线样本覆盖：MP4（回归）、MOV、3GP、HEVC 的 MKV（故意用 MP4 文件名）、VP9/Opus 的 WebM、
TS、M2TS、AVI、FLV、MPG 和 WMV。验证的是能出帧并识别编码，不代表 Switch 上高码率、大分辨率或各编码规格都流畅。

后续硬解应单独接入 MPV 的 OpenGL 渲染上下文与 FBO、实机确认 `hwdec-current`、做软件回退，
再验证休眠、全屏、挂载模式、跳转和退出。仅给软件路径加一个硬解开关不算完成迁移。
