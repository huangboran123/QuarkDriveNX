# 云栈 · Office 实验版 0.3.5-office.1

把测试 ZIP 解压到 SD 卡根目录，在大气层的 **hbmenu 应用模式**启动「云栈 · Office 实验版」。

`sdmc:/switch/QuarkDriveNX-Borealis-Office/QuarkDriveNX-Borealis-Office.nro`

此版本基于 PDF 实验版的媒体软解路线，独立安装，不覆盖 PDF 版、媒体版或硬解实验版。共用 Borealis 登录记录；只有主动退出登录才清除记录。本版保留 PDF、图片和文本预览、视频及音乐在线播放、手动下载。

| 格式 | 首版显示内容 |
| --- | --- |
| DOCX | 正文段落、行内换行、表格内文字；不显示页眉页脚、修订删除文字或附件 |
| XLSX | 按工作簿顺序切换工作表，查看已填单元格及其坐标；显示共享文字、布尔值和公式已保存的结果，不计算公式、不格式化日期或数值 |
| PPTX | 按演示顺序切换幻灯片，读取文本框、形状和表格里的文字；不显示图片、图表、动画或讲者备注 |

选中文件按 **A**，再选「查看内容」。方向键或上下滑动可滚动文字，**L / R** 按屏翻动；XLSX 和 PPTX 可按 **ZL / ZR** 或点底部按钮切换工作表/幻灯片。**B** 返回，切换加载时 **B** 可取消读取。文件操作弹窗里的 **X** 仍是手动下载到 SD 卡。

这不是 Office 排版渲染器。旧 `.doc`、`.xls`、`.ppt`、密码保护文件和宏专用格式不支持预览。Office 内容不解包到 SD 卡、不需要电脑桥接。只解析常见 ZIP/Deflate 格式中需要的 XML，不加载文档外链、宏、公式或对象。大包优先用已授权的 HTTP Range 跳过媒体与附件，不允许分段读取时不会降级成整文件下载。

当前上限：每个 XML 部件 2 MiB，ZIP 中央目录 1 MiB/4096 项，每次最多读取 16 MiB 网络正文，每个工作簿/演示文稿最多 256 个可显示部分，文本输出每部分最多 256 KiB 与 5000 个换行。文字达到输出上限时提示截断；解析或解包超限时可手动下载。非标准部件路径与 ZIP64/分卷暂不支持。

## 构建与依赖

- 按 [Open XML 文档结构](https://learn.microsoft.com/en-us/office/open-xml/about-the-open-xml-sdk) 读取相应部件。[libarchive 3.8.11](https://github.com/libarchive/libarchive/releases/tag/v3.8.11) 负责 ZIP 分段读取及解压，使用 Borealis 固定提交内的 TinyXML2 9 解析；MuPDF 保持 1.28.6。上游许可证随包附带。
- `libarchive-3.8.11.tar.xz` SHA-256：`a3dc0872b1b39da34dc18ef1b944f0f11ffd37425d70ae04be679279f1cf43d2`。
- 按 [PDF 版构建步骤](README-PDF.md) 准备 devkitPro、Borealis、MuPDF 和现有媒体库，再运行 `bash tools/build_office_lib.sh /path/to/libarchive-3.8.11 /path/to/archive-switch switch`。在 Borealis CMake 配置额外传入 `-DQDNX_ARCHIVE_SOURCE=/path/to/libarchive-3.8.11` 和 `-DQDNX_ARCHIVE_LIB=/path/to/archive-switch/libarchive/libarchive.a`；构建目标 `qdnx_borealis_office_nro`。
- 桌面可用构建脚本的 `host` 模式；主项目 CMake 打开 `QDNX_TEST_OFFICE`，传入主机 libarchive、源码和 `QDNX_BOREALIS_DIR`。测试用合成 OOXML 样片和内存 HTTP 替身，不运行端口服务。

建议上机先用三种格式各测一份，XLSX/PPTX 来回切换两次，再复测 PDF 翻页和视频。异常时只需提供版本、格式、操作与错误文字，不必分享文件或登录信息。
