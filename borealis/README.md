# 云栈 · QuarkDriveNX 0.5.0

统一单版本 Switch 夸克网盘客户端，不再区分多个实验后缀版本。

## 安装与使用

将发布包 `QuarkDriveNX-Switch.zip` 解压到 SD 卡根目录，通过大气层的 **hbmenu 应用模式**（推荐按住 R 启动已安装应用进入全内存模式）启动 **云栈**。

安装路径：`sdmc:/switch/QuarkDriveNX/QuarkDriveNX.nro`

## 核心特性

- **原生浏览与会话管理：** Borealis 原生网盘与个人页，支持系统浅/深色主题、二维码扫码登录与加密本地会话恢复。
- **流畅在线播放：** 基于 wiliwili MPVCore 单纹理 OpenGL/FBO 渲染与窗口真实换帧回执（`QDNX_WINDOW_SWAP`），预留双刷新周期缓冲并按 `NEXT_FRAME_INFO` 目标时钟提交，采用 `fbo-format=rgba8` 降低 Switch GPU 带宽开销；默认仅使用内存缓存（`cache-on-disk=no`），避免 SD 卡同步写卡导致的多秒卡顿与掉帧；支持原画、已授权 TS/fMP4 HLS 清晰度切换、全屏播放器 UI、音轨/字幕/倍速/镜像与播放诊断。
- **文档与媒体预览：** 支持图片、音频、UTF-8 文本、PDF（MuPDF）与 Office 文档预览。
- **直连下载与诊断：** 支持 PC 链路整文件流式下载、SD 写入分项计时与首页网速/Range 对比诊断，全程直连，不需要电脑桥接。

## 构建与打包

需准备 devkitA64、libnx、固定的 Borealis 源码（`5f08b286f3df737f3321d2247a6fe633fcead03c`）、Switch GLFW、媒体库、MuPDF 与 libarchive 静态依赖：

```sh
export DEVKITPRO=/opt/devkitpro
cmake -S borealis -B build-switch -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$(pwd)/borealis/switch-toolchain.cmake" \
  -DQDNX_BOREALIS_DIR=/path/to/borealis \
  -DGLFW_PORTLIBS=/path/to/switch-glfw-prefix \
  -DMEDIA_PORTLIBS=/path/to/switch-media-prefix \
  -DQDNX_MUPDF_SOURCE=/path/to/mupdf-1.28.6-source \
  -DQDNX_MUPDF_LIBS=/path/to/mupdf-switch-libs \
  -DQDNX_ARCHIVE_SOURCE=/path/to/libarchive-3.8.11 \
  -DQDNX_ARCHIVE_LIB=/path/to/libarchive.a
cmake --build build-switch --target qdnx_nro -j4
```

打包统一输出至 `dist/QuarkDriveNX.nro`、`dist/QuarkDriveNX-Switch.zip`、`dist/QuarkDriveNX-Source.zip` 与 `dist/SHA256SUMS.txt`：

```sh
python tools/package_borealis.py build-switch/QuarkDriveNX.nro \
  /path/to/borealis /path/to/glfw-3.3.4.zip \
  --mupdf-archive /path/to/mupdf-1.28.6-source.tar.gz \
  --libarchive-archive /path/to/libarchive-3.8.11.tar.xz
```
