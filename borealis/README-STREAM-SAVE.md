# 云栈 · 流式下载版 0.4.7-pc.2

这个版本在 0.4.7-pc.1 的基础上，只修改「保存到 SD 卡」的数据传输方式。
仍用 `drive-pc.quark.cn` 取链，随后像 [QuarkPan](https://github.com/lich0821/QuarkPan/blob/master/quark_client/services/file_service.py#L774-L828)
一样发起一个不带 `Range` 的 GET，边接收边写入 SD 卡，不再每 16 MiB 请求一次。
如果服务器返回 HTTPS 重定向，仍按原有规则检查并跟随。

保留下载进度和取消。先写临时文件，收到完整字节并核对长度后才改成正式文件名；
取消、截断或写入失败不留下成品。单文件仍须小于 4 GiB，不新增断点续传。
播放、预览、测速探测与在线播放缓存策略不变。

把 ZIP 中的 `switch` 文件夹合并到 SD 卡根目录，在 hbmenu 选择「云栈 · 流式下载版」。
旧版可并排保留。对比速度时用同一文件分别执行「保存到 SD 卡」，查看网速诊断里的最近下载结果；
测速按钮本身并不是保存文件。

源码构建选项：`-DQDNX_STREAM_SAVE=ON`，构建目标：`qdnx_borealis_wili_stream_save_nro`。
