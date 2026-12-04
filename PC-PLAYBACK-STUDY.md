# 夸克 PC 与 Switch 在线播放链路对照

对照对象：Windows 安装目录 `D:/Program Files/QuarkCloudDrive/7.5.0.827`，以及 Switch OpenGL 版 0.4.7-pc.2。只读检查了桌面安装包和进程的模块列表，没有抓取会话、媒体地址或账户响应。

## PC 版看到了什么

| 阶段 | 观察 | 证据位置 |
| --- | --- | --- |
| 调起云视频 | 文件列表把文件 ID、文件信息、场景和可能已有的播放信息交给桌面播放器，云文件的本地路径参数为空。主进程尝试 Apollo/Flutter 路径，调起失败时可用 Web 播放器。 | `app.asar → dist/renderer/index.js` 字节 3,842,549 起；`dist/main/main.js` 字节 652,080–658,250 |
| 提前查画质 | 桌面渲染层存在按文件 ID 批量预取播放信息的路径：`POST https://drive-pc.quark.cn/1/clouddrive/batch/file/play/info`。请求列出多个候选档位，渲染层按文件 ID 复用结果。预取、连接预热和媒体预加载有配置开关，不是每次开播都必走。 | `dist/renderer/index.js` 字节 7,656,537–7,660,600、7,938,994–7,939,459 |
| 分片格式 | 桌面包还存在 `POST https://drive-pc.quark.cn/1/clouddrive/file/v2/play` 辅助函数，带 `supports: "fmp4"` 能力声明。它不能证明某一部视频一定返回 fMP4、1080P 或 4K。 | `dist/renderer/index.js` 字节 5,425,874、5,425,992，以及生产主机配置 4,887,011 |
| 原生媒体引擎 | PC 正在运行的该版本进程中已加载 Flutter 组件、`libu3player.dll` 和 `libapolloffmpeg.dll`。x64 播放库导入 FFmpeg 的打开、读帧、跳转及 AVIO 函数，并有 D3D11/DXVA2 绑定。模块加载不等于观察到某次播放实际走硬解。 | 进程模块列表与 `libu3player.dll` PE 导入表 |

`app.asar` SHA-256：`d659c845b6f016ae30ff0ba9c9afe0235567cd708041fcd34aea479366302e86`。直接核对的两个打包 JS 文件均匹配各自 ASAR 内嵌摘要。REA 包清单证据：`ev_ba44006d7d56b052adb5c625bd6c504c57d32eb718aa2b7b308ea53b48a93024`；主进程自动语义分析只留下部分记录 `ev_33c5665a53f7f57a54ac09c918c319a1dd6c19de54a926a52126485705d3ae3f`，主链路结论来自直接读取校验过的 JS，而不是该部分记录。未以其他组件的解包文件作证。

## Switch 当前的区别

- **原画**：从 `drive-pc.quark.cn/1/clouddrive/file/download` 取得原文件地址，随后由 FFmpeg HTTPS 或 libcurl 的 AVIO 输入边播边读。libcurl 连续读取用开放结尾的 Range，不是每 16 MiB 发一次请求；拖到已缓冲范围外或传输中断时可能重开请求。0.4.7-pc.2 的无 Range 整文件 GET 只用于「保存到 SD 卡」。见 [原画入口](native/source/qdnx_media.cpp#L273)、[网络读取](native/source/qdnx_native_io.cpp#L147) 和 [手动保存](native/source/qdnx_client.cpp#L313)。
- **转码**：使用 `drive.quark.cn/1/clouddrive/file/v2/play`，只接已经转完、允许播放的高／超清 H.264 HLS，并且只解析 MPEG-TS 的受限子集，不支持 fMP4 的 `EXT-X-MAP`。当前每次打开 HLS 分片时，先单独探测前 564 字节，再打开正式读取；查档和切档也有额外的首分片／目标分片探测。见 [清单与探测](native/source/qdnx_hls.cpp#L245) 和 [分片读入](native/source/qdnx_hls_io.cpp#L194)。
- **测速**：主页网络探测使用原画读取路径，不解码也不写 SD 卡；手动保存速度包含 SD 写盘，二者都不能替代 HLS 或原画的实播诊断。

## 下一版建议

1. **先做可对照的 HLS 实验版。** 保持现有授权取源、mpv/OpenGL 和缓存配置，把 MPEG-TS 的首字节检查并入同一次分片读取，把已检查的字节交给解复用器，避免常规路径为每片多发一次 GET。保留 HTTPS 与重定向校验，检查完整或部分响应的边界，不把错误页面交给播放器。
2. **再做 PC 格式兼容。** 对比同账号、同文件能获得的档位、真实宽高和清单类型。只有观察到当前会话有权拿到 fMP4 清单时，再把经过验证的初始化段和媒体段交给已有 FFmpeg 路径。PC 批量预取接口能否用 Switch 的正常扫码会话访问，仍需验证；不搬桌面签名、不调整权限、也不把 PC 的预加载量照抄到 Switch。
3. **单变量 A/B。** 同片、同档、同网络，记录首帧、每分片请求次数、缓冲停顿和跳进度恢复，同时读取硬解状态、解码及输出丢帧。原画与转码分开统计。下一次真机测试才可判断改动是否有效，不能用保存速度或静态分析推断提速。

尚未确认 PC 在这台机器上对某一部影片的实际分片请求次数、使用的码率或硬解路径，也未测试 Switch 扫码会话对 PC 播放接口的兼容性。现有原画读取、HLS 探测与流式保存的三项主机离线用例均通过；未更改播放器代码、缓存或 NRO。
