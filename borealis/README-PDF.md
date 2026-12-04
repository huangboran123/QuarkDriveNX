# 云栈 · PDF 实验版 0.3.4-pdf.1

把测试 ZIP 解压到 SD 卡根目录，在大气层的 **hbmenu 应用模式**启动「云栈 · PDF 实验版」。

`sdmc:/switch/QuarkDriveNX-Borealis-PDF/QuarkDriveNX-Borealis-PDF.nro`

此版本基于 0.3.3 媒体版（软解路线），与 0.3.3、0.3.3-hw.1、0.3.2-ui.8、0.3.1 并存。沿用 Borealis 登录记录；关闭应用不会清除记录，手动退出登录才会清除。在 PDF 文件的操作框中，A 预览，X 仍下载到 SD 卡。

| 动作 | 手柄 | 触屏 |
| --- | --- | --- |
| 上一页 / 下一页 | L / R；适页时也可按 ← / → | 点击上一页 / 下一页；适页时可左右滑动 |
| 放大 / 缩小 | ZR / ZL | 点击右侧放大 / 缩小 |
| 移动放大后的页面 | 十字键或左摇杆 | 拖动页面 |
| 恢复适页 | X | 点击「适合页面」 |
| 返回 / 取消读取 | B | 点击底部的返回 / 取消提示 |

支持 100%、125%、150%、200%、250%、300% 六档。缩放不重新请求文件；PDF 纸面保持原色，界面跟随 Switch 主题。文字 PDF 和扫描 PDF 均按页面内容渲染，暂不提供 OCR、编辑、表单交互、打开密码或 Office 预览。大 PDF 使用已授权的 HTTP Range 随机读取；缓存最多六个 128 KiB 块，每次开文档或翻页最多请求 24 MiB 正文。缓存和页面都在内存中，不落盘、不建本地代理、不依赖电脑。单页位图最长边不超过 2048 像素，MuPDF 堆设有独立上限。个别超大扫描页、损坏文件或不提供 Range 的大文件可改用手动下载。

## 上机建议

1. 先打开一份 2–3 页的小 PDF，试 L/R、触屏滑动、放大后拖动和返回；确认前后页没有方向错乱。
2. 再试大体积 PDF：翻到第二页、返回第一页，并在加载时按 B 取消。网络拒绝分段读取时应提示，而不是悄悄写入 SD 或改为整文件下载。
3. 回到网盘复测 MP4、MP3、TXT/MD、图片和手动下载。报告问题时提供版本、操作和错误文字，不需要发登录信息或私有文件链接。

## 构建与来源

- 参考 [ReaderNX 的分页渲染](https://github.com/guyiicn/ReaderNX/blob/e7b18c978b081c3533255859b1c4278666487205/source/ebook.c)，没有移植它的 SD 卡书库、网页上传服务或 SDL 界面。
- PDF 引擎为 [MuPDF 1.28.6](https://github.com/ArtifexSoftware/mupdf-downloads/releases/tag/1.28.6)，构建关闭 JavaScript 和其余无关文档处理；预览只绘制 PDF 页面内容，不执行链接、附件或表单动作。MuPDF 的 AGPL 授权文本随包附上。构建源码 ZIP 含本集成的源码和锁定的 MuPDF 源码归档；旧媒体依赖和 Borealis 的来源见 `MEDIA-DEPENDENCIES.md`、`README.md`，对外再发布前应保留对应源码和许可。
- 官方归档 `mupdf-1.28.6-source.tar.gz` SHA-256：`dc85000640a45d90ca9b77b061f6ca67cce0c4d4fbecf8819647baf573eef101`。

沿用 [Borealis 构建步骤](README.md) 的 devkitA64、libnx、媒体依赖和 GLFW 前缀后，在 Linux/WSL 下先构建 MuPDF 静态库，再开启 PDF 目标：

```sh
export DEVKITPRO=/opt/devkitpro
export MEDIA_PORTLIBS=/path/to/switch-media-prefix
bash tools/build_pdf_lib.sh /path/to/mupdf-1.28.6-source /path/to/mupdf-switch switch
cmake -S borealis -B build-borealis -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$(pwd)/borealis/switch-toolchain.cmake" \
  -DQDNX_BOREALIS_DIR=/path/to/borealis \
  -DGLFW_PORTLIBS=/path/to/switch-glfw-prefix \
  -DMEDIA_PORTLIBS="$MEDIA_PORTLIBS" \
  -DQDNX_MUPDF_SOURCE=/path/to/mupdf-1.28.6-source \
  -DQDNX_MUPDF_LIBS=/path/to/mupdf-switch
cmake --build build-borealis --target qdnx_borealis_pdf_nro -j6
```

桌面测试可用同一构建脚本的 `host` 模式，主项目 CMake 打开 `QDNX_TEST_PDF` 后传入主机的 MuPDF 源码/静态库路径。测试用内存 HTTP 替身，不运行端口服务。
