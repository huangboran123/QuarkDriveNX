# 媒体构建资料

本次 NRO 将 libmpv 静态集成在进程内。播放器使用自行提供的只读字节流回调，软件视频渲染和 Horizon 音频后端；不是启动另一个播放器，也不需要局域网代理。本项目的文件会话逻辑仍在原生客户端中。

## 构建输入

| 组件 | 测试包使用的版本及源码 |
| --- | --- |
| Switch libmpv | 0.36.0-3，[wiliwili 维护的 Switch 构建配置](https://github.com/xfangfang/wiliwili/tree/yoga/scripts/switch)、[预编译包](https://github.com/xfangfang/wiliwili/releases/tag/v0.1.0)、[mpv v0.36.0](https://github.com/mpv-player/mpv/tree/v0.36.0) |
| Switch FFmpeg | 7.1-1，同一批 [wiliwili 构建输入](https://github.com/xfangfang/wiliwili/releases/tag/v0.1.0)；对应 [FFmpeg 7.1](https://github.com/FFmpeg/FFmpeg/tree/n7.1) 与 Switch 适配配置 |
| devkitPro portlibs | 版本、每个包的来源和 SHA-256 见 `tools/media-deps.json`。配方见 [devkitPro/pacman-packages](https://github.com/devkitPro/pacman-packages)；旧版本从归档镜像取得。 |
| Switch mbed TLS | 2.28.3-3，锁定清单中的 devkitPro 包。其加密库同时用于 AES-GCM 会话文件和 PBKDF2 密钥派生。 |
| stb_image | [9600522de53973336fa033a289858a4354cbb04c](https://github.com/nothings/stb/blob/9600522de53973336fa033a289858a4354cbb04c/stb_image.h)。只编入 JPEG 和 PNG，禁用了文件 I/O。 |

从锁定清单取得对应包，核对 SHA-256，用 devkitPro 包管理器安装，或将包中 `opt/devkitpro/portlibs/switch` 下的 `include/` 和 `lib/` 放在单独的媒体库目录。后者可用 `make MEDIA_PORTLIBS=/该目录` 编译。新版本的 MPV、FFmpeg 或其他依赖不能假定与锁定的静态库兼容。链接需要保留 MPV 软件渲染、只读流回调和 Horizon 音频后端。

二进制依赖中的 MPV 版本按其 GPL 构建分发，FFmpeg 包也带独立的许可证约定。测试 ZIP 附带相关授权文本和构建来源。对外再分发时应同时提供对应源码与构建记录，并保留第三方声明。
