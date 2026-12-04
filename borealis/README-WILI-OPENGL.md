# 云栈 · OpenGL 播放版 0.4.2-gl.1

把 Switch.zip 里的 `switch` 文件夹合并到 SD 卡根目录。在 hbmenu 选 **云栈 · OpenGL 播放版**。新版位于 `sdmc:/switch/QuarkDriveNX-Borealis-WiliOpenGL/`，不会替换旧版 NRO，也不需要删除旧版。建议通过游戏进入全内存 hbmenu，而非从相册以小程序模式测试 4K。

## 本版改了什么

- 对照 [wiliwili 常规 Switch 构建](https://github.com/xfangfang/wiliwili/blob/v1.6.0/scripts/build_switch.sh) 和 [MPVCore](https://github.com/xfangfang/wiliwili/blob/v1.6.0/wiliwili/source/view/mpv_core.cpp)。使用普通版 FFmpeg 7.1、libmpv 0.36.0、GLFW、OpenGL；没有链接 Deko3D，不会自动切到 Deko3D。
- mpv 有新画面或画面尺寸变化时，才把画面画到一张与显示区域匹配的 GPU 纹理。Borealis 显示这张纹理，再叠加控件。暂停时仍能打开菜单、切换窗口和全屏；没有为了刷新界面在 CPU 上来回搬运视频帧。
- 原画和夸克授权的 HLS 转码共用这个输出。清晰度按实际授权和分辨率显示，不保证每个视频都有 540P 或 810P。切换保留进度、暂停和倍速；无可用转码时仍可看原画。
- 保留扫码、已有登录、触屏、下载、音乐、图片、文本、PDF 和 Office 文字预览。Switch 直接连接夸克，不用电脑桥接。视频默认延用 mpv 的 **10 MiB 缓存档和 SD 临时缓存**，并尊重已有显式设置；不会把原片当作下载文件保存。此次没有新增预读算法。

## 对照原画卡顿

1. 设置里保留“自动（优先硬解）”。打开之前反复卡的同一原片，选 **原画、1×**，从原来卡顿的时间点播放。没有设置过的不必改缓存。
2. 按 **−** 打开播放诊断。“视频渲染后端”应为 **OpenGL**；“实际解码器”单独报告硬解（如 `nvtegra`）或软解。OpenGL 不等于硬解。高分辨率原画不满足硬解条件时不会为绕过限制而强行启用 4K 软解。
3. “片源 / 新画面提交帧率”只把实际新视频帧作为后一项，不拿界面刷新频率充数。如果有声音但画面停，可对照“最长无新画面”、解码／输出丢帧和可播缓存。诊断不需要提供播放地址、Cookie 或登录信息。

## 验证范围

交叉编译产物的链接映射使用常规静态 libmpv，ELF 中有 OpenGL 显示路径及 H.264 / HEVC 的 NVTEGRA 解码模块；有模块不等于当前片源已用上硬解。

离线在 Mesa/EGL 上对最终绘制结果取样：4 秒、3840×2160、30 fps 的 HEVC Main10 测试片，缩放到 640×360，识别到 120 个不同画面，首帧后未采到空白帧。另一组走应用自己的 Player 和内存测试源，验证原画、540P/810P HLS、切档位置、倍速、暂停跳转、全屏和顶底方向。以上不是 Switch 真机、真实账号流或 4K60 性能实测。
