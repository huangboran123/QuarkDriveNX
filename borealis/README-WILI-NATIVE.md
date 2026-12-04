# 云栈 · wiliwili 在线播放（0.4.4-wili.1）

独立 NRO，目录 `sdmc:/switch/QuarkDriveNX-WiliNative/`，不覆盖其它版本。沿用当前账号、原画、有权限的转码、字幕、倍速、全屏、预览和下载逻辑。播放在 Switch 上完成，不需要电脑或代理。

## 和原版播放器的区别

- 对照的是 [wiliwili v1.6.0 默认 OpenGL](https://github.com/xfangfang/wiliwili/tree/88e5876bea9502d06f46a8656e3530684d3aaf7d)，沿用配套 libmpv 0.36 / FFmpeg 7.1、MPVCore 异步 `loadfile`、OpenGL 单 FBO、Switch 音频和硬件解码路径；没有带入此前试验的换帧参数或 Deko3D。
- 原画和音乐进入 [libmpv 原生网络流](https://github.com/mpv-player/mpv/blob/v0.36.0/stream/stream_lavf.c)，不再由应用按每个读块重新发 Range。现有网盘接口只授权当前资源：播放器只看一个进程内有效的句柄，不能从它得到签名地址或 Cookie。
- 不需账号 Cookie 的授权 CDN 链接尝试由 FFmpeg 持续读 HTTPS；连接只允许当前主机、443 和受信任的 Switch 系统根证书。不同主机的跳转、TLS 不受支持或链接需要 Cookie 时，交给仍验证证书、范围和资源一致性的夸克读取器。它持有一条请求跨多个读取调用；只在实际换位置、可恢复的断线、授权续期或服务端明确限制返回范围时续接。没有跳过会员、账号或文件权限限制。
- 转码仍由 FFmpeg 解复用授权 HLS，选择实际可用的档位。清单由云栈验证，媒体分段也用持续读取，不让内部清单访问其他本地文件或任意地址。不新增播放器缓存；保留用户设置，仍由 libmpv 管理原有缓存。

按 **−** 在诊断中可看实际取流路径：**FFmpeg 原生 HTTPS／夸克授权 HTTPS／授权 HLS**。3 条路都保留真实解码器显示。独立版的离线测试和 NRO 检查不等于已用真实账号真机确认，也不能保证消除过去的卡顿。

构建：启用 `-DQDNX_NATIVE_NET=ON`，目标 `qdnx_borealis_wili_native_nro`。离线持续读回归：主机端 CMake 可设 `-DQDNX_TEST_CURL_HEADERS=<含 curl/curl.h 的目录>` 并运行 `qdnx_native_stream_test`；该目标使用模拟 libcurl，不启动服务器或实际网络。
