# 云栈 · QuarkDriveNX

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Nintendo%20Switch-E60012.svg)](https://github.com/huangboran123/QuarkDriveNX/releases)
[![Release](https://img.shields.io/github/v/release/huangboran123/QuarkDriveNX)](https://github.com/huangboran123/QuarkDriveNX/releases/latest)

面向 Nintendo Switch（Atmosphère / hbmenu）的非官方纯原生夸克网盘客户端（**0.5.0 统一单版本**）。运行时由 Switch **直接通过 HTTPS 连接夸克官方服务端**，无需电脑、NAS、夸克 CLI、Cookie 配置文件或任何中转代理，集网盘浏览、高速直连下载、在线原画/转码播放以及图片/文本/PDF/Office 纯内存预览于一体。

---

## 核心亮点

- **纯原生直连、零外部桥接**：本机完成扫码登录、目录分页、云端最近记录同步、断点续播回写、在线流媒体读取与高速下载，手机与 Switch 无需处于同一局域网。
- **高流畅度 OpenGL 在线播放**：基于移植自 **wiliwili** 的 `MPVCore` 单纹理 OpenGL/FBO 渲染管线与 **`QDNX_WINDOW_SWAP` 窗口真实换帧回执**，默认采用纯内存缓存（`cache-on-disk=no`）规避 SD 卡同步写卡抖动，支持 **31 种视频格式** 与 **13 种音频格式**。
- **原画并发预读 + 云端多清晰度切换**：原画路径采用 **4 连接 × 2 MiB 有界滑动窗口并发预读**；同时支持后台探测并无缝切换夸克云端已转码 **TS / fMP4 HLS** 清晰度（单 GET 边校验边交付），切档保留进度与倍速。
- **全格式纯内存预览（不写 SD 卡）**：内置流式降采样图片解码器（上限 64 MiB）、UTF-8 分页文本阅读器、静态裁剪 **MuPDF 1.28.6** PDF 阅读器与 **libarchive + TinyXML2** Office（`DOCX / XLSX / PPTX`）内容预览器。
- **并发分片高速下载 + 异步写卡**：对 ≥8 MiB 且支持强 `ETag` 的文件自动启用 **4 连接 × 4 MiB 并发分片下载**（不支持 Range 时自动降级单 GET），配合空间预分配、独立写卡线程、`.part` 临时文件校验与原子重命名保护 FAT32 数据完整性。
- **原生系统体验与完备诊断**：基于 **Borealis** 框架支持系统浅/深色自动跟随、原厂 `qlaunch.bfsar` 交互音效（无固件时自动程序化合成兜底）、播放器实时无隐私诊断面板（`−` 键）以及首页网速/双连接 Range 对照测速。
- **硬件随机加密会话**：本机登录态使用 `csrngGetRandomBytes` 与 **AES-256-GCM**（`mbedTLS`）加密存储，退出应用不掉登录，主动退出登录时先删密钥再删密文。

---

## 技术架构

### 整体分层与数据流

```mermaid
flowchart TB
    subgraph UI["borealis/ 原生 UI 与渲染宿主层"]
        BrowserUI["Borealis 浏览与个人页<br/>网盘 / 最近 / 个人中心 / 网速诊断 · 系统浅深色"]
        WiliOSD["wiliwili 全屏播放器 OSD<br/>顶底控制栏 / 锁屏 / 音轨字幕倍速画质抽屉"]
        UISound["低延迟 UI 音效引擎<br/>qlaunch.bfsar (switch-libpulsar) / 程序化兜底"]
        SwapHook["窗口换帧与网络调优<br/>--wrap=glfwSwapBuffers · BSD TCP 2 MiB 接收窗"]
    end

    subgraph Core["native/ 跨平台核心业务与媒体层 (C++17)"]
        Wire["协议与客户端层<br/>qdnx_wire / qdnx_client / qdnx_switch (libcurl 双句柄+CDN池)"]
        Vault["安全与同步层<br/>qdnx_vault (AES-256-GCM) · qdnx_history (云端+本地融合)"]
        Stream["流媒体安全传输层<br/>4x2MiB 并发预读 · qdnx_hls (TS/fMP4 单GET虚拟清单)"]
        Player["播放渲染核心<br/>qdnx_playback (libmpv 0.36) · qdnx_wili_core (单纹理FBO)"]
        Preview["纯内存预览引擎<br/>libjpeg/png/webp · UTF-8分页 · MuPDF 1.28.6 · libarchive+TinyXML2"]
        Diag["无隐私观测探针<br/>qdnx_playstats / qdnx_codec_probe / qdnx_rangediag"]
    end

    subgraph Wrap["链接器 --wrap 安全边界与观测拦截 (10 符号)"]
        WrapIO["avio_open2 / avio_close / ffurl_open_whitelist / avformat_open_input<br/>仅传不透明进程句柄 · 绝不暴露签名 URL 或 Cookie"]
        WrapTLS["mbedtls_x509_crt_parse_file → 注入 HOS 系统根证书"]
        WrapHW["avcodec_receive_frame / send_packet / av_hwframe_transfer_data<br/>观测 NVTEGRA 硬件帧与回读耗时"]
    end

    subgraph OS["Nintendo Switch Horizon OS & 静态依赖"]
        Libs["libnx · FFmpeg 7.1 · libmpv 0.36 · Mesa/EGL · libcurl · mbedTLS · libass"]
        SD[("SD 卡存储<br/>resume.qdv + resume.key · settings/history.json<br/>downloads/ (异步写盘) · fonts/ (字幕字体)")]
    end

    UI <--> Core
    Core <--> Wrap
    Wrap --> Libs
    Core <--> SD
```

### 架构演进与仓库代码定位

项目历经三代演进，并在 **0.5.0** 统一为单一正式发布版本：

| 演进阶段 | 对应目录 / 构建入口 | 定位与现状 | 0.5.0 是否参与构建 |
| :--- | :--- | :--- | :---: |
| **第一代：PC 桥接原型** | `bridge/`、`source/client.cpp`、`include/client.hpp` | 通过电脑/WSL 运行官方 `quarkclouddrive` CLI 提供局域网自签 HTTPS 中转与暂存 | 否（历史归档） |
| **第二代：自绘初版（0.3.1）** | 根目录 `Makefile`、`tools/package.py` | Switch 直连 HTTPS + CPU 软解自绘帧缓冲，仅支持基础 MP4/图/TXT 与口令保险库 | 仅保留作参考 |
| **第三代：统一单版本（0.5.0）** | `borealis/`、`native/`、`native/upstream/wiliwili/`、`tools/package_borealis.py` | **当前主线**：Borealis UI + wiliwili MPVCore OpenGL 渲染 + 云端 HLS + PDF/Office 预览 + 并发预读/分片下载 + 完整诊断 | **是（主发布线）** |

> 通用安全工具 `source/util.cpp` 与 `include/util.hpp`（UTF-8 解码、FAT32 安全文件名清洗、防覆盖编号）在原生层与主机测试中继续复用。

### 关键技术设计要点

1. **wiliwili MPVCore OpenGL 渲染与真实换帧回执（`QDNX_WINDOW_SWAP`）**
   - 通过 `tools/import_wili_core.py` 校验引入 `wiliwili v1.6.0` 的 `MPVCore` OpenGL 着色器、单纹理 FBO 与 Switch 解码参数，改造为按播放会话独立生命周期管理（非进程全局单例）。
   - 采用 `fbo-format=rgba8` 降低 GPU 带宽开销，`video-timing-offset=0.033333` 预留 2 个 60Hz 刷新周期，结合 `NEXT_FRAME_INFO` 目标时钟过滤与 `BLOCK_FOR_TARGET_TIME=0`（不阻塞 UI 线程）；仅在 `--wrap=glfwSwapBuffers` 实际完成窗口换帧后调用 `mpv_render_context_report_swap`，避免虚报换帧导致跳帧与掉帧（真机 720p25 同机 A/B 实测实呈帧率由 `18.57 fps` 提升至 `24.92 fps`，VO 输出丢帧由 `75` 降至 `3`，详见 [diagnostics/0.4.3-sync.2/真机换帧对照.md](diagnostics/0.4.3-sync.2/真机换帧对照.md)）。
2. **链接器 `--wrap` 安全边界与硬解实情**
   - 通过 10 个链接器 `--wrap` 符号统一收口 FFmpeg/mpv 网络入口与 TLS 证书加载：向 mbedTLS 注入 Horizon OS 系统内置根证书（`sslGetCertificates(SslCaCertificateId_All)`），仅允许不透明进程内句柄进入播放器，不开放本地代理端口，不将临时签名 URL 或 Cookie 暴露给外部组件或日志。
   - **硬解机制说明**：默认优先硬件解码（`hwdec=auto`）。受限于锁定的常规 `switch-libmpv 0.36.0-3`（其 GL interop 驱动表为空），Switch 上硬解实际运行于 **`nvtegra-copy`** 路径（Tegra NVDEC 硬件解码 → 硬件帧回读 → OpenGL FBO 渲染）；软解限制在 4,194,304 像素（约 2K）以内，超限的 4K H.264/HEVC/VP9 仅做一次严格硬解尝试（≤8,847,360 像素）而不会盲目回退高分软解。
3. **Switch 网络与存储吞吐调优**
   - `borealis/qdnx_switch_init.c` 在应用模式下将 libnx BSD Socket 接收缓冲区由默认 `64 KiB / 256 KiB` 扩大至 **初始 `256 KiB` / 最大 `2 MiB`**（16 会话），配合 `SO_RCVBUF=1 MiB`、`TCP_NODELAY`、双 libcurl 句柄隔离及跨域 CDN 无 Cookie 连接/TLS 复用池，显著提升高 RTT 下的流媒体与下载吞吐。
   - 在线播放默认强制纯内存缓存（`cache-on-disk=no`，默认 10 MiB，可选 0/10/20/50/100 MiB），避免 Switch SD 卡同步写缓存造成的多秒卡顿。

---

## 功能模块详解

### 1. 账号登录、加密会话与个人中心（`qdnx_client` / `qdnx_vault`）
- **本机二维码扫码登录**：直接向 `uop.quark.cn` 申请 180 秒有效二维码（`qrcodegen` 绘制），手机夸克扫码确认后完成鉴权，不支持也无需手动导出导入 Cookie。
- **自动加密恢复**：使用 Switch 硬件随机数 `csrngGetRandomBytes` 生成独立密钥 `resume.key`，结合 **AES-256-GCM**（头魔数 `QDNXVLT1` 认证）加密会话保存至 `resume.qdv`；退出应用（`+`）保留登录态，主动「退出登录」时**先删密钥再删密文**，不影响其他设备也不删除已下载文件。
- **个人中心**：展示异步裁剪头像、昵称、脱敏 ID/手机号、会员徽章（普通 / VIP / SVIP / SVIP+ / 体验 / 88VIP 与有效期）及云端容量进度条。

### 2. 网盘浏览、排序与「最近」同步（`qdnx_history` / `qdnx_borealis_browser`）
- **目录浏览与排序**：支持多级目录进入与面包屑返回、每页 50 项分页（`L / R`）、刷新（`X`），以及按 **修改时间 / 文件名 / 大小 / 文件类型** 升序或降序排序（偏好自动持久化至 `settings.json`）。
- **「最近」云端同步与本地融合**：
  - **最近观看视频**：拉取夸克 `file/mix_list` 最近 30 天记录并异步加载视频封面缩略图，自动批量校验文件有效性，支持一键清空记录。
  - **最近打开记录**：拉取 `behavior/recent/list` 同步全类型文件打开历史，支持单条移除（仅移出记录，不删云端文件）。
  - **断点续播与云端回写**：视频自动续播（已播 ≥5s 且未看完）、PDF 自动续读至上次页码；独立后台线程 `BehaviorSyncWorker` 按节流策略（首帧立即上报、播放中每 30s 心跳、暂停/拖进度防抖、退出终态上报）同步回夸克云端并融合写入本地 `history.json`。

### 3. 在线媒体播放（`qdnx_media` / `qdnx_playback` / `qdnx_hls` / `qdnx_borealis_wili`）
- **支持格式**：
  - **31 种视频格式**：`mp4, m4v, mov, 3gp, 3gpp, 3g2, fmp4, mkv, webm, ts, mts, m2ts, avi, flv, mpg, mpeg, vob, wmv, asf, ogv, mxf, rm, rmvb, dv, m2v, m1v, h264, 264, h265, 265, hevc`（按文件头魔数白名单识别解复用器）。
  - **13 种音频格式**：`m4a, m4b, mp3, flac, wav, wave, aac, ogg, oga, opus, aiff, aif, ape`（基于 Horizon `hos` 音频输出，读取内嵌曲名/艺人元数据）。
- **多源流策略与云端清晰度**：
  - **原画直连**：走 `drive-pc.quark.cn/1/clouddrive/file/download` 取链，支持 401/403 单次自动续链及 **4 连接 × 2 MiB 并发预读器（`ParallelPrefetchReader`）**。
  - **云端转码 HLS**：异步查询 `file/v2/play` 已完成且账号有权限的 H.264 点播档位（按真实宽高标注），兼容 **MPEG-TS** 与带 `EXT-X-MAP` 的 **fMP4** 清单；通过 `qdnxmem://hls/` 虚拟内存清单 + 单 GET 流式交付（`QDNX_HLS_ONE_GET`）消除重复探测开销，并对 fMP4 跳转采用分片级重开规避 FFmpeg 7.1 已知丢帧缺陷。
- **播放器交互与中文字幕**：
  - 移植自 wiliwili v1.6.0 的全屏 OSD，支持 **10 档倍速**（`0.25×`–`4×`）、**5 种画面比例**（自动适配 / 拉伸 / 裁切填满 / 4:3 / 16:9）、水平镜像、内封多音轨与内封字幕切换、锁屏、音量控制、同目录播放列表与进度条缓存可视化。
  - **中文字幕字体链**：按优先级自动加载 `sdmc:/config/quarkdrivenx/fonts/` 自定义字体 → 导出 Switch 系统共享简体中文字体 → 兜底导出 RomFS 内置 `NotoSansSC.ttf` 供 `libass` 渲染。

### 4. 多格式纯内存预览（`qdnx_image` / `qdnx_pdf` / `qdnx_office`）
| 类型 | 支持扩展名 | 实现内核与资源上限 | 特性说明 |
| :--- | :--- | :--- | :--- |
| **图片** | `jpg, jpeg, png, webp` | `libjpeg`（DCT 1/2/4/8 缩解）+ `libpng` + `libwebp` + `stb_image` 兜底；上限 64 MiB / 24000×24000 | O(dstW) 流式降采样，自动处理 JPEG EXIF 1–8 旋转与 CMYK/YCCK 色彩；超限时自动回退云端缩略图 |
| **纯文本** | `txt, md, log, ini, cfg, json, csv, tsv, xml, srt, lrc, vtt, yaml, yml, toml, nfo` | 内置 UTF-8 分页引擎；每页 256 KiB | 支持 UTF-8 BOM、跨页多字节字符完整性保护、手柄滚动翻页与触屏滑动 |
| **PDF** | `pdf` | 静态裁剪 **MuPDF 1.28.6**；6×128 KiB Range LRU 块缓存、24 MiB 单次读预算、48 MiB 堆上限 | 按需随机读取，不下载整本；支持 100%–300% 六档缩放、拖拽平移、滑屏翻页与页码续读；禁用 JS/表单 |
| **Office** | `docx, xlsx, pptx` | 静态裁剪 **libarchive 3.8.11**（只读 ZIP）+ **TinyXML2**；网络预算 ≤16 MiB | 按 ZIP 中央目录经 Range 跳过图片附件仅解必需 XML，提取正文/表格/工作表单元格/幻灯片文本 |

### 5. 高速直连下载（`qdnx_client` / `qdnx_switch`）
- 对 ≥8 MiB 文件先发 `Range: 0-0` 探测，确认 `206` 与强 `ETag` 后自动启用 **4 连接 × 4 MiB 并发分片下载**（`curl_multi` + `If-Range` + 单块重试）；不支持时无缝回退单 GET 流式下载。
- 预分配文件大小减少 FAT32 碎片，后台独立写卡线程以 2 MiB 聚拢写盘（8 MiB 队列背压），先写 `.qdnx-*.part` 临时文件并校验完整长度及 `fsFileFlush` 后原子重命名，同名自动追加 `(2)` 防覆盖；单文件上限 `4 GiB − 1 B`（兼容 FAT32），随时按 `B` 取消并自动清理临时文件。

### 6. 内置诊断、网速测试与回归测试
- **播放器实时诊断（播放中按 `−`）**：纯内存脱敏展示授权/首块/首帧/跳转耗时、实时取流速率、平均码率、可播缓存、再缓冲统计、`hwdec-current`、FFmpeg 探针观测的 NVTEGRA 帧数与回读耗时、真实提交 fps 与停顿归因。
- **首页「网速诊断」面板**：提供夸克线路短窗测速（≤32 MiB / 8s，不落盘）、上次播放与下载的 **收包 / 写卡 / 刷盘 / 改名** 分项耗时记录，以及 **单连接 vs 双连接 HTTP/1.1 Range 206 反向对照测速**（`qdnx_rangediag`）。
- **主机端回归测试套件（`native/tests/`，37 个文件）**：无需 Switch 或真实账号，全面覆盖协议、并发下载、加密保险库、图片/文本/PDF/Office 预览、TS/fMP4 HLS、20+ 视频与 8 音频容器解码及 Mesa 无头 OpenGL 60 秒稳态压测。
- **私有实验 USB HID 工具（不编入 0.5.0 正式版）**：`qdnx_usb_live` / `qdnx_sync_lab` 与 `tools/usb_*.py` 仅在实验构建宏下用于真机只读性能采样。

### 7. 明确的功能边界
当前版本定位为“只读浏览、在线播控、预览与下载”客户端，**明确不支持**：
- 云盘搜索、文件上传、新建文件夹、云端重命名/移动/删除、回收站、分享/转存、离线下载；
- 手动导入 Cookie、跨重启断点续传、整个文件夹打包下载；
- 外挂同名字幕自动加载、加密 PDF / OCR、旧版 `.doc/.xls/.ppt` 预览、NSP/XCI 安装包直接分发。

---

## 操作说明

同时支持 Joy-Con / Pro 手柄与 Switch 掌机触屏（点击、滑动列表、拖拽进度条/平移页面）：

| 场景 | 常用按键与触屏操作 |
| :--- | :--- |
| **网盘 / 最近 / 个人页** | 方向键/左摇杆移动，**A** 打开目录/操作菜单，**B** 返回上级，**L / R** 翻页，**X** 刷新，**Y** 排序面板（个人页为退出登录），**ZL / ZR** 切换侧栏分区，**−** 网速诊断，**+** 退出应用（保留加密登录态） |
| **全屏视频 / 音频播放** | **A** 暂停/继续，**← / →** 快退/快进（支持防抖合并），**L / R** 大幅跳转，**ZL / ZR** 调整倍速，**Y** 打开右侧设置抽屉（清晰度/音轨/字幕/比例/镜像/倍速/选集），**−** 打开/关闭实时播放诊断，**B** 退出播放；轻触画面唤出/隐藏 OSD，拖动进度条松手提交跳转 |
| **图片 / TXT / PDF / Office 预览** | **B** 返回；TXT / Office 用 **↑ / ↓** 滚动、**L / R** 翻页或切换工作表/幻灯片；PDF 支持多档缩放、十字键/摇杆/触屏拖拽平移及左右滑屏翻页 |
| **下载过程** | 按 **B** 或点击「取消下载」随时中止并自动清理 `.qdnx-*.part` 临时文件 |

---

## 仓库目录结构

```text
QuarkDriveNX/
├── CMakeLists.txt                  # PC 主机端离线构建与 37 文件回归测试配置
├── borealis/                       # 0.5.0 统一单版本 Switch 构建与 Borealis UI 层
│   ├── CMakeLists.txt              # Switch 0.5.0 主构建配置（23 项特性宏 + 10 项 --wrap 符号）
│   ├── switch-toolchain.cmake      # devkitA64 交叉编译工具链
│   ├── qdnx_switch_init.c          # Switch BSD 2 MiB 大接收窗与系统初始化
│   ├── qdnx_borealis*.cpp/.hpp     # 浏览视图、浅/深色主题、按钮配色、呼吸焦点与加载动效
│   ├── qdnx_borealis_wili.cpp/.hpp # wiliwili 风格全屏播放器 OSD 与抽屉设置实现
│   ├── qdnx_ui_sound.cpp/.hpp      # qlaunch.bfsar 原厂音效解码与程序化合成兜底
│   ├── WILIWILI-REFERENCE.md       # 与 wiliwili v1.6.0 (88e5876) 源码对照记录
│   └── README*.md                  # 0.5.0 简介及各演进里程碑技术笔记
├── native/                         # 跨平台 C++17 核心层（40 头文件 + 26 源文件）
│   ├── include/ & source/          # 协议、会话保险库、历史、并发预读、HLS、mpv/OpenGL、PDF/Office、诊断
│   ├── upstream/wiliwili/          # 经校验导入的 wiliwili v1.6.0 MPVCore 片段与 11 个 OSD 图标
│   └── tests/                      # 37 个主机端离线单元测试与 OpenGL/HLS/容器回归用例
├── source/ & include/              # util.cpp/hpp（通用 UTF-8 与安全文件名工具）及历史 client.cpp
├── bridge/                         # [历史归档] 第一代 Python CLI 局域网桥接原型（不参与构建）
├── third_party/                    # 内置单头文件库（nlohmann/json, qrcodegen, stb_image, stb_truetype）
├── tools/                          # 依赖清单 (media-deps.json)、裁剪构建脚本 (PDF/Office)、导入与打包脚本
├── diagnostics/                    # 实机播放、换帧对比与 Range 测速原始数据及分析报告
├── licenses/                       # 完整第三方开源许可证合集（GPL/LGPL/AGPL/Apache/MIT/BSD 等）
├── art/                            # 应用图标 (256x256 JPEG)
├── HOME-MENU.md                    # Sphaira / NTON 创建 Switch HOME 菜单图标说明
├── MEDIA-DEPENDENCIES.md           # 静态媒体库版本、校验值与分发合规说明
├── MEDIA-COMPATIBILITY-STUDY.md    # 媒体与文档兼容性路线调研
├── PLAYBACK-OPTIMIZATION.md        # 播放链路优化规划与策略说明
├── PLAYBACK-COMPARISON.md          # 桌面播放 A/B 实测对照报告
├── PC-PLAYBACK-STUDY.md            # 夸克 PC 端与 Switch 在线播放链路对比
├── Makefile                        # [历史参考] 0.3.1 纯 CPU 自绘版构建入口
└── README.md
```

---

## 参考实现来源与第三方依赖

### 1. 直接引用、移植或仓库内嵌的上游源码与资源

| 来源项目 | 版本 / Commit | 许可证 | 项目内路径与用途 |
| :--- | :--- | :--- | :--- |
| **[xfangfang/wiliwili](https://github.com/xfangfang/wiliwili)** | `v1.6.0` (`88e5876`) | **GPL-3.0** (`licenses/wiliwili-COPYING.txt`) | 经 `tools/import_wili_core.py` 与 `tools/import_wili_osd.py` 校验导入 `MPVCore` OpenGL FBO/着色器/Switch 解码选项及 11 个播放器 OSD SVG/内嵌 PNG 资源（`native/upstream/wiliwili/`） |
| **[nlohmann/json](https://github.com/nlohmann/json)** | `3.12.0` | MIT | `third_party/nlohmann/json.hpp`，JSON 解析与序列化 |
| **[Project Nayuki QR Code generator](https://www.nayuki.io/page/qr-code-generator-library)** | C 版 | MIT | `third_party/qrcodegen.c/.h`，扫码登录二维码矩阵生成 |
| **[nothings/stb](https://github.com/nothings/stb)** | `stb_image` v2.32 / `stb_truetype` v1.28 | Public Domain / MIT | `third_party/stb_image.h`（图片兜底解码）与 `stb_truetype.h`（传统渲染器字形） |

### 2. 直接静态链接与打包的第三方开源库

| 组件 | 锁定版本 / Commit | 许可证 | 来源与用途 |
| :--- | :--- | :--- | :--- |
| **[xfangfang/borealis](https://github.com/xfangfang/borealis)** | `5f08b286f3df737f3321d2247a6fe633fcead03c` | Apache-2.0（含 NanoVG、Yoga、fmt、Tweeny、TinyXML2 9、switch-libpulsar） | Switch 原生 UI、TinyXML2（供 Office 预览复用）、`switch-libpulsar`（`qlaunch.bfsar` 音效解码） |
| **GLFW** | `3.3.4` | zlib/libpng | Switch OpenGL 窗口与上下文后端（`libglfw3.a`） |
| **Switch libmpv** | `0.36.0-3` | **GPL-2.0+ / LGPL-2.1+** | 来自 [wiliwili releases v0.1.0](https://github.com/xfangfang/wiliwili/releases/tag/v0.1.0)，媒体播放引擎与 `hos` 音频输出 |
| **Switch FFmpeg** | `7.1-1` | **LGPL-2.1+ / GPL** | 同上，容器解复用、软解与 NVTEGRA 硬解后端 |
| **[MuPDF](https://github.com/ArtifexSoftware/mupdf-downloads/releases/tag/1.28.6)** | `1.28.6` | **AGPL-3.0** | 经 `tools/build_pdf_lib.sh` 裁剪编译静态库负责 PDF 渲染，并复用内置 `libjpeg` 做流式 JPEG 缩解 |
| **[libarchive](https://github.com/libarchive/libarchive/releases/tag/v3.8.11)** | `3.8.11` | BSD | 经 `tools/build_office_lib.sh` + `tools/archive_readonly.cmake` 裁剪为只读 ZIP，负责 Office OOXML 解压 |
| **devkitPro / devkitA64 / libnx & portlibs** | 详见 [tools/media-deps.json](tools/media-deps.json) | ISC / MIT / Apache-2.0 / BSD / curl / zlib 等 | `switch-curl`、`switch-mbedtls`、`switch-dav1d`、`switch-libass`、`switch-freetype`、`switch-harfbuzz`、`switch-libpng`、`switch-libwebp`、`switch-mesa`、`switch-libdrm_nouveau` 等 |
| **Noto Sans SC**（可选 RomFS 字体） | `NotoSansSC.ttf` | SIL OFL | 构建期经 `QDNX_FONTS_DIR` 打包，作无固件环境界面与字幕兜底字体 |

> 历史 Deko3D 实验依赖清单保留于 [tools/deko3d-deps.json](tools/deko3d-deps.json)，0.5.0 正式版不链接。所有媒体依赖校验值与分发说明见 [MEDIA-DEPENDENCIES.md](MEDIA-DEPENDENCIES.md)。

### 3. 技术方案与协议参考来源（设计参考，未直接复制源码）

- **[xingzhe11011/quark-drive](https://github.com/xingzhe11011/quark-drive/tree/561ff6d1415c5f7e5be7533cc5ff2719fbe7f352)**（MIT）：扫码登录与常规网盘 API 请求流程参考。
- **[lich0821/QuarkPan](https://github.com/lich0821/QuarkPan)**：无 Range 场景单 GET 整文件流式下载策略参考。
- **[guyiicn/ReaderNX](https://github.com/guyiicn/ReaderNX)** & **[DigitalVlad/BookReader-for-Nintendo-Switch](https://github.com/DigitalVlad/BookReader-for-Nintendo-Switch)**：Switch 端 MuPDF 分页渲染思路参考。
- **[proconsule/nxmp](https://github.com/proconsule/nxmp)** & **[proconsule/NXMilk](https://github.com/proconsule/NXMilk)**：Switch 媒体/纯音频播放器架构调研（详见 [MEDIA-COMPATIBILITY-STUDY.md](MEDIA-COMPATIBILITY-STUDY.md)）。
- **[NaGaa95/sphaira](https://github.com/NaGaa95/sphaira)** & **[rlaphoenix/NTON](https://github.com/rlaphoenix/NTON)**：Switch HOME 主界面 NRO 转发器方案（详见 [HOME-MENU.md](HOME-MENU.md)）。
- **[Atmosphère](https://github.com/Atmosphere-NX/Atmosphere)**（`libstratosphere` USB `DsInterface`）、**AndroidX Media3/ExoPlayer**（缓冲分层）、**Shaka Player**（带宽估算）、**RFC 8216 (HLS)**、**RFC 9110 (`If-Range`)** 与 **Microsoft OOXML 规范**：流媒体缓冲、并发控制、文档解析与实验 USB 诊断协议参考。

---

## 构建、测试与打包

### 1. PC 桌面端离线回归测试（无需 Switch 或真实账号）

```sh
cmake -S . -B build-host
cmake --build build-host --config Release
ctest --test-dir build-host -C Release --output-on-failure
```

按需可开启更多桌面回归开关（Linux / WSL 推荐）：

| CMake 开关 | 说明 |
| :--- | :--- |
| `-DQDNX_TEST_VAULT=ON` | 需 mbedTLS 2.28 开发包，验证 AES-256-GCM / PBKDF2 会话加解密 |
| `-DQDNX_TEST_PLAYER=ON` | 需 `ffmpeg`、`pkg-config`、`libmpv`，合成 20+ 视频容器与 8 种音频真实解码回归 |
| `-DQDNX_TEST_OPENGL=ON` | 需 Mesa 无头 `egl`/`gl`，测试 OpenGL FBO 帧呈递与 60s 稳态压测 |
| `-DQDNX_TEST_HLS=ON` | 仅 Linux/WSL，经 ELF 符号插桩回归 TS HLS 切档与高码率原画 Range |
| `-DQDNX_TEST_PDF=ON` | 配合 `tools/build_pdf_lib.sh ... host` 回归 MuPDF 渲染与 Range 块缓存 |
| `-DQDNX_TEST_OFFICE=ON` | 配合 `tools/build_office_lib.sh ... host` 回归 DOCX/XLSX/PPTX 解析 |

### 2. Switch 0.5.0 统一单版本交叉编译与打包

前置准备：`devkitA64`、`libnx`、按 [tools/media-deps.json](tools/media-deps.json) 校验的 Switch 媒体库前缀、固定提交 `5f08b286f3df737f3321d2247a6fe633fcead03c` 的 `borealis`、Switch `GLFW 3.3.4`、`MuPDF 1.28.6` 源码与 `libarchive 3.8.11` 源码：

```sh
export DEVKITPRO=/opt/devkitpro
export MEDIA_PORTLIBS=/path/to/switch-media-prefix

# 1. 静态交叉编译裁剪版 MuPDF 与只读 libarchive
bash tools/build_pdf_lib.sh /path/to/mupdf-1.28.6-source /path/to/mupdf-switch-libs switch
bash tools/build_office_lib.sh /path/to/libarchive-3.8.11 /path/to/libarchive-switch switch

# 2. 编译 0.5.0 统一单版本 QuarkDriveNX.nro（可追加 -DQDNX_FONTS_DIR=/path/to/fonts 打包 NotoSansSC.ttf）
cmake -S borealis -B build-switch -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$(pwd)/borealis/switch-toolchain.cmake" \
  -DQDNX_BOREALIS_DIR=/path/to/borealis \
  -DGLFW_PORTLIBS=/path/to/switch-glfw-prefix \
  -DMEDIA_PORTLIBS="$MEDIA_PORTLIBS" \
  -DQDNX_MUPDF_SOURCE=/path/to/mupdf-1.28.6-source \
  -DQDNX_MUPDF_LIBS=/path/to/mupdf-switch-libs \
  -DQDNX_ARCHIVE_SOURCE=/path/to/libarchive-3.8.11 \
  -DQDNX_ARCHIVE_LIB=/path/to/libarchive-switch/libarchive/libarchive.a
cmake --build build-switch --target qdnx_nro -j4

# 3. 校验产物并生成发布包、合规源码包与校验文件（输出至 dist/）
python tools/package_borealis.py build-switch/QuarkDriveNX.nro \
  /path/to/borealis /path/to/glfw-3.3.4.zip \
  --mupdf-archive /path/to/mupdf-1.28.6-source.tar.gz \
  --libarchive-archive /path/to/libarchive-3.8.11.tar.xz
```

打包输出：`dist/QuarkDriveNX.nro`、`dist/QuarkDriveNX-Switch.zip`、`dist/QuarkDriveNX-Source.zip` 与 `dist/SHA256SUMS.txt`。

> 若需构建历史 0.3.1 纯 CPU 自绘版，可在仓库根目录执行 `make -j4 && python tools/package.py`。

---

## 实机安装与部署

1. 将 `dist/QuarkDriveNX-Switch.zip` 解压覆盖到 Switch SD 卡根目录。
2. **强烈建议以完整应用模式启动**：在 Switch 主界面**按住 `R` 键打开任意已安装游戏（Title Override）**进入 Atmosphère 的 `hbmenu`，再启动 **云栈 · QuarkDriveNX**，以获得完整内存、2 MiB TCP 接收窗口、视频硬解与 PDF/Office 渲染能力。
3. 如需在 Switch HOME 主界面添加桌面图标，请按照 [HOME-MENU.md](HOME-MENU.md) 使用本机 **Sphaira** 或 PC 端 **NTON** 创建转发器（后续更新只需替换 NRO）。

### Switch SD 卡文件布局

```text
sdmc:/
├── switch/
│   ├── QuarkDriveNX/
│   │   ├── QuarkDriveNX.nro     # 0.5.0 主程序
│   │   ├── licenses/            # 第三方开源许可证
│   │   └── downloads/           # 网盘下载保存目录（下载中临时文件为 .qdnx-*.part）
│   └── QuarkDriveNX-Borealis/
│       ├── resume.qdv           # [运行期生成] AES-256-GCM 加密会话密文
│       └── resume.key           # [运行期生成] 本机随机加密密钥（退出登录时优先销毁）
└── config/
    └── quarkdrivenx/
        ├── settings.json        # [运行期生成] 排序、播放偏好与缓存设置
        ├── history.json         # [运行期生成] 本地历史与断点续播融合记录
        ├── fonts/               # 字幕字体目录（自动导出系统字体，也可放入自定义 .ttf/.otf/.ttc）
        └── mpv.conf             # [可选] 仅支持覆写 cache / cache-on-disk / gpu-shader-cache 三项
```

---

## 开源协议、分发合规与安全提示

- **开源协议与分发合规**：本项目源码基于 **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)** 开源。0.5.0 构建的 `QuarkDriveNX.nro` 二进制发行版静态链接了 **GPL-3.0**（wiliwili 移植代码）、**GPL-2.0+ / LGPL-2.1+**（Switch `libmpv` / `FFmpeg`）、**AGPL-3.0**（`MuPDF 1.28.6`）以及 Apache-2.0 / MIT / BSD / zlib / ISC 组件，合并后的二进制分发同时遵守 AGPL-3.0 与 GPL-3.0 §13 的对应源码分发义务。所有第三方许可证原件存于 [licenses/](licenses/)；任何对外再分发均须保留对应许可证声明并提供随 Release 发布的 `QuarkDriveNX-Source.zip` 及完整构建记录。
- **排障与安全**：遇到 HTTPS 证书错误时请先核对 Switch 系统日期与时间，切勿关闭证书校验；反馈问题时只需提供 Switch 系统版本、Atmosphère 版本、hbmenu 进入方式与界面错误编号，**切勿分享登录二维码、Cookie 或任何签名下载地址**。
- **非官方声明**：本项目为第三方学习与个人自用客户端，并非夸克官方发布的 Switch SDK，服务端接口随时可能调整，请遵守夸克网盘服务条款与相关法律法规。

---

## AI 生成声明

> **说明**：本项目的所有工作（包括架构设计、源码实现、构建脚本与说明文档）均由 AI 生成。
