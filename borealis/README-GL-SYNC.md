# 云栈 · 换帧对照 2（0.4.3-sync.2）

独立目录 `sdmc:/switch/QuarkDriveNX-GL-Sync2/`，不替换 OpenGL 正式版或 USB 诊断 2。不改媒体缓存、解码器或丢帧开关。视频仍由 Switch 直接读取，电脑只读 USB 数值。

平常使用采用修复时序：保留 wiliwili 的 GL 单纹理、着色器和 FBO。mpv 回调只标记有更新，在将视频纹理合成到窗口前取一次；不在 UI 线程等待未来的显示时间。预留一次 60 Hz 刷新的提前量，窗口实际完成 GLFW 换帧才向 mpv 报告 swap。不是强制把同一画面多计几次。

## 复核同一片段

打开原来那部 720p H.264 原画，保持 1×。**此独立对照版会在第一部符合条件的视频出画后自动开始，无需按 R3**。程序先后两次跳到 01:15 预热，用原时序 A、修复时序 B 各测 **01:20–02:00**。测试时忽略摇杆漂移、普通按键和瞬时暂停；只有主动返回或播放器终止才中断，保留中断原因和部分记录。两趟完成后继续用修复时序播放。若要主动复测，可按 R3；原始数据只留在内存，电脑读取完成前请不要关应用。

Windows 的源包内运行 `python tools/usb_sync.py --out 一个尚不存在的目录 --wait 240`，需要 Python 的 `hidapi`。只读专用 HID，既不装驱动也不开放端口。手动复制可用 Switch ZIP；Windows MTP 脚本用 `python tools/usb_install_live.py --sync-lab --deploy`，如有不同内容不会覆盖。

每张进入 VO 的帧记录媒体 PTS、取自原有播放器调用的音频 PTS 和采样时刻、mpv 目标显示时刻、进入队列、开始／完成 FBO 绘制及实际窗口换帧时间。时钟统一使用 mpv 的微秒单调时间；不混用播放秒数与系统时间。换帧时间代表 GLFW 返回，不是光学测量。缺失的时刻为空，不算零。匹配两趟的逐帧媒体 PTS，计算真实新画面数和实际 VO 丢帧增量；若 PTS 或边界不一致，保留原始记录，不输出“已改善”。

对照依据是 [wiliwili 默认 OpenGL 内核](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp)、[mpv 0.36 的 VO 调度](https://github.com/mpv-player/mpv/blob/v0.36.0/video/out/vo.c) 与 [libmpv 取帧超时分支](https://github.com/mpv-player/mpv/blob/v0.36.0/video/out/vo_libmpv.c)。只有固定的这一版库导入关系已验证；更换 mpv 须复核内部探针。构建时启用 `-DQDNX_SYNC_LAB=ON`，目标 `qdnx_borealis_sync_nro`。不启用时不编译该实验目标。
