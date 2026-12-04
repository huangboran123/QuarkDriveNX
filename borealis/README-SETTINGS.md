# 云栈 · 设置实验版 0.3.7-set.1

把 ZIP 内的 `switch` 目录合并到 SD 卡根目录，从 Homebrew Menu 启动“云栈 · 设置实验版”。建议使用应用模式。本版与 0.3.6 和 Office 版的路径不同，不覆盖旧包；登录记录沿用现有设置。

## 操作

- 网盘和“我的”页面左侧最下方是独立齿轮。可点按；用手柄可按 − 直接进入，也可按 ← 进左栏、↓ 移到齿轮再按 A。齿轮上方是诊断，+ 仍退出应用。
- 独立设置页左边分为“播放设置”和“界面设置”；L / R 可换页，也可切到左栏用方向键选择。A 或点按修改，B 返回进入设置之前的界面，Y 查看播放诊断。
- 界面可跟随主机、强制浅色或深色，也可让全屏的进度栏和按键提示常驻。界面设置即时生效，解码与缓存改动在下次打开媒体时生效。本版设置只保留在当前会话，不向 SD 卡额外写设置。
- 播放中 Y 打开当前视频的快捷设置，里面按 L 进入独立设置页。全屏、倍速、进度拖动、字幕、音轨和下载仍可用。

## 解码路径

- 对照 wiliwili 的默认 Switch OpenGL 路线和构建脚本：沿用已经锁定的 FFmpeg 7.1 / libmpv 0.36.0 包，以及同一提交的 Borealis。重做了输出和解码的选择：正常输出经 OpenGL FBO，关闭硬解仍可用 OpenGL；“自动”由 libmpv 选择底层硬解，镜像滤镜切至 `auto-copy`，退出镜像恢复 `auto`。
- FBO 更新在界面线程处理，提交后报告交换；启用高级渲染控制，关闭 libavcodec 直接渲染，采用 Switch 的四解码线程及 OpenGL 同步选项。低画质选项使用 libavcodec 快速解码和 OpenGL fast 渲染预设。
- FBO 初始化或首帧输出失败可回退到 CPU 输出；过像素护栏的大源只对限定编码尝试一次严格硬解，不开放大画面软解。诊断分开显示实际解码器与 OpenGL／CPU 输出，不把开启硬解等同于已经硬解。
- 未移植 wiliwili 的独立 deko3d 版本、B 站 DASH 档位或音频编号。继续使用夸克的授权 HTTPS Range、原文件容器白名单、前向缓存预算、内存预览和手动下载。预览、播放都不使用电脑桥接，不在 SD 卡缓存媒体。

真机建议依次测试：从主页齿轮进入、浅／深色切换、全屏控制栏、同一个 H.264 或 HEVC 文件分别打开和关闭硬解后的诊断、首次打开／退出和来回拖动。4K 规格和 NVTEGRA 是否真的启用以 Switch 真机为准。

参考：[主页布局](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/resources/xml/activity/main.xml) · [独立设置页](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/resources/xml/activity/setting_activity.xml) · [MPVCore](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp) · [Switch OpenGL 构建](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/scripts/build_switch.sh)。
