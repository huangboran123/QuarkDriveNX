# Switch 网盘：视频、音乐和文档兼容性调研

基线：Borealis 实验版 `0.3.2-ui.8`。本次检查应用源码、Switch 静态库和固定的 wiliwili 源码，用桌面 libmpv 跑合成样片；**未修改播放器、未重打 NRO、未做 Switch 真机或夸克线上测试。**

## 一、部分 MP4 为什么打不开

MP4 是容器，视频编码、位深、分辨率及音轨是独立变量。当前已经有 MP4/M4V/MOV/3GP、MKV/WebM、TS/MTS/M2TS、AVI、FLV、MPG/MPEG、WMV/ASF 入口。`qdnx_media.cpp` 用文件名开放入口，再按首块签名优先选择受限解复用器；换个扩展名不是换编码。

`qdnx_playback.cpp` 当前是 `hwdec=no`、`MPV_RENDER_API_TYPE_SW`、两条软件解码线程、`max_pixels=4194304`。3840×2160 的源帧有 8294400 像素，超过这条限制；播放器设置里的 480p/720p 只改显示尺寸，解码前的源帧不会变小。也不能直接取消像素上限当作修复，否则会扩大内存使用和卡顿风险。

用现有 `prepareVideo`、`RemoteStream`、`Player` 和内存 HTTP 替身进行补测（不监听端口）：

| 桌面合成样片 | 结果 |
| --- | --- |
| 普通 H.264/AAC MP4、索引在尾部的 H.264/AAC MP4、包含初始化信息的独立 fMP4 | 均出了首帧；尾置索引本身不代表不兼容 |
| 同一份尾置索引 MP4，替身拒绝 Range、只返回整文件 | 打不开，提示不支持分段读取；不是编解码失败 |
| 320×180 HEVC Main10/AAC、320×180 AV1/AAC MP4 | 均出了首帧；不证明 Switch 可以流畅播放同编码的高分辨率版本 |
| 3840×2160 H.264 MP4，无音轨 / 配 AAC | 都没出画面。无音轨时给出 mpv -16；带 AAC 时先触发「已载入」，最终是泛化的 mpv -20。应把「已载入」与「视频轨可播放」分开 |
| 纯音频 ALAC/M4A，经测试入口按 MP4 容器送入 | 桌面 libmpv 识别 ALAC 并走到结束，但没有视频帧；现有网盘没有音频入口，桌面用的是空音频输出，不是 Switch 出声测试 |

现有离线回归另覆盖 MOV、3GP、改名为 MP4 的 HEVC/MKV、VP9/Opus WebM、TS、M2TS、AVI、FLV、MPG 和 WMV。用户手上的失败文件仍需结合实际报码和轨道信息判断，不能全部归因于 4K。

## 二、wiliwili 实际能借什么

- **视频：**核对 [wiliwili v1.6.0 的 MPVCore](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/view/mpv_core.cpp) 和 [Switch FFmpeg 配方](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/scripts/switch/ffmpeg/PKGBUILD)。可复用的是 libmpv 的 OpenGL 渲染上下文、独立视频纹理/FBO、更新回调和 `hwdec-current` 诊断方法。当前链接的 Switch FFmpeg 静态库确实有 H.264、HEVC、MPEG-4 Part 2、VP9 的 NVTEGRA 后端符号；libmpv 同时有 GPU/SW 渲染后端。这不等于网盘已经启用硬解，也不等于这些档次在本机均可用。[NXMP](https://github.com/proconsule/nxmp) 可补充参考通用视频播放器，而不是照搬其独立应用。
- **音频：**wiliwili 有 [B 站 DASH 音轨选择与回退](https://github.com/xfangfang/wiliwili/blob/88e5876bea9502d06f46a8656e3530684d3aaf7d/wiliwili/source/activity/player_base_activity.cpp)，在所核对的版本未发现通用网盘音乐播放器或办公文档阅读器。纯音乐界面更适合参考 [NXMilk](https://github.com/proconsule/NXMilk)。从当前 AArch64 静态库已核实 MP3、AAC、FLAC、Ogg、WAV、AIFF、APE 等解复用器，以及 AAC、ALAC、MP3、FLAC、Vorbis、Opus、PCM、APE 解码器和 libmpv 的 `hos` 音频输出。不需要为了首版再引入一套音频解码库。
- **播放源：**wiliwili 拿的是 B 站返回的多个 DASH 资源，并不是把一条原文件地址变成多档码率。保留夸克授权 Range 读取及内存缓存；只有夸克提供并验证了授权的低码率源，才呈现真正的云端画质切换。

## 三、优先落地方案

1. **P0：先诊断并修复视频。** 给播放器分阶段呈现：授权与 HTTP Range、容器识别、轨道和编码、解码限制或初始化失败、首帧。读取可用的轨道元数据和数值/枚举错误；不要把带签名的 URL、Cookie 或原始请求头写进诊断。保留原缓冲参数，给有视频轨但始终无画面的情况明确错误，不在视频页面默默将其当成音乐。补普通、尾置索引、独立 fMP4、4K、4xx、错误 `Content-Range` 的回归；下载仍可作为显式操作。
2. **P1：Switch 硬解独立实验。** 在 Borealis 渲染线程内接 OpenGL 上下文和 FBO，先验证 H.264/HEVC，再测 10 位 HEVC、VP9 等；用实际 `hwdec-current`、首帧、掉帧和固定码率样片证明表现。可控地回退原软件路径；超出软件上限的样片不得强行回退解码。验收包含切换全屏、拖动、连续开关、HOME 休眠恢复和掌机/底座。AV1 软件解码已有库；高规格能否实时播放不作承诺。若要加扩展名，优先验证 3G2、VOB 等已有容器的变体；不把任意清单、外链或加密内容放开。
3. **P1：纯音乐和通用文本可独立发版。** 音乐首批 MP3、FLAC、WAV、AAC、M4A（AAC/ALAC）、OGG/Opus；纯音频使用同一授权字节流和 `hos`，播放就绪和 seek 完成改由音轨和播放事件判断，而非等待视频帧。提供暂停、进度、曲名、艺人和下一首；先用 mpv 元数据，按需再评估 [TagLib](https://taglib.org/)。文本先支持 UTF-8 TXT、MD、LOG、INI、JSON、CSV/TSV、XML、SRT/LRC，按需分页读取，跨读取边界处理残余字符并限制超长单行。Markdown 首版可看原文，后续用 [MD4C](https://github.com/mity/md4c) 渲染标题/列表等，不执行 HTML、不加载远程资源。
4. **P2：PDF，然后 Office。** PDF 优先做 [MuPDF](https://github.com/ArtifexSoftware/mupdf) 原型：有 [devkitPro Switch 配方](https://github.com/devkitPro/pacman-packages/blob/master/switch/mupdf/PKGBUILD) 和 [ReaderNX](https://github.com/guyiicn/ReaderNX) / [BookReader](https://github.com/DigitalVlad/BookReader-for-Nintendo-Switch) 先例。先给小文件走内存流，按页生成限尺寸位图；长文档再接可取消的 Range 随机读，缓存当前页与相邻页，不承诺每份 PDF 都能只读前几块就预览；EPUB 跟进。禁用脚本和外部资源，受密码保护的文件不绕过。发布前核对 [MuPDF 的 AGPL/商业许可](https://artifex.com/licensing)、依赖版本和源码发布安排；[PDFium](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdfview.h) 有内存与自定义读取接口，可作备选，但尚未在本项目交叉验证。DOCX、XLSX、PPTX 首版使用 [libarchive](https://github.com/libarchive/libarchive/wiki/Examples) + [TinyXML2](https://github.com/leethomason/tinyxml2) 按 [Open XML 文档结构](https://learn.microsoft.com/en-us/office/open-xml/about-the-open-xml-sdk) 做正文、单元格、幻灯片文字预览；先限制解包量、XML 深度和输出行数，不运行公式/宏，不导出文件，不声称复刻原排版。旧 DOC/XLS/PPT 后评估。

约束：全部在 Switch 应用内运行，不需要电脑桥接、额外后台服务或第三方转换；在线播放和预览不将媒体文件写入 SD，用户明确选择「下载到 SD」的功能保留。真机验收记录开源合成样片或用户自有非敏感样片的编码参数、错误码和播放结果，不收账号或网盘链接。
