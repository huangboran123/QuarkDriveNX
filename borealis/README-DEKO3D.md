# 云栈 · Deko3D 实验版 0.3.8-dk.1

将 ZIP 内的 `switch` 目录合并到 SD 卡根目录。在 Homebrew Menu 启动“云栈 · Deko3D 实验版”，推荐按住 R 启动一个已安装应用，以应用模式进入 Homebrew Menu。独立路径 `switch/QuarkDriveNX-Borealis-Deko3D/`，不覆盖 0.3.7 的 OpenGL 版；仍使用原来的登录记录。

## 对照测试 4K HEVC

1. 先播放一个已经正常工作的普通 MP4，暂停、跳转并切换全屏，确认画面和控制栏都正常。
2. 打开设置，确认硬件解码是“自动（优先硬解）”。重新打开之前失败的同一个 HEVC 原片。第一次触及常规像素上限后，符合条件的 HEVC/H.264/VP9 会自动重开一次，进入高分辨率仅硬解路径。保持软件像素限制，不会回退到高分辨率软解。
3. 播放中按 − 看诊断；如果已返回网盘，按 − 再按 Y。截图请包含「实际解码器」「视频渲染后端」「容器／编码／尺寸」、首帧和错误。使用 `hwdec-current` 判定硬件解码；尚未收到属性时显示“未确认”。渲染的 Deko3D、CPU 回退和未初始化是独立信息。
4. 用 OpenGL 版播放同一个原片作对照，记录是否出首帧、拖动后是否恢复、有无黑画面。硬解开启、Deko3D 已初始化和硬解成功不是一回事。

## 实现范围

- 按 [wiliwili 的 Deko3D 构建脚本](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/scripts/build_switch_deko3d.sh) 使用单独的 Deko3D 版 libmpv、libuam 及锁定的 NVTEGRA FFmpeg。
- [MPVCore](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp) 的方式：Borealis 取得当前交换链帧缓冲后，以 ready/done fence 与 mpv 的队列同步，随后再画 NanoVG 控件。此版输出尺寸随主机显示模式，不提供虚假的 480p／720p 切换；原片码率仍不变。
- 保留目录、扫码与登录记录、下载、PDF/Office/文本预览、音轨、字幕、倍速和快捷设置。播放和预览仍走原生 HTTPS Range 与内存，不写 SD 卡、不需要电脑桥接。
- 4K HEVC 的真实硬解兼容性要上机测试；容器、位深、采样、档次和帧率都可能影响结果。桌面验证不代表 Switch 硬解通过。

## 单独构建

沿用 Borealis 的 Switch 交叉编译和 PDF、Office 参数，使用**新的构建目录**。根据 `tools/deko3d-deps.json` 下载、校验 SHA‑256，在单独目录中解包 Deko3D 的两个依赖（不安装覆盖系统 OpenGL mpv），再加：

```
-DQDNX_USE_DEKO3D=ON
-DQDNX_DEKO3D_PORTLIBS=/独立前缀/opt/devkitpro/portlibs/switch
-DQDNX_GLM_INCLUDE=/源码目录/glm-1.0.1
```

本机 devkitPro 提供 deko3d 和 uam。构建目标为 `qdnx_borealis_deko_nro`，Borealis 的三个 NanoVG 着色器编译后放入独立 NRO 的 RomFS。
