# 云栈 · USB 诊断 2（0.4.2-usb.2）

这是 **0.4.2-gl.4 普通 OpenGL 播放器**的独立真机诊断版。解码、渲染和缓存设置保持原样。这一版用于找出卡顿位置，不是已经验证的流畅度修复。程序和 ZIP 安装目录均与旧版不同。

1. 传文件时，Switch 开 MTP。将 ZIP 中的 `switch` 合并到 SD 卡根目录，或仅将 NRO 放到 `sdmc:/switch/QuarkDriveNX-USB-Live2/`。不用换驱动、重启或删除其他 NRO。Windows 随源提供的 `tools/usb_install_live.py --deploy` 只认此新路径，核对本地版本及 SHA-256，传后回读比对；存在不同内容则不覆盖。
2. 退出 MTP，保持同一根 USB 数据线连接，在 hbmenu 的应用模式打开 **云栈 · USB 诊断 2**。MTP 只能传文件，旧播放器或留在 DBI 的界面不会发送播放样本。
3. 用原来的片段、原画、1× 倍速连续播放约 30–45 秒，不调整缓存，不必打开诊断浮层。电脑只接收数值，不是媒体代理，也不远程操作手柄。停止电脑采集或拔线不影响播放。
4. 电脑端 Python 安装 `hidapi` 后运行 `python tools/usb_live.py --wait 90 --seconds 45`。仅匹配本实验专用的厂商自定义 HID 集合，以换行 JSON 输出，不开放 TCP/UDP 端口。默认不保存日志。该 VID/PID 为私有测试值，不是向公众发售的设备标识。

每秒最多一个样本。确认硬解要看实际解码器 `decoder` 和解码探针的 Tegra 帧 `tegra_frames`，不是设置开关 `hardware_requested`。持续播放的数据窗约两秒，包含源帧率、解码出帧、提交的新画面、最长无新画面的间隔、解码/输出丢帧数，以及 OpenGL 绘制、界面和换帧耗时。播放器暂停或未测到时有些值是 `null`，不是零；相邻样本可能来自同一个窗口，不能累加。收包时间的缺口本身不能区分主线程卡顿、断线与主机调度。计数是可观察的提交，不是对屏幕物理扫描输出的测量。

诊断不读取文件名、账号、Cookie、签名地址，也不把诊断或视频复制到 SD 卡；媒体缓存策略保持与 0.4.2-gl.4 一致。如没有有效数据，不据此判断带宽、软硬解或显示瓶颈。

第一版在真机上能被 Windows 识别为正确产品，HidUsb 却报告 Code 10，采集到 0 个样本。在这一版，读取 HID 描述或报告时，控制端点发完数据后会等待反方向的零长度状态阶段；SET_IDLE 等无数据请求只做确认。收尾顺序与 [Atmosphère 的 DsInterface::CtrlWrite / CtrlDone](https://github.com/Atmosphere-NX/Atmosphere/blob/master/libraries/libstratosphere/source/usb/usb_device.cpp) 一致。修复 USB 枚举不等于修复视频帧率。

常规 Switch 构建保持原 OpenGL、Borealis、MuPDF、libarchive 及 wiliwili MPVCore 依赖，在相同的 CMake 配置中额外启用 `-DQDNX_USB_LIVE_LAB=ON`，构建 `qdnx_borealis_wili_usb_nro`；不开启时普通版本不包含 USB 功能。
